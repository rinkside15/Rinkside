//! The launcher's own log: `logs/launcher.log` in the settings folder. It records what the
//! game's log can't, because the game never got far enough to write one: the game failing to
//! start (0xC0000142 and friends), install and update errors, the launcher's window failing
//! to open. "Report a problem" sends its end with the game's log, along with the runtime
//! DLLs the game loads (`runtime_dlls`), so a player who can't start anything can still
//! report it.

use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

/// The log moves to launcher.log.1 at this size, so the two together stay small.
const MAX_BYTES: u64 = 512 * 1024;

pub fn path() -> PathBuf {
    crate::paths::config_dir().join("logs").join("launcher.log")
}

/// Adds a line, with the UTC time, to the log. Never fails: a log that can't be written
/// mustn't stop the launcher.
pub fn line(msg: impl AsRef<str>) {
    let p = path();
    if let Some(dir) = p.parent() {
        let _ = std::fs::create_dir_all(dir);
    }
    if std::fs::metadata(&p).map(|m| m.len() > MAX_BYTES).unwrap_or(false) {
        let _ = std::fs::rename(&p, p.with_extension("log.1"));
    }
    if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(&p) {
        let _ = writeln!(f, "[{}] {}", utc_now(), msg.as_ref());
    }
}

/// The last `max` bytes of the log (the previous file first when the current one is short).
pub fn tail(max: usize) -> Vec<u8> {
    let p = path();
    let mut text = std::fs::read(p.with_extension("log.1")).unwrap_or_default();
    text.extend(std::fs::read(&p).unwrap_or_default());
    if text.len() > max {
        text.drain(..text.len() - max);
    }
    text
}

/// What a report adds from the launcher's side: the system, the DLLs the game would load
/// (when it's installed) and the end of this log.
pub fn report_section(install: Option<&Path>) -> String {
    let mut out = format!("\n--- launcher ---\nlauncher {} on {}\n", env!("CARGO_PKG_VERSION"), os_version());
    if let Some(install) = install {
        out.push_str(&format!("game folder {}\nruntime DLLs:\n{}", install.display(), runtime_dlls(install)));
    }
    out.push_str("\n--- launcher.log ---\n");
    out.push_str(&String::from_utf8_lossy(&tail(256 * 1024)));
    out
}

/// "2026-11-24 18:03:07Z".
fn utc_now() -> String {
    let secs = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs()) as i64;
    let (days, rem) = (secs.div_euclid(86400), secs.rem_euclid(86400));
    // Civil date from days since 1970-01-01 (Howard Hinnant's algorithm).
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + i64::from(m <= 2);
    format!("{y:04}-{m:02}-{d:02} {:02}:{:02}:{:02}Z", rem / 3600, rem / 60 % 60, rem % 60)
}

/// What a game exit code means, for the codes a program that never started gets from
/// Windows (the loader fails before any of the game's code runs, so the game writes no log).
pub fn exit_code_text(code: u32) -> Option<&'static str> {
    Some(match code {
        0xC000_0142 => "STATUS_DLL_INIT_FAILED: a DLL the game loads failed to start",
        0xC000_0135 => "STATUS_DLL_NOT_FOUND: a DLL the game needs is missing",
        0xC000_007B => "STATUS_INVALID_IMAGE_FORMAT: a DLL the game loads is damaged or 32-bit",
        0xC000_0139 => "STATUS_ENTRYPOINT_NOT_FOUND: a DLL the game loads is too old",
        0xC000_0005 => "STATUS_ACCESS_VIOLATION: the game crashed",
        0xC000_0409 => "STATUS_STACK_BUFFER_OVERRUN: the game stopped itself after an error",
        0xC000_001D => "STATUS_ILLEGAL_INSTRUCTION: the CPU lacks an instruction the game uses",
        0xC000_00FD => "STATUS_STACK_OVERFLOW: the game crashed",
        _ => return None,
    })
}

/// Whether `code` is the loader failing before the game ran at all.
pub fn is_startup_failure(code: u32) -> bool {
    matches!(code, 0xC000_0142 | 0xC000_0135 | 0xC000_007B | 0xC000_0139)
}

