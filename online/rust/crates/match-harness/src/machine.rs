//! What machine a run was on. Deliberately no host name, user name or home paths.

use serde_json::{json, Value};
use std::process::Command;

fn run(program: &str, args: &[&str]) -> String {
    Command::new(program).args(args).current_dir(crate::util::repo_root()).output()
        .map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string()).unwrap_or_default()
}

pub fn git_commit() -> String {
    run("git", &["rev-parse", "--short=12", "HEAD"])
}

pub fn info() -> Value {
    let cores = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(0);
    json!({
        "cpu": cpu_model(), "logical_cores": cores, "ram_gb": (ram_bytes() as f64 / (1u64 << 30) as f64 * 10.0).round() / 10.0,
        "os": os_name(), "python": run(crate::util::PYTHON, &["--version"]), "rustc": run("rustc", &["--version"]),
        "commit": git_commit(), "dirty": !run("git", &["status", "--porcelain", "--untracked-files=no"]).is_empty(),
    })
}

#[cfg(windows)]
fn cpu_model() -> String {
    let out = run("reg", &["query", r"HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0", "/v", "ProcessorNameString"]);
    out.lines().find_map(|l| l.split("REG_SZ").nth(1)).map(|s| s.trim().to_string()).unwrap_or_default()
}

#[cfg(not(windows))]
fn cpu_model() -> String {
    std::fs::read_to_string("/proc/cpuinfo").unwrap_or_default().lines()
        .find(|l| l.starts_with("model name")).and_then(|l| l.split(':').nth(1)).unwrap_or("").trim().to_string()
}

#[cfg(windows)]
fn ram_bytes() -> u64 {
    use windows_sys::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};
    unsafe {
        let mut m: MEMORYSTATUSEX = std::mem::zeroed();
        m.dwLength = std::mem::size_of::<MEMORYSTATUSEX>() as u32;
        if GlobalMemoryStatusEx(&mut m) != 0 { m.ullTotalPhys } else { 0 }
    }
}

#[cfg(not(windows))]
fn ram_bytes() -> u64 {
    std::fs::read_to_string("/proc/meminfo").unwrap_or_default().lines()
        .find(|l| l.starts_with("MemTotal:")).and_then(|l| l.split_whitespace().nth(1)).and_then(|k| k.parse::<u64>().ok())
        .unwrap_or(0) * 1024
}

#[cfg(windows)]
fn os_name() -> String {
    let ver = run("cmd", &["/c", "ver"]);
    if ver.is_empty() { "Windows".into() } else { ver }
}

#[cfg(not(windows))]
fn os_name() -> String {
    std::fs::read_to_string("/etc/os-release").unwrap_or_default().lines()
        .find(|l| l.starts_with("PRETTY_NAME=")).map(|l| l[12..].trim_matches('"').to_string())
        .unwrap_or_else(|| "Linux".into())
}
