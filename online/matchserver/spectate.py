"""Spectating (documentation/online/spectating-design.md). Players watch inside their own game (the online lobby
lists matches in progress, or the website's Watch button sends their running game there);
the website shows who is watching each game and a live 3D rink.

Observers polls the Blaze server's list of watchable games (online/blazeserver):
    GET  <blaze api>/spectatable  (X-Observer-Key) -> {"<gameId>": {"delay", "mode", "watchers": [...]}}
<blaze api> is http://<host>:<ApiServerPort>/<ApiServerIdentifier> (zamboni-config.yml).

RemoteSpectate carries a website Watch press to the account's running game (contract C10):
the game polls for it (online/client/spectating/spectate_remote.cpp) and acks what happened.

RinkFeed keeps what the operator's rink copies post (NHL_RINK_FEED: POST /api/rink/<gameId>,
two batches a second, online/client/spectating/rink_feed.cpp) and hands it to browsers as server-sent events,
each batch held back by the game's delay (0: as soon as it arrives).
"""

from __future__ import annotations

import collections
import hmac
import json
import logging
import math
import re
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

log = logging.getLogger("matchserver")

WATCHERS_POLL = 5            # seconds between spectatable list polls
WATCHERS_TTL = 20            # a list this old is dropped (Blaze went quiet)
GAME_ID_RE = re.compile(r"^\d{1,20}$")

# Watch on the website (contract C10): a request for the account's running game.
SPECTATE_TTL = 60            # a request the game hasn't taken by then is dropped
CLIENT_TTL = 15              # a game that polled within this (or is holding a poll) is "open"
SPECTATE_HOLD = 25           # longest a game's poll is held (it times out just after)
SPECTATE_MAX_HELD = 400      # polls held at once, server-wide (each a sleeping server thread)
SPECTATE_RESULTS = ("joined", "busy", "not_online", "failed")

RINK_MAX_BODY = 64 * 1024    # one half-second motion batch
RINK_KEEP = 180               # batches kept per game: a minute and a half
RINK_IDLE = 90               # a game with no batch for this long is forgotten
RINK_MAX_GAMES = 64
RINK_MAX_STREAMS = 200       # browsers watching rinks at once (each holds a server thread)
RINK_STREAMS_EACH = 8        # ... from one address (a household or venue watching several games)
RINK_HEARTBEAT = 15          # under proxies' and CDNs' idle timeouts
RINK_STREAM_MAX = 4 * 3600   # a stream ends after this; the browser reconnects
RINK_BOUND = 1000.0          # coordinates further out than this are not positions


class SpectateError(Exception):
    def __init__(self, status: int, message: str):
        super().__init__(message)
        self.status, self.message = status, message


