//! Starting the game and other programs.

use std::collections::BTreeMap;
use std::path::Path;
use std::process::{Child, Command, Stdio};

use crate::config::Config;
use crate::paths;
use crate::runner;

/// Windows: no console window for a console program started from the launcher.
#[cfg(windows)]
pub fn hide_console(cmd: &mut Command) {
    use std::os::windows::process::CommandExt;
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    cmd.creation_flags(CREATE_NO_WINDOW);
}

#[cfg(not(windows))]
pub fn hide_console(_cmd: &mut Command) {}

/// The environment every game start gets: the player's name and the match
/// server (gamertag tags, the menu's ranked-game notice, src/name_tags.h) and
/// the session (the F1 menu's Friends and Profile tabs, src/account.h).
pub fn game_env(cfg: &Config) -> BTreeMap<String, String> {
    let mut env = BTreeMap::new();
    let name = if cfg.username.is_empty() { "Player" } else { &cfg.username };
    env.insert("NHL_PROFILE_NAME".into(), name.to_string());
    env.insert("NHL_MATCH_SERVER".into(), cfg.server.clone());
    if !cfg.token.is_empty() {
        env.insert("NHL_ACCOUNT_TOKEN".into(), cfg.token.clone());
    }
    env
}

/// Starts the installed game with `env` added: directly on Windows, through
/// the configured Proton or Wine on Linux.
pub fn start_game(cfg: &Config, env: &BTreeMap<String, String>) -> Result<Child, String> {
    if !crate::GAME_RUNS_HERE {
        return Err("NHL Legacy can't run on a Mac yet. Mac support is coming soon.".into());
    }
    let exe = cfg.game_path();
    let runner = runner::resolve(&cfg.runner, &cfg.proton_dir).ok_or_else(|| {
        "no way to run the game here: install Steam with Proton, or wine (Settings shows what was found)".to_string()
    })?;
    let mut cmd = runner.command(&exe);
    cmd.arg("--user_data_root").arg(paths::guest_path(&cfg.save_dir()));
    cmd.envs(env);
    cmd.current_dir(&cfg.install_dir);
    cmd.stdin(Stdio::null());
    cmd.spawn().map_err(|e| format!("couldn't start {}: {e}", paths::GAME_EXE))
}

/// The variables an AppImage's startup script sets (the AppImage runtime and
/// linuxdeploy's GTK hook) to point GTK and GLib at the copies inside it.
const APPIMAGE_VARS: &[&str] = &[
    "APPIMAGE", "APPDIR", "ARGV0", "OWD",
    "GTK_DATA_PREFIX", "GTK_THEME", "GSETTINGS_SCHEMA_DIR", "GI_TYPELIB_PATH", "GIO_MODULE_DIR",
    "GTK_EXE_PREFIX", "GTK_PATH", "GTK_IM_MODULE_FILE", "GDK_PIXBUF_MODULE_FILE",
];

/// Run from an AppImage, a program the launcher starts (the game under Proton
/// or Wine, the installer, the browser, the launcher after an update) gets the
/// system's own GTK and GLib, not the AppImage's.
pub fn outside_appimage(cmd: &mut Command) {
    let Some(appdir) = std::env::var_os("APPDIR").filter(|_| std::env::var_os("APPIMAGE").is_some()) else {
        return;
    };
    for var in APPIMAGE_VARS {
        cmd.env_remove(var);
    }
    if let Some(dirs) = std::env::var_os("XDG_DATA_DIRS") {
        let ours = Path::new(&appdir);
        let kept: Vec<_> = std::env::split_paths(&dirs).filter(|d| !d.starts_with(ours)).collect();
        match std::env::join_paths(kept) {
            Ok(joined) if !joined.is_empty() => {
                cmd.env("XDG_DATA_DIRS", joined);
            }
            _ => {
                cmd.env_remove("XDG_DATA_DIRS");
            }
        }
    }
}

/// Starts `exe` (a native program) with no extra setup, detached.
pub fn start_detached(exe: &Path) -> Result<Child, String> {
    let mut cmd = Command::new(exe);
    outside_appimage(&mut cmd);
    if let Some(dir) = exe.parent() {
        cmd.current_dir(dir);
    }
    cmd.spawn().map_err(|e| format!("couldn't start {}: {e}", exe.display()))
}

/// Whether a started program is still running.
pub fn running(child: &mut Option<Child>) -> bool {
    match child {
        Some(c) => matches!(c.try_wait(), Ok(None)),
        None => false,
    }
}
