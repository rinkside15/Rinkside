"""E2E rig for the Discord-to-GitHub issue bot (discordbot.py, IssueBot).

Runs the real discordbot.py as its own process against stand-ins for Discord's and GitHub's
APIs (one local HTTP server), posts scripted messages into a bugs and a suggestions channel,
and checks which issues and comments come out. Also: first start skips old messages, a
GitHub error is retried without losing or doubling a report, a Discord 429 is waited out,
a restart neither refiles nor forgets, and Discord text can't ping GitHub users.

    py tools/matchserver/issuebot_rig.py [--out out/issuebot-rig] [--openai-key-file <file>]

Without a key the bot's OpenAI calls go to a stand-in that fails, so the word-similarity
fallback is what files; with one, the real model (OpenAIJudge) judges, ~15 small calls.

Writes <out>/report.md (every issue with its comments, then each check) and <out>/result.json;
exit 0 when every check passed.
"""

import argparse
import json
import pathlib
import re
import socket
import sqlite3
import subprocess
import sys
import threading
import time
import urllib.parse
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = pathlib.Path(__file__).resolve().parent
EPOCH_MS = 1420070400000
BUGS, IDEAS, MIXED, GUILD = "111", "222", "333", "999"
REPO = "rinkside15/Rinkside"


def discord_id(name: str) -> str:
    return str(zlib.crc32(name.encode()) % 10 ** 9)


def make_db(out: pathlib.Path) -> pathlib.Path:
    """A match server database: Alice linked with a game ticket and an uploaded log, Dave linked
    with neither, everyone else not linked."""
    path = out / "matchserver.db"
    path.unlink(missing_ok=True)
    db = sqlite3.connect(path)
    db.executescript("CREATE TABLE users (id INTEGER PRIMARY KEY, username TEXT, created REAL, discord_id TEXT);"
                     "CREATE TABLE game_tickets (ticket_hash BLOB, user_id INTEGER, expires REAL, version TEXT, platform TEXT);")
    db.execute("INSERT INTO users VALUES (1, 'AliceRS', 1.7e9, ?)", (discord_id("Alice"),))
    db.execute("INSERT INTO users VALUES (2, 'DaveRS', 1.7e9, ?)", (discord_id("Dave"),))
    db.execute("INSERT INTO game_tickets VALUES (x'01', 1, 1.75e9, '0.33.2', 'windows')")
    db.commit()
    db.close()
    reports = out / "reports"
    reports.mkdir(exist_ok=True)
    for f in reports.glob("*.log"):
        f.unlink()
    (reports / "20261215-120000-AliceRS.log").write_text("log")
    (reports / "20261215-120500-Someone.log").write_text("log")
    return path


class Fake:
    """Discord's and GitHub's sides, with failures that can be armed."""

    def __init__(self):
        self.lock = threading.Lock()
        self.msgs = {BUGS: [], IDEAS: [], MIXED: []}
        self.issues: list[dict] = []
        self.labels: set[str] = {"bug", "enhancement"}
        self.seq = 0
        self.fail_github_posts = 0   # the next N issue/comment POSTs answer 500
        self.discord_429 = 0         # the next N message reads answer 429
        self.log: list[str] = []
        self.openai_calls = 0

    def post(self, ch, author, content, t_ms, reply_to=None, attachments=(), bot=False, mentions=()):
        with self.lock:
            self.seq += 1
            mid = str(((t_ms - EPOCH_MS) << 22) + self.seq)
            m = {"id": mid, "type": 19 if reply_to else 0, "content": content, "channel_id": ch,
                 "author": {"id": discord_id(author), "username": author.lower(), "global_name": author,
                            **({"bot": True} if bot else {})},
                 "attachments": [{"url": u} for u in attachments], "mentions": list(mentions)}
            if reply_to:
                m["message_reference"] = {"message_id": reply_to, "channel_id": ch}
            self.msgs[ch].append(m)
            return mid


