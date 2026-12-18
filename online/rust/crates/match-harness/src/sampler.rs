//! Samples one process (the server under test) every 100 ms: CPU time (user + kernel), working
//! set / RSS and private bytes, with peaks. Also the harness's own CPU and the whole machine's
//! busy CPU time, so the CPU other processes used during a workload can be reported.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

#[derive(Clone, Copy, Debug, Default)]
pub struct Snap {
    /// User + kernel CPU seconds since the process started.
    pub cpu_s: f64,
    /// Working set (Windows) / RSS (Linux), bytes.
    pub ws: u64,
    /// Private bytes (Windows PrivateUsage) / anonymous RSS (Linux RssAnon), bytes.
    pub private: u64,
}

#[derive(Default)]
struct State {
    last: Snap,
    peak_ws: u64,
    peak_private: u64,
}

/// A thread sampling `pid` every 100 ms until dropped.
pub struct Sampler {
    state: Arc<Mutex<State>>,
    stop: Arc<AtomicBool>,
    pid: u32,
}

impl Sampler {
    pub fn start(pid: u32) -> Sampler {
        let state = Arc::new(Mutex::new(State::default()));
        let stop = Arc::new(AtomicBool::new(false));
        let (st, sp) = (state.clone(), stop.clone());
        std::thread::spawn(move || {
            while !sp.load(Ordering::SeqCst) {
                if let Some(s) = snap(pid) {
                    let mut g = st.lock().unwrap();
                    g.last = s;
                    g.peak_ws = g.peak_ws.max(s.ws);
                    g.peak_private = g.peak_private.max(s.private);
                }
                std::thread::sleep(Duration::from_millis(100));
            }
        });
        Sampler { state, stop, pid }
    }

    /// A fresh reading now (also folded into the peaks).
    pub fn now(&self) -> Snap {
        let s = snap(self.pid).unwrap_or_else(|| self.state.lock().unwrap().last);
        let mut g = self.state.lock().unwrap();
        g.peak_ws = g.peak_ws.max(s.ws);
        g.peak_private = g.peak_private.max(s.private);
        s
    }

    /// Peaks since the last reset: (working set, private) bytes.
    pub fn peaks(&self) -> (u64, u64) {
        let g = self.state.lock().unwrap();
        (g.peak_ws, g.peak_private)
    }

    pub fn reset_peaks(&self) {
        let s = self.now();
        let mut g = self.state.lock().unwrap();
        g.peak_ws = s.ws;
        g.peak_private = s.private;
    }
}

impl Drop for Sampler {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::SeqCst);
    }
}

/// The harness's own CPU seconds.
pub fn self_cpu() -> f64 {
    snap(std::process::id()).map(|s| s.cpu_s).unwrap_or(0.0)
}

/// Whole-machine (busy CPU seconds, all-core capacity seconds) since boot; deltas give use.
pub fn machine() -> (f64, f64) {
    machine_times()
}

#[cfg(windows)]
pub fn snap(pid: u32) -> Option<Snap> {
    use windows_sys::Win32::Foundation::{CloseHandle, FILETIME};
    use windows_sys::Win32::System::ProcessStatus::{GetProcessMemoryInfo, PROCESS_MEMORY_COUNTERS, PROCESS_MEMORY_COUNTERS_EX};
    use windows_sys::Win32::System::Threading::{GetProcessTimes, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_VM_READ};
    unsafe {
        let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, 0, pid);
        if h.is_null() {
            return None;
        }
        let z = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
        let (mut c, mut e, mut k, mut u) = (z, z, z, z);
        let mut m: PROCESS_MEMORY_COUNTERS_EX = std::mem::zeroed();
        m.cb = std::mem::size_of::<PROCESS_MEMORY_COUNTERS_EX>() as u32;
        let ok = GetProcessTimes(h, &mut c, &mut e, &mut k, &mut u) != 0
            && GetProcessMemoryInfo(h, &mut m as *mut _ as *mut PROCESS_MEMORY_COUNTERS, m.cb) != 0;
        CloseHandle(h);
        ok.then(|| Snap { cpu_s: (ft(&k) + ft(&u)) as f64 / 1e7, ws: m.WorkingSetSize as u64, private: m.PrivateUsage as u64 })
    }
}

#[cfg(windows)]
fn ft(t: &windows_sys::Win32::Foundation::FILETIME) -> u64 {
    ((t.dwHighDateTime as u64) << 32) | t.dwLowDateTime as u64
}

#[cfg(windows)]
fn machine_times() -> (f64, f64) {
    use windows_sys::Win32::Foundation::FILETIME;
    use windows_sys::Win32::System::Threading::GetSystemTimes;
    let z = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
    let (mut idle, mut kernel, mut user) = (z, z, z);
    unsafe {
        if GetSystemTimes(&mut idle, &mut kernel, &mut user) == 0 {
            return (0.0, 0.0);
        }
    }
    // Kernel time includes idle time; both are summed over all cores.
    let total = (ft(&kernel) + ft(&user)) as f64 / 1e7;
    (total - ft(&idle) as f64 / 1e7, total)
}

#[cfg(unix)]
pub fn snap(pid: u32) -> Option<Snap> {
    let stat = std::fs::read_to_string(format!("/proc/{pid}/stat")).ok()?;
    // Fields after the ")" that ends the command name: utime is field 14, stime 15 (1-based).
    let rest: Vec<&str> = stat.rsplit_once(')')?.1.split_whitespace().collect();
    let tick = unsafe { libc::sysconf(libc::_SC_CLK_TCK) } as f64;
    let cpu_s = (rest.get(11)?.parse::<f64>().ok()? + rest.get(12)?.parse::<f64>().ok()?) / tick;
    let status = std::fs::read_to_string(format!("/proc/{pid}/status")).ok()?;
    let kb = |key: &str| status.lines().find(|l| l.starts_with(key))
        .and_then(|l| l.split_whitespace().nth(1)).and_then(|v| v.parse::<u64>().ok()).unwrap_or(0) * 1024;
    Some(Snap { cpu_s, ws: kb("VmRSS:"), private: kb("RssAnon:") })
}

#[cfg(unix)]
fn machine_times() -> (f64, f64) {
    let text = std::fs::read_to_string("/proc/stat").unwrap_or_default();
    let v: Vec<f64> = text.lines().next().unwrap_or("").split_whitespace().skip(1)
        .filter_map(|x| x.parse().ok()).collect();
    let tick = unsafe { libc::sysconf(libc::_SC_CLK_TCK) } as f64;
    // user nice system idle iowait irq softirq steal ...: busy is all but idle and iowait.
    let total: f64 = v.iter().take(8).sum();
    let idle = v.get(3).copied().unwrap_or(0.0) + v.get(4).copied().unwrap_or(0.0);
    ((total - idle) / tick, total / tick)
}
