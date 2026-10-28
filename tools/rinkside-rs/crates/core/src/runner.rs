//! How a Windows program (the game, the archive unpacker) is started.
//!
//! On Windows it runs directly. On Linux it runs through Steam's Proton (the
//! newest one installed, numbered releases ahead of Experimental) or, without
//! Steam, the system `wine`. The launcher's "runner" setting can name a
//! specific `proton` script or `wine` program instead of "auto".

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
        match self {
            Runner::Native => Command::new(exe),
            Runner::Proton { proton, steam_root, .. } => {
                let mut c = Command::new(proton);
                c.arg("run").arg(exe);
                c.env("STEAM_COMPAT_DATA_PATH", paths::prefix_dir());
                c.env("STEAM_COMPAT_CLIENT_INSTALL_PATH", steam_root);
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
        }
    }
}

/// Everything usable on this machine, best first.
pub fn detect_all() -> Vec<Runner> {
    if cfg!(windows) {
        return vec![Runner::Native];
    }
    let mut found = proton_installs();
    if let Some(wine) = find_on_path("wine") {
        found.push(Runner::Wine { wine });
    }
    found
}

/// The runner for the "runner" setting: "auto" (or empty) picks the best one
/// installed; a path picks that Proton script or wine program. None when
/// nothing can run Windows programs here.
pub fn resolve(setting: &str) -> Option<Runner> {
    if cfg!(windows) {
        return Some(Runner::Native);
    }
    let setting = setting.trim();
    if !setting.is_empty() && setting != "auto" {
        let path = PathBuf::from(setting);
        if let Some(r) = detect_all().into_iter().find(|r| r.setting() == setting) {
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
    detect_all().into_iter().next()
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

fn proton_installs() -> Vec<Runner> {
    let mut found: Vec<(Vec<u32>, Runner)> = Vec::new();
    let mut seen: Vec<PathBuf> = Vec::new();
    for root in steam_roots() {
        let mut dirs: Vec<PathBuf> = library_folders(&root)
            .into_iter()
            .map(|lib| lib.join("steamapps/common"))
            .collect();
        dirs.push(root.join("compatibilitytools.d"));
        for dir in dirs {
            let Ok(entries) = std::fs::read_dir(&dir) else { continue };
            for e in entries.flatten() {
                let proton = e.path().join("proton");
                if !proton.is_file() || seen.contains(&proton) {
                    continue;
                }
                seen.push(proton.clone());
                let name = e.file_name().to_string_lossy().into_owned();
                found.push((
                    proton_rank(&name),
                    Runner::Proton { name, proton, steam_root: root.clone() },
                ));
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
    use super::proton_rank;

    #[test]
    fn newest_proton_first() {
        let mut names = vec!["Proton Experimental", "Proton 9.0 (Beta)", "Proton 11.0", "GE-Proton10-4", "Proton - Hotfix"];
        names.sort_by(|a, b| proton_rank(b).cmp(&proton_rank(a)));
        assert_eq!(names, vec!["Proton 11.0", "GE-Proton10-4", "Proton 9.0 (Beta)", "Proton Experimental", "Proton - Hotfix"]);
    }
}