class Observers:
    """The games the in-game lobby lists as watchable, with their delay, mode and spectators:
    the Blaze server's spectatable list, polled."""

    def __init__(self, blaze_api: str | None, key: str | None, active=None):
        self.base = (blaze_api or "").rstrip("/")
        self.key = key or ""
        # Whether any game is going on (the presence report, in memory): no poll otherwise.
        self.active = active or (lambda: True)
        self._lock = threading.Lock()
        self._games: dict[str, dict] = {}  # game id -> {"delay", "mode", "watchers"}
        self._games_at = 0.0
        self._stopped = threading.Event()

    @property
    def enabled(self) -> bool:
        return bool(self.base and self.key)

    def _call(self, path: str) -> tuple[int, object]:
        req = urllib.request.Request(self.base + path, headers={"X-Observer-Key": self.key})
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, json.loads(r.read() or b"null")
        except urllib.error.HTTPError as e:
            return e.code, None
        except (urllib.error.URLError, OSError, ValueError) as e:
            log.warning("observers: GET %s%s: %s", self.base, path, e)
            return 0, None

    def poll(self) -> None:
        status, out = self._call("/spectatable")
        if status != 200 or not isinstance(out, dict):
            return
        games = {}
        for game, info in out.items():
            if not GAME_ID_RE.match(str(game)) or not isinstance(info, dict):
                continue
            delay = info.get("delay")
            names = info.get("watchers")
            games[str(game)] = {
                "delay": delay if isinstance(delay, int) and not isinstance(delay, bool) and 0 <= delay <= 600 else 0,
                "mode": str(info.get("mode") or "")[:24],
                "watchers": [str(n)[:40] for n in names if isinstance(n, str)][:200] if isinstance(names, list) else []}
        with self._lock:
            self._games, self._games_at = games, time.time()

    def watchable(self, game_id: str) -> dict | None:
        """{"delay", "mode", "watchers"} for a game the in-game lobby lists, else None."""
        with self._lock:
            if time.time() - self._games_at > WATCHERS_TTL or game_id not in self._games:
                return None
            g = self._games[game_id]
            return dict(g, watchers=list(g["watchers"]))

    def can_watch(self, game_id: str) -> bool:
        """The website offers Watch on it."""
        return self.watchable(game_id) is not None

    def watchers(self, game_id: str) -> list[str]:
        g = self.watchable(game_id)
        return g["watchers"] if g else []

    def delay(self, game_id: str) -> int:
        """The game's spectator delay, which the rink keeps too (0 when unknown)."""
        g = self.watchable(game_id)
        return g["delay"] if g else 0

    def run(self) -> None:
        while not self._stopped.is_set():
            try:
                # No game going on: no HTTP call to Blaze (the old list expires by WATCHERS_TTL).
                if self.active():
                    self.poll()
            except Exception:
                log.exception("observers: watcher poll")
            self._stopped.wait(WATCHERS_POLL)

    def start(self) -> None:
        if self.enabled:
            threading.Thread(target=self.run, daemon=True, name="observers").start()

    def stop(self) -> None:
        self._stopped.set()


def blaze_apis(value: str | None) -> dict[str, str]:
    """--blaze-api: one URL (slot ""), or "a=<url>,b=<url>" for Blaze slots (blue/green deploys)."""
    out = {}
    for part in (value or "").split(","):
        slot, sep, url = part.strip().partition("=")
        if sep and re.fullmatch(r"\w{1,16}", slot):
            out[slot] = url.strip()
        elif part.strip():
            out[""] = part.strip()
    return out


OTP_TTL = 60                 # a player's Team Play line is asked of Blaze at most once a minute
OTP_FRESH_TTL = 3  # ?fresh=1: the post-match level card polls for its game's XP
OTP_MAX_CACHED = 4096


