//! Starts the Blaze server under test as a child process: its own folder with a written
//! `zamboni-config.yml`, free loopback ports, the database off unless given, and a Windows job object
//! (Linux: its own process group, and SIGKILL when the harness dies) so the process dies with the
//! harness however the harness ends.

use std::fs;
use std::io;
use std::net::{Ipv4Addr, SocketAddr, TcpListener, TcpStream};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::time::{Duration, Instant};

pub struct Settings {
    /// Extra YAML lines (keys of ZamboniConfig) after the harness's own; `Provider.Key: value` lines
    /// go to the local provider's file instead.
    pub extra: Vec<String>,
    pub match_server: Option<SocketAddr>,
    pub redirector: bool,
    /// The game server provider in Blaze's process (StartLocalGameServerProvider), handing out
    /// relay ports [start, end); its `game-server-provider-config.yml` is written too.
    pub local_provider: Option<(u16, u16)>,
    /// DatabaseConnectionString (Npgsql format); None: empty, the database off.
    pub db: Option<String>,
}

pub struct Blaze {
    pub child: Child,
    pub dir: PathBuf,
    pub ip: Ipv4Addr,
    pub core: SocketAddr,
    pub redirector: Option<SocketAddr>,
    pub api: String,
    /// NodeLinkPort (listened on only with `ProviderLink: NodeLink`).
    pub node_link: SocketAddr,
    /// Spawn to core port and API both answering.
    pub startup: Duration,
    _job: Job,
}

/// A free TCP port on `ip` (closed again: another process could take it before Blaze does), never one
/// handed out before in this run: closed, it can come back for another address, and two Blazes started
/// in parallel then clash (seen on Linux: one's ApiServerPort on 0.0.0.0 was the other's core port).
fn free_port(ip: Ipv4Addr) -> io::Result<u16> {
    static GIVEN: std::sync::Mutex<std::collections::BTreeSet<u16>> = std::sync::Mutex::new(std::collections::BTreeSet::new());
    loop {
        let p = TcpListener::bind((ip, 0))?.local_addr()?.port();
        if GIVEN.lock().unwrap().insert(p) {
            return Ok(p);
        }
    }
}

/// A loopback address of its own (127.0.0.x), so the fixed redirector port 42124 clashes with no
/// other Blaze on this PC. Windows answers on all of 127.0.0.0/8.
fn free_loopback() -> io::Result<Ipv4Addr> {
    for x in 0..200u32 {
        let seed = (std::process::id() + x * 7919) % 200;
        let ip = Ipv4Addr::new(127, 0, 0, 30 + seed as u8);
        if TcpListener::bind((ip, 42124)).is_ok() {
            return Ok(ip);
        }
    }
    Err(io::Error::new(io::ErrorKind::AddrInUse, "no loopback address with port 42124 free"))
}

