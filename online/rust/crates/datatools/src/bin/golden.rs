//! datatools-golden: runs every ported tool as Python and as `rinkside-data` on the same
//! inputs, checks the outputs are byte-identical, and measures both (wall time, CPU time,
//! peak working set, median of N runs), with the CPU the rest of the machine used meanwhile.
//! Writes out/datatools-golden/<date>/report.json and report.md.
//!
//!   datatools-golden [--game "D:\NHL Legacy\game"] [--repo <checkout>] [--python python]
//!                    [--runs 3] [--only tool,...] [--timeout 1800]
//!
//! The game folder is only read: what a tool needs is copied under out/ first.
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::Instant;

#[cfg(windows)]
mod win {
    use windows_sys::Win32::Foundation::{FILETIME, HANDLE, WAIT_TIMEOUT};
    use windows_sys::Win32::System::ProcessStatus::{K32GetProcessMemoryInfo, PROCESS_MEMORY_COUNTERS};
    use windows_sys::Win32::System::Threading::{GetProcessTimes, GetSystemTimes, WaitForSingleObject};

    fn ft(f: FILETIME) -> u64 {
        (f.dwHighDateTime as u64) << 32 | f.dwLowDateTime as u64
    }

    /// (busy, total) of all CPUs in 100 ns units since boot.
    pub fn system_times() -> (u64, u64) {
        let (mut i, mut k, mut u) = unsafe { std::mem::zeroed::<(FILETIME, FILETIME, FILETIME)>() };
        unsafe { GetSystemTimes(&mut i, &mut k, &mut u) };
        let total = ft(k) + ft(u); // kernel time includes idle
        (total - ft(i), total)
    }

    /// Waits up to `ms`; false on timeout.
    pub fn wait(h: HANDLE, ms: u32) -> bool {
        unsafe { WaitForSingleObject(h, ms) != WAIT_TIMEOUT }
    }

    /// (CPU seconds user + kernel, peak working set bytes) of a finished process.
    pub fn usage(h: HANDLE) -> (f64, u64) {
        let (mut c, mut e, mut k, mut u) = unsafe { std::mem::zeroed::<(FILETIME, FILETIME, FILETIME, FILETIME)>() };
        unsafe { GetProcessTimes(h, &mut c, &mut e, &mut k, &mut u) };
        let mut m: PROCESS_MEMORY_COUNTERS = unsafe { std::mem::zeroed() };
        m.cb = std::mem::size_of::<PROCESS_MEMORY_COUNTERS>() as u32;
        unsafe { K32GetProcessMemoryInfo(h, &mut m, m.cb) };
        ((ft(k) + ft(u)) as f64 / 1e7, m.PeakWorkingSetSize as u64)
    }
}

struct Case {
    name: &'static str,
    /// The Python script under tools/ and the rinkside-data subcommand.
    script: &'static str,
    tool: &'static str,
    /// Arguments; {in} = the case's prepared inputs, {run} = this run's folder, {repo}.
    args: Vec<String>,
    /// Folders of {in} copied into {run} before each run (the tool writes into them).
    fresh: Vec<&'static str>,
    /// The run folder names a file by the time (roster_xbox install): "ROSTER <14 digits>".
    timestamped: bool,
    /// The working folder (tunables: a copy of the repo layout they write into).
    cwd_run: bool,
}

struct Run {
    wall: f64,
    cpu: f64,
    peak: u64,
    others: f64,
    ok: bool,
    stdout: String,
    stderr: String,
}