/// The DLLs the game loads at start that don't come with Windows itself (the Visual C++
/// runtime, the Vulkan loader) or that a mod commonly drops beside it, and every copy of
/// each the loader could pick: the game folder first, then System32, then each PATH folder.
/// A stray old copy there is the usual cause of 0xC0000142.
pub fn runtime_dlls(install: &Path) -> String {
    const DLLS: &[&str] = &[
        "msvcp140.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll",
        "vulkan-1.dll", "d3dcompiler_47.dll", "dxgi.dll", "d3d11.dll", "d3d12.dll", "dinput8.dll",
        "winmm.dll", "version.dll",
    ];
    let mut dirs: Vec<PathBuf> = vec![install.to_path_buf()];
    if let Some(root) = std::env::var_os("SystemRoot") {
        dirs.push(PathBuf::from(root).join("System32"));
    }
    if let Some(path) = std::env::var_os("PATH") {
        dirs.extend(std::env::split_paths(&path).filter(|d| !d.as_os_str().is_empty()));
    }
    // PATH often names System32 again, in another case or with a trailing slash.
    let mut seen = std::collections::HashSet::new();
    dirs.retain(|d| seen.insert(d.to_string_lossy().trim_end_matches(['\\', '/']).to_lowercase()));
    let mut out = String::new();
    for dll in DLLS {
        for dir in &dirs {
            let p = dir.join(dll);
            if std::fs::metadata(&p).is_err() { continue; }
            out.push_str(&format!("  {dll}: {}\n", file_description(&p)));
        }
    }
    if out.is_empty() {
        out.push_str("  (none found)\n");
    }
    // Everything else in the game folder that could be loaded: leftovers from mods.
    if let Ok(entries) = std::fs::read_dir(install) {
        let mut names: Vec<String> = entries
            .flatten()
            .map(|e| e.file_name().to_string_lossy().into_owned())
            .filter(|n| n.to_ascii_lowercase().ends_with(".dll"))
            .collect();
        names.sort();
        out.push_str(&format!("  game folder DLLs: {}\n", names.join(", ")));
    }
    out
}

/// A module path, file version and size, shared by inventory and debug-event logs.
pub fn file_description(p: &Path) -> String {
    let version = file_version(p).unwrap_or_else(|| "?".into());
    let size = std::fs::metadata(p).map(|m| m.len().to_string()).unwrap_or_else(|_| "?".into());
    format!("{} (version {version}, {size} bytes)", p.display())
}

/// A Windows DLL's file version ("14.44.35112.1").
fn file_version(p: &Path) -> Option<String> {
    file_version_parts(p).map(|v| format!("{}.{}.{}.{}", v[0], v[1], v[2], v[3]))
}

/// A Windows DLL's file version: major, minor, build, revision.
#[cfg(windows)]
pub fn file_version_parts(p: &Path) -> Option<[u32; 4]> {
    use std::os::windows::ffi::OsStrExt;
    #[repr(C)]
    struct FixedFileInfo {
        signature: u32,
        struc_version: u32,
        file_version_ms: u32,
        file_version_ls: u32,
        _rest: [u32; 9],
    }
    #[link(name = "version")]
    extern "system" {
        fn GetFileVersionInfoSizeW(name: *const u16, handle: *mut u32) -> u32;
        fn GetFileVersionInfoW(name: *const u16, handle: u32, len: u32, data: *mut u8) -> i32;
        fn VerQueryValueW(block: *const u8, sub: *const u16, buf: *mut *mut u8, len: *mut u32) -> i32;
    }
    let wide: Vec<u16> = p.as_os_str().encode_wide().chain(Some(0)).collect();
    let root: Vec<u16> = "\\".encode_utf16().chain(Some(0)).collect();
    unsafe {
        let mut h = 0u32;
        let size = GetFileVersionInfoSizeW(wide.as_ptr(), &mut h);
        if size == 0 {
            return None;
        }
        let mut data = vec![0u8; size as usize];
        if GetFileVersionInfoW(wide.as_ptr(), 0, size, data.as_mut_ptr()) == 0 {
            return None;
        }
        let mut info: *mut u8 = std::ptr::null_mut();
        let mut len = 0u32;
        if VerQueryValueW(data.as_ptr(), root.as_ptr(), &mut info, &mut len) == 0
            || (len as usize) < std::mem::size_of::<FixedFileInfo>()
        {
            return None;
        }
        let f = &*(info as *const FixedFileInfo);
        if f.signature != 0xFEEF_04BD {
            return None;
        }
        Some([f.file_version_ms >> 16, f.file_version_ms & 0xFFFF, f.file_version_ls >> 16, f.file_version_ls & 0xFFFF])
    }
}

#[cfg(not(windows))]
pub fn file_version_parts(_p: &Path) -> Option<[u32; 4]> {
    None
}

/// "Windows 10.0.26200" (the real build: GetVersionEx lies to programs without a manifest).
#[cfg(windows)]
pub fn os_version() -> String {
    #[repr(C)]
    struct OsVersionInfo {
        size: u32,
        major: u32,
        minor: u32,
        build: u32,
        platform: u32,
        csd: [u16; 128],
    }
    #[link(name = "ntdll")]
    extern "system" {
        fn RtlGetVersion(info: *mut OsVersionInfo) -> i32;
    }
    let mut v = OsVersionInfo { size: std::mem::size_of::<OsVersionInfo>() as u32, major: 0, minor: 0, build: 0, platform: 0, csd: [0; 128] };
    unsafe { RtlGetVersion(&mut v) };
    format!("Windows {}.{}.{}", v.major, v.minor, v.build)
}

#[cfg(not(windows))]
pub fn os_version() -> String {
    std::env::consts::OS.to_string()
}
