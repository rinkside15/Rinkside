"""Discord webhook E2E (documentation/servers/discord-webhook.md, "Checking it").

Runs rinkside-match against a stand-in Discord on loopback and checks every embed the match server
posts: global chat (linked and not linked), a muted line, admin actions, a problem report, a game
result and its retry, Blaze's event batch, a burst through Discord's rate limits (bucket headers
and a 429), a dead webhook (404) and that the webhook URL never reaches the log.

Leaves in --out: summary.txt (one line per check), posts.json (every message the stand-in
received, 429s marked), match.log. Exit 0 when every check passed.

    py scripts/e2e/discord_webhook_e2e.py --exe tools/rinkside-rs/target/release/rinkside-match.exe --out out/webhook-e2e
"""

import argparse
import json
import os
import socket
import sqlite3
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

SECRET = "e2e-secret-token-do-not-log"
SERVER_KEY = "e2e-server-key"


class Stub:
    """The stand-in Discord: records each message; answers per `mode`."""

    def __init__(self):
        self.posts = []  # every request: {"t", "status", "body"}
        self.lock = threading.Lock()
        self.mode = "ok"  # ok | 404
        self.limit_every = 4  # every 4th accepted message empties the bucket (Reset-After 0.3 s)
        self.answer_429 = set()  # accepted-message numbers to refuse once with a 429 first
        self.accepted = 0
        self.refused_once = set()

    def accepted_bodies(self):
        with self.lock:
            return [p["body"] for p in self.posts if p["status"] == 200]

    def embeds(self):
        return [e for b in self.accepted_bodies() for e in b.get("embeds", [])]


def serve_stub(stub):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_POST(self):
            n = int(self.headers.get("Content-Length") or 0)
            raw = self.rfile.read(n)
            try:
                body = json.loads(raw)
            except ValueError:
                body = {"unparsed": raw.decode("utf-8", "replace")}
            headers = {}
            with stub.lock:
                if not self.path.startswith("/api/webhooks/1/" + SECRET):
                    status = 404
                elif stub.mode == "404":
                    status = 404
                elif (stub.accepted + 1) in stub.answer_429 and (stub.accepted + 1) not in stub.refused_once:
                    stub.refused_once.add(stub.accepted + 1)
                    status = 429
                else:
                    status = 200
                    stub.accepted += 1
                    if stub.accepted % stub.limit_every == 0:
                        headers = {"X-RateLimit-Remaining": "0", "X-RateLimit-Reset-After": "0.3"}
                stub.posts.append({"t": time.time(), "status": status, "body": body})
            reply = json.dumps({"message": "You are being rate limited.", "retry_after": 0.4, "global": False}).encode() \
                if status == 429 else b"{}" if status == 404 else b""
            self.send_response(204 if status == 200 else status)
            for k, v in headers.items():
                self.send_header(k, v)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(reply)))
            self.end_headers()
            self.wfile.write(reply)

    srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def free_port(kind=socket.SOCK_STREAM):
    s = socket.socket(socket.AF_INET, kind)
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Api:
    def __init__(self, port):
        self.base = f"http://127.0.0.1:{port}"

    def call(self, method, path, body=None, token=None, ip=None, key=None, raw=None):
        data = raw if raw is not None else (json.dumps(body).encode() if body is not None else None)
        req = urllib.request.Request(self.base + path, data=data, method=method)
        req.add_header("Content-Type", "application/json")
        if token:
            req.add_header("Authorization", "Bearer " + token)
        if ip:
            req.add_header("X-Forwarded-For", ip)
        if key:
            req.add_header("X-Server-Key", key)
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                text = r.read().decode()
                return r.status, json.loads(text) if text else {}
        except urllib.error.HTTPError as e:
            text = e.read().decode()
            try:
                return e.code, json.loads(text)
            except ValueError:
                return e.code, {"raw": text}


class Report:
    def __init__(self):
        self.lines = []
        self.failed = 0

    def check(self, name, ok, detail=""):
        line = f"{'ok  ' if ok else 'FAIL'} {name}" + (f": {detail}" if detail and not ok else "")
        print(line, flush=True)
        self.lines.append(line)
        if not ok:
            self.failed += 1
        return ok


def field(e, name):
    return next((f["value"] for f in e.get("fields", []) if f["name"] == name), None)