fn main() {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    let opt = |name: &str| argv.iter().position(|a| a == name).and_then(|i| argv.get(i + 1)).cloned();
    let game = PathBuf::from(opt("--game").unwrap_or_else(|| r"D:\NHL Legacy\game".into()));
    let repo = opt("--repo").map(PathBuf::from).unwrap_or_else(find_repo);
    let python = opt("--python").unwrap_or_else(|| "python".into());
    let runs: usize = opt("--runs").map(|s| s.parse().expect("--runs")).unwrap_or(3);
    let timeout: u32 = opt("--timeout").map(|s| s.parse().expect("--timeout")).unwrap_or(1800);
    let only: Option<Vec<String>> = opt("--only").map(|s| s.split(',').map(str::to_string).collect());
    let rust = std::env::current_exe().unwrap().with_file_name(format!("rinkside-data{}", std::env::consts::EXE_SUFFIX));
    let date = chrono::Local::now().format("%Y-%m-%d").to_string();
    let base = repo.join("out").join("datatools-golden").join(&date);
    let inputs = base.join("inputs");
    // gen_import_trace reads the generated recompiled code, which a checkout may not have.
    let generated = opt("--generated").map(PathBuf::from).unwrap_or_else(|| repo.join("generated").join("default"));
    let mut skipped = Vec::new();
    let cases: Vec<Case> = cases()
        .into_iter()
        .filter(|c| only.as_ref().is_none_or(|o| o.iter().any(|n| n == c.name)))
        .filter(|c| {
            let ok = c.name != "gen_import_trace" || generated.join("nhllegacy_init.cpp").is_file();
            if !ok {
                println!("[skip] {}: no nhllegacy_init.cpp in the generated code (pass --generated <dir>)", c.name);
                skipped.push(c.name);
            }
            ok
        })
        .collect();
    std::fs::create_dir_all(&inputs).unwrap();
    for c in &cases {
        let dir = inputs.join(c.name);
        if !dir.join(".ready").exists() {
            println!("[prepare] {}", c.name);
            let _ = std::fs::remove_dir_all(&dir);
            std::fs::create_dir_all(&dir).unwrap();
            prepare(c.name, &Src { game: &game, repo: &repo, generated: &generated, python: &python }, &dir);
            std::fs::write(dir.join(".ready"), b"").unwrap();
        }
    }
    let py_version = Command::new(&python).arg("--version").output().map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string()).unwrap_or_default();
    let mut results = Vec::new();
    for (k, c) in cases.iter().enumerate() {
        println!("[{}/{}] {}", k + 1, cases.len(), c.name);
        let mut by_impl: BTreeMap<&str, Vec<Run>> = BTreeMap::new();
        for n in 1..=runs {
            for imp in ["py", "rs"] {
                let run_dir = base.join("runs").join(c.name).join(format!("{imp}-{n}"));
                let _ = std::fs::remove_dir_all(&run_dir);
                std::fs::create_dir_all(&run_dir).unwrap();
                for f in &c.fresh {
                    copy_tree(&inputs.join(c.name).join(f), &run_dir.join(f));
                }
                if c.name == "ui_patch" {
                    // A _mods file hard-linked to another game folder's: ui_patch must replace
                    // the link, not write through it (outside/linked.big has to stay as it was).
                    let outside = run_dir.join("outside").join("linked.big");
                    std::fs::create_dir_all(outside.parent().unwrap()).unwrap();
                    std::fs::write(&outside, b"another game folder's file").unwrap();
                    let target = rel(&run_dir.join("game").join("_mods"), UI_PATCH_FILES[0]);
                    std::fs::create_dir_all(target.parent().unwrap()).unwrap();
                    std::fs::hard_link(&outside, &target).unwrap();
                }
                // The cases are written with Windows separators; elsewhere they become "/".
                let fill = |s: &String| (if cfg!(windows) { s.clone() } else { sep(s) }).replace("{in}", &w(&inputs.join(c.name))).replace("{run}", &w(&run_dir)).replace("{repo}", &w(&repo));
                let args: Vec<String> = c.args.iter().map(fill).collect();
                let mut cmd = if imp == "py" {
                    let script = if c.cwd_run { run_dir.join(c.script) } else { repo.join(c.script) };
                    let mut cmd = Command::new(&python);
                    // Python writes a pipe in the locale's code page; UTF-8 makes its text comparable.
                    cmd.arg(script).env("PYTHONIOENCODING", "utf-8");
                    cmd
                } else {
                    let mut cmd = Command::new(&rust);
                    cmd.arg(c.tool);
                    cmd
                };
                cmd.args(&args).current_dir(if c.cwd_run { &run_dir } else { &repo });
                let r = measure(cmd, timeout);
                let r = Run { stdout: r.stdout.replace("\r\n", "\n").replace(&w(&run_dir), "{run}"), ..r };
                println!("  {imp}-{n}: {} wall {:.3}s cpu {:.3}s peak {:.1} MB others {:.0}%",
                         if r.ok { "ok" } else { "FAILED" }, r.wall, r.cpu, r.peak as f64 / 1048576.0, r.others);
                if !r.ok {
                    println!("{}", r.stderr.lines().rev().take(5).collect::<Vec<_>>().into_iter().rev().collect::<Vec<_>>().join("\n"));
                }
                by_impl.entry(imp).or_default().push(r);
            }
        }
        let runs_dir = base.join("runs").join(c.name);
        let tree = |name: &str| snapshot(&runs_dir.join(name), c.timestamped);
        let py = tree("py-1");
        let mut problems = diff(&py, &tree("rs-1"), "rust");
        for n in 2..=runs {
            problems.extend(diff(&py, &tree(&format!("py-{n}")), &format!("python run {n}")));
            problems.extend(diff(&py, &tree(&format!("rs-{n}")), &format!("rust run {n}")));
        }
        let (p, r) = (&by_impl["py"], &by_impl["rs"]);
        if p[0].stdout != r[0].stdout {
            problems.push(format!("stdout differs:\n--- python\n{}\n--- rust\n{}", head(&p[0].stdout), head(&r[0].stdout)));
        }
        if p.iter().chain(r.iter()).any(|x| !x.ok) {
            problems.push("a run failed (exit code or timeout)".into());
        }
        let pass = problems.is_empty();
        println!("  {} ({} files)", if pass { "PASS" } else { "FAIL" }, py.len());
        for x in &problems {
            println!("  - {}", head(x));
        }
        results.push((c, pass, py.len(), problems, stats(p), stats(r)));
    }
    write_report(&base, &date, &py_version, runs, &results, &skipped);
}

