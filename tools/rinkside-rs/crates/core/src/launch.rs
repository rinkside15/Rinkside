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

/// Starts `exe` (a native program) with no extra setup, detached.
pub fn start_detached(exe: &Path) -> Result<Child, String> {
    let mut cmd = Command::new(exe);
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