impl Blaze {
    pub fn start(exe: &Path, dir: &Path, s: &Settings) -> io::Result<Blaze> {
        fs::create_dir_all(dir)?;
        let ip = free_loopback()?;
        let core = free_port(ip)?;
        let api = free_port(Ipv4Addr::UNSPECIFIED)?;
        let callback = free_port(Ipv4Addr::UNSPECIFIED)?;
        let node = free_port(ip)?;
        // Nothing listens here: Blaze's start-up reset of its game server provider fails fast.
        let provider = free_port(Ipv4Addr::LOCALHOST)?;
        let local = s.local_provider.is_some();
        let mut yaml = vec![
            format!("CoreServerIp: {ip}"),
            format!("CoreServerPort: {core}"),
            format!("ListenIp: {ip}"),
            "LogLevel: Info".into(),
            // Empty: the connection fails at once and Blaze runs with the database off.
            format!("DatabaseConnectionString: '{}'", s.db.as_deref().unwrap_or("")),
            format!("HostRedirectorInstance: {}", s.redirector),
            format!("ApiServerPort: '{api}'"),
            "CertPath: no-certificate.pfx".into(),
            format!("CoreServerZProtocolPort: {callback}"),
            format!("NodeLinkPort: {node}"),
            "ZamboniTopology: PeerHosted".into(),
            // The checks pick each game's topology with ZamboniTopology: not every mode on a game server.
            "VersusOnGameServer: false".into(),
            format!("StartLocalGameServerProvider: {local}"),
            "ResultQueuePath: ''".into(),
            "GameServerProviders:".into(),
            "  this:".into(),
            format!("    Ip: {ip}"),
            "    PingSitePort: 17502".into(),
            format!("    ZProtocolPort: {provider}"),
        ];
        if let Some(m) = s.match_server {
            yaml.push(format!("MatchServerUrl: http://{m}"));
            yaml.push("MatchServerKey: harness-key".into());
        }
        // An extra line replaces the harness's own line for its key (YAML takes a key once).
        let key = |l: &String| l.split(':').next().unwrap_or("").to_string();
        let (provider_extra, extra): (Vec<&String>, Vec<&String>) = s.extra.iter().partition(|l| l.starts_with("Provider."));
        let replaced: Vec<String> = extra.iter().filter(|l| !l.starts_with(' ')).map(|l| key(l)).collect();
        yaml.retain(|l| l.starts_with(' ') || !replaced.contains(&key(l)));
        yaml.extend(extra.into_iter().cloned());
        fs::write(dir.join("zamboni-config.yml"), yaml.join("\n") + "\n")?;
        if let Some((start, end)) = s.local_provider {
            // The provider's own file (ZamboniGameServerProvider's GameServerProviderConfig): Blaze
            // reaches it on loopback, and its relays' address is loopback too.
            let mut lines = vec!["MatchmakingServers:".to_string(), "- 127.0.0.1".into(), "PublicIp: 127.0.0.1".into(),
                format!("ZProtocolPort: {provider}"), format!("PortRangeStart: {start}"), format!("PortRangeEnd: {end}")];
            // A "Provider.<key>" setting replaces its default (YAML refuses a key twice).
            let own: Vec<String> = provider_extra.iter().map(|l| l["Provider.".len()..].to_string()).collect();
            lines.retain(|l| l.starts_with('-') || l.ends_with(':') || !own.iter().any(|o| key(o) == key(l)));
            lines.extend(own);
            fs::write(dir.join("game-server-provider-config.yml"), lines.join("\n") + "\n")?;
        }

        let start = Instant::now();
        let mut cmd = Command::new(exe);
        cmd.current_dir(dir)
            .stdin(Stdio::null())
            .stdout(fs::File::create(dir.join("blaze.log"))?)
            .stderr(fs::File::create(dir.join("blaze.err.log"))?)
            .env("DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "1")
            // Relays Blaze starts inherit this: loopback only, so Windows asks no firewall question per build.
            .env("NHL_DEDICATED_BIND", "127.0.0.1")
            .env_remove("NHL_TEST_CORE_HOST");
        let (child, job) = Job::spawn(&mut cmd)?;
        let mut blaze = Blaze {
            child,
            dir: dir.to_path_buf(),
            ip,
            core: SocketAddr::from((ip, core)),
            redirector: s.redirector.then(|| SocketAddr::from((ip, 42124))),
            api: format!("http://127.0.0.1:{api}/nhl14"),
            node_link: SocketAddr::from((ip, node)),
            startup: Duration::ZERO,
            _job: job,
        };
        blaze.wait_ready(Duration::from_secs(60))?;
        blaze.startup = start.elapsed();
        Ok(blaze)
    }

    fn wait_ready(&mut self, timeout: Duration) -> io::Result<()> {
        let deadline = Instant::now() + timeout;
        let up = |a: &SocketAddr| TcpStream::connect_timeout(a, Duration::from_millis(200)).is_ok();
        while Instant::now() < deadline {
            if let Some(status) = self.child.try_wait()? {
                return Err(io::Error::other(format!("Blaze exited during start-up ({status}); see {}", self.dir.display())));
            }
            let api_up = ureq::get(&format!("{}/status", self.api)).timeout(Duration::from_millis(500)).call().is_ok();
            if up(&self.core) && api_up && self.redirector.as_ref().is_none_or(up) {
                return Ok(());
            }
            std::thread::sleep(Duration::from_millis(20));
        }
        Err(io::Error::new(io::ErrorKind::TimedOut, format!("Blaze not ready after {timeout:?}; see {}", self.dir.display())))
    }

    pub fn log(&self) -> String {
        fs::read_to_string(self.dir.join("blaze.log")).unwrap_or_default()
    }

    /// Exit status if it has exited, waiting at most `timeout`.
    pub fn exited_within(&mut self, timeout: Duration) -> Option<std::process::ExitStatus> {
        let deadline = Instant::now() + timeout;
        loop {
            if let Ok(Some(s)) = self.child.try_wait() {
                return Some(s);
            }
            if Instant::now() >= deadline {
                return None;
            }
            std::thread::sleep(Duration::from_millis(50));
        }
    }
}

impl Drop for Blaze {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

/// A job object that kills its processes when the harness exits, even if it crashes.
#[cfg(windows)]
pub struct Job(windows_sys::Win32::Foundation::HANDLE);

#[cfg(windows)]
impl Job {
    pub fn spawn(cmd: &mut Command) -> io::Result<(Child, Job)> {
        let child = cmd.spawn()?;
        let job = Job::adopt(&child)?;
        Ok((child, job))
    }

