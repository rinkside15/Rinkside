"""Match telemetry for matchserver.py: the relay's and Blaze's JSON lines
(POST /api/server/telemetry), the website's live view of a game (connection quality per
player, goals from the scoreboard pushes) and the players' own netstats (POST /api/netstats).

Raw lines are kept as JSONL, one file per UTC day, for `days` days. Recent games are also
kept in memory for the live view and GET /api/server/telemetry. No line ever holds an
address, a port, a name or an account id: slots only (lines with other fields are refused).
"""

from __future__ import annotations

import collections
import datetime
import json
import math
import pathlib
import re
import statistics
import threading
import time

MAX_BODY = 256 * 1024
SOURCES = ("relay", "blaze")
EVENTS = ("join", "leave", "kick", "ready", "start", "end", "syncvote", "topology", "roster_order", "port_alert")
COMMON = {"v", "src", "game", "ts", "kind"}
FIELDS = {
    "player": {"slot", "interval_s", "rtt_ms", "jitter_ms", "uplink_gap_max_ms", "resend_requests", "retransmits",
               "arrival_offset_ms_p50", "arrival_offset_ms_p95", "backlog_max", "folds", "empty_ticks",
               "catchup_ticks_caused", "silences", "endpoint_changes"},
    "ticks": {"interval_s", "ticks", "interval_ms_p50", "interval_ms_p99", "interval_ms_max", "back_to_back"},
}
SIGNED = {"arrival_offset_ms_p50", "arrival_offset_ms_p95"}  # early arrivals are negative
MAX_DETAIL = 2048
NET_KEYS = {"port", "host", "hostname", "ip", "addr", "address"}  # detail keys that would carry what the contract bans
# Addresses never belong in a line; catches the ones a sender slips into reason/detail text.
ADDRESS_RE = re.compile(r"\b\d{1,3}(?:\.\d{1,3}){3}\b|[0-9A-Fa-f]{0,4}(?::[0-9A-Fa-f]{0,4}){3,7}")
TICK_HZ = 30           # relay ticks per second: what loss is counted against
QUALITY_TTL = 60       # a player's quality shows this long after the relay's last report
GAME_TTL = 60 * 60     # a game stays in the admin view this long after its last line
MAX_GAMES = 500
STREAM_IDLE = 10 * 60  # a scoreboard stream quiet this long starts a new game's timeline
MAX_EVENTS = 30
# The numbers a game may upload as netstats: the relay's per-player and per-match names (the same
# stats seen from the client) and a few only the client has. Any other key is dropped.
NETSTAT_FIELDS = (FIELDS["player"] | FIELDS["ticks"] | {"frame_ms_p50", "frame_ms_p99", "frame_ms_max", "stalls",
                                                         "catchup_ticks", "desyncs", "mispredictions"}) - {"slot"}
# The probe build's per-match summary (online/client/diagnostics/probe.cpp FinishMatch): L1b press-to-effect
# stages, R3 sim cost and the D8 digest chain.
_STATS = ("mean", "p50", "p95", "p99", "max")
NETSTAT_FIELDS |= ({f"{s}_{x}" for s in ("l1b_sampled_ms", "l1b_consumed_ms", "l1b_recorded_ms", "l1b_presented_ms")
                    for x in _STATS + ("ci95",)}
                   | {f"{s}_{x}" for s in ("r3_a_ms", "r3_b_ms", "r3_pass_ms", "r3_frames_per_pass") for x in _STATS}
                   | {"l1b_presses", "l1b_dropped", "r3_idle_passes", "digest_ticks", "digest_last_index",
                      "digest_chain48"})
# The D8 chain is an identity, not a measure: listed per upload in the admin view, never averaged.
DIGEST_FIELDS = {"digest_ticks", "digest_last_index", "digest_chain48"}
MAX_DIGESTS = 50
NETSTATS_TTL = 24 * 3600
MAX_NETSTATS = 20000


def _number(x) -> bool:
    return isinstance(x, (int, float)) and not isinstance(x, bool) and math.isfinite(x)


def _refuse(name):
    raise ValueError(name)


def _int(x) -> bool:
    return isinstance(x, int) and not isinstance(x, bool)


