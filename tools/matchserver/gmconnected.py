"""GM Connected's league service (EA's was a web service the game reaches over plain HTTP).

The game asks <server>:80/nhl16_hm/2016/... with zlib-deflated JSON (Content-Encoding: deflate)
and reads JSON back. The field names are the game's own (its serializers, read from the code);
the league's logic (simulating, AI GMs, the calendar) runs in the commissioner's game, which
writes its results here; this keeps the leagues and answers what is asked.

Who is asking: our game build adds X-RinkSide-Ticket (the launcher's game ticket, checked like
the tunnel's) and X-RinkSide-Xuid to each request (src/online/online.cpp, LeagueHeaders).

A new league is a copy of the template (tools/gmc_template.py: the 2026-27 roster pack).
"""
import datetime
import gzip
import json
import logging
import re
import sqlite3
import threading
import time
import urllib.parse
import zlib

log = logging.getLogger("gmconnected")

PREFIX = re.compile(r"^/nhl16_hm/+\d+/+")


# A new league's states (type, tier) -> value: what the game's own league creation (offline Be a GM,
# the same code) sets for the NHL (tier 1 = its AHL side). EA's template carried them; a GM Connected
# game only sends the ones its creation screen changes, and without the others the league is broken
# (state 79 = 1 makes the salary logic that every advance uses: a crash without it). Read with
# NHL_GMC_TRACE=1 (src/online/gmc_trace.cpp, "state set") on 2026-11-02.
DEFAULT_STATES = {
    (0, 0): 42256, (0, 1): 42256, (1, 0): 6, (1, 1): 0,  # today (2015-09-11, a day number), the phase
    (2, 0): 1, (2, 1): 2, (3, 0): 1, (3, 1): 2097152, (4, 0): 0, (4, 1): 51, (5, 0): 50462976,
    (5, 1): 50462976, (6, 0): 117835012, (6, 1): 117835012, (7, 0): 185207048, (7, 1): 185207048,
    (8, 0): 252579084, (8, 1): 252579084, (9, 0): 84148480, (9, 1): 84148480, (10, 0): 218892552,
    (10, 1): 218892552, (11, 0): 201851904, (11, 1): 201851904, (12, 0): 2048, (12, 1): 2048, (13, 0): 2015,
    (14, 0): 0, (14, 1): 0, (15, 0): 575000, (15, 1): 575000, (16, 0): 14280000, (16, 1): 14280000,
    (17, 0): 925000, (17, 1): 925000, (18, 0): 52800000, (18, 1): 52800000, (19, 0): 71400000,
    (19, 1): 71400000, (20, 0): 30, (20, 1): 30, (21, 0): 0, (21, 1): 30, (23, 0): 78, (23, 1): 72,
    (24, 0): 78, (24, 1): 72, (25, 0): 0, (25, 1): 0, (26, 0): 3, (26, 1): 3, (27, 0): 8, (27, 1): 9,
    (28, 0): 0, (28, 1): 0, (29, 0): 0, (29, 1): 0, (30, 0): 0, (30, 1): 0, (31, 0): 3, (31, 1): 3, (32, 0): 3,
    (32, 1): 3, (33, 0): 3, (33, 1): 3, (34, 0): 3, (34, 1): 3, (35, 0): 3, (35, 1): 3, (36, 0): 3, (36, 1): 3,
    (37, 0): 16, (37, 1): 16, (38, 0): 0, (38, 1): 1, (39, 0): 998, (39, 1): 998, (40, 0): 0, (40, 1): 0,
    (41, 0): 1, (41, 1): 0, (42, 0): 0, (42, 1): 0, (43, 0): 1, (43, 1): 1, (44, 0): 1, (44, 1): 0, (45, 0): 1,
    (45, 1): 1, (48, 0): 2, (48, 1): 2, (49, 0): 2, (49, 1): 2, (50, 0): 0, (50, 1): 0, (51, 0): 1, (51, 1): 1,
    (53, 0): 630751232, (54, 0): 2, (54, 1): 0, (55, 0): 60, (56, 0): 61, (57, 0): 62, (58, 0): 63, (64, 0): 0,
    (64, 1): 0, (67, 0): 0, (67, 1): 0, (68, 0): 1, (68, 1): 1, (69, 0): 1, (69, 1): 1, (70, 0): 1, (70, 1): 1,
    (71, 0): 0, (71, 1): 0, (72, 0): 0, (72, 1): 0, (73, 0): 0, (73, 1): 0, (74, 0): 0, (74, 1): 0, (75, 0): 1,
    (75, 1): 1, (76, 0): 1, (76, 1): 1, (77, 0): 1, (77, 1): 1, (78, 0): 1, (78, 1): 1, (79, 0): 1, (79, 1): 1,
    (80, 0): 1, (80, 1): 1, (81, 0): 4, (81, 1): 4, (82, 0): 0, (82, 1): 0, (83, 0): 0, (83, 1): 1, (84, 0): 0,
    (84, 1): 0, (85, 0): 2, (85, 1): 2, (86, 0): 1, (86, 1): 1, (87, 0): 1, (87, 1): 1, (88, 0): 0, (88, 1): 0,
    (90, 0): 0, (90, 1): 0, (91, 0): 1, (91, 1): 1, (92, 0): 0, (92, 1): 0, (93, 0): 1, (93, 1): 1, (94, 0): 1,
    (94, 1): 1, (95, 0): 1, (95, 1): 1, (96, 0): 1, (96, 1): 1, (97, 0): 1, (97, 1): 1, (98, 0): 1, (98, 1): 1,
    (99, 0): 1000000, (99, 1): 1000000, (100, 0): 0, (100, 1): 0, (101, 0): 2147483647, (101, 1): 2147483647,
    (102, 0): 0, (102, 1): 0, (103, 0): 1055424512, (103, 1): 1055424512, (104, 0): 0, (104, 1): 0,
    (105, 0): 0, (105, 1): 0,
}


class Store:
    """The leagues, in SQLite: leagues (info, settings), members, states, and every other record
    as a JSON document in a collection (players by playerId, teams by teamId, ...)."""

    def __init__(self, path):
        self.db = sqlite3.connect(path, check_same_thread=False, isolation_level=None)
        self.lock = threading.RLock()
        self.cache = {}  # (league, collection) -> its records, parsed (dropped on every write)
        self.db.executescript("""
            PRAGMA journal_mode=WAL;
            CREATE TABLE IF NOT EXISTS gmc_leagues (id INTEGER PRIMARY KEY AUTOINCREMENT, info TEXT NOT NULL,
                settings TEXT NOT NULL, created REAL NOT NULL);
            CREATE TABLE IF NOT EXISTS gmc_members (league INTEGER NOT NULL, persona INTEGER NOT NULL,
                doc TEXT NOT NULL, PRIMARY KEY (league, persona));
            CREATE TABLE IF NOT EXISTS gmc_states (league INTEGER NOT NULL, type INTEGER NOT NULL,
                tier INTEGER NOT NULL, value INTEGER NOT NULL, PRIMARY KEY (league, type, tier));
            CREATE TABLE IF NOT EXISTS gmc_docs (league INTEGER NOT NULL, coll TEXT NOT NULL, key TEXT NOT NULL,
                doc TEXT NOT NULL, PRIMARY KEY (league, coll, key));
            -- A league as it was when its advance started (tickprocessing/restore puts it back).
            CREATE TABLE IF NOT EXISTS gmc_tick_docs (league INTEGER NOT NULL, coll TEXT NOT NULL, key TEXT NOT NULL,
                doc TEXT NOT NULL, PRIMARY KEY (league, coll, key));
            CREATE TABLE IF NOT EXISTS gmc_tick_states (league INTEGER NOT NULL, type INTEGER NOT NULL,
                tier INTEGER NOT NULL, value INTEGER NOT NULL, PRIMARY KEY (league, type, tier));
            CREATE TABLE IF NOT EXISTS gmc_tick_info (league INTEGER PRIMARY KEY, info TEXT NOT NULL);
            -- Leagues whose records have had a one-time fix (name: e.g. 'years').
            CREATE TABLE IF NOT EXISTS gmc_fixes (league INTEGER NOT NULL, name TEXT NOT NULL,
                PRIMARY KEY (league, name));
        """)

    def tx(self):
        return _Tx(self)


