"""Two repairs of a league's player records (the Rust server's gmconnected/repair.rs): on a template as it loads
(`template`), and once on each league (`league`).

- Player id 0: the game takes a line slot that holds 0 as an empty one, even on player 0's own team, so player 0
  (Leo Carlsson in the official template) could never be dressed. He gets the next free id.
- An unsigned player on a league team: a custom roster can put a player the official league holds as an unsigned
  prospect (contStatus 1, no contract years) on an NHL or AHL team; the game leaves him off the team, so he went
  missing from the league (and a team holding one fails the roster check). He is signed for 3 seasons, as a
  drafted prospect is.
- A signed player without a contract (contStatus 0, no years, salary 0: AHL-only players in the official template):
  when the league calls him up his salary is under the league minimum and the game refuses every game of that team
  ("Your team has problems with its roster", problem 4) while Roster Moves shows nothing wrong. He gets a one-year
  two-way contract at the league minimum.
"""
import logging

log = logging.getLogger("gmconnected")

LEAGUE_TEAMS = 64
SIGNED_YEARS = 3  # an entry-level contract
MIN_CONTRACT_UNITS = 575_000 // 5000  # the league minimum, in contract units (gmconnected.MIN_CONTRACT_UNITS)
BY_PLAYER = ("rookies", "freeagent", "rfa", "contractoffers", "playerstats")


def sign(b):
    """Signs `b` (a bio) in place when it is on a league team without a contract: a prospect (contStatus 1, no
    years) for SIGNED_YEARS, a signed player with no years and no salary (contStatus 0) for one year at the league
    minimum; whether it changed. Other statuses are the game's own (2-4: restricted free agents)."""
    if not 0 <= b.get("teamID", -1) < LEAGUE_TEAMS or b.get("contCurrLen", 0) >= 1:
        return False
    if b.get("contStatus") == 1:
        b.update(contStatus=0, contCurrLen=SIGNED_YEARS, contMultiYear=1)
        return True
    if b.get("contStatus") == 0 and not b.get("contCurrVal", 0):
        b.update(contCurrLen=1, contCurrVal=MIN_CONTRACT_UNITS, contCurr2Way=1)
        return True
    return False


def renumber_roster(roster, old, new):
    """A team roster with player `old` as `new`, in place: its player list and (when he is on it) its slots."""
    ids = roster.get("playerID")
    if not isinstance(ids, list) or old not in ids:
        return False
    roster["playerID"] = [new if i == old else i for i in ids]
    for k, v in roster.items():
        # every other field is a slot; on another team a slot holding 0 is an empty one, not him
        if k not in ("teamId", "numPlayers") and not isinstance(v, list) and v == old:
            roster[k] = new
    return True


def template(tpl):
    """The template repairs, in place: player 0's new id (None without a player 0)."""
    players = tpl.get("players", [])
    for p in players:
        sign(p["bio"])
    if not any(p["bio"].get("playerId") == 0 for p in players):
        return None
    new = max(p["bio"].get("playerId", -1) for p in players) + 1
    for p in players:
        if p["bio"].get("playerId") == 0:
            p["bio"]["playerId"] = new
    for t in tpl.get("teams", []):
        if "roster" in t:
            renumber_roster(t["roster"], 0, new)
    for coll in BY_PLAYER:
        for d in tpl.get(coll, []):
            if d.get("playerId") == 0:
                d["playerId"] = new
    return new


def league(server, db, league_id):
    """The repairs on a league, once; not while an advance is unfinished (its snapshot would bring the old
    records back)."""
    if db.execute("SELECT 1 FROM gmc_fixes WHERE league = ? AND name = 'players'", (league_id,)).fetchone() \
            or db.execute("SELECT 1 FROM gmc_tick_info WHERE league = ?", (league_id,)).fetchone():
        return
    players = server.docs(db, league_id, "players")
    top = max((p["bio"].get("playerId", -1) for p in players), default=-1)
    zero = None
    signed = []
    for p in players:
        b = dict(p["bio"])
        if b.get("playerId") == 0:
            zero = p
        elif sign(b):
            signed.append(dict(p, bio=b))
    server.put(db, league_id, "players", signed)
    if zero is not None:
        new = top + 1
        b = dict(zero["bio"], playerId=new)
        sign(b)
        drop(server, db, league_id, "players", ["0"])
        server.put(db, league_id, "players", [dict(zero, bio=b)])
        teams = []
        for t in server.docs(db, league_id, "teams"):
            r = dict(t.get("roster") or {})
            if renumber_roster(r, 0, new):
                teams.append(dict(t, roster=r))
        server.put(db, league_id, "teams", teams)
        for coll in BY_PLAYER:
            moved = {k: dict(d, playerId=new) for k, d in server.doc_map(db, league_id, coll).items()
                     if d.get("playerId") == 0}
            if moved:
                drop(server, db, league_id, coll, list(moved))
                server.put(db, league_id, coll, list(moved.values()))
        log.info("gmc: league %d: player 0 is now player %d", league_id, new)
    if signed:
        log.info("gmc: league %d: %d players without a contract on league teams signed", league_id, len(signed))
    db.execute("INSERT OR IGNORE INTO gmc_fixes VALUES (?, 'players')", (league_id,))


def drop(server, db, league_id, coll, keys):
    server.store.cache.pop((league_id, coll), None)
    db.executemany("DELETE FROM gmc_docs WHERE league = ? AND coll = ? AND key = ?",
                   [(league_id, coll, k) for k in keys])
