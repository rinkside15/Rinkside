"""The match server's UDP side as a process of its own (matchserver.py --role tunnel), so a deploy
of the API (--role api) never touches a match: the game tunnel's address table and voice live
here, and this process rarely needs restarting.

It keeps no database and may run on another machine than the api process. Both sides speak HTTP
with the server key (X-Server-Key):

  tunnel -> api   POST <api>/api/server/tunnel {"op", ...}: game tickets, friends, GM Connected
                  league mates and invites (ApiLink), and every PULL_EVERY seconds the Blaze
                  presence and the newest releases (for voice, invites and outdated games)
  api -> tunnel   the tunnel's --control address (TunnelClient; several tunnels merge):
                  GET  /state                   -> {"users", "xuids", "count", "outdated"}
                  GET  /verify?xuid=&ip=        -> {"username"}: a verified game (Blaze sign-in)
                  POST /renamed {"user_id", "username", "xuid"}
                  POST /peer-probe {"a", "b"}   -> Tunnel.peer_probe (a few seconds)

Forwarding needs no lookup: with the api process down every verified game keeps forwarding
and voice keeps going until the presence copy is PRESENCE_TTL old; only lookups (a new game's
ticket, friends lists, invites) fail, and the games ask again. A game is verified once its
ticket's lookup answers, so a game that starts while the api is down forwards once it is back.
"""

from __future__ import annotations

import hmac
import json
import logging
import threading
import time
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler

from matchserver import (HTTP_POLL, PROBE_WAIT, TUNNEL_ONLINE_TTL, HttpServer, Presence, ReleaseGate, Tunnel,
                         parse_version, xuid_for)

log = logging.getLogger("matchserver")

PULL_EVERY = 2.0      # seconds between presence pulls from the api process
LOOKUP_TIMEOUT = 5.0  # a lookup in the api process (on the tunnel's lookup threads)
CONTROL_TIMEOUT = 2.0  # the api process asking a tunnel (inside an API request)
STATE_TTL = 1.0       # the api process asks each tunnel for its state at most this often


