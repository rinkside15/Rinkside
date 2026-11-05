"""Spectating (docs/spectating.md). Players watch inside their own game (the online lobby
lists matches in progress, or the website's Watch button sends their running game there);
the website shows who is watching each game and a live 2D rink.

Observers polls the Blaze server's list of watchable games (tools/blazeserver):
    GET  <blaze api>/spectatable  (X-Observer-Key) -> {"<gameId>": {"delay", "mode", "watchers": [...]}}
<blaze api> is http://<host>:<ApiServerPort>/<ApiServerIdentifier> (zamboni-config.yml).

RemoteSpectate carries a website Watch press to the account's running game (contract C10):
the game polls for it (src/online/spectate_remote.cpp) and acks what happened.

RinkFeed keeps what the operator's rink copies post (NHL_RINK_FEED: POST /api/rink/<gameId>,
a batch a second, src/online/rink_feed.cpp) and hands it to browsers as server-sent events,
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
import urllib.request

log = logging.getLogger("matchserver")

WATCHERS_POLL = 5            # seconds between spectatable list polls
WATCHERS_TTL = 20            # a list this old is dropped (Blaze went quiet)
GAME_ID_RE = re.compile(r"^\d{1,20}$")

# Watch on the website (contract C10): a request for the account's running game.
SPECTATE_TTL = 60            # a request the game hasn't taken by then is dropped
CLIENT_TTL = 15              # a game that polled within this is "open"
SPECTATE_RESULTS = ("joined", "busy", "not_online", "failed")

RINK_MAX_BODY = 64 * 1024    # a second of samples is ~4 KB
RINK_KEEP = 90               # batches kept per game: a minute and a half
RINK_IDLE = 90               # a game with no batch for this long is forgotten
RINK_MAX_GAMES = 64
RINK_MAX_STREAMS = 200       # browsers watching rinks at once (each holds a server thread)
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

    def __init__(self, blaze_api: str | None, key: str | None):
        self.base = (blaze_api or "").rstrip("/")
        self.key = key or ""
        self._lock = threading.Lock()
        self._games: dict[str, dict] = {}  # game id -> {"delay", "mode", "watchers"}
        self._games_at = 0.0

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

    def watchers(self, game_id: str) -> list[str]:
        g = self.watchable(game_id)
        return g["watchers"] if g else []

    def delay(self, game_id: str) -> int:
        """The game's spectator delay, which the rink keeps too (0 when unknown)."""
        g = self.watchable(game_id)
        return g["delay"] if g else 0

    def run(self) -> None:
        while True:
            try:
                self.poll()
            except Exception:
                log.exception("observers: watcher poll")
            time.sleep(WATCHERS_POLL)

    def start(self) -> None:
        if self.enabled:
            threading.Thread(target=self.run, daemon=True, name="observers").start()


class RemoteSpectate:
    """Website Watch -> the account's running game (contract C10). One request per account;
    the game takes it once (GET /api/spectate/pending), then acks the outcome. In memory."""

    def __init__(self):
        self._lock = threading.Lock()
        self._pending: dict[int, dict] = {}   # account -> {id, gameId, mode, created, taken}
        self._results: dict[int, tuple[str, str]] = {}  # account -> (request id, result)
        self._seen: dict[int, float] = {}     # account -> its game's last poll

    def client_open(self, uid: int, now: float | None = None) -> bool:
        now = time.time() if now is None else now
        with self._lock:
            return now - self._seen.get(uid, 0) <= CLIENT_TTL

    def request(self, uid: int, game_id: str, mode: str, now: float | None = None) -> dict:
        """Stores the request (replacing an earlier one); {"status": "sent"|"no_client", "id"}."""
        now = time.time() if now is None else now
        rid = f"{int(now * 1000):x}-{uid}"
        with self._lock:
            self._pending[uid] = {"id": rid, "gameId": game_id, "mode": mode, "created": now, "taken": False}
            self._results.pop(uid, None)
        return {"status": "sent" if self.client_open(uid, now) else "no_client", "id": rid}

    def pending(self, uid: int, now: float | None = None) -> dict | None:
        """The game's poll: marks its client open; the request once, then None."""
        now = time.time() if now is None else now
        with self._lock:
            self._seen[uid] = now
            p = self._pending.get(uid)
            if not p or p["taken"] or now - p["created"] > SPECTATE_TTL:
                return None
            p["taken"] = True
            return {"id": p["id"], "gameId": p["gameId"], "mode": p["mode"]}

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
    """A rink batch rebuilt from checked fields only (src/online/rink_feed.cpp's format), or None."""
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
        samples.append({"puck": None if None in puck else puck, "players": players, "score": score,
                        "period": period, "clock": clock if clock is not None and clock >= 0 else None})
    return {"t": t, "hz": hz, "samples": samples}


class RinkFeed:
    """The live rink: batches observer copies post, kept a little while, served delayed."""

    def __init__(self, key: str | None):
        self.key = key or ""
        self._lock = threading.Lock()
        self._games: dict[str, collections.deque] = {}  # game id -> (received, seq, json)
        self._last: dict[str, float] = {}
        self._seq = 0
        self._streams = 0

    @property
    def enabled(self) -> bool:
        return bool(self.key)

    def check_key(self, given: str) -> bool:
        return self.enabled and hmac.compare_digest(given.encode(), self.key.encode())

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
        now = time.time()
        with self._lock:
            for g in [g for g, at in self._last.items() if now - at > RINK_IDLE]:
                self._games.pop(g, None), self._last.pop(g, None)
            if game_id not in self._games and len(self._games) >= RINK_MAX_GAMES:
                raise SpectateError(503, "too many rinks")
            self._seq += 1
            self._games.setdefault(game_id, collections.deque(maxlen=RINK_KEEP)).append(
                (now, self._seq, json.dumps(batch, separators=(",", ":"))))
            self._last[game_id] = now
        return len(batch["samples"])

    def live(self, game_id: str) -> bool:
        with self._lock:
            return game_id in self._games and time.time() - self._last[game_id] <= RINK_IDLE

    def due(self, game_id: str, after: int, delay: float, now: float | None = None) -> list[tuple[int, str]]:
        """Batches newer than seq `after` that are at least `delay` seconds old."""
        now = time.time() if now is None else now
        with self._lock:
            return [(seq, data) for at, seq, data in self._games.get(game_id, ()) if seq > after and at <= now - delay]

    def open_stream(self) -> bool:
        with self._lock:
            if self._streams >= RINK_MAX_STREAMS:
                return False
            self._streams += 1
            return True

    def close_stream(self) -> None:
        with self._lock:
            self._streams -= 1

    def stream(self, game_id: str, delay: float, write) -> None:
        """Writes the game's batches as server-sent events until it goes quiet or `write`
        fails. Starts at the newest due batch: a viewer joins live, not a minute of backlog."""
        # ponytail: a server thread per viewer, polled; RINK_MAX_STREAMS caps it. An async
        # server or a CDN fan-out if the rink draws hundreds of viewers.
        due = self.due(game_id, 0, delay)
        last = due[-1][0] - 1 if due else 0
        started = beat = time.time()
        write(b"retry: 5000\n\n")
        while time.time() - started < RINK_STREAM_MAX:
            now = time.time()
            for seq, data in self.due(game_id, last, delay, now):
                write(f"id: {seq}\ndata: {data}\n\n".encode())
                last, beat = seq, now
            if not self.live(game_id) and not self.due(game_id, last, delay):
                write(b"event: end\ndata: {}\n\n")
                return
            if now - beat >= RINK_HEARTBEAT:
                write(b": keepalive\n\n")
                beat = now
            time.sleep(0.25)
