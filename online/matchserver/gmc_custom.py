"""Commissioners' own rosters for GM Connected (the launcher's Rosters card uploads a roster save).

A player's custom roster is kept as a league template of its own (gmc_roster.overlay of the official one) in the
league database. While he has one, the leagues he creates start from it, and his Team Select shows its teams;
everyone who joins such a league gets its players from the league, as with any league. One per player: a new
upload replaces it, and removing it gives his next leagues the official roster again. Leagues already made keep
their players either way.
"""
import gzip
import json
import threading
import time

# The parsed custom template of the player who last asked (Team Select asks for each team in turn). Tens of MB
# parsed, so one at a time, dropped when unused for this long.
IDLE_SECONDS = 600
MAX_NAME = 64


class CustomRosters:
    def __init__(self, store, official, prepare):
        """`official()`: the service's parsed template; `prepare(tpl)`: what it does to a template it loads."""
        self.store = store
        self.official = official
        self.prepare = prepare
        self._lock = threading.Lock()
        self._cached = None  # (persona, uploaded, template, last used)
        with store.tx() as db:
            db.execute("CREATE TABLE IF NOT EXISTS gmc_custom_rosters (persona INTEGER PRIMARY KEY, name TEXT NOT NULL, "
                       "uploaded REAL NOT NULL, summary TEXT NOT NULL, template BLOB NOT NULL)")

    def upload(self, persona, name, raw):
        """Makes `raw` (a roster save) the player's custom roster; returns its info. Raises
        gmc_roster.RosterError for a file that cannot make a league."""
        import gmc_roster  # the template tools (tools/gmc_template*.py) only matter for an upload
        tpl, summary = gmc_roster.overlay(self.official(), gmc_roster.read_roster(raw))
        blob = gzip.compress(json.dumps(tpl, ensure_ascii=False, separators=(",", ":")).encode("utf-8"), 6)
        del tpl
        name = (name or "").strip()[:MAX_NAME] or "Custom roster"
        with self.store.tx() as db:
            db.execute("INSERT OR REPLACE INTO gmc_custom_rosters VALUES (?, ?, ?, ?, ?)",
                       (persona, name, time.time(), json.dumps(summary), blob))
        with self._lock:
            self._cached = None
        return self.info(persona)

    def info(self, persona):
        """{"name", "uploaded", "players", "added", "released"} of the player's custom roster, or None."""
        row = self.store.reader.execute("SELECT name, uploaded, summary FROM gmc_custom_rosters WHERE persona = ?",
                                        (persona,)).fetchone()
        return dict(json.loads(row[2]), name=row[0], uploaded=row[1]) if row else None

    def remove(self, persona):
        with self.store.tx() as db:
            db.execute("DELETE FROM gmc_custom_rosters WHERE persona = ?", (persona,))
        with self._lock:
            self._cached = None

    def template(self, persona):
        """The player's custom template, parsed (None without one)."""
        row = self.store.reader.execute("SELECT uploaded FROM gmc_custom_rosters WHERE persona = ?",
                                        (persona,)).fetchone()
        if row is None:
            return None
        with self._lock:
            c = self._cached
            if c and c[0] == persona and c[1] == row[0]:
                self._cached = (*c[:3], time.monotonic())
                return c[2]
            blob = self.store.reader.execute("SELECT template FROM gmc_custom_rosters WHERE persona = ?",
                                             (persona,)).fetchone()
            if blob is None:
                return None
            tpl = self.prepare(json.loads(gzip.decompress(blob[0])))
            self._cached = (persona, row[0], tpl, time.monotonic())
            self._drop_later(IDLE_SECONDS)
            return tpl

    def _drop_later(self, delay):
        timer = threading.Timer(delay, self._drop_idle)
        timer.daemon = True
        timer.start()

    def _drop_idle(self):
        with self._lock:
            if self._cached is None:
                return
            idle = time.monotonic() - self._cached[3]
            if idle < IDLE_SECONDS:
                self._drop_later(IDLE_SECONDS - idle)
                return
            self._cached = None
