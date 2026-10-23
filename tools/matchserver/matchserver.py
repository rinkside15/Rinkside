"""NHL Legacy Recomp match server: accounts, mode queues, and a UDP relay.

One process, Python standard library only, so it runs on any small VPS:

    python matchserver.py --db matchserver.db --http-port 8470 --relay-port 47800

Control plane (HTTP + JSON; put it behind a TLS reverse proxy such as Caddy in
production - passwords and tokens travel in request bodies/headers):

    POST   /api/register      {"username", "password"}  -> {"token", "username"}
    POST   /api/login         {"username", "password"}  -> {"token", "username"}
    GET    /api/me                                       -> {"username", "user_id"}
    GET    /api/modes                                    -> {"modes": [...]}
    POST   /api/queue         {"mode", "can_host"}       -> {"ticket"}
    GET    /api/queue/<ticket>                           -> {"status": "waiting"}
                                                          | {"status": "matched", "match": {...}}
    DELETE /api/queue/<ticket>                           -> {"status": "cancelled"}

    Authenticated calls send "Authorization: Bearer <token>".

Matches are played by host streaming: one player runs the game (slot 0, needs
it installed: "can_host": true), the other watches the stream and sends input
(slot 1). Two players are only paired if at least one of them can host; that
one hosts (the earlier-queued one if both can).

Data plane (UDP relay). Both players send to the relay; neither needs an open
port. Every datagram is

    b"NHLR" | match_id (8) | slot (1) | tag (8) | payload

where tag = HMAC-SHA256(match_key, match_id | slot | payload)[:8]. The relay
checks the tag (so only the two matched players can use a match), remembers the
sender's address for that slot, and forwards the datagram unchanged to the
other slot. The receiver checks the tag again with the same key, so the relay
cannot inject traffic. An empty payload is a keepalive / address registration.
"""

from __future__ import annotations

import argparse
import collections
import hashlib
import hmac
import json
import logging
import re
import secrets
import socket
import sqlite3
import threading
import time
from dataclasses import dataclass, field
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

log = logging.getLogger("matchserver")

MODES = ("versus", "ranked_versus")
USERNAME_RE = re.compile(r"^[A-Za-z0-9_]{3,15}$")  # 15 = Xbox gamertag limit
MIN_PASSWORD = 8
TOKEN_TTL = 30 * 24 * 3600
TICKET_TTL = 10 * 60        # a queued ticket expires if not polled for this long
MATCH_IDLE_TTL = 2 * 60     # a relay match is dropped after this long without traffic
MAX_DATAGRAM = 1200

RELAY_MAGIC = b"NHLR"
RELAY_HEADER = len(RELAY_MAGIC) + 8 + 1 + 8


def relay_tag(key: bytes, match_id: bytes, slot: int, payload: bytes) -> bytes:
    return hmac.new(key, match_id + bytes([slot]) + payload, hashlib.sha256).digest()[:8]


def relay_packet(key: bytes, match_id: bytes, slot: int, payload: bytes) -> bytes:
    return RELAY_MAGIC + match_id + bytes([slot]) + relay_tag(key, match_id, slot, payload) + payload


# --------------------------------------------------------------------------
# Accounts
# --------------------------------------------------------------------------

