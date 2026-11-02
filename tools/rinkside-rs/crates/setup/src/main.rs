//! RinkSide Setup: the one file players pass around. It downloads the current
//! release into a folder the player chooses (by default the per-user programs
//! folder), adds shortcuts, and opens the launcher, which then installs the
//! game from the player's own disc image and keeps itself up to date.

#![cfg_attr(windows, windows_subsystem = "windows")]

mod install;
#[path = "../../launcher/src/chrome.rs"]
mod chrome;

use std::path::PathBuf;
use std::sync::atomic::Ordering;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use slint::ComponentHandle;

slint::include_modules!();

fn open(launcher: &std::path::Path) {
    let _ = rinkside_core::launch::start_detached(launcher);
}

fn main() {
    let ui = match SetupWindow::new() {
        Ok(ui) => ui,
        Err(e) => {
            rfd::MessageDialog::new()
                .set_title("RinkSide Setup")
                .set_description(format!("Setup couldn't open its window: {e}"))
                .set_level(rfd::MessageLevel::Error)
                .show();
            std::process::exit(1);
        }
    };
    let _chrome = chrome::wire_chrome!(ui, WindowChrome);
    // The launcher's light or dark choice, if it was installed before.
    ui.global::<Theme>().set_mode(rinkside_core::config::Config::load().theme.into());
    let state = ui.global::<SetupState>();
    state.set_round_corners(cfg!(target_os = "linux"));
    state.set_folder(install::default_folder().to_string_lossy().into_owned().into());
    state.set_menu_label(if cfg!(windows) { "Start menu shortcut" } else { "Applications menu entry" }.into());
    if let Some(launcher) = install::installed_launcher() {
        state.set_installed_at(launcher.parent().unwrap_or(&launcher).to_string_lossy().into_owned().into());
        state.set_screen("installed".into());
    }

    let picked: Arc<Mutex<Option<PathBuf>>> = Arc::default();
    let progress = Arc::new(install::Progress::default());
    let outcome: Arc<Mutex<Option<Result<PathBuf, String>>>> = Arc::default();

    {
        let picked = Arc::clone(&picked);
        state.on_browse(move || {
            let picked = Arc::clone(&picked);
            std::thread::spawn(move || {
                if let Some(dir) = rfd::FileDialog::new().set_title("Choose where to install RinkSide").pick_folder() {
                    *picked.lock().unwrap() = Some(install::folder_for_pick(&dir));
                }
            });
        });
    }
    {
        let weak = ui.as_weak();
        let (progress, outcome) = (Arc::clone(&progress), Arc::clone(&outcome));
        state.on_install(move || {
            let Some(ui) = weak.upgrade() else { return };
            let s = ui.global::<SetupState>();
            let opts = install::Options {
                dir: PathBuf::from(s.get_folder().trim()),
                desktop_shortcut: s.get_desktop_shortcut(),
                menu_shortcut: s.get_menu_shortcut(),
            };
            s.set_error("".into());
            s.set_status("Downloading RinkSide...".into());
            s.set_progress(0.0);
            s.set_screen("working".into());
            progress.cancel.store(false, Ordering::Relaxed);
            progress.unpacking.store(false, Ordering::Relaxed);
            progress.done.store(0, Ordering::Relaxed);
            let (progress, outcome) = (Arc::clone(&progress), Arc::clone(&outcome));
            std::thread::spawn(move || {
                let result = install::install(&opts, &progress);
                *outcome.lock().unwrap() = Some(result);
            });
        });
    }
    {
        let progress = Arc::clone(&progress);
        state.on_cancel(move || progress.cancel.store(true, Ordering::Relaxed));
    }
    {
        let weak = ui.as_weak();
        state.on_open_installed(move || {
            if let Some(launcher) = install::installed_launcher() {
                open(&launcher);
            }
            if let Some(ui) = weak.upgrade() {
                let _ = ui.hide();
            }
            let _ = slint::quit_event_loop();
        });
    }

    let timer = slint::Timer::default();
    let weak = ui.as_weak();
    timer.start(slint::TimerMode::Repeated, Duration::from_millis(100), move || {
        let Some(ui) = weak.upgrade() else { return };
        let s = ui.global::<SetupState>();
        if let Some(dir) = picked.lock().unwrap().take() {
            s.set_folder(dir.to_string_lossy().into_owned().into());
        }
        if s.get_screen() == "working" {
            s.set_progress(progress.done.load(Ordering::Relaxed) as f32 / 1000.0);
            if progress.unpacking.load(Ordering::Relaxed) {
                s.set_status("Installing...".into());
            }
        }
        match outcome.lock().unwrap().take() {
            Some(Ok(launcher)) => {
                open(&launcher);
                let _ = slint::quit_event_loop();
            }
            Some(Err(e)) => {
                s.set_error(format!("{e}.").into());
                s.set_screen("form".into());
            }
            None => {}
        }
    });

    // RINKSIDE_SETUP_SHOT=<file.png>: saves the window after it has drawn,
    // then closes (UI review without screen capture).
    let shot_timer = slint::Timer::default();
    if let Ok(shot) = std::env::var("RINKSIDE_SETUP_SHOT") {
        // A neutral path in screenshots meant for sharing.
        let s = ui.global::<SetupState>();
        s.set_folder(r"C:\Users\Player\AppData\Local\Programs\RinkSide".into());
        // RINKSIDE_SETUP_SCREEN picks the screen to show: form, working,
        // installed or error.
        match std::env::var("RINKSIDE_SETUP_SCREEN").as_deref() {
            Ok("working") => {
                s.set_screen("working".into());
                s.set_status("Downloading RinkSide...".into());
                s.set_progress(0.42);
            }
            Ok("installed") => {
                s.set_installed_at(r"C:\Users\Player\AppData\Local\Programs\RinkSide".into());
                s.set_screen("installed".into());
            }
            Ok("error") => {
                s.set_screen("form".into());
                s.set_error("couldn't reach the update server: connection timed out.".into());
            }
            Ok("form") => s.set_screen("form".into()),
            _ => {}
        }
        let weak = ui.as_weak();
        shot_timer.start(slint::TimerMode::SingleShot, Duration::from_millis(1500), move || {
            if let Some(ui) = weak.upgrade() {
                if let Ok(b) = ui.window().take_snapshot() {
                    let _ = save_png(&shot, b.width(), b.height(), b.as_bytes());
                }
            }
            let _ = slint::quit_event_loop();
        });
    }

    let _ = ui.run();
}

fn save_png(path: &str, width: u32, height: u32, rgba: &[u8]) -> Result<(), String> {
    let file = std::fs::File::create(path).map_err(|e| e.to_string())?;
    let mut encoder = png::Encoder::new(std::io::BufWriter::new(file), width, height);
    encoder.set_color(png::ColorType::Rgba);
    encoder.set_depth(png::BitDepth::Eight);
    let mut writer = encoder.write_header().map_err(|e| e.to_string())?;
    writer.write_image_data(rgba).map_err(|e| e.to_string())
}