class OtpLines:
    """A player's Team Play line for the in-game lobby player card (online/client/profile/otp_card.cpp):
        GET <blaze api>/players/<name>/otp (X-Observer-Key) -> {"games", "wins", "losses", "otl", "points", "goals", "assists",
        "level", "level_xp", "level_next", "xp"}
    Every slot shares the database, so the first one that answers with a line does; a 404 from every
    slot that answered means no such player (a slot on an older build has no such route). Answers are
    kept OTP_TTL seconds."""

    def __init__(self, apis: dict[str, str], key: str | None):
        self.urls = [url.rstrip("/") for url in apis.values() if url]
        self.key = key or ""
        self._lock = threading.Lock()
        self._cache: dict[str, tuple[float, dict | None]] = {}

    @property
    def enabled(self) -> bool:
        return bool(self.urls and self.key)

    def sign_out(self, old_name: str) -> None:
        """After a rename: each Blaze closes the session signed in as old_name (POST
        <blaze api>/players/<name>/sign-out), so the game signs in again under the new name. A
        player in a game or a search keeps it (409). In the background."""
        if not self.enabled or not 0 < len(old_name) <= 40:
            return

        def run():
            path = "/players/" + urllib.parse.quote(old_name, safe="") + "/sign-out"
            for base in self.urls:
                req = urllib.request.Request(base + path, data=b"", method="POST", headers={"X-Observer-Key": self.key})
                try:
                    urllib.request.urlopen(req, timeout=3).close()
                    log.info("%s: signed out of Blaze for the rename", old_name)
                except urllib.error.HTTPError as e:
                    if e.code == 409:
                        log.info("%s: in a game, the new name comes with the next sign-in", old_name)
                except (urllib.error.URLError, OSError) as e:
                    log.warning("%s: Blaze sign-out after the rename: %s", old_name, e)

        threading.Thread(target=run, daemon=True).start()

    def line(self, name: str, fresh: bool = False) -> dict | None:
        """The line, None for a player Blaze never saw; SpectateError 503 when no Blaze answers.
        fresh: an answer at most OTP_FRESH_TTL old (the post-match level card waits for the game it
        just played)."""
        if not self.enabled:
            raise SpectateError(503, "no Blaze API configured")
        if not 0 < len(name) <= 40:
            return None
        key, now = name.lower(), time.time()
        with self._lock:
            hit = self._cache.get(key)
            if hit and now - hit[0] < (OTP_FRESH_TTL if fresh else OTP_TTL):
                return hit[1]
        path = "/players/" + urllib.parse.quote(name, safe="") + "/otp"
        missing = False
        for base in self.urls:
            req = urllib.request.Request(base + path, headers={"X-Observer-Key": self.key})
            try:
                with urllib.request.urlopen(req, timeout=3) as r:
                    out = json.loads(r.read() or b"null")
            except urllib.error.HTTPError as e:
                missing = missing or e.code == 404
                continue
            except (urllib.error.URLError, OSError, ValueError) as e:
                log.warning("otp line: GET %s%s: %s", base, path, e)
                continue
            line = None
            if isinstance(out, dict):
                line = {k: int(out.get(k) or 0) for k in ("games", "wins", "losses", "otl", "points")
                        if isinstance(out.get(k, 0), int) and not isinstance(out.get(k), bool)}
                if len(line) != 5:
                    continue
                # Goals and assists apart (the EASHL scorer banner) and the player level (the card's LVL,
                # the scorer card's level badge): only from a Blaze that sends them.
                for k in ("goals", "assists", "level", "level_xp", "level_next", "xp", "last_game", "last_xp_game", "last_xp_win", "last_xp_grade", "last_xp_stats"):
                    if isinstance(out.get(k), int) and not isinstance(out.get(k), bool):
                        line[k] = out[k]
            with self._lock:
                if len(self._cache) >= OTP_MAX_CACHED:
                    self._cache.clear()
                self._cache[key] = (now, line)
            return line
        if missing:
            with self._lock:
                if len(self._cache) >= OTP_MAX_CACHED:
                    self._cache.clear()
                self._cache[key] = (now, None)
            return None
        raise SpectateError(503, "Blaze unavailable")


class SlotObservers:
    """Observers per Blaze slot: each slot's spectatable list is polled while that slot's presence
    lists a game, and a game is answered for by the slot that lists it."""

    def __init__(self, apis: dict[str, str], key: str | None, active, draining=lambda slot: False):
        self.slots = {slot: Observers(url, key, active=lambda s=slot: active(s)) for slot, url in apis.items()}
        self.draining = draining

    @property
    def enabled(self) -> bool:
        return any(o.enabled for o in self.slots.values())

    def slot_of(self, game_id: str) -> str | None:
        return next((slot for slot, o in self.slots.items() if o.watchable(game_id) is not None), None)

    def watchable(self, game_id: str) -> dict | None:
        slot = self.slot_of(game_id)
        return self.slots[slot].watchable(game_id) if slot is not None else None

    def can_watch(self, game_id: str) -> bool:
        """A watcher's game joins through the Blaze slot it signed in to, which new sign-ins make
        the active one: a game on a draining slot is offered to nobody."""
        slot = self.slot_of(game_id)
        return slot is not None and not self.draining(slot)

    def watchers(self, game_id: str) -> list[str]:
        g = self.watchable(game_id)
        return g["watchers"] if g else []

    def delay(self, game_id: str) -> int:
        g = self.watchable(game_id)
        return g["delay"] if g else 0

    def start(self) -> None:
        for o in self.slots.values():
            o.start()

    def stop(self) -> None:
        for o in self.slots.values():
            o.stop()