    fn adopt(child: &Child) -> io::Result<Job> {
        use std::os::windows::io::AsRawHandle;
        use windows_sys::Win32::System::JobObjects::*;
        unsafe {
            let job = CreateJobObjectW(std::ptr::null(), std::ptr::null());
            if job.is_null() {
                return Err(io::Error::last_os_error());
            }
            let mut info: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = std::mem::zeroed();
            info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info as *const _ as *const _,
                std::mem::size_of_val(&info) as u32) == 0
                || AssignProcessToJobObject(job, child.as_raw_handle() as _) == 0
            {
                let e = io::Error::last_os_error();
                windows_sys::Win32::Foundation::CloseHandle(job);
                return Err(e);
            }
            Ok(Job(job))
        }
    }
}

#[cfg(windows)]
impl Drop for Job {
    fn drop(&mut self) {
        unsafe { windows_sys::Win32::Foundation::CloseHandle(self.0) };
    }
}

/// Linux: the child leads a process group of its own, so the relays it starts go with it when the
/// harness drops it; and gets SIGKILL when the harness dies (PR_SET_PDEATHSIG: when the thread
/// that spawned it ends, which is never before the harness drops it).
#[cfg(unix)]
pub struct Job(libc::pid_t);

#[cfg(unix)]
impl Job {
    pub fn spawn(cmd: &mut Command) -> io::Result<(Child, Job)> {
        use std::os::unix::process::CommandExt;
        cmd.process_group(0);
        unsafe {
            cmd.pre_exec(|| {
                libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL);
                Ok(())
            });
        }
        let child = cmd.spawn()?;
        let pgid = child.id() as libc::pid_t;
        Ok((child, Job(pgid)))
    }
}

#[cfg(unix)]
impl Drop for Job {
    fn drop(&mut self) {
        unsafe { libc::kill(-self.0, libc::SIGKILL) };
    }
}

const EXE: &str = if cfg!(windows) { "blazeserver.exe" } else { "blazeserver" };

/// blazeserver.exe: `--blaze`, else $RINKSIDE_BLAZE, else the usual build outputs.
pub fn find_exe(arg: Option<&str>, repo: &Path) -> io::Result<PathBuf> {
    let mut candidates: Vec<PathBuf> = arg.map(PathBuf::from).into_iter()
        .chain(std::env::var_os("RINKSIDE_BLAZE").map(PathBuf::from)).collect();
    for cfg in ["Release", "Debug"] {
        candidates.push(repo.join(format!("online/blazeserver/bin/{cfg}/net8.0/{EXE}")));
    }
    // The artifacts layout of a build through a junction folder beside the repo (UseArtifactsOutput).
    if let Some(parent) = repo.parent() {
        candidates.push(parent.join("artifacts/bin/BlazeServer/release").join(EXE));
    }
    for c in candidates {
        let c = if c.is_dir() { c.join(EXE) } else { c };
        if c.is_file() {
            return Ok(c);
        }
    }
    Err(io::Error::new(io::ErrorKind::NotFound, format!("{EXE} not found: build online/blazeserver and pass --blaze <exe>")))
}
