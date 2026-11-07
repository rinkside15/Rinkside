//! Where RinkSide keeps things.
//!
//! - Settings and saves: `%APPDATA%\NHLLegacyOnline` on Windows (the C++
//!   launcher's folder, so a switch keeps the sign-in and saves), and
//!   `$XDG_CONFIG_HOME/NHLLegacyOnline` (usually `~/.config`) on Linux.
//! - The Wine/Proton prefix the game runs in on Linux:
//!   `$XDG_DATA_HOME/RinkSide/prefix` (usually `~/.local/share`).

use std::path::{Path, PathBuf};

const CONFIG_FOLDER: &str = "NHLLegacyOnline";

/// The launcher's settings folder (created if missing). RINKSIDE_CONFIG_DIR replaces it, so a
/// test build runs with its own settings and session beside the installed launcher (Windows'
/// known-folder lookup ignores %APPDATA%, so nothing else can move it).
pub fn config_dir() -> PathBuf {
    let dir = match std::env::var_os("RINKSIDE_CONFIG_DIR") {
        Some(d) if !d.is_empty() => PathBuf::from(d),
        _ => dirs::config_dir().unwrap_or_else(|| PathBuf::from(".")).join(CONFIG_FOLDER),
    };
    let _ = std::fs::create_dir_all(&dir);
    // Owner only on Linux: it holds the session token and the saves.
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let _ = std::fs::set_permissions(&dir, std::fs::Permissions::from_mode(0o700));
    }
    dir
}

/// The folder for big per-user data on Linux (the game's prefix).
pub fn data_dir() -> PathBuf {
    let base = dirs::data_dir().unwrap_or_else(|| PathBuf::from("."));
    let dir = base.join("RinkSide");
    let _ = std::fs::create_dir_all(&dir);
    dir
}

/// The Wine/Proton prefix the game (and the archive unpacker) run in on Linux.
pub fn prefix_dir() -> PathBuf {
    let dir = data_dir().join("prefix");
    let _ = std::fs::create_dir_all(&dir);
    dir
}

/// This program's own file. Run from an AppImage, that is the AppImage (its
/// APPIMAGE variable), not the program inside its read-only mount: the files
/// the launcher keeps beside itself and its self-update live by the AppImage.
pub fn self_path() -> PathBuf {
    if let Some(image) = std::env::var_os("APPIMAGE").map(PathBuf::from).filter(|p| p.is_file()) {
        return image;
    }
    std::env::current_exe().unwrap_or_default()
}

/// The folder this program is in.
pub fn exe_dir() -> PathBuf {
    self_path().parent().map(Path::to_path_buf).unwrap_or_default()
}

/// The game program's name (the game is a Windows program on every system).
pub const GAME_EXE: &str = "nhllegacy.exe";

/// The installer's file name beside the launcher.
pub fn builder_name() -> &'static str {
    if cfg!(windows) {
        "nhl-legacy-builder.exe"
    } else {
        "nhl-legacy-builder"
    }
}

/// The launcher's file name in a release.
pub fn launcher_name() -> &'static str {
    if cfg!(windows) {
        "RinkSide.exe"
    } else {
        "rinkside"
    }
}

/// A path as a Windows program running under Wine sees it. Wine maps the
/// whole Linux file system to drive Z:. On Windows the path is unchanged.
pub fn guest_path(path: &Path) -> String {
    let text = path.to_string_lossy().into_owned();
    if cfg!(windows) {
        return text;
    }
    let absolute = if path.is_absolute() {
        text
    } else {
        std::env::current_dir()
            .map(|d| d.join(path).to_string_lossy().into_owned())
            .unwrap_or(text)
    };
    format!("Z:{}", absolute.replace('/', "\\"))
}

#[cfg(test)]
mod tests {
    #[cfg(not(windows))]
    #[test]
    fn guest_path_maps_to_drive_z() {
        assert_eq!(
            super::guest_path(std::path::Path::new("/home/a/NHL Legacy")),
            "Z:\\home\\a\\NHL Legacy"
        );
    }
}