class Accounts:
    def __init__(self, path: str):
        self._db = sqlite3.connect(path, check_same_thread=False)
        self._lock = threading.Lock()
        with self._lock, self._db:
            self._db.executescript(
                """
                CREATE TABLE IF NOT EXISTS users (
                    id INTEGER PRIMARY KEY,
                    username TEXT NOT NULL UNIQUE COLLATE NOCASE,
                    pw_salt BLOB NOT NULL,
                    pw_hash BLOB NOT NULL,
                    created REAL NOT NULL
                );
                CREATE TABLE IF NOT EXISTS sessions (
                    token_hash BLOB PRIMARY KEY,
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    expires REAL NOT NULL
                );
                """
            )

    @staticmethod
    def _hash_password(password: str, salt: bytes) -> bytes:
        return hashlib.scrypt(password.encode(), salt=salt, n=2**14, r=8, p=1, dklen=32)

    @staticmethod
    def _hash_token(token: str) -> bytes:
        return hashlib.sha256(token.encode()).digest()

    def register(self, username: str, password: str) -> str:
        if not USERNAME_RE.match(username or ""):
            raise ApiError(400, "username must be 3-15 letters, digits or _")
        if len(password or "") < MIN_PASSWORD:
            raise ApiError(400, f"password must be at least {MIN_PASSWORD} characters")
        salt = secrets.token_bytes(16)
        pw_hash = self._hash_password(password, salt)
        try:
            with self._lock, self._db:
                cur = self._db.execute(
                    "INSERT INTO users (username, pw_salt, pw_hash, created) VALUES (?, ?, ?, ?)",
                    (username, salt, pw_hash, time.time()),
                )
                user_id = cur.lastrowid
        except sqlite3.IntegrityError:
            raise ApiError(409, "username is taken")
        return self._new_session(user_id)

    def login(self, username: str, password: str) -> tuple[str, str]:
        with self._lock:
            row = self._db.execute(
                "SELECT id, username, pw_salt, pw_hash FROM users WHERE username = ?",
                (username or "",),
            ).fetchone()
        # Hash even for unknown users so response time doesn't reveal which exist.
        salt = row[2] if row else b"\0" * 16
        candidate = self._hash_password(password or "", salt)
        if not row or not hmac.compare_digest(candidate, row[3]):
            raise ApiError(401, "wrong username or password")
        return self._new_session(row[0]), row[1]

    def _new_session(self, user_id: int) -> str:
        token = secrets.token_urlsafe(32)
        with self._lock, self._db:
            self._db.execute(
                "INSERT INTO sessions (token_hash, user_id, expires) VALUES (?, ?, ?)",
                (self._hash_token(token), user_id, time.time() + TOKEN_TTL),
            )
        return token

    def authenticate(self, token: str) -> tuple[int, str]:
        with self._lock:
            row = self._db.execute(
                "SELECT u.id, u.username, s.expires FROM sessions s JOIN users u ON u.id = s.user_id "
                "WHERE s.token_hash = ?",
                (self._hash_token(token),),
            ).fetchone()
        if not row or row[2] < time.time():
            raise ApiError(401, "not logged in")
        return row[0], row[1]


# --------------------------------------------------------------------------
# Matchmaking
# --------------------------------------------------------------------------

@dataclass
class Ticket:
    id: str
    user_id: int
    username: str
    mode: str
    last_poll: float
    can_host: bool = True
    match: dict | None = None


@dataclass
class Match:
    id: bytes
    key: bytes
    mode: str
    usernames: tuple[str, str]
    addrs: list = field(default_factory=lambda: [None, None])
    last_seen: float = field(default_factory=time.time)


