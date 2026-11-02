"""GM Connected's league service (EA's was a web service the game reaches over plain HTTP).

The game asks <server>:80/nhl16_hm/2016/... with zlib-deflated JSON (Content-Encoding: deflate)
and reads JSON back. The field names are the game's own (its serializers, read from the code);
the league's logic (simulating, AI GMs, the calendar) runs in the commissioner's game, which
writes its results here; this keeps the leagues and answers what is asked.

Who is asking: our game build adds X-RinkSide-Ticket (the launcher's game ticket, checked like
the tunnel's) and X-RinkSide-Xuid to each request (src/online/online.cpp, LeagueHeaders).

A new league is a copy of the template (tools/gmc_template.py: the 2026-27 roster pack).
"""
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


class Store:
    """The leagues, in SQLite: leagues (info, settings), members, states, and every other record
    as a JSON document in a collection (players by playerId, teams by teamId, ...)."""

    def __init__(self, path):
        self.db = sqlite3.connect(path, check_same_thread=False, isolation_level=None)
        self.lock = threading.RLock()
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
        self.store.db.execute("ROLLBACK" if kind else "COMMIT")
        self.store.lock.release()


def doc_key(coll, doc, fallback):
    """A record's identity in its collection (an update replaces it)."""
    if coll == "players":
        return str(doc.get("bio", {}).get("playerId", fallback))
    for k in ("teamId", "playerId", "playerID", "id", "gameId", "consoleKey", "key", "index"):
        if k in doc:
            return f"{k}={doc[k]}" if coll not in ("teams",) else str(doc[k])
    return str(fallback)


class GmConnected:
    def __init__(self, store_path, template_path, identify):
        """identify(headers, ip) -> persona id (XUID) or None (not signed in)."""
        self.store = Store(store_path)
        self.template_path = template_path
        self._template = None
        self.identify = identify

    def template(self):
        if self._template is None:
            with open(self.template_path, encoding="utf-8") as f:
                self._template = json.load(f)
        return self._template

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
        me = self.identify(headers, ip)
        if me is None:
            return 401, {"error": "not signed in"}
        url = urllib.parse.urlsplit(path)
        q = dict(urllib.parse.parse_qsl(url.query))
        p = PREFIX.sub("", re.sub(r"/{2,}", "/", url.path))
        try:
            return self.route(method, p, q, b, me)
        except Exception:  # noqa: BLE001 - one bad request must not stop the service
            log.exception("gmc %s %s", method, path)
            return 500, {"error": "server"}

    # --- the endpoints ---------------------------------------------------------------------------
    def route(self, method, p, q, b, me):
        if p == "protected/global/yeartunable":
            return 200, {}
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
            member = {"competitionid": league, "id": 1, "teamid": b.get("teamid", 0), "personaid": me,
                      "countcpugamestarted": 0, "countcpugameended": 0, "counthumangamestarted": 0,
                      "counthumangameended": 0, "role": "commish"}
            db.execute("INSERT INTO gmc_members VALUES (?, ?, ?)", (league, me, json.dumps(member)))
            for coll in ("teams", "players", "draftpicks"):
                rows = [(league, coll, doc_key(coll, d, i), json.dumps(d, ensure_ascii=False))
                        for i, d in enumerate(tpl.get(coll, []))]
                db.executemany("INSERT OR REPLACE INTO gmc_docs VALUES (?, ?, ?, ?)", rows)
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

    def docs(self, db, league, coll):
        return [json.loads(r[0]) for r in db.execute(
            "SELECT doc FROM gmc_docs WHERE league = ? AND coll = ?", (league, coll))]

    def put(self, db, league, coll, items):
        n = db.execute("SELECT COUNT(*) FROM gmc_docs WHERE league = ? AND coll = ?", (league, coll)).fetchone()[0]
        db.executemany("INSERT OR REPLACE INTO gmc_docs VALUES (?, ?, ?, ?)",
                       [(league, coll, doc_key(coll, d, n + i), json.dumps(d, ensure_ascii=False))
                        for i, d in enumerate(items)])

    def league_route(self, db, league, rest, q, b, me):
        row = db.execute("SELECT info, settings FROM gmc_leagues WHERE id = ?", (league,)).fetchone()
        if row is None:
            return 404, {"error": "no such league"}
        info, settings = json.loads(row[0]), json.loads(row[1])
        if rest == "info":
            return 200, {"competition": info}
        if rest == "update":
            info.update({k: v for k, v in b.items() if k != "competitionId"})
            db.execute("UPDATE gmc_leagues SET info = ? WHERE id = ?", (json.dumps(info), league))
            return 200, {}
        if rest == "settings/info":
            return 200, settings
        if rest == "settings/update":
            settings.update(b.get("settings") or b)
            db.execute("UPDATE gmc_leagues SET settings = ? WHERE id = ?", (json.dumps(settings), league))
            return 200, {}
        if rest == "creationcomplete":
            return 200, {}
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
        if rest.startswith("member/list"):
            members = [json.loads(r[0]) for r in db.execute("SELECT doc FROM gmc_members WHERE league = ?", (league,))]
            role = q.get("role")
            if role == "gm":
                members = [m for m in members if m.get("teamid", -1) >= 0]
            elif role:
                members = [m for m in members if m.get("role") == role]
            return 200, {"member": members}
        if rest == "member/info":
            r = db.execute("SELECT doc FROM gmc_members WHERE league = ? AND persona = ?", (league, me)).fetchone()
            return 200, {"member": [json.loads(r[0])] if r else []}
        if rest == "team/info":
            ids = set(b.get("listTeamId") or [])
            # Without the rosters (team/<id>/roster has them): the game reads a reply into a 50 KB buffer.
            teams = [{k: v for k, v in t.items() if k != "roster"} for t in self.docs(db, league, "teams")
                     if not ids or t.get("teamId") in ids]
            return 200, {"teams": sorted(teams, key=lambda t: t["teamId"])}
        m = re.match(r"team/(-?\d+)/players$", rest)
        if m:
            return 200, {"players": org_page(self.docs(db, league, "players"), int(m.group(1)), q)}
        # A collection the game keeps here: adds and updates store records, lists read them back.
        if re.search(r"(^|/)(add|update|addupdate|addOrUpdate)$", rest) and isinstance(b, dict):
            for k, v in b.items():
                if isinstance(v, list) and all(isinstance(x, dict) for x in v):
                    self.put(db, league, k, v)
                elif isinstance(v, dict):
                    self.put(db, league, k, [v])
            return 200, {}
        if re.search(r"(^|/)list$", rest):
            name = rest.split("/")[0]
            for coll in db.execute("SELECT DISTINCT coll FROM gmc_docs WHERE league = ?", (league,)):
                if coll[0].lower() == name.lower():
                    return 200, {coll[0]: self.docs(db, league, coll[0])}
            return 200, {}
        return 200, {}


