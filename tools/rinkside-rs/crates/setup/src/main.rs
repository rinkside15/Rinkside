//! RinkSide Setup: the one file players pass around. It downloads the current
//! release into a folder the player chooses (by default the per-user programs
//! folder), adds shortcuts, and opens the launcher, which then installs the
//! game from the player's own disc image and keeps itself up to date.
//!
//! The window is ui/ (HTML, CSS, JS), in the launcher's look. It shows one
//! state object (`View`, the "state" event) and sends every button back as
//! `call(action, args)`.

#![cfg_attr(windows, windows_subsystem = "windows")]

mod install;

use std::path::PathBuf;
use std::sync::atomic::Ordering;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use serde::Serialize;
use serde_json::Value;
use tauri::{AppHandle, Emitter, Manager};
use tauri_plugin_dialog::{DialogExt, FilePath};

/// Everything the window shows.
#[derive(Serialize, Clone, Default)]
struct View {
    /// "form", "working" or "installed" (already installed: open it or install again).
    screen: String,
    folder: String,
    desktop_shortcut: bool,
    menu_shortcut: bool,
    menu_label: String,
    installed_at: String,
    status: String,
    /// 0 to 1.
    progress: f32,
    error: String,
    /// The launcher's own setting: "light", "dark" or "system".
    theme: String,
}

struct Setup {
    view: View,
    progress: Arc<install::Progress>,
    outcome: Arc<Mutex<Option<Result<PathBuf, String>>>>,
    picked: Arc<Mutex<Option<PathBuf>>>,
    handle: Option<AppHandle>,
    quit: bool,
    /// A screenshot of one screen (RINKSIDE_SETUP_SCREEN): nothing really runs.
    demo: bool,
}

type Shared = Arc<Mutex<Setup>>;

impl Setup {
    fn new() -> Self {
        let mut view = View {
            screen: "form".into(),
            folder: install::default_folder().to_string_lossy().into_owned(),
            desktop_shortcut: true,
            menu_shortcut: true,
            menu_label: if cfg!(windows) { "Start menu shortcut" } else { "Applications menu entry" }.into(),
            theme: rinkside_core::config::Config::load().theme,
            ..Default::default()
        };
        if let Some(launcher) = install::installed_launcher() {
            view.installed_at = launcher.parent().unwrap_or(&launcher).to_string_lossy().into_owned();
            view.screen = "installed".into();
        }
        let mut setup = Setup {
            view,
            progress: Arc::new(install::Progress::default()),
            outcome: Arc::default(),
            picked: Arc::default(),
            handle: None,
            quit: false,
            demo: false,
        };
        // RINKSIDE_SETUP_SCREEN=form|working|installed|error: shows that screen
        // with sample text, for design review.
        if let Ok(screen) = std::env::var("RINKSIDE_SETUP_SCREEN") {
            setup.demo = true;
            let v = &mut setup.view;
            v.folder = if cfg!(windows) { r"C:\Users\Player\AppData\Local\Programs\RinkSide" } else { "/home/player/.local/share/RinkSide/app" }.into();
            match screen.as_str() {
                "working" => {
                    v.screen = "working".into();
                    v.status = "Downloading RinkSide...".into();
                    v.progress = 0.42;
                }
                "installed" => {
                    v.installed_at = v.folder.clone();
                    v.screen = "installed".into();
                }
                "error" => {
                    v.screen = "form".into();
                    v.error = "Couldn't reach the update server: connection timed out.".into();
                }
                _ => v.screen = "form".into(),
            }
        }
        setup
    }

    fn call(&mut self, action: &str, args: &Value) {
        let flag = |key: &str| args.get(key).and_then(Value::as_bool).unwrap_or(false);
        match action {
            "folder" => {
                if self.view.screen == "form" {
                    self.view.folder = args.get("value").and_then(Value::as_str).unwrap_or("").to_string();
                }
            }
            "desktop" => self.view.desktop_shortcut = flag("on"),
            "menu" => self.view.menu_shortcut = flag("on"),
            "browse" => self.browse(),
            "install" => self.install(),
            "cancel" => self.progress.cancel.store(true, Ordering::Relaxed),
            "show_form" => self.view.screen = "form".into(),
            "open_installed" => {
                if let Some(launcher) = install::installed_launcher() {
                    let _ = rinkside_core::launch::start_detached(&launcher);
                }
                self.quit = true;
            }
            _ => {}
        }
    }