class _Tx:
    def __init__(self, store):
        self.store = store

    def __enter__(self):
        self.store.lock.acquire()
        self.store.db.execute("BEGIN")
        return self.store.db

    def __exit__(self, kind, *_):
        if kind:
            self.store.cache.clear()
        self.store.db.execute("ROLLBACK" if kind else "COMMIT")
        self.store.lock.release()


# The league's record collections: the endpoint name -> the records' root key (the game's descriptor;
# the collection is stored under it), and the fields that make a record's identity.
COLLECTIONS = {
    "gmdata": ("gmdata", ("teamId",)),
    "scoutstaff": ("staff", ("teamId",)),
    "scoutmisc": ("scoutmisc", ("leagueScoutMiscDataId",)),
    "rookies": ("rookies", ("playerId",)),
    "leaguetasks": ("tasks", ("id",)),
    "scoutvisit": ("scoutvisit", ("consolekey",)),
    "draftpick": ("draftPick", ("consoleKey",)),
    "freeagent": ("freeagent", ("playerId",)),
    "freeagentmisc": ("freeagentmisc", ("index",)),
    "cbainfo": ("cbainfo", ("leaguePlayerBuyoutId",)),
    "cbainfos": ("cbainfo", ("leaguePlayerBuyoutId",)),
    "contractoffers": ("contractoffers", ("playerId", "teamId")),
    "leaguetransaction": ("leaguetransaction", None),
    "playerstreak": ("playerstreak", ("consoleKey",)),
    "retirement": ("retirement", ("playerArtId", "firstName", "lastName")),
    "retirements": ("retirement", ("playerArtId", "firstName", "lastName")),
    "rfa": ("rfa", ("playerId",)),
    "rfas": ("rfa", ("playerId",)),
    "tradeblock": ("tradeblock", ("consoleKey",)),
    "draftlist": ("draftList", ("consoleKey",)),
    "newsitem": ("newsItems", None),
    "leaguetweet": ("tweets", None),
    "mailboxitem": ("mailBoxItem", None),
}
ROOT_IDS = {root: ids for root, ids in COLLECTIONS.values()}
# Lists that would not fit the game's 200 KB reply buffer with every field written out.
COMPACT = {"rookies", "scoutvisit", "draftPick"}
# The template's collection names that differ from their root key.
TEMPLATE_COLLECTIONS = {"draftpicks": "draftPick"}


def doc_key(coll, doc, fallback):
    """A record's identity in its collection (an update replaces it)."""
    if coll == "arenas":
        return str(doc["arenaid"])
    if coll == "teamstats":
        return f"{doc.get('team_id')}|{doc.get('year')}|{doc.get('league')}|{doc.get('periodType')}"
    if coll == "playerstats":
        return (f"{doc.get('playerId')}|{doc.get('team')}|{doc.get('year')}|{doc.get('league')}|"
                f"{doc.get('type')}|{doc.get('periodType')}")
    if coll in ("gamestats", "boxscores"):
        return str(doc.get("gameId"))
    if coll == "players":
        return str(doc.get("bio", {}).get("playerId", fallback))
    if coll in ("teams", "strategies"):
        return str(doc["teamId"])
    ids = ROOT_IDS.get(coll)
    if ids and all(k in doc for k in ids):
        return "|".join(str(doc[k]) for k in ids)
    if ids is None and coll in ROOT_IDS:  # a log: every record is new
        return f"#{fallback}"
    for k in ("teamId", "playerId", "playerID", "id", "gameId", "consoleKey", "key", "index"):
        if k in doc:
            return f"{k}={doc[k]}"
    return str(fallback)


ROSTER_FIELDS = ("numPlayers", "teamId")
DRESSED = 20  # 18 skaters and 2 goalies
REGULAR_SLOTS = {"D": [f"l{n}{s}" for n in (1, 2, 3) for s in ("ld", "rd")],
                 "F": [f"l{n}{s}" for n in (1, 2, 3, 4) for s in ("c", "lw", "rw")],
                 "G": ["g1", "g2"]}


def slot_position(slot):
    if slot in ("g1", "g2"):
        return "G"
    if slot.endswith(("ld", "rd")):
        return "D"
    return "F"


def slot_unit(slot):
    for suffix in ("ld", "rd", "lw", "rw", "c"):
        if slot.endswith(suffix) and slot != suffix:
            return slot[: -len(suffix)]
    return slot[:1]  # g1/g2, s1..s5 (the shootout), x1/x2 (the extra attackers)


POSITION_GROUP = {0: "F", 1: "F", 2: "F", 3: "D", 4: "G"}  # bio position -> line slot group


def served_roster(roster, injured=frozenset(), positions=None):
    """A roster as the game reads it. Every line slot must hold one of the team's dressed players:
    one it is not given is player 0 (to the game an empty slot, even on the team player 0 plays for:
    Anaheim's lines were refused), and so is an empty slot in the
    roster the game itself uploads after a tick (the second four-man penalty kill's defence pair
    when a defenceman is scratched). A GM's game then never starts ("Your team has problems with
    its roster", sub_831A3360 -> sub_82B7CE50). Such a slot gets a dressed player of its position
    from the regular lines who is not already in that unit.
    The game also only puts dressed players (rosterStatus 1) on its lines, and a team without
    exactly 18 dressed skaters and 2 dressed goalies fails the same check (sub_82B7D9E8; a league
    made before rosterStatus was right has teams with 3): the players of the regular lines and
    the two goalies are then the dressed ones."""
    if not roster or "playerID" not in roster:
        return roster
    roster = dict(roster)
    ids = [p for p in roster["playerID"] if p >= 0]
    # A slot holding 0 is an empty one to the game, even on player 0's team; an injured player
    # cannot be dressed (sub_82B7D790 -> sub_82B54290: lines state 3, the same refusal).
    usable = set(ids) - {0} - set(injured)
    status = list(roster.get("rosterStatus") or [])
    status += [1] * (len(ids) - len(status))
    # The regular lines first: a slot that is empty (or holds someone off the team, or a player
    # twice) gets a player of the team not on them, a dressed one if there is one.
    regular_slots = [s for slots in REGULAR_SLOTS.values() for s in slots]
    seen = set()
    for slot in regular_slots:
        p = roster.get(slot)
        if p in usable and p not in seen:
            seen.add(p)
            continue
        goalie_slot = slot_position(slot) == "G"
        goalies = {roster.get(s) for s in REGULAR_SLOTS["G"]} - {roster.get(slot)}
        free = [q for q in ids if q in usable and q not in seen and q not in
                {roster.get(s) for s in regular_slots if s != slot} and (goalie_slot or q not in goalies)]
        want = slot_position(slot)
        free.sort(key=lambda q: (POSITION_GROUP.get((positions or {}).get(q), want) != want,
                                 status[ids.index(q)] != 1))
        if free:
            roster[slot] = free[0]
            seen.add(free[0])
    regular = {roster.get(s) for s in regular_slots} & usable
    count = sum(1 for s in status[: len(ids)] if s == 1)
    unfit_dressed = any(status[i] == 1 and p not in usable for i, p in enumerate(ids))
    if len(regular) == DRESSED and (count != DRESSED or unfit_dressed):
        status[: len(ids)] = [1 if p in regular else 0 for p in ids]
    dressed = {p for i, p in enumerate(ids) if status[i] == 1} & usable
    slots = [k for k, v in roster.items() if isinstance(v, int) and k not in ROSTER_FIELDS]
    slots += [s for s in ("x1", "x2") if s not in roster]
    for slot in [s for s in slots if roster.get(s, -1) not in dressed]:
        unit = slot_unit(slot)
        used = {roster.get(s) for s in slots if s != slot and slot_unit(s) == unit}
        position = slot_position(slot)
        goalies = {roster.get(s) for s in REGULAR_SLOTS["G"]}
        others = [p for p in sorted(dressed) if (p in goalies) == (position == "G")]
        order = [roster.get(s) for s in REGULAR_SLOTS[position]]
        if position != "G":
            order += [roster.get(s) for s in REGULAR_SLOTS["D" if position == "F" else "F"]]
        pick = next((p for p in order + others if p in dressed and p not in used), None)
        if pick is not None:
            roster[slot] = pick
    roster["rosterStatus"] = status
    return roster


