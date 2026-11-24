"""RinkSide's Discord bot: /leaderboard, /stats, /lobbies and /status, answered as embeds.

Discord sends each slash command to https://<site>/api/discord/interactions, signed with the
application's key; the reply goes back as the answer, so there's no connection to keep open.

It runs as a service of its own (nhl-bot, tools/deploy/setup.sh), separate from the match
server, so the bot can be updated and restarted without touching the match server (or the
game tunnel it carries). It reads the match server's public API (the leaderboard, player
profiles, /api/lobbies) and, read-only, its database (which account a Discord id is linked
to). The match server can also answer the commands itself (matchserver.py, LocalBotData).

    python3 discordbot.py --match-server http://127.0.0.1:8470 --db matchserver.db --port 8475 \\
        --public-url https://nhllegacy.duckdns.org --discord-client-id <id> --discord-bot-token-file <file>
"""

import argparse
import hashlib
import json
import logging
import pathlib
import re
import sqlite3
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

log = logging.getLogger("discordbot")

PLACEMENT_GAMES = 5  # the match server's; it sends its own with the leaderboard and profiles
UNRANKED = "Unranked"


# --------------------------------------------------------------------------
# Ed25519 signature checks (RFC 8032), for Discord's slash-command requests.
# Python's standard library has no Ed25519; only verifying is needed here.
# --------------------------------------------------------------------------