def wait_embed(stub, pred, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        for e in stub.embeds():
            if pred(e):
                return e
        time.sleep(0.1)
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    for f in ("match.db", "match.db-wal", "match.db-shm"):
        try:
            os.remove(os.path.join(out, f))
        except FileNotFoundError:
            pass

    stub = Stub()
    srv = serve_stub(stub)
    hook_file = os.path.join(out, "webhook.url")
    with open(hook_file, "w") as f:
        f.write(f"http://127.0.0.1:{srv.server_port}/api/webhooks/1/{SECRET}\n")
    admins = os.path.join(out, "admins.txt")
    with open(admins, "w") as f:
        f.write("9001\n")

    port = free_port()
    db = os.path.join(out, "match.db")
    log_path = os.path.join(out, "match.log")
    log = open(log_path, "wb")
    env = dict(os.environ)
    env.pop("RINKSIDE_DISCORD_WEBHOOK", None)
    proc = subprocess.Popen([os.path.abspath(a.exe), "--db", db, "--host", "127.0.0.1", "--http-port", str(port),
                             "--tunnel-port", str(free_port(socket.SOCK_DGRAM)), "--server-key", SERVER_KEY,
                             "--admins-file", admins, "--discord-webhook-file", hook_file, "--no-discord-bot"],
                            stdout=log, stderr=subprocess.STDOUT, env=env)
    r = Report()
    api = Api(port)
    try:
        for _ in range(100):
            try:
                if api.call("GET", "/api/status")[0] == 200:
                    break
            except OSError:
                pass
            time.sleep(0.1)
        else:
            r.check("match server starts", False, "no /api/status in 10 s")
            return finish(r, stub, out, proc)

        r.check("server start embed", wait_embed(stub, lambda e: e["title"] == "Match server started") is not None)

        def register(name, ip):
            code, b = api.call("POST", "/api/register", {"username": name, "password": "e2e-password-1"}, ip=ip)
            if code != 200:
                raise RuntimeError(f"register {name}: {code} {b}")
            return b["token"]

        alice, bob, boss = register("alice", "10.0.0.1"), register("bob", "10.0.0.2"), register("boss", "10.0.0.3")
        e = wait_embed(stub, lambda e: e["title"] == "New account" and field(e, "Account") == "alice")
        r.check("sign-up embed (account, not linked, how)", e is not None and field(e, "Discord") == "not linked"
                and field(e, "Signed up with") == "password", json.dumps(e))

        con = sqlite3.connect(db, timeout=10)
        con.execute("UPDATE users SET discord_id='4242', discord_name='alice_d' WHERE username='alice'")
        con.execute("UPDATE users SET discord_id='9001', discord_name='boss_d' WHERE username='boss'")
        con.commit()
        con.close()

        # Global chat, linked: the Discord mention, Markdown and @everyone escaped.
        code, _ = api.call("POST", "/api/chat", {"text": "hi **all** @everyone"}, token=alice)
        e = wait_embed(stub, lambda e: e["title"] == "Global chat" and field(e, "Player") == "alice")
        r.check("global chat posted", code == 200 and e is not None, f"{code} {e}")
        r.check("global chat: linked player's Discord", e is not None and field(e, "Discord") == "<@4242> (alice\_d)", json.dumps(e))
        r.check("global chat: Markdown and mentions escaped", e is not None and "\\*\\*all\\*\\*" in e["description"]
                and "@everyone" not in e["description"], json.dumps(e))
        code, _ = api.call("POST", "/api/chat", {"text": "hello"}, token=bob)
        e = wait_embed(stub, lambda e: e["title"] == "Global chat" and field(e, "Player") == "bob")
        r.check("global chat: not linked", e is not None and field(e, "Discord") == "not linked", json.dumps(e))

        # An admin mute, then a refused line.
        code, b = api.call("POST", "/api/admin/players/bob/mute", {"chat": True, "voice": False, "minutes": 10, "reason": "spam"}, token=boss)
        e = wait_embed(stub, lambda e: e["title"] == "Admin: mute")
        r.check("admin action embed (admin, target with Discord, detail)", code == 200 and e is not None
                and field(e, "Admin") == "boss" and field(e, "Target") == "bob" and field(e, "Discord") == "not linked" and "spam" in (field(e, "Detail") or ""),
                f"{code} {b} {e}")
        code, _ = api.call("POST", "/api/chat", {"text": "muted words"}, token=bob)
        e = wait_embed(stub, lambda e: e["title"] == "Global chat (not sent)")
        r.check("muted line: refused and posted as not sent", code == 403 and e is not None
                and e["description"] == "muted words" and field(e, "Refused"), f"{code} {e}")

        # A problem report.
        code, b = api.call("POST", "/api/reports", raw=b"x" * 3000, token=alice)
        e = wait_embed(stub, lambda e: e["title"] == "Problem report")
        r.check("problem report embed", code == 200 and e is not None and field(e, "Size") == "3 KB"
                and field(e, "Discord") == "<@4242> (alice\_d)", f"{code} {b} {e}")

        # A result, then the result queue's resend: one embed.
        res = {"match_id": "e2e-match-1", "mode": "versus", "host": "alice", "guest": "bob", "host_score": 3, "guest_score": 1}
        c1 = api.call("POST", "/api/server/results", res, key=SERVER_KEY)
        c2 = api.call("POST", "/api/server/results", res, key=SERVER_KEY)
        e = wait_embed(stub, lambda e: e["title"] == "Game result")
        time.sleep(2.5)
        n = sum(1 for e in stub.embeds() if e["title"] == "Game result")
        r.check("game result embed, once despite the resend", e is not None and n == 1 and "match e2e-match-1" in e["footer"]["text"],
                f"{c1} {c2} count {n}")

        # Blaze's events.
        code, _ = api.call("POST", "/api/server/events", {"events": [{"kind": "chat"}]})
        r.check("events without the server key: refused", code in (401, 403), str(code))
        evs = {"events": [
            {"kind": "chat", "name": "alice", "xuid": 1, "where": "game", "target": 77, "mode": "Versus", "text": "gg", "slot": "a"},
            {"kind": "chat", "name": "bob", "xuid": 2, "where": "room", "target": 5, "text": "lobby line", "blocked": None},
            {"kind": "game_created", "game": 78, "name": "alice", "mode": "Versus", "topology": "Dedicated", "matchmade": True},
            {"kind": "relay_failure", "game": 78, "why": "relay lost"},
            {"kind": "bogus"},
        ]}
        code, b = api.call("POST", "/api/server/events", evs, key=SERVER_KEY)
        r.check("events accepted (unknown kinds skipped)", code == 200 and b.get("accepted") == 4, f"{code} {b}")
        e = wait_embed(stub, lambda e: e["title"] == "Game chat")
        r.check("game chat: game id, mode, Discord", e is not None and field(e, "Game") == "77" and field(e, "Mode") == "Versus"
                and field(e, "Discord") == "<@4242> (alice\_d)" and "slot a" in e["footer"]["text"], json.dumps(e))
        r.check("room chat embed", wait_embed(stub, lambda e: e["title"] == "Room chat" and field(e, "Room") == "5") is not None)
        r.check("game created embed", wait_embed(stub, lambda e: e["title"] == "Game created" and field(e, "Host") == "alice") is not None)
        r.check("relay failure embed", wait_embed(stub, lambda e: e["title"] == "Relay failure") is not None)

        # A burst through the rate limits: 300 lines, a 429 on two messages; all arrive once, in order.
        with stub.lock:
            stub.answer_429 = {stub.accepted + 2, stub.accepted + 5}
        burst = [{"kind": "chat", "name": "bob", "where": "game", "target": 90, "text": f"burst {i}"} for i in range(300)]
        t0 = time.time()
        code, b = api.call("POST", "/api/server/events", {"events": burst}, key=SERVER_KEY)
        r.check("burst accepted", code == 200 and b.get("accepted") == 300, f"{code} {b}")
        r.check("burst: the request did not wait on Discord", time.time() - t0 < 2.0, f"{time.time() - t0:.2f} s")
        deadline = time.time() + 60
        while time.time() < deadline:
            got = [e.get("description", "") for e in stub.embeds() if e.get("description", "").startswith("burst ")]
            if len(got) >= 300:
                break
            time.sleep(0.2)
        got = [e.get("description", "") for e in stub.embeds() if e.get("description", "").startswith("burst ")]
        r.check("burst: every line once, in order, through two 429s", got == [f"burst {i}" for i in range(300)],
                f"{len(got)} lines, {len(set(got))} distinct")
        with stub.lock:
            refused = sum(1 for p in stub.posts if p["status"] == 429)
        r.check("burst: the 429s were answered by resending", refused == 2, str(refused))

        # Every message: within Discord's limits, mentions off.
        bodies = stub.accepted_bodies()
        def size(b):
            return sum(len(e.get("title", "")) + len(e.get("description", "")) + len(e.get("footer", {}).get("text", ""))
                       + sum(len(f["name"]) + len(f["value"]) for f in e.get("fields", [])) for e in b["embeds"])
        r.check("every message: 1-10 embeds, at most 6000 characters", all(1 <= len(b["embeds"]) <= 10 and size(b) <= 6000 for b in bodies),
                str(max((size(b) for b in bodies), default=0)))
        r.check("every message: allowed_mentions empty", all(b.get("allowed_mentions") == {"parse": []} for b in bodies))

        # A dead webhook: dropped, one warning.
        with stub.lock:
            stub.mode = "404"
        for i in range(3):
            api.call("POST", "/api/server/events", {"events": [{"kind": "chat", "name": "bob", "where": "game", "target": 1, "text": f"dead {i}"}]},
                     key=SERVER_KEY)
            time.sleep(1.5)
        time.sleep(1.5)
        log.flush()
        text = open(log_path, encoding="utf-8", errors="replace").read()
        warns = text.count("Discord answered 404")
        r.check("dead webhook: one warning, not one per message", warns == 1, f"{warns} warnings")
        r.check("the webhook URL's token is never logged", SECRET not in text and "discord webhook: on (127.0.0.1:" in text)
    except Exception as ex:  # a lost server or a refused setup step: one failed check
        r.check("run", False, repr(ex))
    return finish(r, stub, out, proc)


def finish(r, stub, out, proc):
    proc.kill()
    proc.wait()
    with stub.lock:
        posts = [{"status": p["status"], "body": p["body"]} for p in stub.posts]
    with open(os.path.join(out, "posts.json"), "w", encoding="utf-8") as f:
        json.dump(posts, f, indent=1)
    summary = r.lines + [f"{len(r.lines) - r.failed} of {len(r.lines)} checks passed, {len(posts)} messages received"]
    with open(os.path.join(out, "summary.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(summary) + "\n")
    print(summary[-1])
    return 1 if r.failed else 0


if __name__ == "__main__":
    sys.exit(main())