def valid(o) -> bool:
    """A line as the telemetry contract has it (documentation/archive/netcode-plan-detail.md, Phase 0)."""
    if not isinstance(o, dict) or o.get("v") != 1 or not _int(o.get("v")) or o.get("src") not in SOURCES:
        return False
    if not (_int(o.get("game")) and o["game"] > 0 and _int(o.get("ts")) and o["ts"] > 0):
        return False
    kind = o.get("kind")
    if kind == "event":
        if set(o) - COMMON - {"event", "slot", "reason", "detail"} or o.get("event") not in EVENTS:
            return False
        if "slot" in o and not (_int(o["slot"]) and 0 <= o["slot"] < 64):
            return False
        if "reason" in o and not (isinstance(o["reason"], str) and len(o["reason"]) <= 200):
            return False
        if "detail" in o and not (isinstance(o["detail"], dict) and len(json.dumps(o["detail"])) <= MAX_DETAIL
                                  and not NET_KEYS & {k.lower() for k in o["detail"]}):
            return False
        return not ADDRESS_RE.search(json.dumps([o.get("reason"), o.get("detail")]))
    if kind not in FIELDS or set(o) - COMMON - FIELDS[kind]:
        return False
    if kind == "player" and not (_int(o.get("slot")) and 0 <= o["slot"] < 64):
        return False
    return all(_number(o[k]) and (o[k] >= 0 or k in SIGNED) for k in FIELDS[kind] if k in o)


def grade(rtt: float, jitter: float, loss: float) -> str:
    if rtt < 80 and jitter < 10 and loss < 1:
        return "good"
    if rtt < 150 and jitter < 25 and loss < 3:
        return "fair"
    return "poor"


def loss_pct(p: dict) -> float:
    # The relay counts no lost packets, only the resend requests a lossy client sends: one per
    # missing tick it notices, so requests per expected tick stand in for downlink loss.
    if not p.get("interval_s") or "resend_requests" not in p:
        return 0.0
    return min(100.0, 100.0 * p["resend_requests"] / (p["interval_s"] * TICK_HZ))


def robust_summary(by_account: dict) -> dict:
    """One value per account (its median), then accounts far outside the rest (beyond 3
    interquartile ranges) dropped, so no single account's uploads move the aggregate."""
    medians = [statistics.median(v) for v in by_account.values() if v]
    kept = medians
    if len(medians) >= 4:
        q1, _, q3 = statistics.quantiles(medians, n=4, method="inclusive")
        # IQR 0: most accounts share one value (counts of resends, silences), and a fence of
        # width 0 would drop every account that has any. Keep all then.
        fence = 3 * (q3 - q1) if q3 > q1 else math.inf
        kept = [m for m in medians if q1 - fence <= m <= q3 + fence]
    return {"accounts": len(kept), "dropped": len(medians) - len(kept),
            "p50": statistics.median(kept) if kept else None, "mean": statistics.fmean(kept) if kept else None}