_ED_P = 2 ** 255 - 19
_ED_L = 2 ** 252 + 27742317777372353535851937790883648493
_ED_D = -121665 * pow(121666, _ED_P - 2, _ED_P) % _ED_P
_ED_SQRT_M1 = pow(2, (_ED_P - 1) // 4, _ED_P)


def _ed_add(a: tuple, b: tuple) -> tuple:
    """Adds two points in extended coordinates (X, Y, Z, T)."""
    p = _ED_P
    x = (a[1] - a[0]) * (b[1] - b[0]) % p
    y = (a[1] + a[0]) * (b[1] + b[0]) % p
    c = 2 * a[3] * b[3] * _ED_D % p
    d = 2 * a[2] * b[2] % p
    e, f, g, h = y - x, d - c, d + c, y + x
    return (e * f % p, g * h % p, f * g % p, e * h % p)


def _ed_mul(k: int, point: tuple) -> tuple:
    out = (0, 1, 1, 0)
    while k:
        if k & 1:
            out = _ed_add(out, point)
        point = _ed_add(point, point)
        k >>= 1
    return out


def _ed_same(a: tuple, b: tuple) -> bool:
    p = _ED_P
    return (a[0] * b[2] - b[0] * a[2]) % p == 0 and (a[1] * b[2] - b[1] * a[2]) % p == 0


def _ed_x(y: int, sign: int) -> int | None:
    p = _ED_P
    if y >= p:
        return None
    x2 = (y * y - 1) * pow(_ED_D * y * y + 1, p - 2, p) % p
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (p + 3) // 8, p)
    if (x * x - x2) % p:
        x = x * _ED_SQRT_M1 % p
    if (x * x - x2) % p:
        return None
    return p - x if (x & 1) != sign else x


def _ed_point(raw: bytes) -> tuple | None:
    """A compressed point (32 bytes), or None when it isn't one."""
    if len(raw) != 32:
        return None
    y = int.from_bytes(raw, "little")
    sign, y = y >> 255, y & ((1 << 255) - 1)
    x = _ed_x(y, sign)
    return None if x is None else (x, y, 1, x * y % _ED_P)


def _ed_bytes(point: tuple) -> bytes:
    zi = pow(point[2], _ED_P - 2, _ED_P)
    x, y = point[0] * zi % _ED_P, point[1] * zi % _ED_P
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


_ED_GY = 4 * pow(5, _ED_P - 2, _ED_P) % _ED_P
_ED_G = (_ed_x(_ED_GY, 0), _ED_GY, 1, _ed_x(_ED_GY, 0) * _ED_GY % _ED_P)


def ed25519_verify(public_key: bytes, message: bytes, signature: bytes) -> bool:
    """Whether `signature` is `public_key`'s signature of `message`."""
    if len(public_key) != 32 or len(signature) != 64:
        return False
    a, r = _ed_point(public_key), _ed_point(signature[:32])
    s = int.from_bytes(signature[32:], "little")
    if a is None or r is None or s >= _ED_L:
        return False
    h = int.from_bytes(hashlib.sha512(signature[:32] + public_key + message).digest(), "little") % _ED_L
    return _ed_same(_ed_mul(s, _ED_G), _ed_add(r, _ed_mul(h, a)))


# --------------------------------------------------------------------------
# The Discord bot: /leaderboard and /stats, answered with embeds
# --------------------------------------------------------------------------

RANK_COLORS = {"Rookie": 0x5B6B7C, "Prospect": 0x127A55, "Starter": 0x0B5FC4, "All-Star": 0x7A3FC0,
               "Hall of Fame": 0xA07000}
BOT_RED, BOT_BLURPLE, BOT_GREY = 0xC8102E, 0x5865F2, 0x77776F
BOT_COMMANDS = [
    {"name": "leaderboard", "type": 1, "description": "The top 5 RinkSide players by rating"},
    {"name": "lobbies", "type": 1, "description": "The games on now, with their live scores, and who's searching"},
    {"name": "stats", "type": 1, "description": "A RinkSide player's rating and record (yours, without a name)",
     "options": [{"type": 3, "name": "player", "description": "Their RinkSide username", "required": False,
                  "max_length": 40}]},
    {"name": "status", "type": 1, "description": "Whether RinkSide's servers are up, and how they're doing"},
]
BOT_GREEN, BOT_AMBER = 0x127A55, 0xA07000
STATUS_TTL = 20  # seconds /status's answer is reused, so a crowd asking doesn't load the match server
SLOW_MS = 1500   # the match server answering slower than this is "degraded"
POOR_RTT_MS, POOR_LOSS_PCT = 150, 3  # telemetry.grade's "fair" limits: past them players' games suffer


class DiscordBot:
    """RinkSide's Discord bot, with no connection of its own to keep open: Discord sends each
    slash command to /api/discord/interactions, signed with the application's key, and the
    answer goes back as the reply. Every reply is an embed. Needs the application's bot
    token (to register the commands and learn the key)."""

    API = "https://discord.com/api/v10"
    MAX_AGE = 5 * 60  # a signed request older than this is refused (a replay)
    SETUP_RETRY_SECONDS = 30

    MAX_GAMES = 10  # games listed in /lobbies (Discord allows 25 fields an embed)

    def __init__(self, data, app_id: str | None, token: str | None,
                 public_url: str | None, public_key: str | None = None):
        """`data` gives the answers: leaderboard(limit) -> {"players", "placement_games"},
        player(name) -> a profile (/api/players/<name>) or None, name_for_discord(id) ->
        a username or None, lobbies() -> /api/lobbies. The match server's own (LocalBotData)
        or, as a service of its own, its public API (RemoteBotData)."""
        self.data = data
        self.app_id, self.token = app_id, token
        self.site = (public_url or "").rstrip("/")
        self.public_key = bytes.fromhex(public_key) if public_key else None
        self._status: tuple[float, dict] | None = None  # (monotonic time, embed)
        self._status_lock = threading.Lock()

    @property
    def enabled(self) -> bool:
        return bool(self.app_id and self.token)

    def _discord(self, method: str, path: str, body=None):
        req = urllib.request.Request(self.API + path, method=method,
                                     data=json.dumps(body).encode() if body is not None else None, headers={
            "Authorization": f"Bot {self.token}", "Content-Type": "application/json",
            "User-Agent": "DiscordBot (https://zamboni.gg/rinkside, 1)"})
        with urllib.request.urlopen(req, timeout=10) as r:
            return json.loads(r.read() or b"null")

    def setup(self) -> None:
        """Learns the application's public key and registers the slash commands. Tries again until it
        has: without the key every interaction is refused, and the process would never restart."""
        while True:
            try:
                if not self.public_key:
                    self.public_key = bytes.fromhex(self._discord("GET", "/applications/@me")["verify_key"])
                self._discord("PUT", f"/applications/{self.app_id}/commands", BOT_COMMANDS)
                log.info("discord bot: %s registered", ", ".join("/" + c["name"] for c in BOT_COMMANDS))
                return
            except Exception as e:
                log.error("discord bot: setup failed (again in %d s): %s", self.SETUP_RETRY_SECONDS, e)
            time.sleep(self.SETUP_RETRY_SECONDS)

    # --- requests ------------------------------------------------------------------------

    def handle(self, signature: str, timestamp: str, raw: bytes) -> tuple[int, dict]:
        """A request from Discord: (HTTP status, the answer)."""
        try:
            sig = bytes.fromhex(signature)
            age = abs(time.time() - int(timestamp))
        except ValueError:
            return 401, {"error": "invalid request signature"}
        if not self.public_key or age > self.MAX_AGE or not ed25519_verify(self.public_key, timestamp.encode() + raw, sig):
            return 401, {"error": "invalid request signature"}
        try:
            body = json.loads(raw)
        except json.JSONDecodeError:
            return 400, {"error": "invalid JSON"}
        if body.get("type") == 1:  # Discord checking the address
            return 200, {"type": 1}
        if body.get("type") != 2:
            return 400, {"error": "unsupported interaction"}
        data = body.get("data") or {}
        options = {o.get("name"): o.get("value") for o in data.get("options") or []}
        user = (body.get("member") or {}).get("user") or body.get("user") or {}
        try:
            if data.get("name") == "leaderboard":
                embed, private = self.leaderboard(), False
            elif data.get("name") == "lobbies":
                embed, private = self.lobbies(), False
            elif data.get("name") == "status":
                embed, private = self.status(), False
            elif data.get("name") == "stats":
                embed, private = self.stats(str(options.get("player") or "").strip(), str(user.get("id", "")))
            else:
                embed, private = self.note("Unknown command", "Try /leaderboard, /stats, /lobbies or /status.", BOT_GREY), True
        except Exception as e:  # an answer even when something broke
            log.exception("discord bot: %s", e)
            embed, private = self.note("Something went wrong", "RinkSide couldn't answer that. Try again soon.", BOT_RED), True
        return 200, {"type": 4, "data": {"embeds": [embed], "flags": 64 if private else 0,
                                         "allowed_mentions": {"parse": []}}}

    # --- embeds --------------------------------------------------------------------------

    def _profile_url(self, name: str) -> str:
        return f"{self.site}/player/{urllib.parse.quote(name, safe='')}" if self.site else ""

    def _rank_image(self, rank: str) -> str:
        return f"{self.site}/ranks/{rank.lower().replace(' ', '-')}.png" if self.site and rank in RANK_COLORS else ""

    @staticmethod
    def _record(p: dict) -> str:
        return f"{p['wins']}-{p['losses']}" + (f"-{p['draws']}" if p.get("draws") else "")

    @staticmethod
    def _md(text: str) -> str:
        """Usernames shown as written, not as Discord formatting."""
        return re.sub(r"([\\*_`~|>\[\]()])", r"\\\1", text)

    def note(self, title: str, text: str, color: int, url: str = "") -> dict:
        embed = {"title": title, "description": text, "color": color}
        if url:
            embed["url"] = url
        return embed

    def leaderboard(self) -> dict:
        board = self.data.leaderboard(5)
        top, placement = board["players"], board.get("placement_games") or PLACEMENT_GAMES
        embed = {"title": "RinkSide leaderboard", "color": BOT_RED,
                 "footer": {"text": f"Ranked games only. Players place after {placement} ranked games."}}
        if self.site:
            embed["url"] = f"{self.site}/#standings"
        if not top:
            embed["description"] = f"No one has placed yet. Play {placement} ranked games to get on the board."
            return embed
        lines = []
        for i, p in enumerate(top, 1):
            name = self._md(p["username"])
            shown = f"[{name}]({self._profile_url(p['username'])})" if self.site else name
            lines.append(f"**{i}.** {shown}  **{p['rating']}**  {p['rank']}  ({self._record(p)})")
        embed["description"] = "\n".join(lines)
        leader = top[0]
        thumb = leader.get("avatar") or self._rank_image(leader["rank"])
        if thumb:
            embed["thumbnail"] = {"url": thumb}
        return embed

    def stats(self, name: str, discord_id: str) -> tuple[dict, bool]:
        """(the embed, whether only the asker sees it)."""
        if not name:
            found = self.data.name_for_discord(discord_id) if discord_id else None
            if not found:
                where = (f"\n**On the website:** [sign in]({self.site}/#signin), open your profile, then **Link Discord**."
                         if self.site else "")
                return self.note(
                    "Your Discord isn't linked to RinkSide",
                    "Link it once and `/stats` shows your rating and record.\n\n"
                    "**In the RinkSide launcher:** Settings, then **Link Discord**." + where +
                    "\n\nOr look anyone up with `/stats player:<name>`.",
                    BOT_BLURPLE, f"{self.site}/#signin" if self.site else ""), True
            name = found
        p = self.data.player(name)
        if p is None:
            return self.note("No player by that name", f"There's no RinkSide player named **{self._md(name)}**.",
                             BOT_GREY), True
        placed = p["rank"] != UNRANKED
        played = p["placement"]["played"] if p.get("placement") else 0
        placement = (p.get("placement") or {}).get("required") or PLACEMENT_GAMES
        rate = round(100 * p["wins"] / p["games"]) if p["games"] else 0
        me = p["username"].lower()
        form = []
        for m in p["recent"][:5]:
            home = m["host"].lower() == me
            a, b = (m["host_score"], m["guest_score"]) if home else (m["guest_score"], m["host_score"])
            if a is not None and b is not None:
                form.append("W" if a > b else "L" if a < b else "D")
        since = time.strftime("%B %Y", time.gmtime(p["joined"])) if p.get("joined") else ""
        embed = {
            "title": p["username"], "color": RANK_COLORS.get(p["rank"], BOT_GREY),
            "fields": [
                {"name": "Rating" if placed else "Placement", "inline": True,
                 "value": str(p["rating"]) if placed else f"{played}/{placement} games"},
                {"name": "Rank", "value": p["rank"] if placed else "Not placed yet", "inline": True},
                {"name": "Record", "value": self._record(p), "inline": True},
                {"name": "Games", "value": str(p["games"]), "inline": True},
                {"name": "Win rate", "value": f"{rate}%", "inline": True},
                {"name": "Goals", "value": f"{p['goals_for']} for, {p['goals_against']} against", "inline": True},
            ],
        }
        if form:
            embed["fields"].append({"name": "Last ranked games", "value": " ".join(form), "inline": False})
        if since:
            embed["footer"] = {"text": f"On RinkSide since {since}"}
        if self.site:
            embed["url"] = self._profile_url(p["username"])
        thumb = p.get("avatar") or self._rank_image(p["rank"])
        if thumb:
            embed["thumbnail"] = {"url": thumb}
        return embed, False

    @staticmethod
    def _name(p) -> str:
        return p if isinstance(p, str) else str((p or {}).get("username") or "")

    def _who(self, g: dict) -> str:
        """Who's playing: club against club, one player against another, else the names."""
        clubs = g.get("clubs") or []
        if len(clubs) == 2:
            return " vs ".join(self._md(c.get("name") or "No club") for c in clubs)
        names = [self._md(self._name(p)) for p in g.get("players") or [] if self._name(p)]
        if len(names) == 2 and g.get("mode") in ("Versus", "Ranked"):
            return f"{names[0]} vs {names[1]}"
        shown = ", ".join(names[:6])
        return shown + (f" and {len(names) - 6} more" if len(names) > 6 else "")

    def lobbies(self) -> dict:
        """The games on now (the website's Lobbies): each with its live score once a
        player's game sent it, who's searching and the drop-ins with open spots."""
        d = self.data.lobbies() or {}
        games = d.get("games") or []
        embed = {"title": "Games on now", "color": BOT_RED}
        if self.site:
            embed["url"] = f"{self.site}/#lobbies"
        head = [f"**{int(q.get('players') or 0)}** searching for {self._md(str(q.get('mode') or ''))}"
                for q in d.get("queues") or []]
        for g in games:
            players = len(g.get("players") or [])
            spots = int(g.get("capacity") or 0) - players
            if not g.get("playing") and str(g.get("mode") or "").startswith("EASHL Drop") and spots > 0:
                head.append(f"{self._md(g['mode'])}: **{spots}** {'spot' if spots == 1 else 'spots'} open")
        playing = [g for g in games if g.get("playing")]
        fields = []
        for g in playing[:self.MAX_GAMES]:
            s = g.get("score")
            when = " ".join(x for x in (str(s.get("period") or ""), str(s.get("clock") or "")) if x) if s else \
                (f"started {int(g['minutes'])} min ago" if int(g.get("minutes") or 0) else "started just now")
            lines = []
            if s:
                lines.append(f"**{self._md(str(s['away']))} {int(s['away_score'])} - "
                             f"{int(s['home_score'])} {self._md(str(s['home']))}**")
            lines.append(self._who(g) or "-")
            fields.append({"name": f"{self._md(str(g.get('mode') or 'Game'))} \u00b7 {when}", "value": "\n".join(lines),
                           "inline": False})
        if fields:
            embed["fields"] = fields
        setting_up = sum(1 for g in games if not g.get("playing"))
        if not playing:
            head.append("No games being played right now.")
        if setting_up:
            head.append(f"{setting_up} {'game' if setting_up == 1 else 'games'} being set up.")
        if not games and d.get("players"):
            head.append(f"{int(d['players'])} in the game's lobby rooms.")
        embed["description"] = "\n".join(head)
        more = len(playing) - self.MAX_GAMES
        footer = f"And {more} more on the website." if more > 0 else "Live on the website's Lobbies."
        embed["footer"] = {"text": footer}
        return embed

    def status(self) -> dict:
        """Whether the servers are healthy, from the match server's /api/status; reused for
        STATUS_TTL seconds. Answers even when the match server can't be reached."""
        with self._status_lock:  # askers wait for one fetch instead of each making their own
            if self._status and time.monotonic() - self._status[0] < STATUS_TTL:
                return self._status[1]
            if not hasattr(self.data, "status"):
                return self.note("Status unavailable", "This bot can't check the servers.", BOT_GREY)
            embed = self._status_embed(*self.data.status())
            self._status = (time.monotonic(), embed)
            return embed

    def _status_embed(self, s: dict | None, ms: int) -> dict:
        """`s`: /api/status, None when the match server didn't answer; `ms`: how long it took."""
        down, degraded = [], []
        fields = []
        if s is None:
            down.append("Match server")
            fields.append({"name": "Match server", "value": "Not reachable", "inline": True})
            for name in ("Blaze (login and lobbies)", "Game tunnel"):
                fields.append({"name": name, "value": "Unknown while the match server is down", "inline": True})
        else:
            if ms > SLOW_MS:
                degraded.append("Match server is slow")
            fields.append({"name": "Match server", "inline": True,
                           "value": f"Up {_span(s['uptime_s'])}\nAnswered in {ms} ms"})
            blaze = s["blaze"]
            if blaze["up"]:
                text = (f"Up, reporting for {_span(blaze['reporting_s'])}\n"
                        f"{blaze['players']} players online, {s['matches']} "
                        f"{'match' if s['matches'] == 1 else 'matches'} in progress")
            else:
                down.append("Blaze (login and lobbies)")
                text = "Not responding: no report from it lately"
            fields.append({"name": "Blaze (login and lobbies)", "value": text, "inline": True})
            fields.append({"name": "Game tunnel", "value": f"{s['tunnel_games']} {'game' if s['tunnel_games'] == 1 else 'games'} connected", "inline": True})
        lat = (s or {}).get("latency")
        if lat:
            if lat["rtt_ms"] >= POOR_RTT_MS or lat["loss_pct"] >= POOR_LOSS_PCT:
                degraded.append("Players' connections are poor")
            ping = (f"**{lat['rtt_ms']} ms** average ping, {lat['jitter_ms']} ms jitter, {lat['loss_pct']}% loss\n"
                    f"{lat['players']} players in games, last {lat['window_s'] // 60} min"
                    + (f", {lat['poor']} poor" if lat["poor"] else ""))
        else:
            ping = "No ping data (no games in the last 5 min)" if s else "Unknown"
        fields.append({"name": "Latency", "value": ping, "inline": True})
        release = (s or {}).get("release")
        notes = [f"Release {self._md(release)}" if release else "Release unknown"]
        if s and s.get("restart_at"):
            notes.append(f"Restart announced for <t:{int(s['restart_at'])}:R>")
        fields.append({"name": "Release", "value": "\n".join(notes), "inline": True})
        if down:
            head, color = "Down: " + ", ".join(down), BOT_RED
        elif degraded:
            head, color = "Degraded: " + ", ".join(degraded), BOT_AMBER
        else:
            head, color = "All systems normal", BOT_GREEN
        return {"title": "RinkSide servers", "description": f"**{head}**", "color": color, "fields": fields,
                "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                "footer": {"text": "Data taken at the time shown. If this command doesn't answer at all, the whole server is down."}}


def _span(seconds: int) -> str:
    d, rest = divmod(max(0, int(seconds)), 86400)
    h, m = rest // 3600, rest % 3600 // 60
    return " ".join(p for p in (f"{d}d" if d else "", f"{h}h" if h or d else "", f"{m}m") if p)


class RemoteBotData:
    """The bot's answers from the match server's public API, and the database (read-only)
    for which account a Discord id is linked to."""

    def __init__(self, base: str, db: str | None):
        self.base = base.rstrip("/")
        self.db = db

    def _get(self, path: str):
        req = urllib.request.Request(self.base + path, headers={"User-Agent": "RinkSide bot (1)"})
        try:
            with urllib.request.urlopen(req, timeout=2.5) as r:  # Discord waits 3 s for the answer
                return json.loads(r.read())
        except urllib.error.HTTPError as e:
            e.close()
            if e.code == 404:
                return None
            raise

    def leaderboard(self, limit: int) -> dict:
        d = self._get(f"/api/leaderboard?mode=ranked_versus&limit={int(limit)}") or {}
        return {"players": d.get("players") or [], "placement_games": d.get("placement_games") or PLACEMENT_GAMES}

    def player(self, name: str):
        return self._get("/api/players/" + urllib.parse.quote(name, safe=""))

    def name_for_discord(self, discord_id: str):
        if not self.db or not discord_id:
            return None
        uri = pathlib.Path(self.db).resolve().as_uri() + "?mode=ro"
        db = sqlite3.connect(uri, uri=True, timeout=2)
        try:
            row = db.execute("SELECT username FROM users WHERE discord_id = ?", (discord_id,)).fetchone()
        finally:
            db.close()  # (a with block would only commit)
        return row[0] if row else None

    def lobbies(self) -> dict:
        return self._get("/api/lobbies") or {}

    def status(self) -> tuple[dict | None, int]:
        """(/api/status or None if the match server didn't answer, milliseconds it took)."""
        t = time.monotonic()
        try:
            out = self._get("/api/status")
        except Exception as e:
            log.warning("discord bot: match server status: %s", e)
            out = None
        return out, round((time.monotonic() - t) * 1000)


def make_handler(bot: DiscordBot):
    class Handler(BaseHTTPRequestHandler):
        server_version = "rinkside-bot/1"
        timeout = 15  # a body announced and never sent must not hold a thread for good

        def log_message(self, fmt, *args):
            log.debug("%s " + fmt, self.address_string(), *args)

        def _send(self, status: int, body: dict) -> None:
            raw = json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_POST(self):
            if self.path.split("?", 1)[0].rstrip("/") != "/api/discord/interactions":
                return self._send(404, {"error": "not found"})
            try:
                n = int(self.headers.get("Content-Length") or 0)
            except ValueError:
                n = -1
            if n < 0:
                return self._send(400, {"error": "bad length"})
            if n > 64 * 1024:
                return self._send(413, {"error": "too large"})
            raw = self.rfile.read(n)
            self._send(*bot.handle(self.headers.get("X-Signature-Ed25519", ""),
                                   self.headers.get("X-Signature-Timestamp", ""), raw))

        def do_GET(self):
            self._send(404, {"error": "not found"})

    return Handler


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--match-server", default="http://127.0.0.1:8470", help="the match server's address")
    ap.add_argument("--db", help="the match server's database (read-only: Discord links for /stats)")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8475)
    ap.add_argument("--public-url", help="the website's address, for links in the embeds")
    ap.add_argument("--discord-client-id", help="the Discord application's id")
    ap.add_argument("--discord-bot-token-file", help="the application's bot token (registers the commands)")
    ap.add_argument("--discord-public-key", help="the application's public key (else learned with the token)")
    args = ap.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    token = None
    if args.discord_bot_token_file:
        try:
            token = pathlib.Path(args.discord_bot_token_file).read_text().strip() or None
        except OSError as e:
            log.error("discord bot: can't read the bot token: %s", e)
    bot = DiscordBot(RemoteBotData(args.match_server, args.db), args.discord_client_id, token, args.public_url,
                     args.discord_public_key)
    if bot.enabled:
        threading.Thread(target=bot.setup, daemon=True, name="discord-bot-setup").start()
    else:
        log.warning("discord bot: off (needs --discord-client-id and --discord-bot-token-file)")
    http = ThreadingHTTPServer((args.host, args.port), make_handler(bot))
    log.info("discord bot: answering on %s:%d (match server %s)", args.host, args.port, args.match_server)
    http.serve_forever()


if __name__ == "__main__":
    main()