class RemoteSpectate:
    """Website Watch -> the account's running game (contract C10). One request per account;
    the game takes it once (GET /api/spectate/pending), then acks the outcome. In memory.

    The game long-polls: pending() holds its request up to `wait` seconds on a per-account
    Condition and answers as soon as request() is made for that account. An open game then
    costs ~2 requests a minute; a held one is a thread asleep in wait(), no CPU."""

    def __init__(self):
        self._lock = threading.Lock()
        self._pending: dict[int, dict] = {}   # account -> {id, gameId, mode, created, taken}
        self._results: dict[int, tuple[str, str]] = {}  # account -> (request id, result)
        self._seen: dict[int, float] = {}     # account -> its game's last poll (start or end)
        self._held: dict[int, int] = {}       # account -> long-polls being held now
        self._wake: dict[int, threading.Condition] = {}  # account -> its wake-up (shares _lock)
        self._held_total = 0

    def _client_open_locked(self, uid: int, now: float) -> bool:
        # A held long-poll is an open game, however long ago it started.
        return self._held.get(uid, 0) > 0 or now - self._seen.get(uid, 0) <= CLIENT_TTL

    def client_open(self, uid: int, now: float | None = None) -> bool:
        now = time.time() if now is None else now
        with self._lock:
            return self._client_open_locked(uid, now)

    def request(self, uid: int, game_id: str, mode: str, now: float | None = None) -> dict:
        """Stores the request (replacing an earlier one) and wakes that account's held poll;
        {"status": "sent"|"no_client", "id"}."""
        now = time.time() if now is None else now
        rid = f"{int(now * 1000):x}-{uid}"
        with self._lock:
            self._pending[uid] = {"id": rid, "gameId": game_id, "mode": mode, "created": now, "taken": False}
            self._results.pop(uid, None)
            if uid in self._wake:
                self._wake[uid].notify_all()
            sent = self._client_open_locked(uid, now)
        return {"status": "sent" if sent else "no_client", "id": rid}

    def _take_locked(self, uid: int, now: float) -> dict | None:
        p = self._pending.get(uid)
        if not p or p["taken"] or now - p["created"] > SPECTATE_TTL:
            return None
        p["taken"] = True
        return {"id": p["id"], "gameId": p["gameId"], "mode": p["mode"]}

    def pending(self, uid: int, now: float | None = None, wait: float = 0) -> dict | None:
        """The game's poll: marks its client open; the request once, then None. With `wait`,
        held until a request comes or `wait` seconds pass (no more than SPECTATE_MAX_HELD at
        once server-wide: past that it answers at once)."""
        now = time.time() if now is None else now
        with self._lock:
            self._seen[uid] = now
            taken = self._take_locked(uid, now)
            if taken or wait <= 0 or self._held_total >= SPECTATE_MAX_HELD:
                return taken
            cond = self._wake.setdefault(uid, threading.Condition(self._lock))
            self._held[uid] = self._held.get(uid, 0) + 1
            self._held_total += 1
            try:
                end = time.monotonic() + wait
                while taken is None and (left := end - time.monotonic()) > 0:
                    cond.wait(left)
                    taken = self._take_locked(uid, time.time())
            finally:
                self._held[uid] -= 1
                self._held_total -= 1
                if not self._held[uid]:
                    del self._held[uid], self._wake[uid]
                self._seen[uid] = time.time()
            return taken

    def ack(self, uid: int, rid: str, result: str) -> bool:
        with self._lock:
            p = self._pending.get(uid)
            if result not in SPECTATE_RESULTS or not p or p["id"] != rid:
                return False
            self._results[uid] = (rid, result)
            return True

    def status(self, uid: int, now: float | None = None) -> dict:
        """{"id", "gameId", "state", "client"}. state: none, waiting (not taken yet), joining
        (taken, no answer yet), expired, or the game's result."""
        now = time.time() if now is None else now
        client = self.client_open(uid, now)
        with self._lock:
            p = self._pending.get(uid)
            if not p:
                return {"id": None, "gameId": None, "state": "none", "client": client}
            result = self._results.get(uid)
            if result and result[0] == p["id"]:
                state = result[1]
            elif p["taken"]:
                state = "joining" if now - p["created"] <= SPECTATE_TTL + 30 else "failed"
            else:
                state = "waiting" if now - p["created"] <= SPECTATE_TTL else "expired"
            return {"id": p["id"], "gameId": p["gameId"], "state": state, "client": client}