fn head(s: &str) -> String {
    s.lines().take(12).collect::<Vec<_>>().join("\n")
}

/// A path as the tools are given it: Windows separators on Windows, "/" elsewhere.
fn w(p: &Path) -> String {
    sep(&p.to_string_lossy())
}

fn sep(s: &str) -> String {
    if cfg!(windows) { s.replace('/', "\\") } else { s.replace('\\', "/") }
}

fn find_repo() -> PathBuf {
    let mut d = std::env::current_dir().unwrap();
    loop {
        if d.join("tools").join("content").join("ui_patch.py").is_file() {
            return d;
        }
        if !d.pop() {
            panic!("run from inside the repo or pass --repo");
        }
    }
}

fn s(x: &str) -> String {
    x.to_string()
}

fn cases() -> Vec<Case> {
    let case = |name, script, tool, args: &[&str], fresh: Vec<&'static str>| Case {
        name, script, tool, args: args.iter().map(|a| s(a)).collect(), fresh, timestamped: false, cwd_run: false,
    };
    let mut v = vec![
        case("ui_patch", "tools/content/ui_patch.py", "ui_patch", &["--game", "{run}\\game"], vec!["game"]),
        case("roster_pack", "tools/content/roster_pack.py", "roster_pack",
             &["--game", "{in}\\game", "--name", "Golden roster", "--out", "{run}\\rosters.nhlpack"], vec![]),
        case("art_pack", "tools/content/art_pack.py", "art_pack",
             &["--game", "{in}\\game", "--out", "{run}\\art", "--option", "golden={in}\\option"], vec![]),
        case("gmc_template", "tools/content/gmc_template.py", "gmc_template",
             &["--db", "{in}\\nhlng.db", "--meta", "{in}\\nhlng-meta.xml", "--out", "{run}\\gmc-template.json"], vec![]),
        case("roster_xbox_export", "tools/content/roster_xbox.py", "roster_xbox",
             &["export", "{repo}\\tools\\content\\data\\player_gear.SYS-DATA", "{run}\\roster.SYS-DATA"], vec![]),
        Case {
            timestamped: true,
            ..case("roster_xbox_install", "tools/content/roster_xbox.py", "roster_xbox",
                   &["install", "{repo}\\tools\\content\\data\\player_gear.SYS-DATA", "{run}\\udr", "--name", "Golden"], vec!["udr"])
        },
    ];
    // They read and write <repo>/docs: each run gets a copy of the script and its docs.
    for (name, script) in [
        ("tunables_build_schema", "tools/tunables/build_schema.py"),
        ("tunables_emit_runtime", "tools/tunables/emit_runtime.py"),
        ("tunables_merge_refined", "tools/tunables/merge_refined.py"),
        ("tunables_prep_chunks", "tools/tunables/prep_chunks.py"),
    ] {
        v.push(Case { cwd_run: true, ..case(name, script, name, &[], vec!["tools"]) });
    }
    // Script-relative too: a copy of the script and what it reads.
    v.push(Case { cwd_run: true, ..case("make_branding_wordmark", "tools/content/make_branding_wordmark.py", "make_branding_wordmark", &[], vec!["tools", "resources"]) });
    v.push(Case { cwd_run: true, ..case("gen_import_trace", "tools/codegen/gen_import_trace.py", "gen_import_trace", &[], vec!["tools", "generated", "offline", "online", "shared", "renderer", "gpu"]) });
    v
}

fn copy_file(from: &Path, to: &Path) {
    std::fs::create_dir_all(to.parent().unwrap()).unwrap();
    std::fs::copy(from, to).unwrap_or_else(|e| panic!("{}: {e}", from.display()));
}

