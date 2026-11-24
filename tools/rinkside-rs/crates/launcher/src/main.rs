//! RinkSide, the NHL Legacy launcher, on Tauri: install the game from your own
//! disc, play online against the community server, profile and friends. The
//! window is ui/ (HTML, CSS, JS); everything it does is app.rs.
//!
//! Layout it expects (a release): the launcher beside nhl-legacy-builder and
//! payload/; the game lives in the install folder the player picks.

#![cfg_attr(windows, windows_subsystem = "windows")]

mod app;
mod installer;
mod jobs;
mod profile;
mod view;

use std::path::Path;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use rinkside_core::config::Config;
use rinkside_core::{launch, packs, paths, updater};

/// Headless: --apply-roster-pack <pack> <install folder> (scripts, tests).
fn apply_roster_pack(pack: &str, install: &str) -> i32 {
    let result = std::fs::read(pack)
        .map_err(|_| "can't read the pack".to_string())
        .and_then(|bytes| packs::apply_roster_pack(&bytes, Path::new(install)));
    match result {
        Ok(()) => 0,
        Err(e) => {
            eprintln!("roster pack: {e}");
            1
        }
    }
}

/// Windows 11 rounds a frameless window's corners only when asked (Windows 10
/// has no rounded windows and ignores this).
#[cfg(windows)]
fn round_corners(window: &tauri::WebviewWindow) {
    #[link(name = "dwmapi")]
    extern "system" {
        fn DwmSetWindowAttribute(hwnd: *mut std::ffi::c_void, attribute: u32, value: *const std::ffi::c_void, size: u32) -> i32;
    }
    const DWMWA_WINDOW_CORNER_PREFERENCE: u32 = 33;
    const DWMWCP_ROUND: u32 = 2;
    if let Ok(hwnd) = window.hwnd() {
        unsafe {
            DwmSetWindowAttribute(hwnd.0, DWMWA_WINDOW_CORNER_PREFERENCE, &DWMWCP_ROUND as *const u32 as *const _, 4);
        }
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() == 4 && args[1] == "--apply-roster-pack" {
        std::process::exit(apply_roster_pack(&args[2], &args[3]));
    }
    let exe_dir = paths::exe_dir();

    // The launcher under its old name, updated: RinkSide.exe (which the same
    // update brought) takes over and removes this one.
    let self_name = paths::self_path().file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let renamed = exe_dir.join(paths::launcher_name());
    if self_name == updater::LEGACY_LAUNCHER && renamed.is_file() && launch::start_detached(&renamed).is_ok() {
        return;
    }

    // One launcher per settings folder: two would download the same update
    // files over each other and overwrite each other's settings. One that a
    // self-update just started waits for the old one to close. The lock goes
    // when this process ends.
    let lock = std::fs::OpenOptions::new().create(true).write(true).truncate(false).open(paths::config_dir().join("launcher.lock"));
    if let Ok(lock) = &lock {
        let mut tries = 0;
        while lock.try_lock().is_err() {
            tries += 1;
            if tries == 50 {
                return; // another launcher is open
            }
            std::thread::sleep(Duration::from_millis(200));
        }
    }

    // First run: a release's server.txt names the community server.
    let first_run = !Config::exists();
    let mut cfg = Config::load();
    if first_run {
        if let Ok(text) = std::fs::read_to_string(exe_dir.join("server.txt")) {
            if let Some(server) = text.lines().next().map(str::trim).filter(|s| !s.is_empty()) {
                cfg.server = server.to_string();
            }
        }
    }

    // The launcher a self-update replaced may still be closing for a moment.
    {
        let dir = exe_dir.clone();
        std::thread::spawn(move || {
            for _ in 0..10 {
                updater::clean_old_files(&dir);
                std::thread::sleep(Duration::from_secs(1));
            }
        });
    }

    let auto_update = cfg.auto_update;
    let mut launcher = app::App::new(cfg, exe_dir);
    if auto_update {
        launcher.start_update();
    }
    launcher.start_art_sync();
    launcher.sync_rosters_now();
    let shared: app::Shared = Arc::new(Mutex::new(launcher));

    let for_setup = Arc::clone(&shared);
    let result = tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .manage(shared)
        .invoke_handler(tauri::generate_handler![app::snapshot, app::call])
        .setup(move |t| {
            #[cfg(windows)]
            if let Some(w) = tauri::Manager::get_webview_window(t, "main") {
                round_corners(&w);
            }
            app::start(t.handle().clone(), for_setup);
            Ok(())
        })
        .run(tauri::generate_context!());
    if let Err(e) = result {
        eprintln!("RinkSide couldn't open its window: {e}");
        std::process::exit(1);
    }
}