class Matchmaker:
    def __init__(self, relay_port: int):
        self._relay_port = relay_port
        self._lock = threading.Lock()
        self._tickets: dict[str, Ticket] = {}
        self._queues: dict[str, collections.deque[str]] = {m: collections.deque() for m in MODES}
        self.matches: dict[bytes, Match] = {}

    def enqueue(self, user_id: int, username: str, mode: str, can_host: bool = True) -> str:
        if mode not in MODES:
            raise ApiError(400, f"unknown mode; one of {', '.join(MODES)}")
        with self._lock:
            self._expire_locked()
            # One live ticket per user: re-queueing replaces the old one.
            for t in list(self._tickets.values()):
                if t.user_id == user_id and t.match is None:
                    self._remove_locked(t.id)
            ticket = Ticket(secrets.token_urlsafe(16), user_id, username, mode, time.time(),
                            bool(can_host))
            self._tickets[ticket.id] = ticket
            queue = self._queues[mode]
            opponent = next((tid for tid in queue
                             if self._tickets[tid].user_id != user_id
                             and (can_host or self._tickets[tid].can_host)), None)
            if opponent is None:
                queue.append(ticket.id)
            else:
                queue.remove(opponent)
                other = self._tickets[opponent]
                # The earlier-queued player hosts if they can; otherwise we do.
                if other.can_host:
                    self._pair_locked(other, ticket)
                else:
                    self._pair_locked(ticket, other)
            return ticket.id

    def _pair_locked(self, host: Ticket, guest: Ticket) -> None:
        match = Match(secrets.token_bytes(8), secrets.token_bytes(16), host.mode,
                      (host.username, guest.username))
        self.matches[match.id] = match
        for slot, (me, them) in enumerate(((host, guest), (guest, host))):
            me.match = {
                "match_id": match.id.hex(),
                "key": match.key.hex(),
                "mode": match.mode,
                "slot": slot,
                "role": "host" if slot == 0 else "guest",
                "opponent": them.username,
                "relay_port": self._relay_port,
            }
        log.info("matched %s vs %s in %s (match %s)", host.username, guest.username,
                 match.mode, match.id.hex())

    def poll(self, ticket_id: str, user_id: int) -> dict:
        with self._lock:
            self._expire_locked()
            t = self._tickets.get(ticket_id)
            if not t or t.user_id != user_id:
                raise ApiError(404, "no such ticket")
            t.last_poll = time.time()
            if t.match is None:
                position = list(self._queues[t.mode]).index(t.id) + 1
                return {"status": "waiting", "mode": t.mode, "position": position}
            # Hand the match over once; the ticket is done.
            del self._tickets[t.id]
            return {"status": "matched", "match": t.match}

    def cancel(self, ticket_id: str, user_id: int) -> None:
        with self._lock:
            t = self._tickets.get(ticket_id)
            if not t or t.user_id != user_id:
                raise ApiError(404, "no such ticket")
            self._remove_locked(ticket_id)

    def _remove_locked(self, ticket_id: str) -> None:
        t = self._tickets.pop(ticket_id, None)
        if t and ticket_id in self._queues[t.mode]:
            self._queues[t.mode].remove(ticket_id)

    def _expire_locked(self) -> None:
        now = time.time()
        for t in [t for t in self._tickets.values() if now - t.last_poll > TICKET_TTL]:
            self._remove_locked(t.id)
        for mid in [m.id for m in self.matches.values() if now - m.last_seen > MATCH_IDLE_TTL]:
            del self.matches[mid]

    def queue_sizes(self) -> dict:
        with self._lock:
            return {m: len(q) for m, q in self._queues.items()}


# --------------------------------------------------------------------------
# UDP relay
# --------------------------------------------------------------------------

class Relay(threading.Thread):
    def __init__(self, matchmaker: Matchmaker, host: str, port: int):
        super().__init__(daemon=True, name="relay")
        self._mm = matchmaker
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((host, port))
        self.port = self.sock.getsockname()[1]

    def run(self) -> None:
        while True:
            try:
                data, addr = self.sock.recvfrom(MAX_DATAGRAM + RELAY_HEADER)
            except OSError:
                continue  # e.g. WSAECONNRESET from an ICMP unreachable
            self.handle(data, addr)

    def handle(self, data: bytes, addr) -> None:
        if len(data) < RELAY_HEADER or not data.startswith(RELAY_MAGIC):
            return
        match_id = data[4:12]
        slot = data[12]
        tag = data[13:21]
        payload = data[21:]
        match = self._mm.matches.get(match_id)
        if match is None or slot > 1:
            return
        if not hmac.compare_digest(tag, relay_tag(match.key, match_id, slot, payload)):
            return
        match.addrs[slot] = addr
        match.last_seen = time.time()
        peer = match.addrs[1 - slot]
        if payload and peer is not None:
            self.sock.sendto(data, peer)


# --------------------------------------------------------------------------
# HTTP API
# --------------------------------------------------------------------------

class ApiError(Exception):
    def __init__(self, status: int, message: str):
        super().__init__(message)
        self.status = status
        self.message = message