fn copy_tree(from: &Path, to: &Path) {
    std::fs::create_dir_all(to).unwrap();
    for e in std::fs::read_dir(from).unwrap().flatten() {
        let p = e.path();
        if p.is_dir() {
            copy_tree(&p, &to.join(e.file_name()));
        } else {
            copy_file(&p, &to.join(e.file_name()));
        }
    }
}

fn files(root: &Path) -> Vec<String> {
    let mut out = Vec::new();
    let mut stack = vec![root.to_path_buf()];
    while let Some(d) = stack.pop() {
        let Ok(rd) = std::fs::read_dir(&d) else { continue };
        for e in rd.flatten() {
            let p = e.path();
            if p.is_dir() {
                stack.push(p);
            } else {
                out.push(p.strip_prefix(root).unwrap().to_string_lossy().replace('\\', "/"));
            }
        }
    }
    out.sort();
    out
}

fn rel(root: &Path, r: &str) -> PathBuf {
    let mut p = root.to_path_buf();
    p.extend(r.split('/'));
    p
}

/// Where inputs come from: the game folder (read only), the repo, the generated code.
struct Src<'a> {
    game: &'a Path,
    repo: &'a Path,
    generated: &'a Path,
    python: &'a str,
}

/// The inputs a case needs, copied under out/.
fn prepare(name: &str, src: &Src, dir: &Path) {
    let (game, repo) = (src.game, src.repo);
    let compiled = game.join("_compiled");
    let mods = game.join("_mods");
    match name {
        "ui_patch" => {
            let mut list: Vec<String> = UI_PATCH_FILES.iter().map(|s| s.to_string()).collect();
            list.push("fe/ion/external/ion_online/artassets/matchmakingcarouselicons/match_3.big".into());
            list.push("fe/ion/artassets/jerseys/customhome.big".into());
            list.push("fe/ion/artassets/jerseys/customaway.big".into());
            for f in list {
                copy_file(&rel(&compiled, &f), &rel(&dir.join("game").join("_compiled"), &f));
            }
            std::fs::create_dir_all(dir.join("game").join("_mods")).unwrap();
        }
        "roster_pack" | "art_pack" => {
            let g = dir.join("game");
            let media = |r: &str| ["fe/ion/artassets/", "rendering/", "audio/"].iter().any(|m| r.starts_with(m));
            let chosen: Vec<String> = files(&mods)
                .into_iter()
                .filter(|r| !["rosterpack.json", "artpacks.json", "art-sources.json"].contains(&r.rsplit('/').next().unwrap()))
                .filter(|r| if name == "roster_pack" { !media(r) } else { media(r) && ART_CHUNKS.iter().any(|c| art_chunk(r) == *c) })
                .collect();
            for r in &chosen {
                copy_file(&rel(&mods, r), &rel(&g.join("_mods"), r));
                for src in sources(r) {
                    if rel(&compiled, &src).is_file() {
                        copy_file(&rel(&compiled, &src), &rel(&g.join("_compiled"), &src));
                    }
                }
            }
            if name == "art_pack" {
                // The option: two of a regular chunk's jerseys (merged into it) and a sock of a
                // team the regular chunks leave out (a chunk of its own).
                let jerseys: Vec<&String> = chosen.iter().filter(|r| art_chunk(r) == "3d-jersey-010").take(2).collect();
                for r in jerseys {
                    copy_file(&rel(&mods, r), &rel(&dir.join("option"), r));
                }
                let sock = files(&mods.join("rendering").join("sock")).into_iter().find(|f| art_chunk(&format!("rendering/sock/{f}")) == "3d-sock-011").unwrap();
                let r = format!("rendering/sock/{sock}");
                copy_file(&rel(&mods, &r), &rel(&dir.join("option"), &r));
                copy_file(&rel(&compiled, &r), &rel(&g.join("_compiled"), &r));
            }
        }
        "gmc_template" => {
            copy_file(&mods.join("db").join("nhlng.db"), &dir.join("nhlng.db"));
            copy_file(&compiled.join("db").join("nhlng-meta.xml"), &dir.join("nhlng-meta.xml"));
        }
        "roster_xbox_install" => {
            for p in ["0123456789ABCDEF", "E000000000000001"] {
                std::fs::create_dir_all(dir.join("udr").join(p)).unwrap();
            }
        }
        t if t.starts_with("tunables_") => {
            let script = format!("{}.py", &t["tunables_".len()..]);
            copy_file(&repo.join("tools").join("tunables").join(&script), &dir.join("tools").join("tunables").join(&script));
            let docs = repo.join("tools").join("tunables").join("data");
            let need: &[&str] = match t {
                "tunables_build_schema" => &["tunable_values_runtime.json"],
                "tunables_emit_runtime" => &["tunables_schema.json"],
                "tunables_prep_chunks" => &["tunables_schema.json", "tunable_values_runtime.json"],
                _ => &["tunables_schema.auto.json"],
            };
            for f in need {
                copy_file(&docs.join(f), &dir.join("tools").join("tunables").join("data").join(f));
            }
            if t == "tunables_merge_refined" {
                // The refiners' chunk files are not kept in the repo, the refined schema they
                // were merged into is: its entries, 130 to a file, are those files again (one
                // file reversed with an unknown name added, for the order and skip paths).
                let code = "import json,sys,pathlib\n\
s=json.loads(pathlib.Path(sys.argv[1]).read_text(encoding='utf-8'))\n\
d=pathlib.Path(sys.argv[2]);d.mkdir(parents=True,exist_ok=True)\n\
for n,i in enumerate(range(0,len(s),130)): \
e=s[i:i+130]; e=e[::-1]+[{'name':'gNoSuchTunable','label':'x'}] if n==3 else e; \
(d/f'chunk_{n:03d}.refined.json').write_text(json.dumps({'chunk_id':n,'entries':e}),encoding='utf-8')\n";
                let mut cmd = Command::new(src.python);
                cmd.args(["-c", code]).arg(docs.join("tunables_schema.json")).arg(dir.join("tools").join("tunables").join("data").join("tunables_chunks"));
                let r = measure(cmd, 300);
                assert!(r.ok, "making the refined chunk files failed: {}", r.stderr);
            }
        }
        "make_branding_wordmark" => {
            copy_file(&repo.join("tools").join("content").join("make_branding_wordmark.py"), &dir.join("tools").join("content").join("make_branding_wordmark.py"));
            for f in ["rinkside-logo.png", "rinkside-title.png"] {
                copy_file(&repo.join("resources").join("branding").join(f), &dir.join("resources").join("branding").join(f));
            }
        }
        "gen_import_trace" => {
            copy_file(&repo.join("tools").join("codegen").join("gen_import_trace.py"), &dir.join("tools").join("codegen").join("gen_import_trace.py"));
            copy_file(&src.generated.join("nhllegacy_init.cpp"), &dir.join("generated").join("default").join("nhllegacy_init.cpp"));
            // The sources it scans for overrides (pathlib's *.c*: a name containing ".c").
            for d in ["offline", "online/client", "shared", "renderer", "gpu", "tools/replay"] {
                for f in files(&rel(repo, d)) {
                    if f.rsplit('/').next().unwrap().to_lowercase().contains(".c") {
                        copy_file(&rel(&rel(repo, d), &f), &rel(&rel(dir, d), &f));
                    }
                }
            }
        }
        _ => {}
    }
}

