//! How a Windows program (the game, the archive unpacker) is started.
//!
//! On Windows it runs directly. On Linux it runs through Steam's Proton (the
//! newest one installed, numbered releases ahead of Experimental) or, without
//! Steam, the system `wine`. The launcher's "runner" setting can name a
//! specific Proton (its folder or `proton` script) or `wine` program instead
//! of "auto". Protons are looked for in Steam's folders, the system-wide
//! compatibilitytools.d folders (Arch's proton-cachyos, for example), the
//! folders in STEAM_EXTRA_COMPAT_TOOLS_PATHS, and the "Proton folder" setting.

use std::path::{Path, PathBuf};
use std::process::Command;

use crate::paths;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Runner {
    /// Windows: run the program itself.
    Native,
    /// A Proton install: `proton` is its launch script, `steam_root` the Steam
    /// folder it belongs to (Proton needs it to find the Steam runtime).
    Proton { name: String, proton: PathBuf, steam_root: PathBuf },
    Wine { wine: PathBuf },
}

impl Runner {
    /// What the Settings page shows.
    pub fn label(&self) -> String {
        match self {
            Runner::Native => "Windows".into(),
            Runner::Proton { name, .. } => name.clone(),
            Runner::Wine { wine } => format!("Wine ({})", wine.display()),
        }
    }

    /// The value stored in the "runner" setting to pick this one.
    pub fn setting(&self) -> String {
        match self {
            Runner::Native => "auto".into(),
            Runner::Proton { proton, .. } => proton.to_string_lossy().into_owned(),
            Runner::Wine { wine } => wine.to_string_lossy().into_owned(),
        }
    }

    /// A command that runs the Windows program `exe` with this runner. The
    /// caller adds the arguments (as the program should see them: use
    /// `paths::guest_path` for paths), environment and working folder.
    pub fn command(&self, exe: &Path) -> Command {
        let mut cmd = match self {
            Runner::Native => Command::new(exe),
            Runner::Proton { proton, steam_root, .. } => {
                let mut c = Command::new(proton);
                c.arg("run").arg(exe);
                c.env("STEAM_COMPAT_DATA_PATH", paths::prefix_dir());
                if !steam_root.as_os_str().is_empty() {
                    c.env("STEAM_COMPAT_CLIENT_INSTALL_PATH", steam_root);
                }
                c
            }
            Runner::Wine { wine } => {
                let mut c = Command::new(wine);
                c.arg(exe);
                c.env("WINEPREFIX", paths::prefix_dir().join("pfx"));
                // No "install Mono/Gecko?" dialogs on the first start.
                c.env("WINEDLLOVERRIDES", "mscoree,mshtml=");
                c
            }
        };
        crate::launch::outside_appimage(&mut cmd);
        cmd
    }
}

/// Everything usable on this machine, best first. `proton_dir` is the
/// "Proton folder" setting: one Proton, or a folder of them ("" for none).
pub fn detect_all(proton_dir: &str) -> Vec<Runner> {
    if cfg!(windows) {
        return vec![Runner::Native];
    }
    let mut found = proton_installs(proton_dir);
    if let Some(wine) = find_on_path("wine") {
        found.push(Runner::Wine { wine });
    }
    found
}

/// The runner for the "runner" setting: "auto" (or empty) picks the best one
/// installed; a path picks that Proton (folder or script) or wine program.
/// None when nothing can run Windows programs here.
pub fn resolve(setting: &str, proton_dir: &str) -> Option<Runner> {
    if cfg!(windows) {
        return Some(Runner::Native);
    }
    let setting = setting.trim();
    if !setting.is_empty() && setting != "auto" {
        let mut path = expand_home(setting);
        if path.is_dir() && path.join("proton").is_file() {
            path = path.join("proton");
        }
        let setting = path.to_string_lossy().into_owned();
        if let Some(r) = detect_all(proton_dir).into_iter().find(|r| r.setting() == setting) {
            return Some(r);
        }
        if path.is_file() {
            if path.file_name().map(|n| n == "proton").unwrap_or(false) {
                let name = path
                    .parent()
                    .and_then(Path::file_name)
                    .map(|n| n.to_string_lossy().into_owned())
                    .unwrap_or_else(|| "Proton".into());
                let steam_root = steam_roots().into_iter().next().unwrap_or_default();
                return Some(Runner::Proton { name, proton: path, steam_root });
            }
            return Some(Runner::Wine { wine: path });
        }
    }
    detect_all(proton_dir).into_iter().next()
}

