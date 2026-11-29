//! namefilter.py: the characters a username may use and the word filter (see that file's
//! docstring for the dodges each step undoes). A name reaches `bad_word` only after
//! `username_ok`, so it is ASCII and handled as bytes.

use std::collections::HashSet;

pub const FORMAT_RULE: &str = "username must be 3-15 letters, digits or _ (no spaces or other symbols), \
with at least one letter and no _ at the start, the end or twice in a row";

const STRONG: &[&str] = &[
    "fuck", "fuk", "fuq", "fck", "motherf", "shit", "shite", "bitch", "biatch", "cunt",
    "whore", "slut", "asshole", "arsehole", "dumbass", "jackass", "fatass", "badass", "smartass",
    "kickass", "bigass", "lardass", "asshat", "assclown", "asswipe", "assface", "asslick",
    "dickhead", "dickwad", "cocksuck", "bastard", "bollock", "wank", "twat", "douche", "bullshit",
    "goddamn",
    "nigger", "nigga", "nigg", "negro", "faggot", "fagot", "retard", "tranny",
    "trannie", "wetback", "beaner", "gook", "raghead", "towelhead", "sandnigg",
    "dyke", "hitler", "heilhit", "siegheil", "nazi", "kkk", "whitepower", "whitepride",
    "1488", "jihad", "holocaust", "genocide", "terrorist",
    "penis", "vagina", "pussy", "pussi", "dildo", "porn", "pr0n", "hentai", "milf", "dilf",
    "boob", "titty", "titties", "tits", "clit", "cunny", "jizz", "semen", "orgasm",
    "ejacul", "masturb", "fap", "blowjob", "handjob", "rimjob", "footjob", "deepthroat",
    "anus", "butthole", "buttplug", "scrotum", "testicle", "ballsack", "nutsack",
    "horny", "nude", "naked", "nsfw", "erection", "cumshot", "creampie", "bukkake",
    "gangbang", "threesome", "incest", "pedo", "paedo", "pedophil", "molest", "onlyfans",
    "pornhub", "xvideos", "camgirl", "stripper", "prostitut", "sexy", "secks", "seggs", "sexx",
    "killyourself", "killurself", "suicide", "neckyourself",
];

const SHORT: &[&str] = &[
    "ass", "arse", "dick", "cock", "cum", "rape", "raping", "rapist", "rapey", "fag", "sex",
    "spic", "coon", "jap", "chink", "niga", "paki", "homo", "piss", "prick", "hoe", "tit",
    "cuck", "simp", "thot", "kys", "anal", "sperm", "kike", "puta", "puto", "verga", "merde",
    "putain", "scheisse",
];

const ALLOWED: &[&str] = &[
    "class", "glass", "grass", "brass", "pass", "bass", "mass", "lass", "sass", "cass", "hass",
    "assist", "assign", "assassin", "assault", "asset", "assess", "assembl", "assert", "assort",
    "assum", "assur", "associat", "assoc", "ambassad", "embarrass", "harass", "carcass",
    "kassian", "hasse", "nass", "wass", "vass", "tasse", "asson", "assad", "assan", "lukasz",
    "mazzon", "arsen", "marsei", "parse", "oarse", "jazz", "razz", "azzur",
    "dickson", "dickinson", "dickens", "dickey", "dickie", "dickerson", "benedick", "dickman",
    "jedlick", "dyck", "hancock", "hitchcock", "peacock", "babcock", "woodcock", "gamecock",
    "cockburn", "cockpit", "cocktail", "cockatoo", "cockroach", "cockney", "cocker",
    "shuttlecock", "laycock", "adcock", "alcock", "glasscock", "hiscock", "hickock", "hickcock",
    "cucumber", "cumbe", "document", "circum", "cumming", "cummin", "cumisk", "accum", "cumul",
    "scum", "cumbia", "incumb", "succumb", "tecum", "vacuum",
    "grap", "drap", "scrap", "trap", "crape", "therap", "rapeseed",
    "fagan", "fagioli", "fagerl", "fagemo", "carfagn", "essex", "sussex", "middlesex", "sexton",
    "sextant", "sextet", "spice", "spicy", "spicer", "conspic", "auspic", "perspic", "raccoon",
    "racoon", "cocoon", "tycoon", "japan", "schink", "nygard", "pakkil", "pakistan",
    "analys", "analog", "canal", "banal", "danai", "vaakanai",
    "homolk",
    "homola", "homog",
    "pissarro", "prickl", "shoe", "choe", "hoek", "hoef", "hoey", "hoen", "phoenix", "phoeb",
    "oboe", "title", "titl", "tittl", "titan", "petit", "pettit", "titov", "titus", "tito", "titud",
    "titi", "stitch", "institut", "substitut", "constitut", "restitut", "quantit", "entit",
    "identit", "repetit", "competit", "partit", "appetit", "superstit", "cuckoo", "simpl",
    "simpson", "thoth", "computa", "reputa", "deputa", "amputa", "disputa", "sky", "makysh",
    "mikysk",
];