const UI_PATCH_FILES: [&str; 16] = [
    "fe/ion/online/screens/matchmaking/matchmakingscreen.big",
    "fe/ion/game/pods/helpers/onlinehelpers.big",
    "fe/ion/game/menus/mainmenuitems.big",
    "fe/ion/game/menus/cards/futmenuitems.big",
    "fe/ion/game/screens/playnow/01_selectteams08.big",
    "fe/ion/game/screens/cards/gamehub.big",
    "fe/ion/game/screens/online/clubs/clubcampusmenu.big",
    "fe/ion/game/screens/online/gamesetup/otp/nhlsideselectscreen.big",
    "fe/ion/game/custom/customlibrary.big",
    "fe/ion/online/screens/stats/leaderboardscreen.big",
    "fe/ion/online/components/framework.big",
    "fe/ion/online/components/stats/leaderboardcomponent.big",
    "fe/ion/ion/component/branded/carousel.big",
    "fe/ion/online/screens/rooms/roomlistscreen.big",
    "fe/ion/external/ion_online/main/zoneonlinemain.big",
    "fe/ion/external/ion_online/screens/online/lobby/room.big",
];

/// The picture chunks the art_pack check packs (a jersey, pant and sock team, logos, old and
/// new players' portraits, the menu jerseys): about 40 MB of the 650.
const ART_CHUNKS: [&str; 9] = ["3d-jersey-010", "3d-pant-010", "3d-sock-010", "3d-logo", "jerseys", "playerheads-000",
                               "playerheads-100", "playerheadssmall-100", "teamlogossmall"];