def org_page(players, org, q):
    """One page of team/<org>/players: the players of an organisation (bio proTeamID: an NHL team's
    players, its AHL affiliate's and its unsigned prospects; -1 = nobody's), by player id.

    The game loads a list page by page and takes the organisation of the next page (and the one it
    marks loaded) from the last player of the page it got, so every player of a page must be of
    the organisation asked for."""
    mine = sorted((x for x in players if x["bio"].get("proTeamID", -1) == org), key=lambda x: x["bio"]["playerId"])
    first = int(q.get("firstResult", 0))
    return mine[first:first + int(q.get("maxResults", 100))]


RATING_BASE = 36            # the game's tables (and so these records) keep a rating as value - 36
MONEY_UNIT = 5000           # contract values count $5,000 (tools/gmc_template.py)
SALARY_CAP = 71_400_000     # the game's own cap
GOALIE, DEFENSE = 4, 3      # bio position: 0 C, 1 LW, 2 RW, 3 D, 4 G
SEASON_YEAR = 2015          # the game's calendar (birth years are on it too)


def overall(p):
    a = p.get("attributesSkater") or p.get("attributesGoalie") or {}
    return a.get("p_overall", a.get("g_overall", 0)) + RATING_BASE


def average(ps, best=None):
    """The rounded mean overall of the best `best` players (all when None)."""
    vals = sorted((overall(p) for p in ps), reverse=True)[:best]
    return round(sum(vals) / len(vals)) if vals else 0


def team_summary(t, players, affiliate=None, affiliate_players=()):
    """TemplateTeamMetaInfo's record of a team (Team Select's panel)."""
    signed = [p for p in players if p["bio"].get("contCurrVal", 0) > 0]
    forwards = [p for p in players if p["bio"]["position"] < DEFENSE]
    defense = [p for p in players if p["bio"]["position"] == DEFENSE]
    goalies = [p for p in players if p["bio"]["position"] == GOALIE]
    top = sorted(players, key=overall, reverse=True)[:3]
    names = [f"{p['bio']['firstname'][:1]}. {p['bio']['lastname']}" for p in top] + ["", "", ""]
    payroll = sum(p["bio"].get("contCurrVal", 0) for p in signed) * MONEY_UNIT
    ages = [SEASON_YEAR - p["bio"]["birthYear"] for p in players]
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
        "ratingOffense": average(forwards, 12), "ratingDefense": average(defense, 6),
        "ratingGoalTending": average(goalies, 1),
        "playersUnderContract": len(signed), "salarySpace": max(0, SALARY_CAP - payroll), "capValue": payroll,
        "numForwards": len(forwards), "numDefense": len(defense), "numGoalies": len(goalies),
        "affiliateAssetId": affiliate["artID"] if affiliate else -1,
        "affiliateRating": average(affiliate_players, 19) if affiliate else 0,
        "averageAge": round(sum(ages) / len(ages), 1) if ages else 0.0,
    }
