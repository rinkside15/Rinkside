//! rinkside-match-harness: black-box conformance checks and benchmarks for the match server.
//!
//!   conformance --impl python|rust [--exe PATH] [--out DIR] [--jobs N] [--only TEXT]
//!   bench       --impl python|rust [--exe PATH] [--out DIR] [--quick] [--only WORKLOAD]
//!   compare A.json B.json
//!
//! The server runs as child processes started with its CLI flags only, on 127.0.0.1.

mod check;
mod checks;
mod compare;
mod http;
mod machine;
mod proc;
mod server;
mod udp;
mod util;
#[cfg(feature = "bench")]
mod bench;
#[cfg(feature = "bench")]
mod sampler;

use server::Impl;
use std::path::PathBuf;
use std::time::Instant;

struct Args {
    cmd: String,
    imp: String,
    exe: Option<PathBuf>,
    out: Option<PathBuf>,
    jobs: usize,
    only: Vec<String>,
    quick: bool,
    rest: Vec<String>,
}

fn parse() -> Result<Args, String> {
    let mut it = std::env::args().skip(1);
    let cmd = it.next().ok_or(USAGE)?;
    let mut a = Args { cmd, imp: String::new(), exe: None, out: None, jobs: 6, only: Vec::new(), quick: false, rest: Vec::new() };
    while let Some(x) = it.next() {
        let mut val = || it.next().ok_or(format!("{x} needs a value"));
        match x.as_str() {
            "--impl" => a.imp = val()?,
            "--exe" => a.exe = Some(PathBuf::from(val()?)),
            "--out" => a.out = Some(PathBuf::from(val()?)),
            "--jobs" => a.jobs = val()?.parse().map_err(|_| "--jobs takes a number")?,
            "--only" => a.only.push(val()?),
            "--quick" => a.quick = true,
            _ if x.starts_with("--") => return Err(format!("unknown flag {x}\n{USAGE}")),
            _ => a.rest.push(x),
        }
    }
    Ok(a)
}

const USAGE: &str = "usage:\n  rinkside-match-harness conformance --impl python|rust [--exe PATH] [--out DIR] [--jobs N] [--only TEXT]\n  \
rinkside-match-harness bench --impl python|rust [--exe PATH] [--out DIR] [--quick]\n  rinkside-match-harness compare A.json B.json";

fn out_dir(a: &Args, what: &str) -> PathBuf {
    // Absolute: servers run in the repo root, so a relative --db would point elsewhere.
    let dir = a.out.clone().unwrap_or_else(|| {
        let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs();
        util::repo_root().join("out/match-harness").join(format!("{what}-{}-{stamp}", a.imp))
    });
    std::path::absolute(&dir).unwrap_or(dir)
}

fn main() {
    let a = match parse() {
        Ok(a) => a,
        Err(e) => {
            eprintln!("{e}");
            std::process::exit(2);
        }
    };
    let code = match a.cmd.as_str() {
        "conformance" => conformance(&a),
        "bench" => bench_cmd(&a),
        "compare" if a.rest.len() == 2 => compare::run(&a.rest[0], &a.rest[1]).map(|_| 0).map_err(|e| e.0),
        _ => Err(USAGE.to_string()),
    };
    match code {
        Ok(c) => std::process::exit(c),
        Err(e) => {
            eprintln!("error: {e}");
            std::process::exit(2);
        }
    }
}

fn conformance(a: &Args) -> Result<i32, String> {
    let imp = Impl::by_name(&a.imp, a.exe.clone()).map_err(|e| e.0)?;
    // The other implementation, for the mixed checks (production swaps them one at a time).
    // MATCH_HARNESS_OTHER=python runs the mixed checks against Python on both sides: a
    // self-test of those checks before a second implementation exists.
    let other = match (imp.kind, std::env::var("MATCH_HARNESS_OTHER").as_deref()) {
        (_, Ok("python")) => Impl::python().ok(),
        (server::Kind::Python, _) => Impl::rust(a.exe.clone()).ok(),
        (server::Kind::Rust, _) => Impl::python().ok(),
    };
    let out = out_dir(a, "conformance");
    server::set_out(out.clone());
    let mut list = checks::all();
    if !a.only.is_empty() {
        list.retain(|c| a.only.iter().any(|o| c.name.contains(o.as_str())));
    }
    eprintln!("conformance: {} checks against {} ({} at a time); other impl: {}; out {}",
              list.len(), imp.name(), a.jobs, other.as_ref().map(|o| o.name()).unwrap_or("none"), out.display());
    let t0 = Instant::now();
    let outcomes = check::run_all(list, &imp, other.as_ref(), a.jobs);
    let ids = check::python_test_ids(&util::repo_root());
    check::write_reports(&out, &imp, other.as_ref(), &outcomes, &checks::not_black_box(), &ids, t0.elapsed().as_secs_f64())
        .map_err(|e| e.0)?;
    let failed = outcomes.iter().filter(|o| o.status == "fail").count();
    eprintln!("conformance: {} passed, {failed} failed, {} skipped; reports in {}",
              outcomes.iter().filter(|o| o.status == "pass").count(),
              outcomes.iter().filter(|o| o.status == "skip").count(), out.display());
    if failed == 0 {
        // Servers' folders of a clean run hold nothing worth keeping.
        let _ = std::fs::remove_dir_all(out.join("servers"));
    }
    Ok(if failed == 0 { 0 } else { 1 })
}

#[cfg(feature = "bench")]
fn bench_cmd(a: &Args) -> Result<i32, String> {
    let imp = Impl::by_name(&a.imp, a.exe.clone()).map_err(|e| e.0)?;
    let out = out_dir(a, "bench");
    server::set_out(out.clone());
    bench::run(&imp, &out, a.quick, &a.only).map(|_| 0).map_err(|e| e.0)
}

#[cfg(not(feature = "bench"))]
fn bench_cmd(_: &Args) -> Result<i32, String> {
    Err("built without the bench feature".into())
}
