//! Downloading and installing RinkSide: the release archive the server serves
//! (tools/deploy/publish_update.ps1) is unpacked into the chosen folder, over
//! an older copy, then shortcuts are added.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};

use rinkside_core::{http, paths};

/// The community server Setup downloads from.
fn server() -> &'static str {
    option_env!("RINKSIDE_SERVER").unwrap_or(rinkside_core::config::DEFAULT_SERVER)
}

/// The release download's path on the server, for this system.
fn download_path() -> &'static str {
    if cfg!(windows) {
        "/updates/download/RinkSide.zip"
    } else {
        "/updates/download/RinkSide-linux.tar.gz"
    }
}

/// Where RinkSide goes unless the player picks another folder.
pub fn default_folder() -> PathBuf {
    if cfg!(windows) {
        dirs::data_local_dir().unwrap_or_default().join("Programs").join("RinkSide")
    } else {
        dirs::data_dir().unwrap_or_default().join("RinkSide").join("app")
    }
}

/// A folder picked with Browse: RinkSide gets its own folder inside it, unless
/// it already is one.
pub fn folder_for_pick(picked: &Path) -> PathBuf {
    let named = picked.file_name().map(|n| n.to_string_lossy().eq_ignore_ascii_case("RinkSide")).unwrap_or(false);
    if named || picked.join(paths::launcher_name()).is_file() {
        picked.to_path_buf()
    } else {
        picked.join("RinkSide")
    }
}

/// Where Setup remembers the install (so running it again offers to open it).
fn record_file() -> PathBuf {
    paths::config_dir().join("setup.json")
}

pub fn installed_launcher() -> Option<PathBuf> {
    let text = std::fs::read_to_string(record_file()).ok()?;
    let v: serde_json::Value = serde_json::from_str(&text).ok()?;
    let launcher = PathBuf::from(v.get("install_dir")?.as_str()?).join(paths::launcher_name());
    launcher.is_file().then_some(launcher).or_else(|| {
        // Installed by the older setup, which always used the default folder.
        let old = default_folder().join(paths::launcher_name());
        old.is_file().then_some(old)
    })
}

fn remember(dir: &Path) {
    let v = serde_json::json!({"install_dir": dir.to_string_lossy()});
    let _ = std::fs::write(record_file(), v.to_string());
}

pub struct Progress {
    /// Thousandths.
    pub done: AtomicU32,
    pub unpacking: AtomicBool,
    pub cancel: AtomicBool,
}

impl Default for Progress {
    fn default() -> Self {
        Self { done: AtomicU32::new(0), unpacking: AtomicBool::new(false), cancel: AtomicBool::new(false) }
    }
}

pub struct Options {
    pub dir: PathBuf,
    pub desktop_shortcut: bool,
    pub menu_shortcut: bool,
}

/// Downloads and installs; the launcher's path, or what went wrong.
pub fn install(opts: &Options, progress: &Progress) -> Result<PathBuf, String> {
    // The server only has Windows and Linux releases.
    if cfg!(target_os = "macos") {
        return Err("RinkSide Setup isn't available on a Mac yet. Mac support is coming soon.".into());
    }
    // Writable before downloading 100+ MB.
    std::fs::create_dir_all(&opts.dir).map_err(|e| cant_write(&opts.dir, &e))?;
    let probe = opts.dir.join(".rinkside-write-test");
    std::fs::write(&probe, b"").map_err(|e| cant_write(&opts.dir, &e))?;
    let _ = std::fs::remove_file(&probe);

    // A fresh, randomly named folder only this user can open (removed when
    // done): nobody else on the machine can plant files in the download.
    let work = tempfile::Builder::new()
        .prefix("RinkSide-Setup-")
        .tempdir()
        .map_err(|e| format!("Couldn't make a folder for the download: {e}"))?;
    std::fs::create_dir(work.path().join("unpacked")).map_err(|e| e.to_string())?;
    let launcher = download_and_copy(opts, progress, work.path())?;
    remember(&opts.dir);
    if opts.desktop_shortcut || opts.menu_shortcut {
        add_shortcuts(&launcher, opts.desktop_shortcut, opts.menu_shortcut);
    }
    Ok(launcher)
}

fn cant_write(dir: &Path, e: &std::io::Error) -> String {
    format!("Couldn't write to {} ({e}). Pick a folder you own, for example in your user folder", dir.display())
}