def handler(fake: Fake):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def _send(self, code, body, headers=None):
            raw = json.dumps(body).encode()
            self.send_response(code)
            for k, v in (headers or {}).items():
                self.send_header(k, v)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def _body(self):
            return json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)) or b"null")

        def do_GET(self):
            u = urllib.parse.urlsplit(self.path)
            q = dict(urllib.parse.parse_qsl(u.query))
            with fake.lock:
                fake.log.append("GET " + self.path)
                m = re.fullmatch(r"/discord/channels/(\d+)", u.path)
                if m:
                    return self._send(200, {"id": m[1], "guild_id": GUILD, "name": {BUGS: "bugs", IDEAS: "suggestions"}.get(m[1], "bugs-and-suggestions")})
                m = re.fullmatch(r"/discord/channels/(\d+)/messages", u.path)
                if m:
                    if self.headers.get("Authorization") != "Bot discord-token":
                        return self._send(401, {"message": "401: Unauthorized"})
                    if fake.discord_429:
                        fake.discord_429 -= 1
                        return self._send(429, {"message": "You are being rate limited.", "retry_after": 0.5})
                    msgs = sorted(fake.msgs[m[1]], key=lambda x: int(x["id"]))
                    limit = int(q.get("limit", 50))
                    if "after" in q:  # Discord: the oldest `limit` after it, newest first
                        out = [x for x in msgs if int(x["id"]) > int(q["after"])][:limit]
                    else:
                        out = msgs[-limit:]
                    return self._send(200, list(reversed(out)))
                if u.path == f"/github/repos/{REPO}/issues":
                    want = q.get("labels")
                    page, per = int(q.get("page", 1)), int(q.get("per_page", 30))
                    out = [i for i in fake.issues if i["state"] == q.get("state", "open")
                           and (not want or want in [lb["name"] for lb in i["labels"]])]
                    return self._send(200, out[(page - 1) * per:page * per])
            self._send(404, {"message": "Not Found"})

        def do_POST(self):
            u = urllib.parse.urlsplit(self.path)
            body = self._body()
            with fake.lock:
                fake.log.append("POST " + self.path)
                if u.path == "/openai/chat/completions":
                    fake.openai_calls += 1
                    return self._send(500, {"error": {"message": "stand-in: down"}})
                if not u.path.startswith("/github/"):
                    return self._send(404, {})
                if self.headers.get("Authorization") != "Bearer github-token":
                    return self._send(401, {"message": "Bad credentials"})
                if u.path == f"/github/repos/{REPO}/labels":
                    if body["name"] in fake.labels:
                        return self._send(422, {"message": "Validation Failed"})
                    fake.labels.add(body["name"])
                    return self._send(201, {"name": body["name"]})
                if fake.fail_github_posts:
                    fake.fail_github_posts -= 1
                    return self._send(500, {"message": "Server Error"})
                if u.path == f"/github/repos/{REPO}/issues":
                    n = len(fake.issues) + 1
                    issue = {"number": n, "title": body["title"], "body": body["body"], "state": "open",
                             "labels": [{"name": x} for x in body.get("labels", [])], "comments": []}
                    fake.issues.append(issue)
                    return self._send(201, {k: v for k, v in issue.items() if k != "comments"})
                m = re.fullmatch(rf"/github/repos/{REPO}/issues/(\d+)/comments", u.path)
                if m:
                    fake.issues[int(m[1]) - 1]["comments"].append(body["body"])
                    return self._send(201, {"id": 1})
            self._send(404, {})

    return H