    fn browse(&self) {
        let Some(h) = &self.handle else { return };
        let mut dialog = h.dialog().file().set_title("Choose where to install RinkSide");
        if let Some(w) = h.get_webview_window("main") {
            dialog = dialog.set_parent(&w);
        }
        let slot = Arc::clone(&self.picked);
        dialog.pick_folder(move |p: Option<FilePath>| {
            if let Some(dir) = p.and_then(|p| p.into_path().ok()) {
                *slot.lock().unwrap() = Some(install::folder_for_pick(&dir));
            }
        });
    }

    fn install(&mut self) {
        if self.view.screen != "form" || self.view.folder.trim().is_empty() {
            return;
        }
        let opts = install::Options {
            dir: PathBuf::from(self.view.folder.trim()),
            desktop_shortcut: self.view.desktop_shortcut,
            menu_shortcut: self.view.menu_shortcut,
        };
        self.view.error.clear();
        self.view.status = "Downloading RinkSide...".into();
        self.view.progress = 0.0;
        self.view.screen = "working".into();
        if self.demo {
            return;
        }
        self.progress.cancel.store(false, Ordering::Relaxed);
        self.progress.unpacking.store(false, Ordering::Relaxed);
        self.progress.done.store(0, Ordering::Relaxed);
        let (progress, outcome) = (Arc::clone(&self.progress), Arc::clone(&self.outcome));
        std::thread::spawn(move || {
            let result = install::install(&opts, &progress);
            *outcome.lock().unwrap() = Some(result);
        });
    }

    /// Collects the folder picker's answer and the download's progress.
    fn tick(&mut self) {
        if let Some(dir) = self.picked.lock().unwrap().take() {
            self.view.folder = dir.to_string_lossy().into_owned();
        }
        if self.view.screen == "working" && !self.demo {
            self.view.progress = self.progress.done.load(Ordering::Relaxed) as f32 / 1000.0;
            if self.progress.unpacking.load(Ordering::Relaxed) {
                self.view.status = "Installing...".into();
            }
        }
        match self.outcome.lock().unwrap().take() {
            Some(Ok(launcher)) => {
                let _ = rinkside_core::launch::start_detached(&launcher);
                self.quit = true;
            }
            Some(Err(e)) => {
                let mut e = capitalized(&e);
                if !e.ends_with(['.', '!', '?']) {
                    e.push('.');
                }
                self.view.error = e;
                self.view.screen = "form".into();
            }
            None => {}
        }
    }
}

fn capitalized(text: &str) -> String {
    let mut chars = text.chars();
    match chars.next() {
        Some(first) => first.to_uppercase().chain(chars).collect(),
        None => String::new(),
    }
}

#[tauri::command]
fn snapshot(setup: tauri::State<'_, Shared>) -> View {
    setup.lock().unwrap().view.clone()
}

#[tauri::command]
fn call(setup: tauri::State<'_, Shared>, action: String, args: Option<Value>) -> View {
    let mut s = setup.lock().unwrap();
    s.call(&action, &args.unwrap_or(Value::Null));
    s.view.clone()
}

/// Every 100 ms: the view goes to the window when it changed.
fn start(handle: AppHandle, setup: Shared) {
    setup.lock().unwrap().handle = Some(handle.clone());
    let h = handle.clone();
    std::thread::spawn(move || {
        let mut last = String::new();
        loop {
            std::thread::sleep(Duration::from_millis(100));
            let (view, quit) = {
                let mut s = setup.lock().unwrap();
                s.tick();
                (s.view.clone(), s.quit)
            };
            let text = serde_json::to_string(&view).unwrap_or_default();
            if text != last {
                let _ = handle.emit("state", &view);
                last = text;
            }
            if quit {
                handle.exit(0);
                break;
            }
        }
    });
    // The window shows itself once it has drawn; this is in case it can't.
    std::thread::spawn(move || {
        std::thread::sleep(Duration::from_millis(2500));
        if let Some(w) = h.get_webview_window("main") {
            if !w.is_visible().unwrap_or(true) {
                let _ = w.show();
            }
        }
    });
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
    let shared: Shared = Arc::new(Mutex::new(Setup::new()));
    let for_setup = Arc::clone(&shared);
    let result = tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .manage(shared)
        .invoke_handler(tauri::generate_handler![snapshot, call])
        .setup(move |t| {
            #[cfg(windows)]
            if let Some(w) = t.get_webview_window("main") {
                round_corners(&w);
            }
            start(t.handle().clone(), for_setup);
            Ok(())
        })
        .run(tauri::generate_context!());
    if let Err(e) = result {
        eprintln!("RinkSide Setup couldn't open its window: {e}");
        std::process::exit(1);
    }
}