def _num(v) -> float | None:
    if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v) or abs(v) > RINK_BOUND:
        return None
    return round(float(v), 2)


def clean_batch(b) -> dict | None:
    """A rink batch rebuilt from checked fields only (online/client/spectating/rink_feed.cpp's format), or None."""
    if not isinstance(b, dict) or not isinstance(b.get("samples"), list) or not 0 < len(b["samples"]) <= 60:
        return None
    t, hz = b.get("t"), b.get("hz")
    if isinstance(t, bool) or not isinstance(t, int) or t < 0 or isinstance(hz, bool) or not isinstance(hz, int) or not 1 <= hz <= 60:
        return None
    samples = []
    for s in b["samples"]:
        if not isinstance(s, dict) or not isinstance(s.get("puck"), list) or len(s["puck"]) != 3:
            return None
        puck = [_num(v) for v in s["puck"]]
        players = []
        for p in s.get("players") or []:
            if not (isinstance(p, list) and len(p) == 4 and p[0] in (0, 1) and isinstance(p[1], int)
                    and not isinstance(p[1], bool) and 0 <= p[1] <= 99):
                return None
            x, y = _num(p[2]), _num(p[3])
            if x is not None and y is not None:
                players.append([p[0], p[1], x, y])
        if len(players) > 40:
            return None
        score = s.get("score")
        if not (isinstance(score, list) and len(score) == 2
                and all(isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= 99 for v in score)):
            score = None
        period = s.get("period")
        if isinstance(period, bool) or not isinstance(period, int) or not 0 <= period <= 20:
            period = None
        clock = _num(s.get("clock"))
        extra = {}
        # Only forward bounded numeric fields. Pose rows correspond one-to-one
        # with the accepted players and can never shift to another skater.
        for field, width in (("velocity", 3), ("poses", 10)):
            if field not in s:
                continue
            rows = [s[field]] if field == "velocity" else s[field]
            if not isinstance(rows, list) or (field == "poses" and
                    (len(rows) != len(players) or len(rows) != len(s.get("players") or []))):
                return None
            if any(not isinstance(row, list) or len(row) != width or
                   any(_num(x) is None for x in row) for row in rows):
                return None
            extra[field] = s[field]
        samples.append({**extra, "puck": None if None in puck else puck, "players": players, "score": score,
                        "period": period, "clock": clock if clock is not None and clock >= 0 else None})
    return {"t": t, "hz": hz, "samples": samples}


