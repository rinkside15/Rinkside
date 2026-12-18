"""Username rules: the characters a name may use, and a filter that refuses names that
spell swearing, slurs, sexual or hate words.

A username is 3-15 characters (15 = the Xbox gamertag the game signs in with) of A-Z,
a-z, 0-9 and _ only: no spaces, no other symbols, no accented or look-alike Unicode
letters. It needs at least one letter, and _ can't start or end it or come twice in a
row (USERNAME_RE). The dodges left are the ones below, and each is undone before a name
is compared:

    capitals                  "FuCk"            letters compared lower-case
    digits for letters        "sh1t", "a55"     0=o 1=i/l 2=z 3=e 4=a 5=s 6=g/b 7=t 8=b 9=g
    letters for letters       "fvck", "shlt"    v=u, l=i, y=i, z=s, q=k, ph=f, vv=w
    padding                   "f_u_c_k", "f2uck" _ and digits can also be skipped
    repeats                   "fuuuuck"         a letter may repeat (but "as" isn't "ass")
    hidden inside a name      "xXbigdickXx"     words are looked for anywhere in the name
    backwards                 "kcuf", "reggin"  the worst words are looked for reversed too

Two lists: STRONG words are refused wherever they appear (only a few real words that
happen to hold one, like Scunthorpe, are let through); SHORT words are common inside
harmless words ("class", "Hancock", "grape"), so the harmless words in ALLOWED are taken
out of the name first and what is left is checked. A SHORT word also has to keep to the
pieces a name is split into by _ and capitals: "a_s_s" and "aSs" are refused, but
"Lukas_Strnad" and "DylanAllie" don't spell "ass" and "anal" across their two names.

name_problem(name) -> None for a fine name, else a message for the player.
"""

from __future__ import annotations

import functools
import re

MIN_LENGTH, MAX_LENGTH = 3, 15
# fullmatch it: with match(), "$" would let a trailing newline through.
USERNAME_RE = re.compile(rf"(?=[A-Za-z0-9_]{{{MIN_LENGTH},{MAX_LENGTH}}}\Z)"  # the characters, the length
                         r"(?=.*[A-Za-z])(?!_)(?!.*__)(?!.*_\Z)[A-Za-z0-9_]+", re.ASCII)
FORMAT_RULE = (f"username must be {MIN_LENGTH}-{MAX_LENGTH} letters, digits or _ (no spaces or other "
               "symbols), with at least one letter and no _ at the start, the end or twice in a row")

# Refused anywhere in the name.
STRONG = (
    # swearing
    "fuck", "fuk", "fuq", "fck", "motherf", "shit", "shite", "bitch", "biatch", "cunt",
    "whore", "slut", "asshole", "arsehole", "dumbass", "jackass", "fatass", "badass", "smartass",
    "kickass", "bigass", "lardass", "asshat", "assclown", "asswipe", "assface", "asslick",
    "dickhead", "dickwad", "cocksuck", "bastard", "bollock", "wank", "twat", "douche", "bullshit",
    "goddamn",
    # slurs and hate
    "nigger", "nigga", "nigg", "negro", "faggot", "fagot", "retard", "tranny",
    "trannie", "wetback", "beaner", "gook", "raghead", "towelhead", "sandnigg",
    "dyke", "hitler", "heilhit", "siegheil", "nazi", "kkk", "whitepower", "whitepride",
    "1488", "jihad", "holocaust", "genocide", "terrorist",
    # sexual
    "penis", "vagina", "pussy", "pussi", "dildo", "porn", "pr0n", "hentai", "milf", "dilf",
    "boob", "titty", "titties", "tits", "clit", "cunny", "jizz", "semen", "orgasm",
    "ejacul", "masturb", "fap", "blowjob", "handjob", "rimjob", "footjob", "deepthroat",
    "anus", "butthole", "buttplug", "scrotum", "testicle", "ballsack", "nutsack",
    "horny", "nude", "naked", "nsfw", "erection", "cumshot", "creampie", "bukkake",
    "gangbang", "threesome", "incest", "pedo", "paedo", "pedophil", "molest", "onlyfans",
    "pornhub", "xvideos", "camgirl", "stripper", "prostitut", "sexy", "secks", "seggs", "sexx",
    # self-harm
    "killyourself", "killurself", "suicide", "neckyourself",
)