const REVERSED: &[&str] = &["fuck", "shit", "cunt", "bitch", "nigger", "whore", "faggot", "penis"];

const STRONG_ALLOWED: &[&str] = &[
    "scunthorpe", "penistone", "matsushita", "shiitake", "shitake", "anusha", "manus", "janus",
    "uranus", "pakistan", "nazim", "nazir", "sniggering", "pedometer", "torpedo", "speedo",
    "montenegr", "negroni", "vandyk", "swank", "clither", "semenk", "semenov", "semenya",
    "thorny", "sporn", "titsch", "gawank",
];

/// `_LOOKS.get(ch, ch)`: what a character can stand for.
fn looks(ch: u8) -> &'static [u8] {
    match ch {
        b'0' => b"o",
        b'1' => b"il",
        b'2' => b"z",
        b'3' => b"e",
        b'4' => b"a",
        b'5' => b"s",
        b'6' => b"gb",
        b'7' => b"t",
        b'8' => b"b",
        b'9' => b"g",
        b'v' => b"vu",
        b'l' => b"li",
        b'z' => b"zs",
        b'q' => b"qk",
        b'u' => b"uv",
        b'y' => b"yi",
        _ => std::slice::from_ref(&ALPHABET[ch as usize]),
    }
}

static ALPHABET: [u8; 256] = {
    let mut a = [0u8; 256];
    let mut i = 0;
    while i < 256 {
        a[i] = i as u8;
        i += 1;
    }
    a
};

fn stands_for(ch: u8, want: u8) -> bool {
    looks(ch).contains(&want)
}

/// `_PAIRS.get(name[j:j+2])`.
fn pair(name: &[u8], j: usize) -> Option<u8> {
    match name.get(j..j + 2)? {
        b"ph" => Some(b'f'),
        b"vv" | b"uu" => Some(b'w'),
        b"ck" => Some(b'k'),
        _ => None,
    }
}

fn skippable(ch: u8) -> bool {
    ch == b'_' || ch.is_ascii_digit()
}

/// `_ends`: where `name` can finish spelling `word` begun at `start`.
fn ends(word: &[u8], name: &[u8], start: usize) -> Vec<usize> {
    let first = word[0];
    let ch = name[start];
    if first != ch && !stands_for(ch, first) && pair(name, start) != Some(first) {
        return Vec::new();
    }
    let mut found = Vec::new();
    let mut seen = HashSet::new();
    go(word, name, 0, start, 0, &mut seen, &mut found);
    found
}

// `prev` 0 is Python's "" (nothing matched yet).
fn go(word: &[u8], name: &[u8], p: usize, j: usize, prev: u8, seen: &mut HashSet<(usize, usize, u8)>, found: &mut Vec<usize>) {
    if !seen.insert((p, j, prev)) {
        return;
    }
    let n = name.len();
    if p == word.len() {
        if !found.contains(&j) {
            found.push(j);
        }
        if j < n && stands_for(name[j], prev) {
            go(word, name, p, j + 1, prev, seen, found);
        }
        return;
    }
    if j >= n {
        return;
    }
    let ch = name[j];
    let want = word[p];
    if want == ch || stands_for(ch, want) {
        go(word, name, p + 1, j + 1, want, seen, found);
    }
    if pair(name, j) == Some(want) {
        go(word, name, p + 1, j + 2, want, seen, found);
    }
    if p > 0 && (skippable(ch) || stands_for(ch, prev)) {
        go(word, name, p, j + 1, prev, seen, found);
    }
}