class Telemetry:
    max_body = MAX_BODY

    def __init__(self, folder: pathlib.Path, days: int = 30):
        self.folder, self.days = pathlib.Path(folder), days
        self._lock = threading.Lock()
        self._pruned = ""
        # Blaze game id -> {"seen", "players": {slot: (received, line)}, "measured": {slot: last line with rtt_ms},
        #                   "teams": {slot: team}, "ticks": deque}
        self._games: dict[int, dict] = {}
        self._streams: dict[str, dict] = {}  # lower-case username -> its game's scoreboard timeline
        self._netstats: collections.deque = collections.deque(maxlen=MAX_NETSTATS)

    def _append(self, prefix: str, lines: list[str], now: float) -> None:
        day = datetime.datetime.fromtimestamp(now, datetime.timezone.utc).date()
        self.folder.mkdir(parents=True, exist_ok=True)
        if self._pruned != day.isoformat():
            self._pruned = day.isoformat()
            oldest = (day - datetime.timedelta(days=self.days)).isoformat()
            for prefix_ in ("telemetry", "netstats"):  # only our own files: the folder may be shared
                for f in self.folder.glob(f"{prefix_}-????-??-??.jsonl"):
                    if f.stem[-10:] < oldest:
                        f.unlink(missing_ok=True)
        with open(self.folder / f"{prefix}-{day.isoformat()}.jsonl", "a", encoding="utf-8") as out:
            out.writelines(line + "\n" for line in lines)

    def ingest(self, body: bytes, now: float | None = None) -> tuple[int, int]:
        """Stores a batch of lines; (accepted, rejected)."""
        now = time.time() if now is None else now
        good, rejected = [], 0
        for raw in body.splitlines():
            if not raw.strip():
                continue
            try:
                o = json.loads(raw, parse_constant=_refuse)  # NaN/Infinity would break strict readers of the file
            except ValueError:
                o = None
            if valid(o):
                good.append(o)
            else:
                rejected += 1
        with self._lock:
            if good:
                self._append("telemetry", [json.dumps(o, separators=(",", ":")) for o in good], now)
            for o in good:
                g = self._games.setdefault(o["game"], {"players": {}, "measured": {}, "teams": {},
                                                      "ticks": collections.deque(maxlen=30)})
                g["seen"] = now
                if o.get("event") == "leave" and "slot" in o:
                    g["measured"].pop(o["slot"], None)  # a reused slot is a new player
                if o["kind"] == "player":
                    g["players"][o["slot"]] = (now, o)
                    if "rtt_ms" in o:
                        g["measured"][o["slot"]] = o
                elif o["kind"] == "ticks":
                    g["ticks"].append(o)
                elif "slot" in o and isinstance(o.get("detail"), dict) and o["detail"].get("team") in ("home", "away"):
                    # Slots carry no side; a Blaze event that names one maps the slot for the live view.
                    g["teams"][o["slot"]] = o["detail"]["team"]
            if good:
                self._games = dict(sorted(((k, v) for k, v in self._games.items() if now - v["seen"] <= GAME_TTL),
                                          key=lambda kv: kv[1]["seen"])[-MAX_GAMES:])
        return len(good), rejected

    def _players(self, g: dict, now: float, ttl: float) -> list[dict]:
        out = []
        for slot, (at, p) in sorted(g["players"].items()):
            # A line without rtt_ms (an interval with no RTT sample, such as the relay's short final
            # flush) keeps the last measured RTT and jitter rather than hiding the player.
            m = g["measured"].get(slot)
            if now - at > ttl or m is None:
                continue
            jitter, loss = m.get("jitter_ms", 0), loss_pct(p)
            out.append({"slot": slot, "team": g["teams"].get(slot), "grade": grade(m["rtt_ms"], jitter, loss),
                        "rtt_ms": round(m["rtt_ms"]), "jitter_ms": round(jitter), "loss_pct": round(loss, 1)})
        return out

    def quality(self, game: int, now: float | None = None) -> dict | None:
        """The live view's "quality" of a Blaze game: each player's latest relay report."""
        now = time.time() if now is None else now
        with self._lock:
            g = self._games.get(game)
            players = self._players(g, now, QUALITY_TTL) if g else []
            if not players:
                return None
            return {"updated_ms": int(max(at for at, _ in g["players"].values()) * 1000), "players": players}

    def recent_quality(self, ttl: float = 300, now: float | None = None) -> dict | None:
        """GET /api/status's latency: the average of every player's latest relay report from the
        last `ttl` seconds, or None when there is none. Counts and averages only."""
        now = time.time() if now is None else now
        with self._lock:
            players = [p for g in self._games.values() for p in self._players(g, now, ttl)]
        if not players:
            return None
        n = len(players)
        return {"players": n, "window_s": int(ttl), "rtt_ms": round(sum(p["rtt_ms"] for p in players) / n),
                "jitter_ms": round(sum(p["jitter_ms"] for p in players) / n),
                "loss_pct": round(sum(p["loss_pct"] for p in players) / n, 1),
                "poor": sum(1 for p in players if p["grade"] == "poor")}

    def board(self, username: str, board: dict, now: float | None = None) -> None:
        """A player's scoreboard push (POST /api/live): a goal when exactly one side's score
        rose since that player's previous push. A drop is a new game (or a reset): a new baseline."""
        now = time.time() if now is None else now
        score, teams = (board["home_score"], board["away_score"]), (board["home"], board["away"])
        with self._lock:
            self._streams = {k: s for k, s in self._streams.items() if now - s["seen"] <= STREAM_IDLE}
            s = self._streams.get(username.lower())
            if s is None or s["teams"] != teams or score[0] < s["score"][0] or score[1] < s["score"][1]:
                self._streams[username.lower()] = {"teams": teams, "score": score, "seen": now, "goals": []}
                return
            rise = (score[0] > s["score"][0], score[1] > s["score"][1])
            if rise in ((True, False), (False, True)):
                period = board["period"]
                s["goals"] = (s["goals"] + [{"t_ms": int(now * 1000), "type": "goal",
                                             "team": "home" if rise[0] else "away",
                                             "home_score": score[0], "away_score": score[1],
                                             "period": int(period) if period.isdigit() else period,
                                             "clock": board["clock"]}])[-MAX_EVENTS:]
            s["score"], s["seen"] = score, now

    def events(self, players, ttl: float, now: float | None = None) -> list[dict]:
        """The goals of the game these players are in, from any of their games' pushes in the
        last `ttl` seconds: each score reached once (the earliest report of it), oldest first."""
        now = time.time() if now is None else now
        seen: dict[tuple, dict] = {}
        with self._lock:
            for p in players:
                s = self._streams.get(p.lower())
                if s and now - s["seen"] <= ttl:
                    for e in s["goals"]:
                        key = (e["team"], e["home_score"], e["away_score"])
                        if key not in seen or e["t_ms"] < seen[key]["t_ms"]:
                            seen[key] = dict(e)
        return sorted(seen.values(), key=lambda e: e["t_ms"])[-MAX_EVENTS:]

    def netstats(self, account: int, body: dict, now: float | None = None) -> int:
        """A player's own connection stats (POST /api/netstats): the numbers kept, by account."""
        now = time.time() if now is None else now
        # Bounded: JSON allows 300-digit integers, which would make each kept line tens of KB. 2**53
        # leaves digest_chain48 (48 bits) whole.
        stats = {k: v for k, v in body.items() if k in NETSTAT_FIELDS and _number(v) and abs(v) <= 2**53}
        if not stats:
            return 0
        line = {"ts": int(now * 1000), "account": account, "stats": stats}
        if _int(body.get("game")) and 0 < body["game"] < 2**64:
            line["game"] = body["game"]
        with self._lock:
            self._append("netstats", [json.dumps(line, separators=(",", ":"))], now)
            self._netstats.append(line)
            while now * 1000 - self._netstats[0]["ts"] > NETSTATS_TTL * 1000:  # admin() reads the last day only
                self._netstats.popleft()
        return len(stats)

    def admin(self, now: float | None = None) -> dict:
        """GET /api/server/telemetry: tick stats and player quality of the recent games, and
        the last day's netstats with per-account outliers dropped."""
        now = time.time() if now is None else now
        games = []
        with self._lock:
            for game, g in sorted(self._games.items(), key=lambda kv: -kv[1]["seen"])[:50]:
                t = list(g["ticks"])
                ticks = {"intervals": len(t), "ticks": sum(x.get("ticks", 0) for x in t),
                         "interval_ms_p50": statistics.median([x["interval_ms_p50"] for x in t if "interval_ms_p50" in x] or [0]),
                         "interval_ms_p99": max([x["interval_ms_p99"] for x in t if "interval_ms_p99" in x] or [0]),
                         "interval_ms_max": max([x["interval_ms_max"] for x in t if "interval_ms_max" in x] or [0]),
                         "back_to_back": sum(x.get("back_to_back", 0) for x in t)}
                players = self._players(g, now, GAME_TTL)
                for p in players:
                    p["last"] = g["players"][p["slot"]][1]
                games.append({"game": game, "updated_ms": int(g["seen"] * 1000), "ticks": ticks, "players": players})
            by_field: dict[str, dict[int, list]] = {}
            digests = []
            for line in self._netstats:
                if now * 1000 - line["ts"] <= NETSTATS_TTL * 1000:
                    for k, v in line["stats"].items():
                        if k not in DIGEST_FIELDS:
                            by_field.setdefault(k, {}).setdefault(line["account"], []).append(v)
                    d = {k: v for k, v in line["stats"].items() if k in DIGEST_FIELDS}
                    if d:
                        digests.append({"ts": line["ts"], **({"game": line["game"]} if "game" in line else {}), **d})
        return {"games": games, "netstats": {k: robust_summary(v) for k, v in sorted(by_field.items())},
                "digests": digests[-MAX_DIGESTS:]}