/// art_pack.chunk_of, for picking the inputs.
fn art_chunk(r: &str) -> String {
    let heads = regex::Regex::new(r"^fe/ion/artassets/(playerheads(?:small)?)/[^/]+/p(\d+)\.big$").unwrap();
    if let Some(m) = heads.captures(r) {
        return format!("{}-{:03}", &m[1], m[2].parse::<u64>().unwrap() / 400);
    }
    let kit = regex::Regex::new(r"^rendering/(jersey|pant|sock)/[a-z]+_\d+_(\d+)(?:_\d+)*(?:_[a-z]+)?\.rx2$").unwrap();
    if let Some(m) = kit.captures(r) {
        return format!("3d-{}-{:03}", &m[1], m[2].parse::<u64>().unwrap());
    }
    let parts: Vec<&str> = r.split('/').collect();
    if r.starts_with("rendering/") {
        return format!("3d-{}", parts[1]);
    }
    parts.get(3).unwrap_or(&"").to_string()
}

/// The _compiled files a _mods file may be built from: itself or roster_pack's templates.
fn sources(r: &str) -> Vec<String> {
    let mut v = vec![r.to_string(), "db/nhlng-meta.xml".into(), "fe/ion/artassets/jerseys/customhome.big".into(),
                     "fe/ion/artassets/jerseys/customaway.big".into()];
    if let Some(m) = regex::Regex::new(r"^(fe/ion/artassets/playerheads(?:small)?)/").unwrap().captures(r) {
        v.push(format!("{}/p0_4000/p100.big", &m[1]));
    }
    if let Some(m) = regex::Regex::new(r"^(fe/ion/artassets/[^/]+)/([a-z]+)\d+\.big$").unwrap().captures(r) {
        v.push(format!("{}/{}0.big", &m[1], &m[2]));
    }
    v
}

fn measure(mut cmd: Command, timeout_s: u32) -> Run {
    cmd.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    let (busy0, total0) = sys_times();
    let t0 = Instant::now();
    let mut child = cmd.spawn().expect("spawn");
    // Drain the pipes on threads so a chatty tool never blocks on a full pipe.
    let mut out = child.stdout.take().unwrap();
    let mut err = child.stderr.take().unwrap();
    let to = std::thread::spawn(move || { let mut s = Vec::new(); std::io::Read::read_to_end(&mut out, &mut s).ok(); s });
    let te = std::thread::spawn(move || { let mut s = Vec::new(); std::io::Read::read_to_end(&mut err, &mut s).ok(); s });
    let finished = wait(&child, timeout_s);
    if !finished {
        let _ = child.kill();
    }
    let status = child.wait().expect("wait");
    let wall = t0.elapsed().as_secs_f64();
    let (busy1, total1) = sys_times();
    let (cpu, peak) = usage(&child);
    let ncpu = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1) as f64;
    // Busy time of all CPUs during the run minus the tool's own, as a share of every CPU.
    let others_s = ((busy1 - busy0) as f64 / 1e7 - cpu).max(0.0);
    let span = ((total1 - total0) as f64 / 1e7).max(wall * ncpu);
    let stdout = String::from_utf8_lossy(&to.join().unwrap()).into_owned();
    let stderr = String::from_utf8_lossy(&te.join().unwrap()).into_owned();
    Run { wall, cpu, peak, others: 100.0 * others_s / span, ok: finished && status.success(), stdout, stderr }
}

#[cfg(windows)]
fn sys_times() -> (u64, u64) {
    win::system_times()
}
#[cfg(windows)]
fn wait(child: &std::process::Child, timeout_s: u32) -> bool {
    use std::os::windows::io::AsRawHandle;
    win::wait(child.as_raw_handle() as _, timeout_s.saturating_mul(1000))
}
#[cfg(windows)]
fn usage(child: &std::process::Child) -> (f64, u64) {
    use std::os::windows::io::AsRawHandle;
    win::usage(child.as_raw_handle() as _)
}

#[cfg(target_os = "linux")]
mod lin {
    use std::cell::Cell;

    thread_local! {
        /// (CPU seconds, peak RSS bytes) of the child `wait` last saw finish.
        static LAST: Cell<(f64, u64)> = const { Cell::new((0.0, 0)) };
    }

    fn tick() -> f64 {
        unsafe { libc::sysconf(libc::_SC_CLK_TCK) as f64 }
    }

