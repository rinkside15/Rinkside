//! The benchmark's database: the Python server makes the schema once, then rows go in directly
//! with SQLite. Cached under out/match-harness/seed/ and copied fresh for every server run, so
//! both implementations start from the same data.

use crate::server::{Impl, Opts, Server, PW};
use crate::util::{repo_root, Fail, R};
use rusqlite::params;
use sha2::{Digest, Sha256};
use std::path::PathBuf;

pub const ACCOUNTS: usize = 5000;
pub const MATCHES: usize = 20000;
pub const CLUBS: usize = 40;
pub const CLUB_GAMES: usize = 500;
const VERSION: &str = "v1";

/// Account `i` (1-based): its username and its session token (seeded, so signed-in
/// workloads skip scrypt).
pub fn name(i: usize) -> String {
    format!("user_{i}")
}
pub fn token(i: usize) -> String {
    format!("bench-session-token-{i:05}")
}

/// A small deterministic generator: the same seed data on every machine.
struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }
    fn below(&mut self, n: u64) -> u64 {
        self.next() % n
    }
}

/// The seeded database's path (made on first use).
pub fn seeded_db() -> R<PathBuf> {
    let dir = repo_root().join("out/match-harness/seed");
    let path = dir.join(format!("seed-{VERSION}.db"));
    if path.is_file() {
        return Ok(path);
    }
    std::fs::create_dir_all(&dir)?;
    eprintln!("bench: seeding {} accounts, {} matches (once; cached in {})", ACCOUNTS, MATCHES, dir.display());
    // The schema, as the Python server makes it (production settings: no test knobs).
    let work = dir.join("schema");
    let _ = std::fs::remove_dir_all(&work);
    let mut s = Server::start(&Impl::python()?, Opts::production().in_dir(&work))?;
    s.stop();
    let db = work.join("t.db");
    fill(&db)?;
    let tmp = dir.join(format!("seed-{VERSION}.db.tmp"));
    std::fs::copy(&db, &tmp)?;
    std::fs::rename(&tmp, &path)?;
    let _ = std::fs::remove_dir_all(&work);
    Ok(path)
}

/// Real scrypt hashes of PW under production cost, as Accounts._hash_password makes them.
fn password_hashes() -> R<Vec<(Vec<u8>, Vec<u8>)>> {
    let code = format!("import hashlib,os\nfor _ in range(8):\n s=os.urandom(16)\n \
                        print(s.hex(), hashlib.scrypt({PW:?}.encode(), salt=s, n=2**14, r=8, p=1, dklen=32).hex())");
    let out = std::process::Command::new(crate::util::PYTHON).args(["-c", &code]).output()?;
    let text = String::from_utf8_lossy(&out.stdout).to_string();
    let v: Vec<(Vec<u8>, Vec<u8>)> = text.lines().filter_map(|l| {
        let (a, b) = l.split_once(' ')?;
        Some((hex::decode(a).ok()?, hex::decode(b).ok()?))
    }).collect();
    if v.len() != 8 {
        return Err(Fail(format!("password hashes: {text}")));
    }
    Ok(v)
}