/// Steam folders on this machine (native, Debian package, Flatpak).
fn steam_roots() -> Vec<PathBuf> {
    let Some(home) = dirs::home_dir() else { return Vec::new() };
    let mut roots: Vec<PathBuf> = Vec::new();
    for rel in [
        ".steam/root",
        ".steam/steam",
        ".local/share/Steam",
        ".steam/debian-installation",
        ".var/app/com.valvesoftware.Steam/data/Steam",
    ] {
        let p = home.join(rel);
        if !p.join("steamapps").is_dir() {
            continue;
        }
        let canonical = std::fs::canonicalize(&p).unwrap_or(p);
        if !roots.contains(&canonical) {
            roots.push(canonical);
        }
    }
    roots
}

/// Library folders a Steam root lists in steamapps/libraryfolders.vdf (games
/// on other drives), the root itself first.
fn library_folders(root: &Path) -> Vec<PathBuf> {
    let mut libs = vec![root.to_path_buf()];
    if let Ok(vdf) = std::fs::read_to_string(root.join("steamapps/libraryfolders.vdf")) {
        for line in vdf.lines() {
            let parts: Vec<&str> = line.split('"').collect();
            // \t\t"path"\t\t"/mnt/games/SteamLibrary"
            if parts.len() >= 4 && parts[1] == "path" {
                let p = PathBuf::from(parts[3].replace("\\\\", "\\"));
                if !libs.contains(&p) {
                    libs.push(p);
                }
            }
        }
    }
    libs
}

/// Folders outside Steam that hold Protons, each a folder of Proton folders:
/// the system-wide ones distribution packages install into, and Steam's own
/// STEAM_EXTRA_COMPAT_TOOLS_PATHS list.
fn system_tool_dirs() -> Vec<PathBuf> {
    let mut dirs = vec![
        PathBuf::from("/usr/share/steam/compatibilitytools.d"),
        PathBuf::from("/usr/local/share/steam/compatibilitytools.d"),
    ];
    if let Some(extra) = std::env::var_os("STEAM_EXTRA_COMPAT_TOOLS_PATHS") {
        dirs.extend(std::env::split_paths(&extra).filter(|p| !p.as_os_str().is_empty()));
    }
    dirs
}

/// A typed path with a leading `~` meaning the home folder.
fn expand_home(path: &str) -> PathBuf {
    if path == "~" || path.starts_with("~/") {
        if let Some(home) = dirs::home_dir() {
            return home.join(path[1..].trim_start_matches('/'));
        }
    }
    PathBuf::from(path)
}

/// Proton folders: `dir` itself when it is one, else the ones inside it.
fn protons_in(dir: &Path) -> Vec<PathBuf> {
    if dir.join("proton").is_file() {
        return vec![dir.to_path_buf()];
    }
    let Ok(entries) = std::fs::read_dir(dir) else { return Vec::new() };
    entries.flatten().map(|e| e.path()).filter(|p| p.join("proton").is_file()).collect()
}