def make_handler(accounts: Accounts, mm: Matchmaker):
    class Handler(BaseHTTPRequestHandler):
        server_version = "nhl-matchserver/1"

        def log_message(self, fmt, *args):  # route through logging
            log.debug("%s %s", self.address_string(), fmt % args)

        def _send(self, status: int, body: dict) -> None:
            raw = json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def _body(self) -> dict:
            n = int(self.headers.get("Content-Length") or 0)
            if n > 4096:
                raise ApiError(413, "request too large")
            try:
                body = json.loads(self.rfile.read(n) or b"{}")
            except json.JSONDecodeError:
                raise ApiError(400, "invalid JSON")
            if not isinstance(body, dict):
                raise ApiError(400, "expected a JSON object")
            return body

        def _user(self) -> tuple[int, str]:
            auth = self.headers.get("Authorization", "")
            if not auth.startswith("Bearer "):
                raise ApiError(401, "not logged in")
            return accounts.authenticate(auth[len("Bearer "):])

        def _dispatch(self, method: str) -> None:
            try:
                path = self.path.split("?", 1)[0].rstrip("/")
                if method == "POST" and path == "/api/register":
                    b = self._body()
                    token = accounts.register(b.get("username"), b.get("password"))
                    self._send(200, {"token": token, "username": b.get("username")})
                elif method == "POST" and path == "/api/login":
                    b = self._body()
                    token, name = accounts.login(b.get("username"), b.get("password"))
                    self._send(200, {"token": token, "username": name})
                elif method == "GET" and path == "/api/me":
                    uid, name = self._user()
                    self._send(200, {"user_id": uid, "username": name})
                elif method == "GET" and path == "/api/modes":
                    self._send(200, {"modes": list(MODES), "queued": mm.queue_sizes()})
                elif method == "POST" and path == "/api/queue":
                    uid, name = self._user()
                    b = self._body()
                    self._send(200, {"ticket": mm.enqueue(uid, name, b.get("mode"),
                                                          b.get("can_host", True))})
                elif path.startswith("/api/queue/") and method in ("GET", "DELETE"):
                    uid, _ = self._user()
                    ticket = path[len("/api/queue/"):]
                    if method == "GET":
                        self._send(200, mm.poll(ticket, uid))
                    else:
                        mm.cancel(ticket, uid)
                        self._send(200, {"status": "cancelled"})
                else:
                    raise ApiError(404, "not found")
            except ApiError as e:
                self._send(e.status, {"error": e.message})
            except Exception:
                log.exception("unhandled error")
                self._send(500, {"error": "internal error"})

        def do_GET(self):
            self._dispatch("GET")

        def do_POST(self):
            self._dispatch("POST")

        def do_DELETE(self):
            self._dispatch("DELETE")

    return Handler


class MatchServer:
    """Accounts + matchmaker + relay; start() runs the HTTP server on a thread."""

    def __init__(self, db: str, host: str = "0.0.0.0", http_port: int = 8470,
                 relay_port: int = 47800):
        self.accounts = Accounts(db)
        self.matchmaker = Matchmaker(relay_port)
        self.relay = Relay(self.matchmaker, host, relay_port)
        self.matchmaker._relay_port = self.relay.port  # resolved if 0 was asked for
        self.http = ThreadingHTTPServer((host, http_port), make_handler(self.accounts, self.matchmaker))
        self.http_port = self.http.server_address[1]

    def start(self) -> None:
        self.relay.start()
        threading.Thread(target=self.http.serve_forever, daemon=True, name="http").start()

    def stop(self) -> None:
        self.http.shutdown()
        self.http.server_close()
        self.relay.sock.close()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--db", default="matchserver.db")
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--http-port", type=int, default=8470)
    ap.add_argument("--relay-port", type=int, default=47800)
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(message)s")
    server = MatchServer(args.db, args.host, args.http_port, args.relay_port)
    server.start()
    log.info("http on :%d, relay on udp :%d, modes %s", server.http_port, server.relay.port,
             ", ".join(MODES))
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        server.stop()


if __name__ == "__main__":
    main()
