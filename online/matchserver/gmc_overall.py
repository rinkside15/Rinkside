"""A custom roster player's overall worked out from his ratings when the one his roster save stores is stale.

Roster editors change ratings without the overall (a community save had Makar stored as a 36 and McDavid as a
74), and GM Connected shows and trades by the stored one (player report 2026-12-15: "Sam Malinski is near 2x
trade value as Makar"). The fit is the roster tools' (roster_sysdata.overalls): least squares of the official
template's overalls on its ratings, per position and player style, per position where a group is small, else
over all skaters (or goalies). The Rust server's is gmconnected/overall_fit.rs, step for step.
"""

SKATER = ("acceleration", "aggression", "agility", "balance", "bodychecking", "defawareness", "deking", "discipline",
          "durability", "endurance", "faceoffs", "fightingskill", "handeye", "offawareness", "passing", "poise",
          "puckcontrol", "shotblocking", "slapaccuracy", "slapshotpower", "speed", "stickchecking", "strength",
          "wristaccuracy", "wristshotpower")
GOALIE = ("aggression", "agility", "positioning", "breakaway", "durability", "endurance", "5hole", "gsh", "gsl",
          "passing", "poise", "pokecheck", "puckplayfrequency", "reboundcontrol", "shotrecover", "speed", "ssh", "ssl",
          "vision")
# A stored overall this far from the fit is stale: the fit is off by about 1 on the official template, and the
# official players' own overalls stay as they are.
STALE_BY = 5
MAX_OVERALL = 63  # stored 0-63 (shown + 36)
# A little ridge on the ratings' weights: ratings that move together (a rank-deficient group) still fit.
RIDGE = 1e-3


def _int(v):
    return int(v) if isinstance(v, int) else None


def _rated(p):
    """(goalie, position, style, ratings + [1], stored overall, its key), None without ratings."""
    a = p.get("attributesSkater")
    goalie = not isinstance(a, dict)
    if goalie:
        a = p.get("attributesGoalie")
        if not isinstance(a, dict):
            return None
    names, pre = (GOALIE, "g_") if goalie else (SKATER, "p_")
    x = []
    for n in names:
        v = _int(a.get(pre + n))
        if v is None:
            return None
        x.append(float(v))
    x.append(1.0)
    pos, overall = _int(p.get("bio", {}).get("position")), _int(a.get(pre + "overall"))
    if pos is None or overall is None:
        return None
    style = _int(a.get(pre + "style"))
    return goalie, pos, -1 if style is None else style, x, overall, pre + "overall"


def _solve(rows):
    """Least squares X w = y (normal equations with RIDGE, Gaussian elimination with partial pivoting)."""
    n = len(rows[0][0])
    m = [[0.0] * (n + 1) for _ in range(n)]
    for x, y in rows:
        for i in range(n):
            for j in range(n):
                m[i][j] += x[i] * x[j]
            m[i][n] += x[i] * y
    for i in range(n - 1):
        m[i][i] += RIDGE * len(rows)
    for c in range(n):
        p = c
        for r in range(c + 1, n):
            if abs(m[r][c]) >= abs(m[p][c]):  # the last of equals, as Rust's max_by
                p = r
        if abs(m[p][c]) < 1e-9:
            return None
        m[c], m[p] = m[p], m[c]
        for r in range(n):
            if r != c:
                f = m[r][c] / m[c][c]
                for k in range(c, n + 1):
                    m[r][k] -= f * m[c][k]
    return [m[i][n] / m[i][i] for i in range(n)]


class Fits:
    def __init__(self, players):
        """The fits of players' overalls (those above 0) on their ratings; a group needs 3 players a rating."""
        groups = {}
        for r in filter(None, map(_rated, players)):
            goalie, pos, style, x, overall, _ = r
            if overall <= 0:
                continue
            for g in ((goalie, pos, style), (goalie, pos, None), (goalie, None, None)):
                groups.setdefault(g, []).append((x, float(overall)))
        self.fits = {}
        for g, rows in groups.items():
            if len(rows) >= 3 * len(rows[0][0]):
                w = _solve(rows)
                if w is not None:
                    self.fits[g] = w

    def overall(self, p):
        """The overall p's ratings make, None without ratings or a fit."""
        r = _rated(p)
        if r is None:
            return None
        goalie, pos, style, x, _, _ = r
        w = next((self.fits[g] for g in ((goalie, pos, style), (goalie, pos, None), (goalie, None, None))
                  if g in self.fits), None)
        if w is None:
            return None
        return min(max(round(sum(a * b for a, b in zip(w, x))), 0), MAX_OVERALL)

    def fix_stale(self, p, official=None):
        """Gives p the overall his ratings make when his stored one is more than STALE_BY away; whether it did.
        A player with official's ratings (the league's record of him) keeps the official overall's."""
        r, v = _rated(p), self.overall(p)
        if r is None or v is None or abs(v - r[4]) <= STALE_BY:
            return False
        o = _rated(official) if official is not None else None
        if o is not None and o[0] == r[0] and o[3] == r[3]:
            return False
        key = "attributesGoalie" if r[0] else "attributesSkater"
        p[key] = dict(p[key], **{r[5]: v})
        return True