# Short words that harmless words hold: refused only outside the words in ALLOWED.
SHORT = (
    "ass", "arse", "dick", "cock", "cum", "rape", "raping", "rapist", "rapey", "fag", "sex",
    "spic", "coon", "jap", "chink", "niga", "paki", "homo", "piss", "prick", "hoe", "tit",
    "cuck", "simp", "thot", "kys", "anal", "sperm", "kike", "puta", "puto", "verga", "merde",
    "putain", "scheisse",
)

# Harmless words holding a SHORT word (lower-case, as typed; leetspeak isn't let through).
ALLOWED = (
    # ass / arse
    "class", "glass", "grass", "brass", "pass", "bass", "mass", "lass", "sass", "cass", "hass",
    "assist", "assign", "assassin", "assault", "asset", "assess", "assembl", "assert", "assort",
    "assum", "assur", "associat", "assoc", "ambassad", "embarrass", "harass", "carcass",
    "kassian", "hasse", "nass", "wass", "vass", "tasse", "asson", "assad", "assan", "lukasz",
    "mazzon", "arsen", "marsei", "parse", "oarse", "jazz", "razz", "azzur",
    # dick / cock
    "dickson", "dickinson", "dickens", "dickey", "dickie", "dickerson", "benedick", "dickman",
    "jedlick", "dyck", "hancock", "hitchcock", "peacock", "babcock", "woodcock", "gamecock",
    "cockburn", "cockpit", "cocktail", "cockatoo", "cockroach", "cockney", "cocker",
    "shuttlecock", "laycock", "adcock", "alcock", "glasscock", "hiscock", "hickock", "hickcock",
    # cum
    "cucumber", "cumbe", "document", "circum", "cumming", "cummin", "cumisk", "accum", "cumul",
    "scum", "cumbia", "incumb", "succumb", "tecum", "vacuum",
    # rape
    "grap", "drap", "scrap", "trap", "crape", "therap", "rapeseed",
    # fag / sex / spic / coon / jap / chink / niga / paki / homo
    "fagan", "fagioli", "fagerl", "fagemo", "carfagn", "essex", "sussex", "middlesex", "sexton",
    "sextant", "sextet", "spice", "spicy", "spicer", "conspic", "auspic", "perspic", "raccoon",
    "racoon", "cocoon", "tycoon", "japan", "schink", "nygard", "pakkil", "pakistan",
    "analys", "analog", "canal", "banal", "danai", "vaakanai",
    "homolk",
    "homola", "homog",
    # piss / prick / hoe / tit / cuck / simp / thot / kys
    "pissarro", "prickl", "shoe", "choe", "hoek", "hoef", "hoey", "hoen", "phoenix", "phoeb",
    "oboe", "title", "titl", "tittl", "titan", "petit", "pettit", "titov", "titus", "tito", "titud",
    "titi", "stitch", "institut", "substitut", "constitut", "restitut", "quantit", "entit",
    "identit", "repetit", "competit", "partit", "appetit", "superstit", "cuckoo", "simpl",
    "simpson", "thoth", "computa", "reputa", "deputa", "amputa", "disputa", "sky", "makysh",
    "mikysk",
)

# Looked for reversed as well (others give false hits backwards: "Higgins", "Tulsa").
REVERSED = ("fuck", "shit", "cunt", "bitch", "nigger", "whore", "faggot", "penis")

# What a character of a name can stand for (letters otherwise stand for themselves). Kept
# to the look-alikes players use: wider ones (k for c, i for l) refuse real surnames.
_LOOKS = {
    "0": "o", "1": "il", "2": "z", "3": "e", "4": "a", "5": "s", "6": "gb", "7": "t",
    "8": "b", "9": "g", "v": "vu", "l": "li", "z": "zs", "q": "qk", "u": "uv", "y": "yi",
}
# Two characters typed for one letter.
_PAIRS = {"ph": "f", "vv": "w", "uu": "w", "ck": "k"}


def _skippable(ch: str) -> bool:
    return ch == "_" or ch.isdigit()