def free_port() -> int:
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="out/issuebot-rig")
    ap.add_argument("--openai-key-file", help="judge with the real OpenAI model (else a failing stand-in)")
    args = ap.parse_args()
    out = pathlib.Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    state = out / "issuebot.json"
    for f in (state, out / "bot.log"):
        f.unlink(missing_ok=True)
    (out / "discord.token").write_text("discord-token")
    db = make_db(out)
    (out / "github.token").write_text("github-token")

    fake = Fake()
    api = ThreadingHTTPServer(("127.0.0.1", 0), handler(fake))
    api.handle_error = lambda *a: None  # the bot killed mid-request between phases
    threading.Thread(target=api.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{api.server_address[1]}"
    logf = open(out / "bot.log", "a", encoding="utf-8")
    live = bool(args.openai_key_file)
    if live:
        ai = ["--openai-key-file", str(pathlib.Path(args.openai_key_file).resolve())]
    else:
        (out / "openai.key").write_text("openai-key")
        ai = ["--openai-key-file", str(out / "openai.key"), "--openai-api", base + "/openai"]

    def start():
        return subprocess.Popen([sys.executable, "-u", str(HERE / "discordbot.py"), "--port", str(free_port()), "--db", str(db),
                                 "--public-url", "https://rinkside.example",
                                 "--discord-bot-token-file", str(out / "discord.token"),
                                 "--github-token-file", str(out / "github.token"), "--github-repo", REPO,
                                 "--issue-channels", f"bug={BUGS},suggestions={IDEAS},mixed={MIXED}", "--issue-state", str(state),
                                 "--issue-interval", "0.3", "--discord-api", base + "/discord",
                                 "--github-api", base + "/github", *ai], stdout=logf, stderr=subprocess.STDOUT)

    def settle(timeout=20):
        """Until the bot has read every channel to its newest message."""
        end = time.time() + timeout
        while time.time() < end:
            try:
                s = json.loads(state.read_text())
                if all(s["channels"].get(c, {}).get("last") == (fake.msgs[c][-1]["id"] if fake.msgs[c] else "0")
                       for c in (BUGS, IDEAS, MIXED)):
                    time.sleep(0.5)  # a round more: nothing else may happen
                    return True
            except (OSError, ValueError, KeyError):
                pass
            time.sleep(0.2)
        return False

    now = int(time.time() * 1000)
    checks: list[tuple[str, bool, str]] = []

    def check(name, ok, detail=""):
        checks.append((name, bool(ok), detail))
        print(("PASS " if ok else "FAIL ") + name + (f": {detail}" if detail and not ok else ""))

    # Before the first start: history the bot must not file.
    fake.post(BUGS, "OldTimer", "The old menu music is way too loud compared to the game sounds in every mode", now - 86400000)
    bot = start()
    check("first start begins at the newest message", settle())
    check("first start files no history", not fake.issues, f"{len(fake.issues)} issues")
    check("the discord label is made", "discord" in fake.labels)

    t = now
    b1 = fake.post(BUGS, "Alice", "The game crashes when I open the EASHL lobby after a match, every time since the last update.\n"
                                  "Thanks @octocat, see #12", t)
    fake.post(BUGS, "Alice", "Using an RTX 3060 and Windows 11", t + 30_000)  # follow-up
    fake.post(BUGS, "Bob", "same", t + 40_000)                                # chatter
    fake.post(BUGS, "Bob", "happens to me too, also when I join the lobby from the main menu", t + 50_000, reply_to=b1)
    fake.post(BUGS, "Carol", "EASHL lobby crash after finishing a match, the game closes to the desktop", t + 3_600_000)
    b6 = fake.post(BUGS, "Dave", "Goalie gets stuck behind the net during shootouts in Versus mode", t + 3_700_000)
    fake.post(BUGS, "Erin", "Audio sounds robotic in the menus when using bluetooth headphones", t + 3_800_000)
    fake.post(BUGS, "Frank", "screenshot of the goalie stuck behind the net in a shootout", t + 3_900_000,
              attachments=["https://cdn.discordapp.com/attachments/1/2/goalie.png"])
    fake.post(BUGS, "RinkSideBot", "Thanks for the report, it's filed on GitHub as a new issue now", t + 3_910_000, bot=True)
    fake.post(BUGS, "Gina", "", t + 3_920_000)                                # no text (intent off)
    fake.post(BUGS, "Jack", "Crashes every time I load my Be a GM save in the second season", t + 3_925_000)
    fake.post(IDEAS, "Hank", "Please add a replay button to the pause menu in online matches", t + 3_930_000)
    fake.fail_github_posts = 1  # the next report: GitHub fails once
    fake.post(IDEAS, "Ivy", "It would be great to have a crash report button in the EASHL lobby screen", t + 3_940_000)
    fake.discord_429 = 1
    check("phase 1 settles", settle(30))
    # One channel for both: each message sorted into bug or suggestion.
    fake.post(MIXED, "Kim", "Would be nice to have custom goal horns for every team in online play", t + 3_950_000)
    fake.post(MIXED, "Leo", "The EASHL lobby crash after a match happens to me too, the game closes to desktop", t + 3_960_000)
    fake.post(MIXED, "Mia", "Menu music volume slider does not save, it resets after a restart every time", t + 3_970_000)
    check("mixed channel settles", settle(30))

    by_title = {i["title"]: i for i in fake.issues}
    bugs = [i for i in fake.issues if {"name": "bug"} in i["labels"]]
    ideas = [i for i in fake.issues if {"name": "enhancement"} in i["labels"]]
    check("8 issues: 5 bugs, 3 suggestions (a different crash stays apart)", len(bugs) == 5 and len(ideas) == 3,
          f"{len(bugs)} bugs, {len(ideas)} suggestions: {list(by_title)}")
    check("every issue has the discord label", all({"name": "discord"} in i["labels"] for i in fake.issues))
    crash = next((i for i in bugs if "eashl" in i["title"].lower()), None)
    check("crash issue gets follow-up, reply, similar report and the mixed channel's report (4 comments)",
          crash and len(crash["comments"]) == 4, crash and f"{len(crash['comments'])} comments")
    check("mixed channel: suggestion and bug sorted",
          any("goal horns" in i["body"] for i in ideas) and any("volume slider" in i["body"] for i in bugs)
          and crash and "bugs-and-suggestions" in crash["comments"][-1])
    if crash and len(crash["comments"]) >= 3:
        check("comments say why they joined", "follow-up" in crash["comments"][0] and "a reply" in crash["comments"][1]
              and ("similar report" in crash["comments"][2] or "the same bug" in crash["comments"][2]))
    goalie = next((i for i in bugs if "goalie" in i["title"].lower()), None)
    check("screenshot report joins the goalie issue", goalie and len(goalie["comments"]) == 1
          and "goalie.png" in goalie["comments"][0])
    check("'same', bot and empty messages are ignored",
          not any("same" == c.split("\n\n> ")[-1].strip() for i in fake.issues for c in i["comments"])
          and not any("RinkSideBot" in i["body"] + "".join(i["comments"]) for i in fake.issues))
    check("a suggestion never joins a bug", all(not i["comments"] for i in ideas))
    check("GitHub error retried: the report filed once",
          sum("crash report button" in i["body"] for i in fake.issues) == 1)
    check("no @mention or #ref reaches GitHub",
          crash and "@​octocat" in crash["body"] and "#​12" in crash["body"]
          and not re.search(r"@octocat|#12", crash["body"]))
    check("reporter details: RinkSide user, release, their log, server-log hint",
          crash and "**[AliceRS](https://rinkside.example/player/AliceRS)**" in crash["body"]
          and "release 0.33.2 on windows" in crash["body"] and "20261215-120000-AliceRS.log" in crash["body"]
          and "Someone.log" not in crash["body"] and "grep -i 'AliceRS'" in crash["body"])
    check("reporter details on comments; unlinked reporter flagged",
          crash and "unknown (Discord not linked" in crash["comments"][1] and "AliceRS" in crash["comments"][0])
    check("linked reporter without ticket or log is asked for one",
          goalie and "DaveRS" in goalie["body"] and "No uploaded log" in goalie["body"])
    check("issue links the Discord message", crash and f"discord.com/channels/{GUILD}/{BUGS}/{b1}" in crash["body"])
    check("Discord 429 waited out", fake.discord_429 == 0)

    # Restart: nothing refiled; a reply to a report from before the restart still finds its issue.
    bot.terminate()
    bot.wait(10)
    before = (len(fake.issues), sum(len(i["comments"]) for i in fake.issues))
    fake.post(BUGS, "Carol", "Still happening for me today, the goalie freezes behind the net again", t + 4_000_000, reply_to=b6)
    bot = start()
    check("after restart: settles", settle())
    after = (len(fake.issues), sum(len(i["comments"]) for i in fake.issues))
    check("after restart: no issue refiled, one comment added", after == (before[0], before[1] + 1), f"{before} -> {after}")
    check("after restart: the reply joined the goalie issue", goalie and len(goalie["comments"]) == 2)
    use = json.loads(state.read_text()).get("ai") or {}
    if live:
        check("OpenAI judged, within budget (<= 15 calls)", 0 < use.get("calls", 0) <= 15, str(use))
    else:
        check("OpenAI down: fell back to word similarity", fake.openai_calls > 0, f"{fake.openai_calls} calls")
    bot.terminate()
    bot.wait(10)
    logf.close()
    api.shutdown()

    lines = ["# Issue bot rig", "", f"{time.strftime('%Y-%m-%d %H:%M:%S')}, "
             f"{'live OpenAI: ' + json.dumps(use) if live else 'OpenAI stand-in down (word similarity)'}", ""]
    for i in fake.issues:
        lines += [f"## #{i['number']} {i['title']}  ({', '.join(lb['name'] for lb in i['labels'])})", "", i["body"], ""]
        for c in i["comments"]:
            lines += ["**Comment:**", "", c, ""]
    passed = all(ok for _, ok, _ in checks)
    lines += ["## Checks", ""] + [f"- {'PASS' if ok else 'FAIL'} {n}" + (f" ({d})" if d and not ok else "")
                                  for n, ok, d in checks]
    lines += ["", f"**{'PASS' if passed else 'FAIL'}** ({sum(ok for _, ok, _ in checks)}/{len(checks)})"]
    (out / "report.md").write_text("\n".join(lines), encoding="utf-8")
    (out / "result.json").write_text(json.dumps({"passed": passed, "checks": [{"name": n, "ok": ok, "detail": d}
                                                                               for n, ok, d in checks],
                                                 "issues": fake.issues}, indent=1), encoding="utf-8")
    print(f"{'PASS' if passed else 'FAIL'}: {out / 'report.md'}")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