fn proton_installs(proton_dir: &str) -> Vec<Runner> {
    let mut found: Vec<(Vec<u32>, Runner)> = Vec::new();
    let mut seen: Vec<PathBuf> = Vec::new();
    let mut add = |folder: PathBuf, steam_root: &Path| {
        let proton = folder.join("proton");
        let key = std::fs::canonicalize(&proton).unwrap_or_else(|_| proton.clone());
        if seen.contains(&key) {
            return;
        }
        seen.push(key);
        let name = folder.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| "Proton".into());
        found.push((proton_rank(&name), Runner::Proton { name, proton, steam_root: steam_root.to_path_buf() }));
    };
    let roots = steam_roots();
    // The setting first, so a Proton it names keeps its place among equals.
    let own = proton_dir.trim();
    let mut outside: Vec<PathBuf> = Vec::new();
    if !own.is_empty() {
        outside.push(expand_home(own));
    }
    outside.extend(system_tool_dirs());
    // Protons outside Steam still use its runtime when Steam is installed.
    let first_root = roots.first().cloned().unwrap_or_default();
    for dir in &outside {
        for folder in protons_in(dir) {
            add(folder, &first_root);
        }
    }
    for root in &roots {
        let mut dirs: Vec<PathBuf> = library_folders(root)
            .into_iter()
            .map(|lib| lib.join("steamapps/common"))
            .collect();
        dirs.push(root.join("compatibilitytools.d"));
        for dir in dirs {
            let Ok(entries) = std::fs::read_dir(&dir) else { continue };
            for e in entries.flatten() {
                if e.path().join("proton").is_file() {
                    add(e.path(), root);
                }
            }
        }
    }
    // Highest version first; same version keeps discovery order.
    found.sort_by(|a, b| b.0.cmp(&a.0));
    found.into_iter().map(|(_, r)| r).collect()
}

/// Sort key for a Proton folder name: its version numbers ("Proton 11.0" ->
/// [11, 0], "GE-Proton10-4" -> [10, 4]). Experimental ranks below every
/// numbered release, and other names lowest.
fn proton_rank(name: &str) -> Vec<u32> {
    if name.contains("Experimental") {
        return vec![1];
    }
    let numbers: Vec<u32> = name
        .split(|c: char| !c.is_ascii_digit())
        .filter(|s| !s.is_empty())
        .filter_map(|s| s.parse().ok())
        .collect();
    if numbers.is_empty() {
        return vec![0];
    }
    let mut key = vec![2];
    key.extend(numbers);
    key
}

fn find_on_path(program: &str) -> Option<PathBuf> {
    let path = std::env::var_os("PATH")?;
    std::env::split_paths(&path).map(|d| d.join(program)).find(|p| p.is_file())
}

#[cfg(test)]
mod tests {
    use super::{expand_home, proton_rank, protons_in};

    #[test]
    fn tilde_is_home() {
        let home = dirs::home_dir().unwrap();
        assert_eq!(expand_home("~/protons"), home.join("protons"));
        assert_eq!(expand_home("/opt/protons"), std::path::PathBuf::from("/opt/protons"));
    }

    #[test]
    fn proton_folder_or_folder_of_protons() {
        let tmp = std::env::temp_dir().join(format!("rinkside-protons-{}", std::process::id()));
        let one = tmp.join("proton-cachyos");
        std::fs::create_dir_all(&one).unwrap();
        std::fs::write(one.join("proton"), "").unwrap();
        std::fs::create_dir_all(tmp.join("not-a-proton")).unwrap();
        assert_eq!(protons_in(&one), vec![one.clone()]);
        assert_eq!(protons_in(&tmp), vec![one.clone()]);
        assert!(protons_in(&tmp.join("missing")).is_empty());
        let _ = std::fs::remove_dir_all(&tmp);
    }

    #[test]
    fn newest_proton_first() {
        let mut names = vec!["Proton Experimental", "Proton 9.0 (Beta)", "Proton 11.0", "GE-Proton10-4", "Proton - Hotfix"];
        names.sort_by(|a, b| proton_rank(b).cmp(&proton_rank(a)));
        assert_eq!(names, vec!["Proton 11.0", "GE-Proton10-4", "Proton 9.0 (Beta)", "Proton Experimental", "Proton - Hotfix"]);
    }
}