def _request(url: str, key: str, body: dict | None, timeout: float) -> dict:
    """A JSON call with the server key; raises OSError (urllib's errors are) when it fails."""
    req = urllib.request.Request(url, data=json.dumps(body).encode() if body is not None else None,
                                 headers={"X-Server-Key": key, "Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read() or b"{}")


class ApiLink:
    """The tunnel's lookups in the api process. Stands in for Friends, its Accounts and GM Connected
    in Tunnel (same methods)."""

    def __init__(self, api_url: str, key: str):
        self.url = api_url.rstrip("/") + "/api/server/tunnel"
        self.key = key
        self.accounts = self
        # Lower-case username -> XUID, as the api process said: a renamed account's XUID stays
        # built from its first name, which only the accounts database knows.
        self._xuids: dict[str, int] = {}

    def _ask(self, op: str, **args) -> dict:
        return _request(self.url, self.key, dict(args, op=op), LOOKUP_TIMEOUT)

    def learn(self, username: str, xuid: int) -> None:
        self._xuids[username.lower()] = int(xuid)

    def xuid(self, username: str) -> int:
        return self._xuids.get(username.lower()) or xuid_for(username)

    def ticket_info(self, ticket: str, ip: str = ""):
        u = self._ask("ticket", ticket=ticket, ip=ip)["user"]
        if not u:
            return None
        self.learn(u["username"], u["xuid"])
        return u["id"], u["username"], u["version"], u["platform"]

    def listing(self, user_id: int) -> dict:
        friends = self._ask("friends", user_id=user_id)["friends"]
        for f in friends:
            self.learn(f["username"], f["xuid"])
        return {"friends": [f["username"] for f in friends]}

    def user_for_xuid(self, xuid: int):
        u = self._ask("user_for_xuid", xuid=xuid)["user"]
        return (u["id"], u["username"]) if u else None

    def are_friends(self, a: int, b: int) -> bool:
        return self._ask("are_friends", a=a, b=b)["friends"]

    def league_mates(self, a: int, b: int) -> bool:
        return self._ask("league_mates", a=a, b=b)["mates"]

    def note_invite(self, sender: int, invitee: int, text: str) -> list[str]:
        return self._ask("note_invite", sender=sender, invitee=invitee, text=text)["leagues"]

    def pull(self) -> dict:
        return self._ask("presence")


class PulledGate(ReleaseGate):
    """The newest releases as the api process last said (this machine may have no update folder);
    none known yet: no check, as with no --updates."""

    def __init__(self):
        super().__init__(None)
        self.folder = "api"  # checks on: ReleaseGate checks nothing without a folder
        self.versions: dict[str, str] = {}

    def latest(self, platform: str):
        text = self.versions.get("linux" if platform == "linux" else "windows", "")
        return parse_version(text), text


class TunnelServer:
    """--role tunnel: the game tunnel, its voice and the control HTTP."""

    def __init__(self, host: str, tunnel_port: int, control: str, api_url: str, key: str):
        self.key = key
        self.link = ApiLink(api_url, key)
        self.presence = Presence()
        self.gate = PulledGate()
        self.tunnel = Tunnel(host, tunnel_port, self.link)
        self.tunnel.presence, self.tunnel.gate, self.tunnel.gmc = self.presence, self.gate, self.link
        self.tunnel.later = ThreadPoolExecutor(4, thread_name_prefix="tunnel-lookup")
        control_host, control_port = control.rsplit(":", 1)
        self.control = HttpServer((control_host, int(control_port)), _control_handler(self))
        self.control_port = self.control.server_address[1]
        self._stopped = threading.Event()

    def pull(self) -> None:
        out = self.link.pull()
        self.presence.load(out["presence"])
        self.gate.versions = out["releases"]
        # Admins' voice mutes and bans (Moderation in the api process); an older api sends none.
        self.tunnel.voice_muted = frozenset(int(u) for u in out.get("voice_muted", ()))

    def _pull_loop(self) -> None:
        failing = False
        while not self._stopped.is_set():
            try:
                self.pull()
                if failing:
                    log.info("tunnel: the api process answers again")
                failing = False
            except Exception as e:  # noqa: BLE001 - the copy ages out by PRESENCE_TTL; try again
                if not failing:
                    log.warning("tunnel: presence pull failed (%s); retrying every %s s", e, PULL_EVERY)
                failing = True
            self._stopped.wait(PULL_EVERY)

    def start(self) -> None:
        self.tunnel.start()
        threading.Thread(target=self._pull_loop, daemon=True, name="presence-pull").start()
        threading.Thread(target=self.control.serve_forever, args=(HTTP_POLL,), daemon=True, name="control").start()

    def stop(self) -> None:
        self._stopped.set()
        self.control.shutdown()
        self.control.server_close()
        self.tunnel.close()
        self.tunnel.later.shutdown(wait=False)


def _control_handler(server: TunnelServer):
    tunnel = server.tunnel

    class Handler(BaseHTTPRequestHandler):
        timeout = 60  # a stalled connection lets go of its thread (as matchserver's Handler)

        def log_message(self, *args):
            pass

        def _send(self, status: int, body: dict) -> None:
            raw = json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def _handle(self, method: str) -> None:
            body = None
            if method == "POST":
                try:
                    body = json.loads(self.rfile.read(min(int(self.headers.get("Content-Length") or 0), 65536)))
                except (ValueError, json.JSONDecodeError):
                    return self._send(400, {"error": "bad body"})
            if not hmac.compare_digest(self.headers.get("X-Server-Key", "").encode(), server.key.encode()):
                return self._send(403, {"error": "bad server key"})
            url = urllib.parse.urlsplit(self.path)
            q = dict(urllib.parse.parse_qsl(url.query))
            try:
                if method == "GET" and url.path == "/state":
                    return self._send(200, {"users": tunnel.online_users(), "xuids": tunnel.online_xuids(),
                                            "count": tunnel.online_count(), "outdated": tunnel.outdated_users()})
                if method == "GET" and url.path == "/verify":
                    return self._send(200, {"username": tunnel.verify(int(q.get("xuid", "0")), q.get("ip", ""))})
                if method == "POST" and url.path == "/peer-probe":
                    return self._send(200, tunnel.peer_probe(int(body["a"]), int(body["b"])))
                if method == "POST" and url.path == "/renamed":
                    server.link.learn(str(body["username"]), int(body["xuid"]))
                    tunnel.renamed(int(body["user_id"]), str(body["username"]))
                    return self._send(200, {})
            except (KeyError, TypeError, ValueError):
                return self._send(400, {"error": "bad request"})
            self._send(404, {"error": "not found"})

        def do_GET(self):
            self._handle("GET")

        def do_POST(self):
            self._handle("POST")

    return Handler


class TunnelClient:
    """--role api: the tunnel processes (--tunnel-url, one or more), read with the methods the API
    used on its own Tunnel, their answers merged. A tunnel that stops answering keeps counting
    with its last state for TUNNEL_ONLINE_TTL (a restart), then drops out."""

    def __init__(self, urls: list[str], key: str, xuid):
        self.urls = [u.rstrip("/") for u in urls]
        self.key = key
        self._xuid = xuid  # Accounts.xuid: a renamed account's games keep their XUID
        self._lock = threading.Lock()
        self._last: dict[str, tuple[dict, float]] = {}  # url -> (its state, when)
        self._merged: dict = {}
        self._at = float("-inf")

    def _state(self) -> dict:
        with self._lock:  # one request asks; the others wait for its answer
            now = time.monotonic()
            if now - self._at < STATE_TTL:
                return self._merged
            for url in self.urls:
                try:
                    self._last[url] = (_request(url + "/state", self.key, None, CONTROL_TIMEOUT), now)
                except (OSError, ValueError) as e:
                    log.warning("tunnel %s: no state (%s)", url, e)
            states = [s for s, at in self._last.values() if now - at <= TUNNEL_ONLINE_TTL]
            self._merged = {"users": sorted({n for s in states for n in s["users"]}, key=str.lower),
                            "xuids": {x for s in states for x in s["xuids"]},
                            "count": sum(s["count"] for s in states),
                            "outdated": sorted({n for s in states for n in s["outdated"]}, key=str.lower)}
            # After the asking: a tunnel that timed out is not asked again by every waiter in turn.
            self._at = time.monotonic()
            return self._merged

    def online_users(self) -> list[str]:
        return list(self._state()["users"])

    def online_count(self) -> int:
        return self._state()["count"]

    def online(self, xuid: int) -> bool:
        return xuid in self._state()["xuids"]

    def outdated_users(self) -> list[str]:
        return list(self._state()["outdated"])

    def verify(self, xuid: int, ip: str) -> str | None:
        for url in self.urls:
            try:
                name = _request(f"{url}/verify?xuid={int(xuid)}&ip={urllib.parse.quote(ip)}", self.key, None,
                                CONTROL_TIMEOUT)["username"]
            except (OSError, ValueError, KeyError) as e:
                log.warning("tunnel %s: verify failed (%s)", url, e)
                continue
            if name:
                return name
        return None

    def _tell(self, path: str, body: dict) -> None:
        for url in self.urls:
            try:
                _request(url + path, self.key, body, CONTROL_TIMEOUT)
            except (OSError, ValueError) as e:
                log.warning("tunnel %s: %s not told (%s)", url, path, e)

    def peer_probe(self, xuid_a: int, xuid_b: int) -> dict:
        """The first tunnel that holds both games answers (they are on one tunnel in practice)."""
        answer = {"ok": False, "why": "no tunnel"}
        for url in self.urls:
            try:
                answer = _request(url + "/peer-probe", self.key, {"a": xuid_a, "b": xuid_b}, PROBE_WAIT + 2)
            except (OSError, ValueError) as e:
                log.warning("tunnel %s: peer probe failed (%s)", url, e)
                continue
            if answer.get("ok"):
                return answer
        return answer

    def renamed(self, user_id: int, username: str) -> None:
        self._tell("/renamed", {"user_id": user_id, "username": username, "xuid": self._xuid(username)})