fn download_and_copy(opts: &Options, progress: &Progress, work: &Path) -> Result<PathBuf, String> {
    let archive = work.join("release");
    {
        let mut file = std::fs::File::create(&archive).map_err(|e| format!("Couldn't save the download: {e}"))?;
        // Resumes after a dropped or stalled connection rather than failing the install.
        let got = http::download_resuming(
            server(),
            download_path(),
            "",
            &mut file,
            &mut |done, total| {
                if total > 0 {
                    progress.done.store((done.min(total) * 900 / total) as u32, Ordering::Relaxed);
                }
            },
            &|| progress.cancel.load(Ordering::Relaxed),
        );
        if !got.ok() {
            return Err(match got.status {
                0 if got.error == "cancelled" => got.error,
                0 => format!(
                    "Couldn't download RinkSide from {} ({}). Check your internet connection and try again",
                    rinkside_core::config::shown_host(server()),
                    got.error
                ),
                code => format!("The server has no release to download right now (HTTP {code})"),
            });
        }
    }
    progress.unpacking.store(true, Ordering::Relaxed);
    progress.done.store(920, Ordering::Relaxed);
    let unpacked = work.join("unpacked");
    unpack(&archive, &unpacked)?;

    // The archive holds one folder (RinkSide-<version>) with the launcher.
    let root = find_launcher_dir(&unpacked).ok_or_else(|| format!("The download doesn't hold {}", paths::launcher_name()))?;
    copy_tree(&root, &opts.dir).map_err(|e| {
        format!("Couldn't copy RinkSide into {} ({e}). Is it running? Close it and try again", opts.dir.display())
    })?;
    progress.done.store(1000, Ordering::Relaxed);
    Ok(opts.dir.join(paths::launcher_name()))
}

fn unpack(archive: &Path, into: &Path) -> Result<(), String> {
    let file = std::fs::File::open(archive).map_err(|e| e.to_string())?;
    let damaged = |e: &dyn std::fmt::Display| format!("Couldn't unpack the download ({e}); try again");
    if cfg!(windows) {
        let mut zip = zip::ZipArchive::new(file).map_err(|e| damaged(&e))?;
        zip.extract(into).map_err(|e| damaged(&e))
    } else {
        let mut tar = tar::Archive::new(flate2::read::GzDecoder::new(file));
        tar.set_preserve_permissions(true);
        tar.unpack(into).map_err(|e| damaged(&e))
    }
}

fn find_launcher_dir(dir: &Path) -> Option<PathBuf> {
    if dir.join(paths::launcher_name()).is_file() {
        return Some(dir.to_path_buf());
    }
    std::fs::read_dir(dir).ok()?.flatten().filter(|e| e.path().is_dir()).find_map(|e| find_launcher_dir(&e.path()))
}

fn copy_tree(from: &Path, to: &Path) -> std::io::Result<()> {
    std::fs::create_dir_all(to)?;
    for e in std::fs::read_dir(from)? {
        let e = e?;
        let target = to.join(e.file_name());
        if e.file_type()?.is_dir() {
            copy_tree(&e.path(), &target)?;
        } else {
            std::fs::copy(e.path(), &target)?;
        }
    }
    Ok(())
}

#[cfg(windows)]
fn add_shortcuts(launcher: &Path, desktop: bool, menu: bool) {
    let mut places = Vec::new();
    if desktop {
        places.extend(dirs::desktop_dir());
    }
    if menu {
        places.extend(dirs::data_dir().map(|d| d.join("Microsoft").join("Windows").join("Start Menu").join("Programs")));
    }
    for dir in places {
        if let Ok(mut link) = mslnk::ShellLink::new(launcher) {
            link.set_working_dir(launcher.parent().map(|p| p.to_string_lossy().into_owned()));
            link.set_name(Some("RinkSide - NHL Legacy online".into()));
            let _ = link.create_lnk(dir.join("RinkSide.lnk"));
        }
    }
}

#[cfg(not(windows))]
fn add_shortcuts(launcher: &Path, desktop: bool, menu: bool) {
    use std::os::unix::fs::PermissionsExt;
    // The icon beside the launcher, for the menu entry.
    let icon = launcher.with_file_name("rinkside.png");
    let _ = std::fs::write(&icon, include_bytes!("../icons/icon.png"));
    let quote = |p: &Path| format!("\"{}\"", p.to_string_lossy().replace('"', "\\\""));
    let entry = format!(
        "[Desktop Entry]\nType=Application\nName=RinkSide\nComment=NHL Legacy online\nExec={}\nPath={}\nIcon={}\nTerminal=false\nCategories=Game;\n",
        quote(launcher),
        launcher.parent().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default(),
        icon.to_string_lossy()
    );
    let mut places = Vec::new();
    if menu {
        places.extend(dirs::data_dir().map(|d| d.join("applications")));
    }
    if desktop {
        places.extend(dirs::desktop_dir());
    }
    for dir in places {
        let _ = std::fs::create_dir_all(&dir);
        let file = dir.join("rinkside.desktop");
        if std::fs::write(&file, &entry).is_ok() {
            let _ = std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o755));
        }
    }
}
