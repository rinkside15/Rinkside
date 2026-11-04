"""Relay tick logs shipped off the game hosts (plan 7.6, rule 2; docs/orchestrator-design.md M2).

rinkside-node tails each managed relay's tick log and POSTs it here as it is written:
POST /api/ticklog/<uuid>?offset=N, a body of whole JSON lines. They are appended to one file per
match, <dir>/<uuid>.jsonl, and files older than `days` days are deleted.

Each POST carries X-Node (its node id) and X-Node-Mac: hex HMAC-SHA256(node key,
"rinkside-ticklog-v1" | uuid | offset as 8 bytes big-endian | body), under the key Blaze's
NodeKeysFile holds for that node (the same file is read here). `offset` is where the body goes
in the match's file: bytes already there are acknowledged and not written again (a retry whose
answer was lost), and an offset past the end gets 409, so the node resends from the size given.
Answers {"size": bytes stored for the match}.
"""

from __future__ import annotations

import hashlib
import hmac
import pathlib
import re
import threading
import time

MAX_CHUNK = 64 * 1024
MAX_FILE = 64 * 1024 * 1024  # a match's log is 1.5-9 MB (plan 7.4); past this it is refused
UUID_RE = re.compile(r"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}")


def parse_keys(lines) -> dict[str, bytes]:
    """Blaze's NodeKeysFile: "<node id> <64 hex key>" per line; blank lines and # comments skipped."""
    keys = {}
    for n, raw in enumerate(lines, 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        try:
            if len(parts) != 2 or len(parts[1]) != 64:
                raise ValueError
            keys[parts[0]] = bytes.fromhex(parts[1])
        except ValueError:
            # The line itself is never echoed: it holds a key.
            raise ValueError(f"node keys line {n}: expected <node id> <64 hex characters>") from None
    return keys


def mac(key: bytes, uuid: str, offset: int, body: bytes) -> str:
    msg = b"rinkside-ticklog-v1" + uuid.encode() + offset.to_bytes(8, "big") + body
    return hmac.new(key, msg, hashlib.sha256).hexdigest()


class TickLogs:
    max_chunk = MAX_CHUNK

    def __init__(self, folder: pathlib.Path, keys: dict[str, bytes], days: int = 14):
        self.folder = folder
        self.keys = keys
        self.days = days
        self._lock = threading.Lock()
        self._pruned = 0.0

    def append(self, node: str, given_mac: str, uuid: str, offset: int, body: bytes,
               now: float | None = None) -> tuple[int, dict]:
        """(HTTP status, answer) for one POST."""
        now = time.time() if now is None else now
        key = self.keys.get(node)
        if not UUID_RE.fullmatch(uuid) or offset < 0:
            return 400, {"error": "bad uuid or offset"}
        if key is None or not hmac.compare_digest(given_mac.encode(), mac(key, uuid, offset, body).encode()):
            return 403, {"error": "bad node MAC"}
        if len(body) > MAX_CHUNK:
            return 413, {"error": "chunk too large"}
        path = self.folder / f"{uuid}.jsonl"
        # ponytail: one lock for every match; per-match locks if many hosts post at once.
        with self._lock:
            self._prune(now)
            size = path.stat().st_size if path.exists() else 0
            if offset > size:
                return 409, {"size": size}
            tail = body[size - offset:]
            if size + len(tail) > MAX_FILE:
                return 413, {"error": "match log too large", "size": size}
            if tail:
                self.folder.mkdir(parents=True, exist_ok=True)
                with open(path, "ab") as f:
                    f.write(tail)
                size += len(tail)
        return 200, {"size": size}

    def _prune(self, now: float) -> None:
        """Hourly: deletes the files of matches last written over `days` days ago."""
        if now - self._pruned < 3600:
            return
        self._pruned = now
        for f in self.folder.glob("*.jsonl"):
            try:
                if f.stat().st_mtime < now - self.days * 86400:
                    f.unlink()
            except OSError:
                pass