def _ends(word: str, name: str, start: int) -> set[int]:
    """Where `name` can finish spelling `word` begun at `start` (letters may stand in, repeat
    or have padding between them; the word's own doubled letters need as many in the name).
    An end can also take in repeats of the last letter ("fuckkk")."""
    n = len(name)
    ends: set[int] = set()
    first, ch = word[0], name[start]
    if first != ch and first not in _LOOKS.get(ch, ch) and _PAIRS.get(name[start:start + 2]) != first:
        return ends  # most starts: no need for the search below

    @functools.lru_cache(maxsize=None)
    def go(p: int, j: int, prev: str) -> None:
        if p == len(word):
            ends.add(j)
            if j < n and prev in _LOOKS.get(name[j], name[j]):
                go(p, j + 1, prev)
            return
        if j >= n:
            return
        ch = name[j]
        want = word[p]
        if want == ch or want in _LOOKS.get(ch, ch):
            go(p + 1, j + 1, want)
        pair = name[j:j + 2]
        if pair in _PAIRS and want == _PAIRS[pair]:
            go(p + 1, j + 2, want)
        if p > 0:  # padding or a repeat between the word's letters (not before its first)
            if _skippable(ch) or prev in _LOOKS.get(ch, ch):
                go(p, j + 1, prev)

    go(0, start, "")
    return ends


def _pieces(name: str) -> list[int]:
    """Which piece of the name each character is in: pieces are split by _ and by a capital
    after a small letter ("Lukas_Strnad", "DylanAllie"); -1 for an _."""
    piece, out = 0, []
    for j, ch in enumerate(name):
        if ch == "_":
            out.append(-1)
            piece += 1
            continue
        if j and ch.isupper() and name[j - 1].islower():
            piece += 1
        out.append(piece)
    return out


def _holds(word: str, low: str, pieces: list[int] | None = None) -> bool:
    """Is `word` spelled anywhere in `low`. With `pieces`, a spelling that runs across a
    break between pieces counts only when it begins and ends at piece edges ("a_s_s", "aSs"),
    not when it just straddles two words ("Lukas_Strnad")."""
    n = len(low)
    for start in range(n):
        ends = _ends(word, low, start)
        if not ends:
            continue
        if pieces is None:
            return True
        at_start = start == 0 or pieces[start - 1] != pieces[start]
        for end in ends:
            inside = {pieces[k] for k in range(start, end) if pieces[k] >= 0}
            if len(inside) <= 1:
                return True
            if at_start and (end == n or pieces[end] != pieces[end - 1] or not low[end].isalnum()):
                return True
    return False


# Real words holding a STRONG one (place and family names).
_STRONG_ALLOWED = (
    "scunthorpe", "penistone", "matsushita", "shiitake", "shitake", "anusha", "manus", "janus",
    "uranus", "pakistan", "nazim", "nazir", "sniggering", "pedometer", "torpedo", "speedo",
    "montenegr", "negroni", "vandyk", "swank", "clither", "semenk", "semenov", "semenya",
    "thorny", "sporn", "titsch", "gawank",
)


def _blank(low: str, allowed: tuple[str, ...]) -> str:
    """`low` with the allowed words in it blanked out ("#": no word can run through one)."""
    out = list(low)
    for good in allowed:
        at = low.find(good)
        while at >= 0:
            out[at:at + len(good)] = "#" * len(good)
            at = low.find(good, at + 1)
    return "".join(out)


@functools.lru_cache(maxsize=4096)
def bad_word(name: str) -> str | None:
    """The word a name was refused for, else None."""
    name = name or ""
    low = name.lower()
    strong = _blank(low, _STRONG_ALLOWED)
    for word in STRONG:
        if _holds(word, strong):
            return word
    backwards = low[::-1]
    for word in REVERSED:
        if _holds(word, backwards):
            return word
    short, pieces = _blank(low, ALLOWED + _STRONG_ALLOWED), _pieces(name)
    for word in SHORT:
        if _holds(word, short, pieces):
            return word
    return None


def name_problem(name: str) -> str | None:
    """None for an acceptable name, else what to tell the player."""
    if not isinstance(name, str) or not USERNAME_RE.fullmatch(name):
        return FORMAT_RULE
    if bad_word(name):
        return "that username isn't allowed; pick another"
    return None
