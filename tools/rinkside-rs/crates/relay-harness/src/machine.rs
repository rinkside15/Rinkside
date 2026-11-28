//! What the numbers were measured on: CPU, cores, RAM, OS, .NET and rustc versions, the git
//! commit. Never the host name, user name or home paths.

use serde_json::{json, Value};
use std::path::Path;
use std::process::Command;
use std::time::{SystemTime, UNIX_EPOCH};

fn run(cmd: &str, args: &[&str]) -> String {
    Command::new(cmd).args(args).output().map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string()).unwrap_or_default()
}

/// (CPU name, cores, threads, RAM bytes, OS).
#[cfg(windows)]
fn facts() -> (Value, Value, Value, f64, String) {
    let ps = |script: &str| run("powershell", &["-NoProfile", "-NonInteractive", "-Command", script]);
    let cpu = ps("(Get-CimInstance Win32_Processor | Select-Object -First 1 Name,NumberOfCores,NumberOfLogicalProcessors | ConvertTo-Json -Compress)");
    let cpu: Value = serde_json::from_str(&cpu).unwrap_or(Value::Null);
    let ram = ps("(Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory").parse::<f64>().unwrap_or(0.0);
    let os = ps("$o = Get-CimInstance Win32_OperatingSystem; \"$($o.Caption) $($o.Version)\"");
    (json!(cpu["Name"].as_str().map(|s| s.trim())), cpu["NumberOfCores"].clone(), cpu["NumberOfLogicalProcessors"].clone(), ram, os)
}

/// (CPU name, cores, threads, RAM bytes, OS) from /proc and /etc/os-release.
#[cfg(not(windows))]
fn facts() -> (Value, Value, Value, f64, String) {
    let cpuinfo = std::fs::read_to_string("/proc/cpuinfo").unwrap_or_default();
    let field = |l: &str| l.split(':').nth(1).unwrap_or("").trim().to_string();
    let name = cpuinfo.lines().find(|l| l.starts_with("model name")).map(field);
    let threads = cpuinfo.lines().filter(|l| l.starts_with("processor")).count();
    // Distinct (physical id, core id) pairs; a VM may list neither, then cores = threads.
    let (mut cores, mut phys) = (std::collections::HashSet::new(), String::new());
    for l in cpuinfo.lines() {
        if l.starts_with("physical id") {
            phys = field(l);
        } else if l.starts_with("core id") {
            cores.insert((phys.clone(), field(l)));
        }
    }
    let ram = std::fs::read_to_string("/proc/meminfo").unwrap_or_default().lines()
        .find(|l| l.starts_with("MemTotal:")).and_then(|l| l.split_whitespace().nth(1)).and_then(|k| k.parse::<f64>().ok())
        .unwrap_or(0.0) * 1024.0;
    let os = std::fs::read_to_string("/etc/os-release").unwrap_or_default().lines()
        .find(|l| l.starts_with("PRETTY_NAME=")).map(|l| l[12..].trim_matches('"').to_string()).unwrap_or_else(|| "Linux".into());
    (json!(name), json!(if cores.is_empty() { threads } else { cores.len() }), json!(threads), ram, os)
}

pub fn info(relay: Option<&Path>) -> Value {
    let (cpu, cores, threads, ram, os) = facts();
    let runtimes: Vec<String> = run("dotnet", &["--list-runtimes"]).lines().filter(|l| l.starts_with("Microsoft.NETCore.App 8.")).map(|l| l.split_whitespace().nth(1).unwrap_or("").to_string()).collect();
    let commit = run("git", &["rev-parse", "--short=12", "HEAD"]);
    let dirty = !run("git", &["status", "--porcelain", "--untracked-files=no"]).is_empty();
    json!({
        "cpu": cpu,
        "cores": cores,
        "threads": threads,
        "ram_gb": (ram / 1e9 * 10.0).round() / 10.0,
        "os": os,
        "dotnet_sdk": run("dotnet", &["--version"]),
        "dotnet_runtime_net8": runtimes.last(),
        "rustc": run("rustc", &["--version"]),
        "git_commit": commit,
        "git_dirty": dirty,
        "relay_file": relay.and_then(|p| p.file_name()).and_then(|n| n.to_str()),
        "measured_utc": utc_stamp(),
    })
}

/// yyyyMMdd-HHmmss, UTC.
pub fn utc_stamp() -> String {
    let s = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_secs() as i64;
    let (days, rem) = (s.div_euclid(86400), s.rem_euclid(86400));
    // Days to civil date (Howard Hinnant's algorithm).
    let z = days + 719468;
    let era = z.div_euclid(146097);
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + if m <= 2 { 1 } else { 0 };
    format!("{y:04}{m:02}{d:02}-{:02}{:02}{:02}", rem / 3600, rem % 3600 / 60, rem % 60)
}