/// `_pieces`: the piece of the name each character is in (-1 for an _).
fn pieces(name: &[u8]) -> Vec<i32> {
    let mut piece = 0;
    let mut out = Vec::with_capacity(name.len());
    for (j, &ch) in name.iter().enumerate() {
        if ch == b'_' {
            out.push(-1);
            piece += 1;
            continue;
        }
        if j > 0 && ch.is_ascii_uppercase() && name[j - 1].is_ascii_lowercase() {
            piece += 1;
        }
        out.push(piece);
    }
    out
}

fn holds(word: &str, low: &[u8], pieces: Option<&[i32]>) -> bool {
    let word = word.as_bytes();
    let n = low.len();
    for start in 0..n {
        let found = ends(word, low, start);
        if found.is_empty() {
            continue;
        }
        let Some(pieces) = pieces else { return true };
        let at_start = start == 0 || pieces[start - 1] != pieces[start];
        for &end in &found {
            let inside: HashSet<i32> = (start..end).map(|k| pieces[k]).filter(|p| *p >= 0).collect();
            if inside.len() <= 1 {
                return true;
            }
            if at_start && (end == n || pieces[end] != pieces[end - 1] || !low[end].is_ascii_alphanumeric()) {
                return true;
            }
        }
    }
    false
}

/// `_blank`: the allowed words in `low` overwritten with '#'.
fn blank(low: &[u8], allowed: &[&[&str]]) -> Vec<u8> {
    let mut out = low.to_vec();
    for good in allowed.iter().flat_map(|l| l.iter()) {
        let g = good.as_bytes();
        let mut at = 0;
        while let Some(i) = find(low, g, at) {
            out[i..i + g.len()].fill(b'#');
            at = i + 1;
        }
    }
    out
}

fn find(hay: &[u8], needle: &[u8], from: usize) -> Option<usize> {
    if from > hay.len() || needle.len() > hay.len() {
        return None;
    }
    (from..=hay.len() - needle.len()).find(|&i| &hay[i..i + needle.len()] == needle)
}

/// The word a name was refused for, else None.
pub fn bad_word(name: &str) -> Option<&'static str> {
    let low = name.to_ascii_lowercase().into_bytes();
    let strong = blank(&low, &[STRONG_ALLOWED]);
    if let Some(w) = STRONG.iter().find(|w| holds(w, &strong, None)) {
        return Some(w);
    }
    let backwards: Vec<u8> = low.iter().rev().copied().collect();
    if let Some(w) = REVERSED.iter().find(|w| holds(w, &backwards, None)) {
        return Some(w);
    }
    let short = blank(&low, &[ALLOWED, STRONG_ALLOWED]);
    let p = pieces(name.as_bytes());
    SHORT.iter().find(|w| holds(w, &short, Some(&p))).copied()
}

/// USERNAME_RE.fullmatch.
pub fn username_ok(name: &str) -> bool {
    let b = name.as_bytes();
    (3..=15).contains(&b.len())
        && b.iter().all(|c| c.is_ascii_alphanumeric() || *c == b'_')
        && b.iter().any(|c| c.is_ascii_alphabetic())
        && b[0] != b'_'
        && b[b.len() - 1] != b'_'
        && !name.contains("__")
}

/// `name_problem`: None for an acceptable name, else what to tell the player. `None` in is
/// a non-string username (Python's `isinstance(name, str)` check).
pub fn name_problem(name: Option<&str>) -> Option<&'static str> {
    match name {
        Some(n) if username_ok(n) => bad_word(n).map(|_| "that username isn't allowed; pick another"),
        _ => Some(FORMAT_RULE),
    }
}