def game_slot(g):
    """A scheduled game's identity apart from its id."""
    return (g.get("year"), g.get("month"), g.get("day"), g.get("homeTeamId"), g.get("awayTeamId"),
            g.get("league"), g.get("round"))


def own(doc, league):
    """A record as this league's (the template's records say competition 0)."""
    for k in ("competitionId", "competitionid"):
        if k in doc and doc[k] != league:
            return dict(doc, **{k: league})
    return doc


def matches(doc, q):
    """A list's query filters (owner=, team=, player=, year=, ...) against a record (any key case)."""
    low = {k.lower(): v for k, v in doc.items()}
    names = {"owner": ("owner",), "origteam": ("origteamid",), "year": ("year",), "round": ("round",),
             "player": ("playerindex", "playerid"), "team": ("teamid", "team"), "teamid": ("teamid",),
             "playerid": ("playerid",), "status": ("status",), "league": ("league",),
             "mailboxitemtype": ("mailboxitemtype",)}
    for k, v in q.items():
        keys = names.get(k.lower())
        if not keys or k in ("firstResult", "maxResults", "firstresult", "numrecords", "maxRecords", "count"):
            continue
        have = [low[x] for x in keys if x in low]
        if have and str(have[0]) != str(v):
            return False
    return True


class GmConnected:
    def __init__(self, store_path, template_path, identify):
        """identify(headers, ip) -> persona id (XUID) or None (not signed in)."""
        self.store = Store(store_path)
        self.template_path = template_path
        self._template = None
        self.identify = identify
        self._by_ip = {}  # address -> (persona, when): the last player a ticket named there (identify_request)

    def template(self):
        if self._template is None:
            opener = gzip.open if str(self.template_path).endswith(".gz") else open
            with opener(self.template_path, "rt", encoding="utf-8") as f:
                tpl = json.load(f)
            for p in tpl.get("players", []):
                player_years(p)
            for d in tpl.get("draftpicks", []):
                pick_years(d)
            self._template = tpl
        return self._template

    def league_mates(self, a, b):
        """Whether two players (XUIDs) are members of one league: a GM's head-to-head game
        invites the other team's GM (XInviteSend), friends or not (matchserver.Tunnel)."""
        with self.store.lock:
            return self.store.db.execute(
                "SELECT 1 FROM gmc_members x JOIN gmc_members y ON x.league = y.league "
                "WHERE x.persona = ? AND y.persona = ? LIMIT 1", (a, b)).fetchone() is not None

    # --- HTTP ------------------------------------------------------------------------------------
    def handle(self, method, path, headers, raw, ip):
        """(status, JSON-able or str) for one request."""
        body = raw or b""
        if body and (headers.get("Content-Encoding") or "").lower() == "deflate":
            try:
                body = zlib.decompress(body)
            except zlib.error:
                body = zlib.decompress(body, -15)
        try:
            b = json.loads(body) if body else {}
        except ValueError:
            b = {}
        me = self.identify_request(headers, ip)
        if me is None:
            log.info("gmc: %s %s from %s refused: no ticket", method, path.split("?", 1)[0], ip)
            return 401, {"error": "not signed in"}
        url = urllib.parse.urlsplit(path)
        q = dict(urllib.parse.parse_qsl(url.query))
        p = PREFIX.sub("", re.sub(r"/{2,}", "/", url.path))
        try:
            return self.route(method, p, q, b, me)
        except Exception:  # noqa: BLE001 - one bad request must not stop the service
            log.exception("gmc %s %s", method, path)
            return 500, {"error": "server"}

    def identify_request(self, headers, ip):
        """The request's player. The game sends its ticket on the first request of each connection only
        (src/online/online.cpp adds it as it goes out), and the proxy in front keeps a connection open, so
        a later request on it carries none: that is the player whose ticket last came from that address.
        Answering it "not signed in" made the game say the RinkSide server is not available, until a
        restart gave it new connections."""
        me = self.identify(headers, ip)
        now = time.time()
        if me is not None:
            self._by_ip[ip] = (me, now)
            return me
        seen = self._by_ip.get(ip)
        if seen and now - seen[1] < IP_IDENTITY_SECONDS:
            return seen[0]
        return None

    # --- the endpoints ---------------------------------------------------------------------------
    def route(self, method, p, q, b, me):
        if p == "protected/global/yeartunable":
            return 200, {"values": LEAGUE_LENGTHS, "defaultvalue": DEFAULT_LEAGUE_LENGTH}
        if p == "protected/global/TemplateTeamMetaInfo":
            # Every reply's records sit under the descriptor's root container (here an array).
            return 200, {"templateteammetadata": self.team_meta(b)}
        if p == "global/competition/list":
            return 200, {"competition": self.leagues(me, q.get("memberOnly") == "true")}
        if p == "protected/global/competition/add":
            return 200, {"competitionId": self.create(b, me)}
        m = re.match(r"protected/competition/(\d+)/(.*)$", p)
        if not m:
            return 200, {}
        league, rest = int(m.group(1)), m.group(2)
        if league == 0:  # no league yet: Team Select shows the template's teams
            return self.template_route(rest, q, b)
        with self.store.tx() as db:
            return self.league_route(db, league, rest, q, b, me)

    def template_route(self, rest, q, b):
        tpl = self.template()
        if rest == "team/info":
            ids = set(b.get("listTeamId") or [])
            return 200, {"teams": [{k: v for k, v in t.items() if k != "roster"} for t in tpl["teams"] if not ids or t["teamId"] in ids]}
        m = re.match(r"team/(-?\d+)/players$", rest)
        if m:
            return 200, {"players": org_page(tpl["players"], int(m.group(1)), q)}
        return 200, {}

    def leagues(self, me, member_only):
        with self.store.tx() as db:
            if member_only:
                rows = db.execute("SELECT l.info FROM gmc_leagues l JOIN gmc_members m ON m.league = l.id "
                                  "WHERE m.persona = ?", (me,)).fetchall()
            else:
                rows = db.execute("SELECT info FROM gmc_leagues").fetchall()
        return [json.loads(r[0]) for r in rows]

    def create(self, b, me):
        tpl = self.template()
        with self.store.tx() as db:
            cur = db.execute("INSERT INTO gmc_leagues (info, settings, created) VALUES ('{}', '{}', ?)", (time.time(),))
            league = cur.lastrowid
            settings = dict(b.get("settings") or {}, competitionId=league)
            info = {"name": b.get("name", ""), "creationDate": time.strftime("%Y-%m-%d"), "competitionId": league,
                    "mbrs": 1, "teams": tpl.get("nhlTeams", 30), "season": 0}
            db.execute("UPDATE gmc_leagues SET info = ?, settings = ? WHERE id = ?",
                       (json.dumps(info), json.dumps(settings), league))
            db.executemany("INSERT OR REPLACE INTO gmc_states VALUES (?, ?, ?, ?)",
                           [(league, t, tier, v) for (t, tier), v in DEFAULT_STATES.items()])
            # Its first schedule period, as an advance makes the next ones: the hub shows its dates
            # and the team's games in it. Without one the hub showed two empty days (26-27 Sep, the
            # games begin on the 29th) until the first advance.
            self.set_period(db, league, info, settings, LEAGUE_START_DAY)
            member = {"competitionid": league, "id": 1, "teamid": b.get("teamid", 0), "personaid": me,
                      "countcpugamestarted": 0, "countcpugameended": 0, "counthumangamestarted": 0,
                      "counthumangameended": 0, "role": "commish"}
            db.execute("INSERT INTO gmc_members VALUES (?, ?, ?)", (league, me, json.dumps(member)))
            for name, records in tpl.items():  # the schedule: made on the first schedule/list
                if name == "schedule" or not isinstance(records, list):
                    continue
                coll = TEMPLATE_COLLECTIONS.get(name, name)
                rows = [(league, coll, doc_key(coll, d, i), json.dumps(d, ensure_ascii=False))
                        for i, d in enumerate(records)]
                db.executemany("INSERT OR REPLACE INTO gmc_docs VALUES (?, ?, ?, ?)", rows)
                self.store.cache.pop((league, coll), None)
            db.execute("INSERT OR IGNORE INTO gmc_fixes VALUES (?, 'years')", (league,))
        log.info("gmc: league %d %r created by %d", league, b.get("name"), me)
        return league

    def team_meta(self, b):
        """Team Select's summary of each NHL team (the template's)."""
        tpl = self.template()
        by_team = {}
        for pl in tpl["players"]:
            by_team.setdefault(pl["bio"]["teamID"], []).append(pl)
        teams = {t["teamId"]: t for t in tpl["teams"]}
        out = []
        for t in tpl["teams"][:tpl.get("nhlTeams", 30)]:
            aff = teams.get(t.get("ahlAffiliate", -1))
            out.append(team_summary(t, by_team.get(t["teamId"], []), aff, by_team.get(aff["teamId"], []) if aff else []))
        return out

    # --- the schedule ------------------------------------------------------------------------------
    def make_schedule(self, db, league, year):
        """The regular season starting in `year` (the template's games; months from August on are
        `year`, the rest the next year)."""
        db.execute("DELETE FROM gmc_docs WHERE league = ? AND coll = 'schedule'", (league,))
        self.store.cache.pop((league, "schedule"), None)
        games = []
        for n, g in enumerate(self.template().get("schedule", [])):
            games.append(dict(g, year=year if g["month"] >= SEASON_FIRST_MONTH else year + 1, status=0,
                              competitionId=league, gameId=n))
        self.put_games(db, league, games)
        log.info("gmc: league %d schedule for %d: %d games", league, year, len(games))

    def put_games(self, db, league, games):
        self.store.cache.pop((league, "schedule"), None)
        db.executemany("INSERT OR REPLACE INTO gmc_docs VALUES (?, 'schedule', ?, ?)",
                       [(league, str(g["gameId"]), json.dumps(g)) for g in games])

    def games(self, db, league):
        return sorted(self.docs(db, league, "schedule"), key=lambda g: (g["year"], g["month"], g["day"], g["gameId"]))

    def schedule_route(self, db, league, rest, q, b):
        if rest == "list":
            games = self.games(db, league)
            if not games and "startYear" in q:
                self.make_schedule(db, league, int(q["startYear"]))
                games = self.games(db, league)
            if "startYear" in q:
                lo = (int(q["startYear"]), int(q.get("startMonth", 0)), int(q.get("startDay", 0)))
                hi = (int(q.get("endYear", 9999)), int(q.get("endMonth", 11)), int(q.get("endDay", 31)))
                games = [g for g in games if lo <= (g["year"], g["month"], g["day"]) <= hi]
            return 200, {"schedule": games}
        m = re.match(r"gen/year/(\d+)$", rest)
        if m:
            self.make_schedule(db, league, int(m.group(1)))
            return 200, {}
        if rest == "delete":
            db.execute("DELETE FROM gmc_docs WHERE league = ? AND coll = 'schedule'", (league,))
            self.store.cache.pop((league, "schedule"), None)
            return 200, {}
        m = re.match(r"update/game/(\d+)/status/(\d+)$", rest)
        if m:
            row = db.execute("SELECT doc FROM gmc_docs WHERE league = ? AND coll = 'schedule' AND key = ?",
                             (league, m.group(1))).fetchone()
            if row:
                g = json.loads(row[0])
                g["status"] = int(m.group(2))
                self.put_games(db, league, [g])
            return 200, {}
        if rest.startswith("add/game") or rest == "update/game":
            items = b.get("schedule") if isinstance(b, dict) else None
            items = items if isinstance(items, list) else [b] if isinstance(b, dict) and b else []
            current = self.docs(db, league, "schedule")
            known = {g["gameId"] for g in current}
            # The game sends the season's schedule (each game with gameId 0) once a season starts:
            # a game already here (the same day, teams, league and round) keeps its id.
            same = {game_slot(g): g["gameId"] for g in current}
            nxt = max(known, default=-1) + 1
            out = []
            for g in items:
                g = dict(g, competitionId=league)
                if rest.startswith("add/game"):
                    if game_slot(g) in same:
                        g["gameId"] = same[game_slot(g)]
                    elif g.get("gameId") is None or g.get("gameId", -1) < 0 or g["gameId"] in known:
                        g["gameId"], nxt = nxt, nxt + 1
                    same[game_slot(g)] = g["gameId"]
                    known.add(g["gameId"])
                out.append(g)
            self.put_games(db, league, out)
            return 200, {"schedule": out} if rest.startswith("add/game") else {}
        log.info("gmc: unhandled schedule/%s %s", rest, q)
        return 200, {}

    def docs(self, db, league, coll):
        """The collection's records (shared, parsed once: callers copy before changing one)."""
        key = (league, coll)
        if key not in self.store.cache:
            self.store.cache[key] = [json.loads(r[0]) for r in db.execute(
                "SELECT doc FROM gmc_docs WHERE league = ? AND coll = ?", (league, coll))]
        return self.store.cache[key]

    def injured(self, db, league):
        """The league's players who cannot play now (an injury with days left)."""
        return {p["bio"]["playerId"] for p in self.docs(db, league, "players")
                if p["bio"].get("injuryDaysLeft", 0) > 0 and not p["bio"].get("isInjuryPlayable")}

    def positions(self, db, league):
        """Each of the league's players' bio position (0 C, 1 LW, 2 RW, 3 D, 4 G)."""
        return {p["bio"]["playerId"]: p["bio"].get("position") for p in self.docs(db, league, "players")}

    def stamped_news(self, db, league, items, me):
        """News as the game posts it has no id, sender or time (newsItemId 0, senderId -1, a
        creation date of 0s): the service gives each its own id, the poster and the time."""
        top = max((d.get("newsItemId", 0) for d in self.docs(db, league, "newsItems")), default=0)
        now = datetime.datetime.now(datetime.timezone.utc)
        out = []
        for i, x in enumerate(items):
            x = dict(x)
            if not x.get("newsItemId"):
                x["newsItemId"] = top + 1 + i
            if x.get("senderId", -1) == -1 and me and x.get("msgtype") != 5:
                x["senderId"] = me
            if not x.get("creationYear"):
                # the game counts the month and the day from 0 (3 Nov showed as 4/12)
                x.update(creationYear=now.year, creationMonth=now.month - 1, creationDay=now.day - 1,
                         creationHour=now.hour, creationMinute=now.minute, creationSecond=now.second)
            out.append(x)
        return out

    def put(self, db, league, coll, items):
        self.store.cache.pop((league, coll), None)
        n = db.execute("SELECT COUNT(*) FROM gmc_docs WHERE league = ? AND coll = ?", (league, coll)).fetchone()[0]
        db.executemany("INSERT OR REPLACE INTO gmc_docs VALUES (?, ?, ?, ?)",
                       [(league, coll, doc_key(coll, d, n + i), json.dumps(d, ensure_ascii=False))
                        for i, d in enumerate(items)])

    def fix_years(self, db, league):
        """A league made before the years were fixed: its players' and draft picks' years as the game reads
        them (YEAR_FIXES), once."""
        if db.execute("SELECT 1 FROM gmc_fixes WHERE league = ? AND name = 'years'", (league,)).fetchone():
            return
        n = 0
        for table in ("gmc_docs", "gmc_tick_docs"):
            for coll, fix in YEAR_FIXES.items():
                rows = db.execute(f"SELECT key, doc FROM {table} WHERE league = ? AND coll = ?", (league, coll)).fetchall()
                out = []
                for key, doc in rows:
                    d = json.loads(doc)
                    if fix(d):
                        out.append((json.dumps(d, ensure_ascii=False), league, coll, key))
                db.executemany(f"UPDATE {table} SET doc = ? WHERE league = ? AND coll = ? AND key = ?", out)
                n += len(out)
                self.store.cache.pop((league, coll), None)
        db.execute("INSERT OR IGNORE INTO gmc_fixes VALUES (?, 'years')", (league,))
        if n:
            log.info("gmc: league %d: years of %d records fixed", league, n)

    def league_route(self, db, league, rest, q, b, me):
        row = db.execute("SELECT info, settings FROM gmc_leagues WHERE id = ?", (league,)).fetchone()
        if row is None:
            return 404, {"error": "no such league"}
        self.fix_years(db, league)
        info, settings = json.loads(row[0]), json.loads(row[1])
        if rest == "info":
            return 200, {"competition": info}
        if rest == "update":
            info.update({k: v for k, v in b.items() if k != "competitionId"})
            db.execute("UPDATE gmc_leagues SET info = ? WHERE id = ?", (json.dumps(info), league))
            self.set_today(db, league, info)
            return 200, {}
        if rest == "settings/info":
            return 200, settings
        if rest == "settings/update":
            settings.update(b.get("settings") or b)
            db.execute("UPDATE gmc_leagues SET settings = ? WHERE id = ?", (json.dumps(settings), league))
            return 200, {}
        if rest == "creationcomplete":
            return 200, {}
        if rest.startswith("tickprocessing/"):
            return self.tick_route(db, league, rest.split("/")[1], info, settings)
        if rest in ("team/roster/update", "team/roster/org/update") or re.fullmatch(r"team/\d+/roster(/update)?", rest) and b:
            # the GM's (or the advance's) rosters: {"teamIds": [...], "rosters": [...]} or one roster
            rosters = b.get("rosters") if isinstance(b.get("rosters"), list) else [b]
            ids = b.get("teamIds") or []
            teams = {t["teamId"]: t for t in self.docs(db, league, "teams")}
            changed = []
            for i, roster in enumerate(rosters):
                team = ids[i] if i < len(ids) else roster.get("teamId")
                if team in teams and isinstance(roster, dict):
                    changed.append(dict(teams[team], roster=dict(teams[team].get("roster", {}), teamId=team, **roster)))
            self.put(db, league, "teams", changed)
            return 200, {}
        if rest == "team/roster":  # every asked team's roster
            ids = b.get("listTeamId") or []
            teams = {t["teamId"]: t for t in self.docs(db, league, "teams")}
            hurt, where = self.injured(db, league), self.positions(db, league)
            return 200, {"rosters": [served_roster(teams[i]["roster"], hurt, where)
                                     for i in ids if i in teams and "roster" in teams[i]]}
        m = re.match(r"team/(\d+)/roster$", rest)
        if m:
            team = next((t for t in self.docs(db, league, "teams") if t["teamId"] == int(m.group(1))), None)
            return 200, served_roster((team or {}).get("roster", {}), self.injured(db, league), self.positions(db, league))
        if rest == "teamstrategy/list":
            ids = set(b.get("listTeamId") or [])
            return 200, {"teamstrategy": [dict(st, competitionId=league) for st in self.docs(db, league, "strategies")
                                          if not ids or st["teamId"] in ids]}
        if rest == "arena/info":
            ids = b.get("arenaIds")
            if ids is None and "arenaId" in q:
                ids = [int(q["arenaId"])]
            arenas = {a["arenaid"]: a for a in self.docs(db, league, "arenas")}
            if "arenaId" in q:  # one arena: the record alone (the game rejected it in a list)
                return 200, arenas.get(int(q["arenaId"]), {})
            return 200, {"arenas": [arenas[i] for i in ids or arenas if i in arenas]}
        if rest.startswith("schedule/"):
            return self.schedule_route(db, league, rest[len("schedule/"):], q, b)
        if rest == "states/list":
            want = b.get("states") or []
            if want:
                out = []
                for s in want:
                    r = db.execute("SELECT value FROM gmc_states WHERE league = ? AND type = ? AND tier = ?",
                                   (league, s.get("type"), s.get("tier"))).fetchone()
                    if r is not None:
                        out.append({"value": r[0], "type": s.get("type"), "tier": s.get("tier")})
            else:
                out = [{"value": v, "type": t, "tier": r} for t, r, v in db.execute(
                    "SELECT type, tier, value FROM gmc_states WHERE league = ?", (league,))]
            return 200, {"states": out}
        if rest == "states/update":
            db.executemany("INSERT OR REPLACE INTO gmc_states VALUES (?, ?, ?, ?)",
                           [(league, s.get("type"), s.get("tier"), s.get("value", 0)) for s in b.get("states") or []])
            return 200, {}
        if rest.startswith("member/"):
            return self.member_route(db, league, rest, q, b, me, info)
        if rest == "team/info":
            ids = set(b.get("listTeamId") or [])
            # Without the rosters (team/<id>/roster has them): the game reads a reply into a 50 KB buffer.
            teams = [{k: v for k, v in t.items() if k != "roster"} for t in self.docs(db, league, "teams")
                     if not ids or t.get("teamId") in ids]
            return 200, {"teams": sorted(teams, key=lambda t: t["teamId"])}
        m = re.match(r"team/(-?\d+)/players$", rest)
        if m:
            return 200, {"players": org_page(self.docs(db, league, "players"), int(m.group(1)), q)}
        if rest.startswith("player/"):
            return self.player_route(db, league, rest, q, b)
        if rest.startswith("stats/") or "/boxscore/" in rest:
            return self.stats_route(db, league, rest, q, b)
        return self.collection_route(db, league, rest, q, b, me)

    def set_today(self, db, league, info):
        """The league's date (state 0: a day number) is the start of its current period: a GM
        Connected game leaves it to the server (it writes -1). An advance moves the period on, and
        the game then plays the new period from that date."""
        if "tickStartYear" not in info:
            return
        today = day_number(game_date(info["tickStartYear"], info["tickStartMonth"], info["tickStartDay"]))
        db.execute("INSERT OR REPLACE INTO gmc_states VALUES (?, 0, 0, ?)", (league, today))

    # --- members -----------------------------------------------------------------------------------
    # A member: {competitionid, id, teamid (-1 none), personaid (the player's XUID), the game
    # counts, role ("commish", "gm", "member", "pending" while a join request waits)}.
    def members(self, db, league):
        return [json.loads(r[0]) for r in db.execute("SELECT doc FROM gmc_members WHERE league = ?", (league,))]

    def save_member(self, db, league, member):
        db.execute("INSERT OR REPLACE INTO gmc_members VALUES (?, ?, ?)",
                   (league, member["personaid"], json.dumps(member)))

    def recount(self, db, league, info):
        info["mbrs"] = sum(1 for m in self.members(db, league) if m.get("role") != "pending")
        db.execute("UPDATE gmc_leagues SET info = ? WHERE id = ?", (json.dumps(info), league))

    @staticmethod
    def as_seen(members):
        """Members as the game reads them: a commissioner who runs a team is listed twice, as the
        commissioner and as that team's GM (the game's roles are one each: as "commish" alone the
        creator could not play his team's games, as "gm" alone he could not advance the league)."""
        out = []
        for m in members:
            out.append(m)
            if m.get("role") == "commish" and m.get("teamid", -1) >= 0:
                out.append(dict(m, role="gm"))
        return out

    def member_route(self, db, league, rest, q, b, me, info):
        members = self.members(db, league)
        by_id = {m["id"]: m for m in members}
        members = self.as_seen(members)
        if rest == "member/list":
            role = q.get("role")
            if role:
                members = [m for m in members if m.get("role") == role]
            if "teamId" in q:
                members = [m for m in members if m.get("teamid") == int(q["teamId"])]
            return 200, {"member": members}
        if rest == "member/info":
            # The player's own records, the commissioner's last: the game takes its rights from
            # the last (with "gm" last Advance Schedule Period was greyed out) and its team menus
            # from a "gm" one (with "commish" alone GM Options, Make Trade, ... were gone).
            mine = [m for m in members if m.get("personaid") == me]
            return 200, {"member": sorted(mine, key=lambda m: m.get("role") == "commish")}
        m = re.match(r"member/(-?\d+)/info$", rest)
        if m:
            who = int(m.group(1))
            return 200, {"member": [x for x in members if who in (x["id"], x.get("personaid"))]}
        m = re.match(r"member/(-?\d+)/join$", rest)
        if m:
            # member/<team>/join: the team the player asks to be a GM of (-1: none)
            mine = next((x for x in members if x.get("personaid") == me), None)
            if mine is None:
                settings = self.settings_of(db, league)
                team = int(m.group(1))
                mine = {"competitionid": league, "id": max(by_id, default=0) + 1, "teamid": team, "personaid": me,
                        "countcpugamestarted": 0, "countcpugameended": 0, "counthumangamestarted": 0,
                        "counthumangameended": 0, "role": "gm" if settings.get("ispublic", True) else "pending"}
                self.save_member(db, league, mine)
                self.recount(db, league, info)
                log.info("gmc: %d joined league %d (%s)", me, league, mine["role"])
            return 200, {"member": [mine]}
        m = re.match(r"member/(-?\d+)/approve$", rest)
        if m and int(m.group(1)) in by_id:
            target = dict(by_id[int(m.group(1))], role="gm")
            self.save_member(db, league, target)
            self.recount(db, league, info)
            return 200, {}
        m = re.match(r"member/(-?\d+)/delete$", rest)
        if m and int(m.group(1)) in by_id:
            db.execute("DELETE FROM gmc_members WHERE league = ? AND persona = ?",
                       (league, by_id[int(m.group(1))]["personaid"]))
            self.recount(db, league, info)
            return 200, {}
        m = re.match(r"member/(-?\d+)/team/(-?\d+)/update/role/(\w+)$", rest)
        if m and int(m.group(1)) in by_id:
            target = dict(by_id[int(m.group(1))], teamid=int(m.group(2)), role=m.group(3))
            self.save_member(db, league, target)
            return 200, {}
        # A GM's game started or ended (member -1: the one asking), vs the CPU or a GM.
        m = re.match(r"member/(-?\d+)/team/(-?\d+)/isCpugame/(\w+)/game(Started|Ended)/update$", rest)
        if m:
            who = int(m.group(1))
            target = by_id.get(who) if who >= 0 else next((x for x in members if x.get("personaid") == me), None)
            if target is not None:
                key = f"count{'cpu' if m.group(3).lower() == 'true' else 'human'}game{m.group(4).lower()}"
                self.save_member(db, league, dict(target, **{key: target.get(key, 0) + 1}))
            return 200, {}
        log.info("gmc: unhandled %s %s %s", rest, q, str(b)[:200])
        return 200, {}

    def settings_of(self, db, league):
        row = db.execute("SELECT settings FROM gmc_leagues WHERE id = ?", (league,)).fetchone()
        return json.loads(row[0]) if row else {}

    # --- an advance (the commissioner's game simulates the next schedule period) -----------------
    def tick_route(self, db, league, step, info, settings):
        """An advance. start: keep the league as it is (restore puts it back) and make the period
        the one that begins on the league's date (state 0); the game plays it, which moves its
        date past it. end: the next period begins on the date the game reached (it writes state 0;
        else the day after the period)."""
        if step == "start":
            for t in ("docs", "states"):
                db.execute(f"DELETE FROM gmc_tick_{t} WHERE league = ?", (league,))
                db.execute(f"INSERT INTO gmc_tick_{t} SELECT * FROM gmc_{t} WHERE league = ?", (league,))
            db.execute("INSERT OR REPLACE INTO gmc_tick_info VALUES (?, ?)", (league, json.dumps(info)))
            today = self.today(db, league, info)
            if today is not None:
                self.set_period(db, league, info, settings, today)
                log.info("gmc: league %d advance from day %d", league, today)
            return 200, {}
        if step == "end":
            for t in ("docs", "states", "info"):
                db.execute(f"DELETE FROM gmc_tick_{t} WHERE league = ?", (league,))
            if "tickEndYear" in info:
                end = day_number(game_date(info["tickEndYear"], info["tickEndMonth"], info["tickEndDay"]))
                today = self.today(db, league, info)
                self.set_period(db, league, info, settings, today if today is not None and today > end else end + 1)
            log.info("gmc: league %d advance done", league)
            return 200, {}
        if step == "restore":
            row = db.execute("SELECT info FROM gmc_tick_info WHERE league = ?", (league,)).fetchone()
            if row:
                for t in ("docs", "states"):
                    db.execute(f"DELETE FROM gmc_{t} WHERE league = ?", (league,))
                    db.execute(f"INSERT INTO gmc_{t} SELECT * FROM gmc_tick_{t} WHERE league = ?", (league,))
                    db.execute(f"DELETE FROM gmc_tick_{t} WHERE league = ?", (league,))
                db.execute("UPDATE gmc_leagues SET info = ? WHERE id = ?", (row[0], league))
                db.execute("DELETE FROM gmc_tick_info WHERE league = ?", (league,))
                self.store.cache.clear()
            log.warning("gmc: league %d advance failed: restored", league)
            return 200, {}
        return 200, {}

    def today(self, db, league, info):
        """The league's date (state 0), else its period's start; None when it has neither."""
        row = db.execute("SELECT value FROM gmc_states WHERE league = ? AND type = 0 AND tier = 0", (league,)).fetchone()
        if row and row[0] > 0:
            return row[0]
        if "tickStartYear" in info:
            return day_number(game_date(info["tickStartYear"], info["tickStartMonth"], info["tickStartDay"]))
        return None

    def set_period(self, db, league, info, settings, start_day):
        """The period that begins on `start_day` (settings gametimeticklength long); the league's date."""
        start = DAY_ZERO + datetime.timedelta(days=start_day)
        last = start + datetime.timedelta(days=period_days(settings) - 1)
        info.update(tick_fields("tickStart", start), **tick_fields("tickEnd", last))
        db.execute("UPDATE gmc_leagues SET info = ? WHERE id = ?", (json.dumps(info), league))
        db.execute("INSERT OR REPLACE INTO gmc_states VALUES (?, 0, 0, ?)", (league, start_day))

    # --- stats -----------------------------------------------------------------------------------
    # A played or simulated game's box score (periodType/<season|playoffs>/game/<id>/boxscore/update)
    # carries both teams' updated season lines and the players' lines: they replace the stored
    # ones, and the stats lists read them back ({"stats": [...]}).
    def stats_route(self, db, league, rest, q, b):
        m = re.match(r"periodType/(\w+)/game/(\d+)/boxscore/update$", rest)
        if m:
            period, game = m.group(1), int(m.group(2))
            teams, players = [], []
            for key, value in (b.items() if isinstance(b, dict) else []):
                if key.endswith("teamstats") and isinstance(value, dict):
                    teams.append(dict(value, periodType=period))
                elif key.endswith("playerstats") or key.endswith("goaliestats"):
                    players += [dict(p, periodType=period) for p in value if isinstance(p, dict)]
                elif key == "gameresult" and isinstance(value, dict):
                    # The hub's stats/game/list says which games of the period were played.
                    record = {GAME_RESULT.get(k, k): v for k, v in value.items() if k != "id"}
                    self.put(db, league, "gamestats", [dict(record, gameId=value.get("gameid", game),
                                                            competitionid=league)])
                elif key in ("gamestats", "gamestat") and isinstance(value, (dict, list)):
                    for g in value if isinstance(value, list) else [value]:
                        self.put(db, league, "gamestats", [dict(g, gameId=g.get("gameId", game), competitionid=league)])
            self.put(db, league, "teamstats", teams)
            self.put(db, league, "playerstats", players)
            self.put(db, league, "boxscores", [{"gameId": game, "periodType": period, "box": b}])
            return 200, {}
        m = re.match(r"stats/team/key(?:/(\d+))?/periodType/(\w+)$", rest)
        if m:
            keys = [int(m.group(1))] if m.group(1) else (b.get("consoleKeys") or [])
            teams = {k // TEAM_STATS_KEY for k in keys}
            out = [{k: v for k, v in d.items() if k != "periodType"} for d in self.docs(db, league, "teamstats")
                   if d.get("periodType") == m.group(2) and (not teams or d.get("team_id") in teams)]
            if m.group(1):  # one team (stats/team/key/<key>/...): its record alone, as for one arena
                return 200, out[0] if out else {}
            return 200, {"stats": out} if out else {}
        m = re.match(r"stats/player(?:/(\d+))?/periodType/(\w+)(?:/year/(-?\d+))?(?:/type/(\w+))?$", rest)
        if m:
            player, period, year = m.group(1), m.group(2), m.group(3)
            league_q = q.get("league")
            wanted = set(b.get("listPlayerId") or []) if isinstance(b, dict) else set()
            out = [d for d in self.docs(db, league, "playerstats") if d.get("periodType") == period
                   and (player is None or d.get("playerId") == int(player))
                   and (not wanted or d.get("playerId") in wanted)
                   and (year is None or d.get("year") == int(year))
                   and (league_q is None or d.get("league") == int(league_q))]
            out = [{k: v for k, v in d.items() if k != "periodType"} for d in out]
            if player is not None:  # one player: the record alone
                return 200, out[0] if out else {}
            return 200, {"stats": out} if out else {}
        if rest == "stats/game/list":
            want = {g.get("gameId") for g in b.get("gamestats") or [] if isinstance(g, dict)}
            return 200, {"gamestats": [g for g in self.docs(db, league, "gamestats") if not want or g.get("gameId") in want]}
        if rest in ("stats/game/delete", "stats/player/periodType/latest/delete"):
            coll = "gamestats" if "game" in rest else "playerstats"
            db.execute("DELETE FROM gmc_docs WHERE league = ? AND coll = ?", (league, coll))
            self.store.cache.pop((league, coll), None)
            return 200, {}
        log.info("gmc: unhandled %s %s", rest, q)
        return 200, {}

    # --- players ---------------------------------------------------------------------------------
    def put_players(self, db, league, records):
        """Add or update players (a record's sections replace the stored ones)."""
        known = {str(x["bio"]["playerId"]): x for x in self.docs(db, league, "players")}
        out = []
        for rec in records:
            if not isinstance(rec, dict) or "playerId" not in rec.get("bio", {}):
                continue
            merged = dict(known.get(str(rec["bio"]["playerId"]), {}))
            for section, value in rec.items():
                if isinstance(value, dict):
                    old = merged.get(section, {})
                    value = dict(value)
                    # The game sends a player's overall as 0 (it works it out as it plays): the
                    # stored one stays (else every player read back 36 overall).
                    for k in OVERALLS:
                        if value.get(k) == 0 and old.get(k):
                            value[k] = old[k]
                    merged[section] = dict(old, **value)
                else:
                    merged[section] = value
            out.append(merged)
        self.put(db, league, "players", out)
        return out

    def player_route(self, db, league, rest, q, b):
        m = re.match(r"player/(\d+)/info$", rest)
        if m:
            rec = next((x for x in self.docs(db, league, "players") if x["bio"]["playerId"] == int(m.group(1))), None)
            return 200, served_player(rec) if rec else {}
        if re.match(r"player/(\d+)/update$", rest) or re.match(r"player/[^/]+/add$", rest):
            self.put_players(db, league, b.get("players") if isinstance(b.get("players"), list) else [b])
            return 200, {}
        if rest.startswith("player/update/"):
            self.put_players(db, league, b.get("players") or [])
            return 200, {}
        if rest == "player/delete":
            gone = {str(x) for x in b.get("listPlayerId") or []}
            if gone:
                self.store.cache.pop((league, "players"), None)
                db.executemany("DELETE FROM gmc_docs WHERE league = ? AND coll = 'players' AND key = ?",
                               [(league, x) for x in gone])
            return 200, {}
        if rest == "player/injured/list":
            return 200, {"players": [served_player(x) for x in self.docs(db, league, "players")
                                     if x["bio"].get("injuryDaysLeft", 0) > 0 or x["bio"].get("imsInjuryStatus", 0)]}
        log.info("gmc: unhandled %s %s", rest, q)
        return 200, {}

    # --- every other collection ------------------------------------------------------------------
    def collection_route(self, db, league, rest, q, b, me=None):
        parts = rest.split("/")
        name = parts[0].lower()
        if name not in COLLECTIONS:
            log.info("gmc: unhandled %s %s %s", rest, q, str(b)[:200])
            return 200, {}
        root, ids = COLLECTIONS[name]
        verb = parts[-1]
        # <name>/<team>/<verb> (tradeblock/29/list): that team's records
        team = int(parts[1]) if len(parts) == 3 and re.fullmatch(r"-?\d+", parts[1]) else None
        if team is not None:
            q = dict(q, teamid=str(team))
        if verb == "list":
            records = [d for d in self.docs(db, league, root) if matches(d, q)]
            if q.get("count") == "true":  # a count: the game reads its "number" alone
                return 200, {"number": len(records)}
            first = int(q.get("firstResult", q.get("firstresult", 0)))
            count = q.get("maxResults") or q.get("maxRecords") or q.get("numrecords")
            records = records[first:first + int(count)] if count else records[first:]
            records = [own(d, league) for d in records]
            if root in COMPACT:  # big lists: zero fields left out (the game's records start at 0)
                records = [{k: v for k, v in d.items() if v != 0} for d in records]
            # An empty list is no list ({"newsItems": []} crashed the hub; {} is what EA's said).
            return 200, {root: records} if records else {}
        if verb in ("add", "update", "addupdate", "addOrUpdate", "Update"):
            items = b.get(root) if isinstance(b, dict) else None
            if items is None and isinstance(b, dict):
                items = next((v for v in b.values() if isinstance(v, list)), [b] if b else [])
            items = [dict(x, competitionId=league) if "competitionId" in x else x for x in items if isinstance(x, dict)]
            if ids:  # an update changes the stored record's fields
                known = {doc_key(root, d, 0): d for d in self.docs(db, league, root)}
                items = [dict(known.get(doc_key(root, x, 0), {}), **x) for x in items]
            if root == "newsItems" and verb == "add":
                items = self.stamped_news(db, league, items, me)
            self.put(db, league, root, items)
            return 200, {}
        if verb in ("delete", "deleteall", "drop"):
            if verb == "deleteall" or not b:
                db.execute("DELETE FROM gmc_docs WHERE league = ? AND coll = ?", (league, root))
            else:
                keep = []
                gone_players = {x for k, v in b.items() if k.lower().startswith("listplayer") for x in v}
                gone = [x for v in b.values() if isinstance(v, list) for x in v if isinstance(x, dict)]
                gone_keys = {doc_key(root, x, 0) for x in gone}
                for d in self.docs(db, league, root):
                    if d.get("playerId") in gone_players or doc_key(root, d, 0) in gone_keys:
                        continue
                    keep.append(d)
                db.execute("DELETE FROM gmc_docs WHERE league = ? AND coll = ?", (league, root))
                self.store.cache.pop((league, root), None)
                self.put(db, league, root, keep)
            self.store.cache.pop((league, root), None)
            return 200, {}
        log.info("gmc: unhandled %s %s %s", rest, q, str(b)[:200])
        return 200, {}


def game_date(year, month, day):
    """A date in the game's terms (month and day count from 0)."""
    return datetime.date(year, month + 1, day + 1)


DAY_ZERO = datetime.date(1900, 1, 1)  # the game's day numbers count from it
# The day a new league begins (2015-09-26; src/online/gmc_fixes.cpp kLeagueStart): its first period
# starts then, a few days before the template's first games.
LEAGUE_START_DAY = 42271


def day_number(d):
    """The game's day number of a date (days since 1900-01-01: 2015-09-11 is 42256)."""
    return (d - datetime.date(1900, 1, 1)).days


def tick_fields(prefix, d):
    return {f"{prefix}Day": d.day - 1, f"{prefix}Month": d.month - 1, f"{prefix}Year": d.year}


def period_days(settings):
    """The league's schedule period (settings gametimeticklength: 1-4 weeks; 0 a few days)."""
    weeks = int(settings.get("gametimeticklength", 2) or 0)
    return 7 * weeks if weeks > 0 else 3


def served_player(p):
    """A player as the game reads him. A record keeps four 33-byte rating sets from +130 (overall
    and 32 ratings, sub_82B003C0); the game reads delta_p_* into the first and p_* into the second,
    and works out a skater's overall (sub_82B1FAC8 -> sub_82A6C870), team stars and line choices
    from the first. A template player with his ratings only in p_* / g_* (every delta_ 0) came out
    0 (36 on screen, half a star per team): the first set gets those ratings then.
    The game reads traits as 32 flags (a list); a template's are a bit mask, which it dropped."""
    out = p
    for sec in ("attributesSkater", "attributesGoalie"):
        a = out.get(sec)
        if not a:
            continue
        b = a
        delta, base = ("delta_p_", "p_") if sec == "attributesSkater" else ("delta_g_", "g_")
        if not any(a.get(k) for k in a if k.startswith(delta)):
            b = dict(b, **{k: a.get(base + k[len(delta):], 0) for k in a if k.startswith(delta)})
        if isinstance(a.get("traits"), int):
            b = dict(b, traits=[(a["traits"] >> n) & 1 for n in range(32)])
        if b is not a:
            out = dict(out, **{sec: b})
    return out


def org_page(players, org, q):
    """One page of team/<org>/players: the players of an organisation (bio proTeamID: an NHL team's
    players, its AHL affiliate's and its unsigned prospects; -1 = nobody's), by player id.

    The game loads a list page by page and takes the organisation of the next page (and the one it
    marks loaded) from the last player of the page it got, so every player of a page must be of
    the organisation asked for."""
    mine = sorted((x for x in players if x["bio"].get("proTeamID", -1) == org), key=lambda x: x["bio"]["playerId"])
    first = int(q.get("firstResult", 0))
    return [served_player(x) for x in mine[first:first + int(q.get("maxResults", 100))]]


OVERALLS = ("p_overall", "g_overall")
# A box score's gameresult -> the game's gamestats record (stats/game/list).
GAME_RESULT = {"gameid": "gameId", "engoalsaway": "engaway", "engoalshome": "enghome",
               "penaltycountaway": "penaway", "penaltycounthome": "penhome",
               "penaltyminuteaway": "penminaway", "penaltyminutehome": "penminhome",
               "ppchancesaway": "ppcaway", "ppchanceshome": "pphome", "ppgoalsaway": "ppgaway",
               "ppgoalshome": "ppghome", "shgoalsaway": "shgaway", "shgoalshome": "shghome"}
TEAM_STATS_KEY = 150        # stats/team/key: a team's console key is its id times this
SEASON_FIRST_MONTH = 7      # August (months count from 0): a season's games before it are next year's
RATING_BASE = 36            # the game's tables (and so these records) keep a rating as value - 36
MONEY_UNIT = 5000           # contract values count $5,000 (tools/gmc_template.py)
SALARY_CAP = 71_400_000     # the game's own cap
GOALIE, DEFENSE = 4, 3      # bio position: 0 C, 1 LW, 2 RW, 3 D, 4 G
SEASON_YEAR = 2015          # the game's calendar (birth years are on it too)
IP_IDENTITY_SECONDS = 12 * 3600  # a ticket from an address names its later ticketless requests this long
GAME_YEAR_BASE = 1900       # a record's years count from 1900 (the game adds it when it reads one)
# A player's years as the game's records keep them (years since 1900; -1 = none). The game adds 1900 to these
# when it reads a player (sub_831D0FF8) and takes it off when it writes one (sub_831E0800); a template made
# with full years had every age past two million and every pick in the year 3916.
BIO_YEARS = ("birthYear", "ufaYear", "draftYear", "wiYearFirstSigned", "wiYearProDebut", "wiYearWaiverEligible")
# Create League's GM Connected Length (protected/global/yeartunable: {values: up to 10 numbers, defaultvalue}).
# A value is the game's length choice, shown as label value - 4 of its settings text list (rig-read 2026-11-05):
# 0 "25", 1 "5", 2 "10", 3 "15", 4 "20" seasons (5-11 are "1".."7", then season phases). {} showed "undefined".
LEAGUE_LENGTHS = [1, 2, 3, 4, 0]   # 5, 10, 15, 20, 25 seasons
DEFAULT_LEAGUE_LENGTH = 0          # 25 seasons


def record_year(v):
    """A year as a record keeps it: a full year (1900 on) less 1900; -1 and years since 1900 stay."""
    return v - GAME_YEAR_BASE if isinstance(v, int) and v >= GAME_YEAR_BASE else v


def player_years(p):
    """`p` (a player record) with its years as the game reads them; True when one changed."""
    bio = p.get("bio") or {}
    changed = False
    for k in BIO_YEARS:
        v = bio.get(k)
        if isinstance(v, int) and v >= GAME_YEAR_BASE:
            bio[k] = v - GAME_YEAR_BASE
            changed = True
    return changed


def pick_years(d):
    """A draft pick with its year as the game reads it (the game shows year + 1900); True when it changed."""
    v = d.get("year")
    if isinstance(v, int) and v >= GAME_YEAR_BASE:
        d["year"] = v - GAME_YEAR_BASE
        return True
    return False


YEAR_FIXES = {"players": player_years, "draftPick": pick_years}


def overall(p):
    a = p.get("attributesSkater") or p.get("attributesGoalie") or {}
    return a.get("p_overall", a.get("g_overall", 0)) + RATING_BASE


def average(ps, best=None):
    """The rounded mean overall of the best `best` players (all when None)."""
    vals = sorted((overall(p) for p in ps), reverse=True)[:best]
    return round(sum(vals) / len(vals)) if vals else 0


# Team Select's OFF / DEF / GOA stars: the game reads ratingOffense / ratingDefense / ratingGoalTending
# as half stars (0..10, 5 stars at 10; rig-checked). A team's mean overall (12 best forwards, 6 best
# defensemen, its best goalie) makes them: a star every 4 points above 65, so 85+ is 5 stars and
# today's NHL teams come out at 3 to 5.
STARS_FROM = 65
OVERALL_PER_HALF_STAR = 2


def half_stars(mean_overall):
    """A team's mean overall as Team Select's half stars (0..10)."""
    return max(0, min(10, round((mean_overall - STARS_FROM) / OVERALL_PER_HALF_STAR)))


def mean_overall(ps, best=None):
    """The mean overall of the best `best` players (all when None); 0 for nobody."""
    vals = sorted((overall(p) for p in ps), reverse=True)[:best]
    return sum(vals) / len(vals) if vals else 0


def team_summary(t, players, affiliate=None, affiliate_players=()):
    """TemplateTeamMetaInfo's record of a team (Team Select's panel)."""
    signed = [p for p in players if p["bio"].get("contCurrVal", 0) > 0]
    forwards = [p for p in players if p["bio"]["position"] < DEFENSE]
    defense = [p for p in players if p["bio"]["position"] == DEFENSE]
    goalies = [p for p in players if p["bio"]["position"] == GOALIE]
    top = sorted(players, key=overall, reverse=True)[:3]
    names = [f"{p['bio']['firstname'][:1]}. {p['bio']['lastname']}" for p in top] + ["", "", ""]
    payroll = sum(p["bio"].get("contCurrVal", 0) for p in signed) * MONEY_UNIT
    ages = [SEASON_YEAR - GAME_YEAR_BASE - record_year(p["bio"]["birthYear"]) for p in players]
    # The dressed lineup decides the ratings: 12 forwards, 6 defensemen, the starting goalie.
    return {
        "teamfullname": t["fullname"], "teamshortname": t["cityname"], "teamabbreviatedname": t["artabbr"],
        "teamname1": t["cityname"], "teamname2": t["fullname"], "teamfirstcolour": "", "teamsecondcolour": "",
        "topnameone": names[0], "topnametwo": names[1], "topnamethree": names[2],
        "affiliatename": affiliate["fullname"] if affiliate else "",
        "leagueId": t["league"], "teamId": t["teamId"], "assetId": t["artID"],
        "ratingOverall": average(sorted(forwards, key=overall, reverse=True)[:12]
                                 + sorted(defense, key=overall, reverse=True)[:6]
                                 + sorted(goalies, key=overall, reverse=True)[:1]),
        "ratingOffense": half_stars(mean_overall(forwards, 12)),
        "ratingDefense": half_stars(mean_overall(defense, 6)),
        "ratingGoalTending": half_stars(mean_overall(goalies, 1)),
        "playersUnderContract": len(signed), "salarySpace": max(0, SALARY_CAP - payroll), "capValue": payroll,
        "numForwards": len(forwards), "numDefense": len(defense), "numGoalies": len(goalies),
        "affiliateAssetId": affiliate["artID"] if affiliate else -1,
        "affiliateRating": average(affiliate_players, 19) if affiliate else 0,
        "averageAge": round(sum(ages) / len(ages), 1) if ages else 0.0,
    }