    /// (busy, total) of all CPUs in 100 ns units since boot, from /proc/stat (busy: all but idle and iowait).
    pub fn system_times() -> (u64, u64) {
        let text = std::fs::read_to_string("/proc/stat").unwrap_or_default();
        let v: Vec<f64> = text.lines().next().unwrap_or("").split_whitespace().skip(1).take(8)
            .filter_map(|x| x.parse().ok()).collect();
        let total: f64 = v.iter().sum();
        let idle = v.get(3).copied().unwrap_or(0.0) + v.get(4).copied().unwrap_or(0.0);
        (((total - idle) / tick() * 1e7) as u64, (total / tick() * 1e7) as u64)
    }

    fn hwm(pid: u32) -> Option<u64> {
        let s = std::fs::read_to_string(format!("/proc/{pid}/status")).ok()?;
        let l = s.lines().find(|l| l.starts_with("VmHWM:"))?;
        Some(l.split_whitespace().nth(1)?.parse::<u64>().ok()? * 1024)
    }

    /// Waits up to `ms` without reaping the child (WNOWAIT), so its /proc entry still gives its CPU time.
    /// ponytail: peak RSS is VmHWM polled every 5 ms; a peak in the last 5 ms before exit is missed.
    /// wait4's ru_maxrss is exact but reaps the child under std's Child.
    pub fn wait(pid: u32, ms: u32) -> bool {
        let t0 = std::time::Instant::now();
        let mut peak = 0;
        loop {
            let mut info: libc::siginfo_t = unsafe { std::mem::zeroed() };
            let r = unsafe { libc::waitid(libc::P_PID, pid, &mut info, libc::WEXITED | libc::WNOHANG | libc::WNOWAIT) };
            if r == 0 && unsafe { info.si_pid() } == pid as i32 {
                // A zombie keeps utime/stime (fields 14, 15 after the name) but no memory map.
                let stat = std::fs::read_to_string(format!("/proc/{pid}/stat")).unwrap_or_default();
                let rest: Vec<f64> = stat.rsplit_once(')').map(|x| x.1).unwrap_or("").split_whitespace()
                    .map(|x| x.parse().unwrap_or(0.0)).collect();
                let cpu = (rest.get(11).copied().unwrap_or(0.0) + rest.get(12).copied().unwrap_or(0.0)) / tick();
                LAST.with(|c| c.set((cpu, peak)));
                return true;
            }
            if r != 0 || t0.elapsed().as_millis() as u64 >= ms as u64 {
                return false;
            }
            peak = peak.max(hwm(pid).unwrap_or(0));
            std::thread::sleep(std::time::Duration::from_millis(5));
        }
    }

    pub fn usage() -> (f64, u64) {
        LAST.with(|c| c.get())
    }
}
#[cfg(target_os = "linux")]
fn sys_times() -> (u64, u64) {
    lin::system_times()
}
#[cfg(target_os = "linux")]
fn wait(child: &std::process::Child, timeout_s: u32) -> bool {
    lin::wait(child.id(), timeout_s.saturating_mul(1000))
}
#[cfg(target_os = "linux")]
fn usage(_child: &std::process::Child) -> (f64, u64) {
    lin::usage()
}

/// The run folder's files and their bytes; the time in roster_xbox's names made "<time>".
fn snapshot(root: &Path, timestamped: bool) -> BTreeMap<String, Vec<u8>> {
    let re = regex::bytes::Regex::new(r"ROSTER \d{14}").unwrap();
    files(root)
        .into_iter()
        .map(|r| {
            let data = std::fs::read(rel(root, &r)).unwrap();
            if timestamped {
                let r = String::from_utf8(re.replace_all(r.as_bytes(), &b"ROSTER <time>"[..]).into_owned()).unwrap();
                (r, re.replace_all(&data, &b"ROSTER <time>"[..]).into_owned())
            } else {
                (r, data)
            }
        })
        .collect()
}

fn diff(a: &BTreeMap<String, Vec<u8>>, b: &BTreeMap<String, Vec<u8>>, who: &str) -> Vec<String> {
    let mut out = Vec::new();
    for k in a.keys().filter(|k| !b.contains_key(*k)) {
        out.push(format!("{who}: missing {k}"));
    }
    for k in b.keys().filter(|k| !a.contains_key(*k)) {
        out.push(format!("{who}: extra {k}"));
    }
    for (k, v) in a {
        if let Some(v2) = b.get(k) {
            if v != v2 {
                let at = v.iter().zip(v2).position(|(x, y)| x != y).unwrap_or(v.len().min(v2.len()));
                out.push(format!("{who}: {k} differs ({} vs {} bytes, first at byte {at})", v.len(), v2.len()));
            }
        }
    }
    out
}

struct Stats {
    wall: f64,
    cpu: f64,
    peak_mb: f64,
    others: f64,
    all: Vec<(f64, f64, f64, f64)>,
}