fn fill(db: &std::path::Path) -> R {
    let hashes = password_hashes()?;
    let mut c = rusqlite::Connection::open(db)?;
    let tx = c.transaction()?;
    let now = crate::util::now_unix();
    let mut rng = Rng(0x9E37_79B9_7F4A_7C15);
    {
        let mut user = tx.prepare("INSERT INTO users (id, username, pw_salt, pw_hash, created) VALUES (?, ?, ?, ?, ?)")?;
        let mut session = tx.prepare("INSERT INTO sessions (token_hash, user_id, expires) VALUES (?, ?, ?)")?;
        for i in 1..=ACCOUNTS {
            let (salt, hash) = &hashes[i % hashes.len()];
            user.execute(params![i as i64, name(i), salt, hash, now - 86400.0 * (rng.below(365) as f64)])?;
            let th = Sha256::digest(token(i).as_bytes()).to_vec();
            session.execute(params![th, i as i64, now + 3650.0 * 86400.0])?;
        }
        // Friends: each of the first 2000 accounts with the next five (both rows), plus a request.
        let mut friend = tx.prepare("INSERT OR IGNORE INTO friends (user_id, friend_id, accepted, created) VALUES (?, ?, ?, ?)")?;
        for i in 1..=2000i64 {
            for k in 1..=5 {
                let j = (i - 1 + k) % 2000 + 1;
                friend.execute(params![i, j, 1, now])?;
                friend.execute(params![j, i, 1, now])?;
            }
            friend.execute(params![i, 2000 + i, 0, now])?;
        }
        // Matches over 90 days, oldest first, Elo counted as Records does for ranked ones.
        let mut ratings = vec![1000.0f64; ACCOUNTS + 1];
        #[derive(Default, Clone)]
        struct St { games: i64, wins: i64, losses: i64, draws: i64, gf: i64, ga: i64 }
        let mut st = vec![St::default(); ACCOUNTS + 1];
        let mut m = tx.prepare("INSERT INTO matches (id, mode, host_id, guest_id, created, status, host_score, guest_score, \
                                reported_at, resolved_at, host_elo_change, guest_elo_change, host_elo_after, guest_elo_after) \
                                VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)")?;
        for n in 0..MATCHES {
            let h = 1 + rng.below(3000) as usize;
            let mut g = 1 + rng.below(3000) as usize;
            if g == h {
                g = h % 3000 + 1;
            }
            let ranked = rng.below(10) < 7;
            let status = if rng.below(20) == 0 { "voided" } else { "confirmed" };
            let (hs, gs) = (rng.below(7) as i64, rng.below(7) as i64);
            let created = now - 90.0 * 86400.0 + n as f64 * (90.0 * 86400.0 / MATCHES as f64);
            let (mut hc, mut gc, mut ha, mut ga) = (None, None, None, None);
            if ranked && status == "confirmed" {
                let e = 1.0 / (1.0 + 10f64.powf((ratings[g] - ratings[h]) / 400.0));
                let s = if hs > gs { 1.0 } else if hs < gs { 0.0 } else { 0.5 };
                let d = 32.0 * (s - e);
                ratings[h] += d;
                ratings[g] -= d;
                (hc, gc, ha, ga) = (Some(d), Some(-d), Some(ratings[h]), Some(ratings[g]));
                for (p, f, a) in [(h, hs, gs), (g, gs, hs)] {
                    let x = &mut st[p];
                    x.games += 1;
                    x.gf += f;
                    x.ga += a;
                    match f.cmp(&a) {
                        std::cmp::Ordering::Greater => x.wins += 1,
                        std::cmp::Ordering::Less => x.losses += 1,
                        std::cmp::Ordering::Equal => x.draws += 1,
                    }
                }
            }
            m.execute(params![format!("00000000-0000-4000-8000-{n:012}"), if ranked { "ranked_versus" } else { "versus" },
                              h as i64, g as i64, created, status, hs, gs, created + 600.0, created + 600.0, hc, gc, ha, ga])?;
        }
        let mut s = tx.prepare("INSERT INTO stats (user_id, rating, games, wins, losses, draws, goals_for, goals_against, \
                                ranked_games) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)")?;
        for (i, x) in st.iter().enumerate().skip(1) {
            if x.games > 0 {
                s.execute(params![i as i64, ratings[i], x.games, x.wins, x.losses, x.draws, x.gf, x.ga, x.games])?;
            }
        }
        // EASHL clubs and their finished games.
        #[derive(Default, Clone)]
        struct Club { w: i64, l: i64, otl: i64, gf: i64, ga: i64 }
        let mut clubs = vec![Club::default(); CLUBS + 1];
        let mut game = tx.prepare("INSERT INTO eashl_games (id, home_id, home_name, home_score, away_id, away_name, away_score, \
                                   overtime, created) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)")?;
        for n in 0..CLUB_GAMES {
            let a = 1 + rng.below(CLUBS as u64) as usize;
            let b = a % CLUBS + 1;
            let (sa, mut sb) = (rng.below(6) as i64, rng.below(6) as i64);
            if sa == sb {
                sb += 1;
            }
            let ot = rng.below(5) == 0;
            let (win, lose) = if sa > sb { (a, b) } else { (b, a) };
            clubs[win].w += 1;
            if ot { clubs[lose].otl += 1 } else { clubs[lose].l += 1 }
            clubs[a].gf += sa;
            clubs[a].ga += sb;
            clubs[b].gf += sb;
            clubs[b].ga += sa;
            game.execute(params![format!("club-game-{n}"), a as i64, format!("Club {a}"), sa, b as i64, format!("Club {b}"), sb,
                                 ot as i64, now - (CLUB_GAMES - n) as f64 * 3600.0])?;
        }
        let mut club = tx.prepare("INSERT INTO eashl_clubs (id, name, wins, losses, otl, goals_for, goals_against, last_played) \
                                   VALUES (?, ?, ?, ?, ?, ?, ?, ?)")?;
        for (i, x) in clubs.iter().enumerate().skip(1) {
            club.execute(params![i as i64, format!("Club {i}"), x.w, x.l, x.otl, x.gf, x.ga, now - 3600.0])?;
        }
    }
    tx.commit()?;
    Ok(())
}