class RinkFeed:
    """The live rink: batches observer copies post, kept a little while, served delayed.

    Each batch is encoded once, as its whole server-sent event, and every viewer is written
    those same bytes. A viewer's thread sleeps on its game's Condition between batches and
    heartbeats: an idle stream costs nothing, and a batch wakes only that game's viewers."""

    def __init__(self, key: str | None):
        self.key = key or ""
        self._lock = threading.Lock()
        self._games: dict[str, collections.deque] = {}  # game id -> (received, seq, event bytes)
        self._last: dict[str, float] = {}
        self._wake: dict[str, threading.Condition] = {}  # game id -> its viewers' wake-up
        self._seq = 0
        self._streams = 0
        self._by_who: dict[str, int] = {}  # viewer address -> its open streams

    @property
    def enabled(self) -> bool:
        return bool(self.key)

    def check_key(self, given: str) -> bool:
        return self.enabled and hmac.compare_digest(given.encode(), self.key.encode())

    def _cond(self, game_id: str) -> threading.Condition:
        return self._wake.setdefault(game_id, threading.Condition(self._lock))

    def ingest(self, game_id: str, raw: bytes) -> int:
        """Keeps a batch; returns how many samples it held."""
        if not GAME_ID_RE.match(game_id):
            raise SpectateError(404, "not found")
        try:
            batch = clean_batch(json.loads(raw))
        except ValueError:
            batch = None
        if batch is None:
            raise SpectateError(400, "that isn't a rink batch")
        data = json.dumps(batch, separators=(",", ":"))
        now = time.time()
        with self._lock:
            for g in [g for g, at in self._last.items() if now - at > RINK_IDLE]:
                self._games.pop(g, None), self._last.pop(g, None)
                if g in self._wake:
                    self._wake.pop(g).notify_all()  # its viewers see it gone and end
            if game_id not in self._games and len(self._games) >= RINK_MAX_GAMES:
                raise SpectateError(503, "too many rinks")
            self._seq += 1
            self._games.setdefault(game_id, collections.deque(maxlen=RINK_KEEP)).append(
                (now, self._seq, f"id: {self._seq}\ndata: {data}\n\n".encode()))
            self._last[game_id] = now
            if game_id in self._wake:
                self._wake[game_id].notify_all()
        return len(batch["samples"])

    def _live_locked(self, game_id: str, now: float) -> bool:
        return game_id in self._games and now - self._last[game_id] <= RINK_IDLE

    def live(self, game_id: str) -> bool:
        with self._lock:
            return self._live_locked(game_id, time.time())

    def _due_locked(self, game_id: str, after: int, delay: float, now: float):
        """(due batches newer than seq `after`, when the next one falls due or None)."""
        out, next_at = [], None
        for at, seq, event in self._games.get(game_id, ()):
            if seq <= after:
                continue
            if at <= now - delay:
                out.append((seq, event))
            elif next_at is None:
                next_at = at + delay
        return out, next_at

    def due(self, game_id: str, after: int, delay: float, now: float | None = None) -> list[tuple[int, bytes]]:
        """Batches newer than seq `after` that are at least `delay` seconds old."""
        with self._lock:
            return self._due_locked(game_id, after, delay, time.time() if now is None else now)[0]

    def open_stream(self, who: str = "") -> bool:
        """A stream for `who` (the viewer's address; "" counts toward the total only)."""
        with self._lock:
            if self._streams >= RINK_MAX_STREAMS or (who and self._by_who.get(who, 0) >= RINK_STREAMS_EACH):
                return False
            self._streams += 1
            if who:
                self._by_who[who] = self._by_who.get(who, 0) + 1
            return True

    def close_stream(self, who: str = "") -> None:
        with self._lock:
            self._streams -= 1
            if who:
                left = self._by_who.get(who, 1) - 1
                if left > 0:
                    self._by_who[who] = left
                else:
                    self._by_who.pop(who, None)

    def stream(self, game_id: str, delay: float, write) -> None:
        """Writes the game's batches as server-sent events until it goes quiet or `write`
        fails. Starts at the newest due batch: a viewer joins live, not a minute of backlog.
        Writes happen outside the lock, so a slow viewer never holds up the others."""
        # ponytail: a server thread per viewer (ThreadingHTTPServer), asleep between batches;
        # RINK_MAX_STREAMS caps them. An async server or a CDN fan-out for hundreds of viewers.
        due = self.due(game_id, 0, delay)
        last = due[-1][0] - 1 if due else 0
        started = beat = time.monotonic()
        write(b"retry: 5000\n\n")
        while time.monotonic() - started < RINK_STREAM_MAX:
            with self._lock:
                now = time.time()
                out, next_at = self._due_locked(game_id, last, delay, now)
                live = self._live_locked(game_id, now)
                if not out and (live or next_at is not None):
                    # Asleep until a batch comes, one falls due, or the heartbeat is due.
                    left = beat + RINK_HEARTBEAT - time.monotonic()
                    if next_at is not None:
                        left = min(left, next_at - now)
                    if left > 0:
                        self._cond(game_id).wait(left)
                    now = time.time()
                    out, next_at = self._due_locked(game_id, last, delay, now)
                    live = self._live_locked(game_id, now)
            if out:
                write(b"".join(event for _, event in out))
                last, beat = out[-1][0], time.monotonic()
            elif not live and next_at is None:
                write(b"event: end\ndata: {}\n\n")
                return
            elif time.monotonic() - beat >= RINK_HEARTBEAT:
                write(b": keepalive\n\n")
                beat = time.monotonic()