fn median(mut v: Vec<f64>) -> f64 {
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[v.len() / 2]
}

fn stats(runs: &[Run]) -> Stats {
    Stats {
        wall: median(runs.iter().map(|r| r.wall).collect()),
        cpu: median(runs.iter().map(|r| r.cpu).collect()),
        peak_mb: median(runs.iter().map(|r| r.peak as f64 / 1048576.0).collect()),
        others: median(runs.iter().map(|r| r.others).collect()),
        all: runs.iter().map(|r| (r.wall, r.cpu, r.peak as f64 / 1048576.0, r.others)).collect(),
    }
}

fn jstr(s: &str) -> String {
    let mut o = String::from("\"");
    for c in s.chars() {
        match c {
            '"' => o.push_str("\\\""),
            '\\' => o.push_str("\\\\"),
            '\n' => o.push_str("\\n"),
            c if (c as u32) < 0x20 => o.push_str(&format!("\\u{:04x}", c as u32)),
            c => o.push(c),
        }
    }
    o + "\""
}

type Result1<'a> = (&'a Case, bool, usize, Vec<String>, Stats, Stats);

fn write_report(base: &Path, date: &str, py_version: &str, runs: usize, results: &[Result1], skipped: &[&str]) {
    let ncpu = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1);
    let stat_json = |s: &Stats| {
        let all: Vec<String> = s.all.iter().map(|(w, c, p, o)| format!("{{\"wall_s\": {w:.4}, \"cpu_s\": {c:.4}, \"peak_mb\": {p:.2}, \"others_cpu_pct\": {o:.1}}}")).collect();
        format!("{{\"wall_s\": {:.4}, \"cpu_s\": {:.4}, \"peak_mb\": {:.2}, \"others_cpu_pct\": {:.1}, \"runs\": [{}]}}", s.wall, s.cpu, s.peak_mb, s.others, all.join(", "))
    };
    let mut j = format!("{{\n \"date\": {},\n \"logical_cpus\": {ncpu},\n \"python\": {},\n \"runs_per_tool\": {runs},\n \"note\": \"numbers are medians; others_cpu_pct is the CPU every other process used meanwhile, as a share of all CPUs\",\n \"tools\": [\n",
                        jstr(date), jstr(py_version));
    let mut md = format!("# Data tools: Python vs Rust ({date})\n\n{py_version}, {ncpu} logical CPUs, median of {runs} runs. \
\"Others\" is the CPU all other processes used during the runs (share of all CPUs): high values make the numbers provisional.\n\n\
| Tool | Golden | Files | Python wall s | Rust wall s | Speed-up | Python CPU s | Rust CPU s | Python peak MB | Rust peak MB | Others % (py/rs) |\n|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (k, (c, pass, n, problems, p, r)) in results.iter().enumerate() {
        let probs: Vec<String> = problems.iter().map(|x| jstr(x)).collect();
        j += &format!("  {{\"tool\": {}, \"pass\": {pass}, \"files\": {n}, \"problems\": [{}],\n   \"python\": {},\n   \"rust\": {}}}{}\n",
                      jstr(c.name), probs.join(", "), stat_json(p), stat_json(r), if k + 1 < results.len() { "," } else { "" });
        md += &format!("| {} | {} | {n} | {:.3} | {:.3} | {:.1}x | {:.3} | {:.3} | {:.1} | {:.1} | {:.0} / {:.0} |\n",
                       c.name, if *pass { "pass" } else { "FAIL" }, p.wall, r.wall, p.wall / r.wall.max(1e-9), p.cpu, r.cpu, p.peak_mb, r.peak_mb, p.others, r.others);
    }
    let skip: Vec<String> = skipped.iter().map(|s| jstr(s)).collect();
    j += &format!(" ],\n \"skipped\": [{}]\n}}\n", skip.join(", "));
    let passed = results.iter().filter(|r| r.1).count();
    md += &format!("\n{passed} of {} pass. \"Files\" counts every file of a run's folder compared (outputs and the inputs a tool writes beside).\n", results.len());
    if !skipped.is_empty() {
        md += &format!("Skipped (inputs missing): {}.\n", skipped.join(", "));
    }
    for (c, pass, _, problems, _, _) in results {
        if !pass {
            md += &format!("\n## {} problems\n\n```\n{}\n```\n", c.name, problems.join("\n"));
        }
    }
    std::fs::write(base.join("report.json"), j).unwrap();
    std::fs::write(base.join("report.md"), md).unwrap();
    println!("wrote {}", base.join("report.md").display());
}
