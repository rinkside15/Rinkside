//! The launcher's behavior: what each page's buttons do, and a tick (10 a
//! second) that collects finished background work and refreshes the window.
//! Same behavior as the C++ launcher (tools/launcher/main.cpp).

use std::cell::RefCell;
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};
use std::process::Child;
use std::rc::Rc;
use std::sync::atomic::{AtomicI32, AtomicU32, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use serde_json::{json, Value};
use slint::{ComponentHandle, ModelRc, SharedString, VecModel};

use rinkside_core::config::Config;
use rinkside_core::game_settings::GameSettings;
use rinkside_core::http::{self, Body, HttpResult};
use rinkside_core::runner::{self, Runner};
use rinkside_core::{launch, mover, packs, paths, updater};

use crate::installer::{self, InstallState};
use crate::jobs::Job;
use crate::{profile, AppWindow, Friend, LauncherState, OnlinePlayer, Profile};

const TOAST_FOR: Duration = Duration::from_secs(8);

// Frame rate (src/frame_pacing.cpp): 0 = the game's own 30/60, -1 = uncapped.
const FPS_CAPS: [i32; 7] = [0, 60, 120, 144, 165, 240, -1];
const WINDOW_SIZES: [(i32, i32); 5] = [(1280, 720), (1600, 900), (1920, 1080), (2560, 1440), (3840, 2160)];
// Upscaling (ffx_effect, src/nhllegacy_app.h).
const EFFECTS: [&str; 3] = ["bilinear", "fsr", "cas"];
const EFFECT_NAMES: [&str; 3] = ["Off (plain scaling)", "AMD FSR 1 (sharper upscale)", "AMD CAS (sharpen only)"];

struct LaunchPrep {
    result: HttpResult,
    updated: bool,
    /// Why the pictures couldn't be brought up to date (empty: they are).
    art_error: String,
    ticket: String,
    /// The server turned the game ticket down: a newer release is out (why, to show).
    outdated: String,
}

pub struct App {
    cfg: Config,
    exe_dir: PathBuf,
    toast: String,
    toast_at: Instant,

    auth: Job<HttpResult>,
    update: Job<Result<updater::UpdateResult, String>>,
    update_progress: Arc<AtomicU32>,
    update_note: String,
    roster: Job<Result<bool, String>>,
    /// A roster or picture choice waiting for the downloads or the game to finish.
    packs_changed: bool,
    art: Job<Result<(), String>>,
    art_done: Arc<AtomicI32>,
    art_total: Arc<AtomicI32>,
    report: Job<HttpResult>,
    launch: Job<LaunchPrep>,
    launch_env: BTreeMap<String, String>,
    stats: Job<HttpResult>,
    stats_for: Option<String>,
    friends: Job<HttpResult>,
    friend_action: Job<HttpResult>,
    friends_body: Value,
    friends_for: String,
    friends_at: Option<Instant>,
    /// Who is online (/api/online), polled with the friends.
    online: Job<HttpResult>,
    online_body: Value,
    known_incoming: BTreeSet<String>,
    friends_first: bool,
    password: Job<HttpResult>,
    password_changes: i32,
    dialog: Job<Option<(String, PathBuf)>>,
    /// Moving the game to another folder (mover): the new folder and a note.
    moving: Job<Result<(PathBuf, String), String>>,
    move_done: Arc<AtomicU64>,
    move_total: Arc<AtomicU64>,

    install: Arc<Mutex<InstallState>>,
    install_failure: String,
    /// A finished install switches to the Play page.
    page_after_install: bool,
    game: Option<Child>,

    settings: Option<GameSettings>,
    settings_for: String,
    settings_at: Instant,
    runners: Vec<Runner>,
    quit: bool,
}

pub type Shared = Rc<RefCell<App>>;

impl App {
    pub fn new(cfg: Config, exe_dir: PathBuf) -> Self {
        let runners = runner::detect_all(&cfg.proton_dir);
        Self {
            cfg,
            exe_dir,
            toast: String::new(),
            toast_at: Instant::now(),
            auth: Job::default(),
            update: Job::default(),
            update_progress: Arc::default(),
            update_note: String::new(),
            roster: Job::default(),
            packs_changed: false,
            art: Job::default(),
            art_done: Arc::default(),
            art_total: Arc::default(),
            report: Job::default(),
            launch: Job::default(),
            launch_env: BTreeMap::new(),
            stats: Job::default(),
            stats_for: None,
            friends: Job::default(),
            friend_action: Job::default(),
            friends_body: Value::Null,
            friends_for: String::new(),
            friends_at: None,
            online: Job::default(),
            online_body: Value::Null,
            known_incoming: BTreeSet::new(),
            friends_first: true,
            password: Job::default(),
            password_changes: 0,
            dialog: Job::default(),
            moving: Job::default(),
            move_done: Arc::default(),
            move_total: Arc::default(),
            install: Arc::default(),
            install_failure: String::new(),
            page_after_install: false,
            game: None,
            settings: None,
            settings_for: String::new(),
            settings_at: Instant::now(),
            runners,
            quit: false,
        }
    }

    fn toast(&mut self, text: impl Into<String>) {
        self.toast = text.into();
        self.toast_at = Instant::now();
    }

    fn install_path(&self) -> PathBuf {
        PathBuf::from(&self.cfg.install_dir)
    }

    fn game_running(&mut self) -> bool {
        launch::running(&mut self.game)
    }

    /// A sign-in the server no longer accepts (another server, expired): back
    /// to signed out. True when that happened.
    fn signed_out(&mut self, r: &HttpResult) -> bool {
        if r.status != 401 {
            return false;
        }
        self.cfg.token.clear();
        self.cfg.offline = false;
        self.cfg.save();
        let server = self.cfg.server.clone();
        self.toast(format!("Please sign in to {server} again"));
        true
    }

    fn api(&self, method: &'static str, path: String, body: Option<Value>) -> impl FnOnce() -> HttpResult + Send + 'static {
        let (server, token) = (self.cfg.server.clone(), self.cfg.token.clone());
        move || match body {
            Some(b) => http::request(method, &server, &path, Body::Json(&b), &token),
            None => http::request(method, &server, &path, Body::None, &token),
        }
    }

    // ------------------------------------------------------------ updates --

    pub fn start_update(&mut self) {
        // No Mac releases yet: the update channels carry Windows and Linux files.
        if !rinkside_core::GAME_RUNS_HERE || !updater::packaged_release(&self.exe_dir) || self.update.busy() || self.game_running() {
            return;
        }
        self.update_progress.store(0, Ordering::Relaxed);
        let server = self.cfg.server.clone();
        let app_dir = self.exe_dir.clone();
        let install = (!self.cfg.install_dir.is_empty()).then(|| self.install_path());
        let progress = Arc::clone(&self.update_progress);
        self.update.run(move || {
            updater::run_update(&server, &app_dir, install.as_deref(), paths::config_dir().join("hashes.json"), &progress)
        });
    }

    fn finish_update(&mut self) {
        let Some(r) = self.update.take() else { return };
        match r {
            Err(e) => {
                self.update_note = format!("Update failed: {e}");
                let note = self.update_note.clone();
                self.toast(note);
            }
            Ok(u) => {
                self.update_note = if u.changed > 0 { format!("Updated to {}", u.version) } else { "Up to date".into() };
                if u.changed > 0 {
                    let note = self.update_note.clone();
                    self.toast(note);
                }
                if u.restart && launch::start_detached(&paths::self_path()).is_ok() {
                    self.quit = true; // the new launcher is starting
                }
            }
        }
    }

    // ---------------------------------------------------- rosters and art --

    pub fn start_art_sync(&mut self) {
        if self.cfg.install_dir.is_empty() || !self.cfg.wants_art() || self.art.busy() {
            return;
        }
        let (server, install, options) = (self.cfg.server.clone(), self.install_path(), self.cfg.art_options());
        let (done, total) = (Arc::clone(&self.art_done), Arc::clone(&self.art_total));
        done.store(0, Ordering::Relaxed);
        total.store(0, Ordering::Relaxed);
        self.art.run(move || packs::sync_art_packs(&server, &install, &options, &done, &total));
    }

    fn finish_art_sync(&mut self) {
        match self.art.take() {
            Some(Err(e)) => self.toast(format!("Photos and logos not updated: {e}")),
            Some(Ok(())) if self.art_total.load(Ordering::Relaxed) > 0 => self.toast("Player photos and team logos are up to date"),
            _ => {}
        }
    }

    /// The rosters are the server's (online, everyone needs the same ones),
    /// unless the player picked the game's own for offline play.
    pub fn sync_rosters_now(&mut self) {
        if self.cfg.install_dir.is_empty() || self.cfg.classic_rosters || self.roster.busy() {
            return;
        }
        let (server, install) = (self.cfg.server.clone(), self.install_path());
        self.roster.run(move || packs::sync_roster_pack(&server, &install));
    }

    /// Brings the game folder in line with the roster and picture choices,
    /// once nothing else is writing there and the game is closed.
    fn apply_pack_choices(&mut self) {
        if self.cfg.install_dir.is_empty() {
            return;
        }
        if self.game_running() || self.busy_with_game_files() {
            self.packs_changed = true;
            return;
        }
        self.packs_changed = false;
        let install = self.install_path();
        if self.cfg.classic_rosters {
            packs::remove_roster_pack(&install);
            packs::remove_art_packs(&install);
            return;
        }
        self.sync_rosters_now();
        if self.cfg.wants_art() {
            self.start_art_sync();
        } else {
            packs::remove_art_packs(&install);
        }
    }

    // ------------------------------------------------------------ install --

    /// Downloads or a move write into the game folder.
    fn busy_with_game_files(&self) -> bool {
        self.art.busy() || self.roster.busy() || self.launch.busy() || self.moving.busy()
    }

    /// Moves the game into the folder the player picked (mover::target_for).
    fn start_move(&mut self, chosen: &Path) {
        if self.cfg.install_dir.is_empty() || self.game_running() || self.busy_with_game_files() {
            return;
        }
        let from = self.install_path();
        if self.exe_dir.starts_with(&from) {
            self.toast("RinkSide is inside the game folder; move it with File Explorer instead");
            return;
        }
        let to = mover::target_for(&from, chosen);
        let (done, total) = (Arc::clone(&self.move_done), Arc::clone(&self.move_total));
        self.moving.run(move || mover::move_install(&from, &to, &done, &total));
    }

    fn start_install(&mut self, iso: String, dir: String) {
        if !game_runs_here() {
            self.toast("Installing NHL Legacy on a Mac is coming soon");
            return;
        }
        self.install_failure.clear();
        let builder = self.exe_dir.join(paths::builder_name());
        installer::start(&self.install, builder, iso, dir, self.cfg.runner.clone());
    }

    fn finish_install(&mut self, install_to: &str, iso: &str) {
        let (finished, code, error) = {
            let mut s = self.install.lock().unwrap();
            let f = std::mem::take(&mut s.finished);
            (f, s.exit_code, s.error.clone())
        };
        if !finished {
            return;
        }
        let game = Path::new(install_to).join(paths::GAME_EXE);
        if code == 0 && game.is_file() {
            self.cfg.install_dir = install_to.to_string();
            self.cfg.last_iso = iso.to_string();
            self.cfg.save();
            self.toast("Installed - getting the latest rosters, logos and jerseys");
            self.page_after_install = true;
            self.sync_rosters_now();
            self.start_art_sync();
        } else {
            self.install_failure = if !error.is_empty() {
                error
            } else if code == 0 {
                format!("the install finished but {} isn't in that folder", paths::GAME_EXE)
            } else {
                format!("the installer stopped (code {code})")
            };
        }
    }

    // --------------------------------------------------------------- play --

    fn start_game_online(&mut self) {
        if !game_runs_here() {
            self.toast("NHL Legacy can't run on a Mac yet. Mac support is coming soon.");
            return;
        }
        // The startup syncs write the same files; Play waits for them.
        if self.launch.busy() || self.art.busy() || self.roster.busy() || self.game_running() {
            return;
        }
        if self.cfg.classic_rosters {
            self.start_game_offline();
            return;
        }
        let host = self.cfg.server_host();
        let mut env = launch::game_env(&self.cfg);
        env.insert("NHL_ONLINE".into(), "1".into());
        env.insert("NHL_ONLINE_SERVER".into(), host.clone());
        env.insert("NHL_ONLINE_TUNNEL".into(), format!("{host}:47801"));
        // The game shows when a newer release is out (online is only for the newest).
        env.insert("NHL_RINKSIDE_VERSION".into(), updater::release_version(&self.exe_dir));
        env.insert("NHL_RINKSIDE_PLATFORM".into(), (if cfg!(windows) { "windows" } else { "linux" }).into());
        self.launch_env = env;
        let (server, install, token) = (self.cfg.server.clone(), self.install_path(), self.cfg.token.clone());
        let (art, options) = (self.cfg.wants_art(), self.cfg.art_options());
        // Online is only for the newest release (everyone in a game runs the same build).
        let version = updater::release_version(&self.exe_dir);
        let platform = if cfg!(windows) { "windows" } else { "linux" };
        let (done, total) = (Arc::clone(&self.art_done), Arc::clone(&self.art_total));
        done.store(0, Ordering::Relaxed);
        total.store(0, Ordering::Relaxed);
        self.launch.run(move || {
            let mut prep = LaunchPrep {
                result: HttpResult::done(String::new()),
                updated: false,
                art_error: String::new(),
                ticket: String::new(),
                outdated: String::new(),
            };
            // Every game starts with the server's rosters, and its pictures
            // unless turned off (only what changed is downloaded).
            if art {
                if let Err(e) = packs::sync_art_packs(&server, &install, &options, &done, &total) {
                    prep.art_error = e;
                }
            }
            match packs::sync_roster_pack(&server, &install) {
                Ok(updated) => prep.updated = updated,
                Err(e) => prep.result.error = e,
            }
            // Online, the game proves the account with a game ticket (tunnel, Blaze sign-in).
            if !token.is_empty() {
                let body = json!({"version": version, "platform": platform});
                let t = http::request("POST", &server, "/api/game-ticket", Body::Json(&body), &token);
                if t.status == 401 {
                    prep.result = t;
                    return prep;
                }
                if t.status == 426 {
                    prep.outdated = t.str("error");
                    if prep.outdated.is_empty() {
                        prep.outdated = "A new RinkSide is out: update to play online".into();
                    }
                    return prep;
                }
                if t.ok() {
                    prep.ticket = t.str("ticket");
                }
            }
            prep
        });
    }

    /// The game's own rosters: no syncs, no server (online needs the server's rosters).
    fn start_game_offline(&mut self) {
        match launch::start_game(&self.cfg, &launch::game_env(&self.cfg)) {
            Ok(child) => {
                self.game = Some(child);
                self.toast("Game started offline with the game's own 2014-15 rosters");
            }
            Err(e) => self.toast(e),
        }
    }

    fn finish_game_start(&mut self) {
        let Some(prep) = self.launch.take() else { return };
        if self.signed_out(&prep.result) {
            self.toast("Sign in again to play online");
            return;
        }
        if !prep.outdated.is_empty() {
            // Not started: the game couldn't sign in online. Bring the release up to date.
            let note = if updater::packaged_release(&self.exe_dir) {
                format!("{} - updating now", prep.outdated)
            } else {
                prep.outdated
            };
            self.toast(note);
            self.start_update();
            return;
        }
        if !prep.ticket.is_empty() {
            self.launch_env.insert("NHL_ONLINE_TICKET".into(), prep.ticket);
        }
        let note = if !prep.result.error.is_empty() {
            format!(" (rosters not updated: {})", prep.result.error)
        } else if !prep.art_error.is_empty() {
            format!(" (photos and logos not updated: {})", prep.art_error)
        } else if prep.updated {
            " with the latest rosters".into()
        } else {
            String::new()
        };
        match launch::start_game(&self.cfg, &self.launch_env) {
            Ok(child) => {
                self.game = Some(child);
                self.toast(format!("Game started{note} - go to Online Versus"));
            }
            Err(e) => self.toast(e),
        }
    }

    /// The newest game log, for "Report a problem".
    fn newest_game_log(&self) -> Option<PathBuf> {
        std::fs::read_dir(self.install_path().join("logs"))
            .ok()?
            .flatten()
            .filter(|e| e.path().extension().map(|x| x == "log").unwrap_or(false))
            .filter_map(|e| Some((e.metadata().ok()?.modified().ok()?, e.path())))
            .max_by_key(|(t, _)| *t)
            .map(|(_, p)| p)
    }

    fn report_problem(&mut self) {
        if self.report.busy() || self.cfg.token.is_empty() || !self.cfg.installed() {
            return;
        }
        let Some(log) = self.newest_game_log() else {
            self.toast("No game log yet - play first, then report");
            return;
        };
        let Ok(mut text) = std::fs::read(&log) else {
            self.toast("No game log yet - play first, then report");
            return;
        };
        const MAX: usize = 3 << 20; // the end of the log is what matters
        if text.len() > MAX {
            text.drain(..text.len() - MAX);
        }
        let mut body = format!(
            "launcher: user {}, server {}, log {}\n",
            self.cfg.username,
            self.cfg.server,
            log.file_name().unwrap_or_default().to_string_lossy()
        )
        .into_bytes();
        body.extend(text);
        let (server, token) = (self.cfg.server.clone(), self.cfg.token.clone());
        self.report.run(move || {
            http::request("POST", &server, "/api/reports", Body::Raw(&body, "text/plain; charset=utf-8"), &token)
        });
    }

    // ------------------------------------------------------------ friends --

    /// The list every 15 s while the friends list is open, every minute when it
    /// is closed, so a new friend request shows up (a notice, the badge).
    fn poll_friends(&mut self, on_page: bool) {
        if self.cfg.token.is_empty() {
            return;
        }
        if self.friends_for != self.cfg.username {
            self.friends_for = self.cfg.username.clone();
            self.friends_body = Value::Null;
            self.friends_at = None;
        }
        let every = Duration::from_secs(if on_page { 15 } else { 60 });
        let due = self.friends_at.map(|t| t.elapsed() > every).unwrap_or(true);
        if due && !self.friends.busy() {
            let work = self.api("GET", "/api/friends".into(), None);
            self.friends.run(work);
            if !self.online.busy() {
                let work = self.api("GET", "/api/online".into(), None);
                self.online.run(work);
            }
            self.friends_at = Some(Instant::now());
        }
        if let Some(r) = self.online.take() {
            if r.ok() {
                self.online_body = r.body;
            }
        }
        if let Some(r) = self.friends.take() {
            if r.ok() {
                let incoming: Vec<String> = string_list(&r.body, "incoming");
                for who in incoming {
                    if self.known_incoming.insert(who.clone()) && !self.friends_first && !on_page {
                        self.toast(format!("{who} sent you a friend request"));
                    }
                }
                self.friends_first = false;
                self.friends_body = r.body;
            } else if on_page && !self.signed_out(&r) {
                self.toast(r.error);
            }
        }
    }

    fn friend_action(&mut self, method: &'static str, name: String) {
        if self.friend_action.busy() || name.is_empty() {
            return;
        }
        let work = if method == "DELETE" {
            self.api("DELETE", format!("/api/friends/{}", http::url_path(&name)), None)
        } else {
            self.api("POST", "/api/friends".into(), Some(json!({"username": name})))
        };
        self.friend_action.run(work);
    }

    // ----------------------------------------------------------- settings --

    /// The game's settings, re-read every couple of seconds: the in-game F1
    /// menu edits the same file.
    fn game_settings(&mut self) -> &mut GameSettings {
        let stale = self.settings.is_none()
            || self.settings_for != self.cfg.install_dir
            || self.settings_at.elapsed() > Duration::from_secs(2);
        if stale {
            self.settings = Some(GameSettings::load(&self.install_path()));
            self.settings_for = self.cfg.install_dir.clone();
            self.settings_at = Instant::now();
        }
        self.settings.as_mut().unwrap()
    }

    fn upscale_names(effect: &str) -> Vec<String> {
        let mut names: Vec<String> = EFFECT_NAMES.iter().map(|s| s.to_string()).collect();
        // Another effect picked in the F1 menu shows as is.
        if !EFFECTS.contains(&effect) {
            names.push(effect.to_string());
        }
        names
    }

    fn set_graphic(&mut self, key: &str, index: i32) {
        let i = index.max(0) as usize;
        let s = self.game_settings();
        match key {
            "fps" => s.set_int("fps_cap", FPS_CAPS[i.min(FPS_CAPS.len() - 1)]),
            // The game's display_mode (0 windowed, 1 borderless, 2 fullscreen); "fullscreen"
            // too, for game builds that only know that one.
            "display" => {
                s.set_int("display_mode", i.min(2) as i32);
                s.set_bool("fullscreen", i > 0);
            }
            "size" => {
                let (w, h) = WINDOW_SIZES[i.min(WINDOW_SIZES.len() - 1)];
                s.set_int("window_width", w);
                s.set_int("window_height", h);
            }
            "render" => s.set_int("supersampling", i as i32 + 1),
            "upscale" if i < EFFECTS.len() => s.set_str("ffx_effect", EFFECTS[i]),
            "upscale" => return,
            "aniso" => s.set_int("anisotropic", i as i32),
            "aa" => s.set_bool("fxaa", i == 1),
            _ => return,
        }
        let saved = s.save();
        self.settings_at = Instant::now();
        let running = self.game_running();
        self.toast(match (saved, running) {
            (true, true) => "Saved - restart the game to apply",
            (true, false) => "Saved",
            (false, _) => "Couldn't save the game's settings (is the install folder writable?)",
        });
    }

    /// The "Proton folder" setting changed: save it and look for Protons again.
    fn set_proton_dir(&mut self, dir: String) {
        let dir = dir.trim().to_string();
        if dir == self.cfg.proton_dir {
            return;
        }
        self.cfg.proton_dir = dir;
        self.cfg.save();
        self.runners = runner::detect_all(&self.cfg.proton_dir);
    }

    fn runner_choices(&self) -> (Vec<String>, i32) {
        let auto = match self.runners.first() {
            Some(best) => format!("Automatic ({})", best.label()),
            None => "Automatic (nothing found)".into(),
        };
        let mut names = vec![auto];
        names.extend(self.runners.iter().map(Runner::label));
        let mut index = self.runners.iter().position(|r| r.setting() == self.cfg.runner).map(|i| i as i32 + 1).unwrap_or(0);
        if index == 0 && self.cfg.runner != "auto" && !self.cfg.runner.is_empty() {
            names.push(format!("Custom ({})", self.cfg.runner));
            index = names.len() as i32 - 1;
        }
        (names, index)
    }

    fn runner_note(&self) -> String {
        match runner::resolve(&self.cfg.runner, &self.cfg.proton_dir) {
            None => "No Proton or wine found. Install Steam (with any Proton from its library) or wine, then restart RinkSide.".into(),
            Some(Runner::Proton { proton, .. }) => format!("Uses {}", proton.display()),
            Some(r) => format!("Uses {}", r.label()),
        }
    }
}

fn string_list(body: &Value, key: &str) -> Vec<String> {
    body.get(key)
        .and_then(Value::as_array)
        .map(|a| a.iter().filter_map(Value::as_str).map(String::from).collect())
        .unwrap_or_default()
}

/// A person's first letter, for their avatar.
fn initial(name: &str) -> String {
    name.chars().next().map(|c| c.to_uppercase().collect()).unwrap_or_default()
}

fn model<T: Clone + 'static>(items: Vec<T>) -> ModelRc<T> {
    ModelRc::new(VecModel::from(items))
}

fn strings(items: Vec<String>) -> ModelRc<SharedString> {
    model(items.into_iter().map(SharedString::from).collect())
}

/// What was last pushed to the window, so lists are only rebuilt on change.
#[derive(Default)]
struct Pushed {
    friends: Value,
    online: (Value, Value),
    runner: String,
    settings: String,
}

/// Whether the game can be installed and played here. NHLLAUNCHER_PREVIEW_MAC=1
/// shows the Mac version of the pages on any system.
fn game_runs_here() -> bool {
    rinkside_core::GAME_RUNS_HERE && std::env::var_os("NHLLAUNCHER_PREVIEW_MAC").is_none()
}

/// Wires the window to the app and starts the tick.
pub fn attach(ui: &AppWindow, app: Shared) -> slint::Timer {
    let state = ui.global::<LauncherState>();
    {
        let a = app.borrow();
        state.set_server(a.cfg.server.clone().into());
        state.set_version(updater::release_version(&a.exe_dir).into());
        state.set_packaged(updater::packaged_release(&a.exe_dir));
        state.set_auto_update(a.cfg.auto_update);
        state.set_game_supported(game_runs_here());
        state.set_show_runner(!cfg!(windows) && game_runs_here());
        state.set_proton_dir(a.cfg.proton_dir.clone().into());
        state.set_iso_path(a.cfg.last_iso.clone().into());
        let install_to = if a.cfg.install_dir.is_empty() {
            a.exe_dir.join("NHL Legacy").to_string_lossy().into_owned()
        } else {
            a.cfg.install_dir.clone()
        };
        state.set_install_to(install_to.into());
        let start_on_play = a.cfg.installed() || !game_runs_here();
        state.set_page(if start_on_play { "Play" } else { "Install" }.into());
        state.set_window_sizes(strings(WINDOW_SIZES.iter().map(|(w, h)| format!("{w} x {h}")).collect()));
        state.set_upscale_names(strings(App::upscale_names("bilinear")));
    }

    macro_rules! on {
        ($setter:ident, |$a:ident, $ui:ident $(, $arg:ident : $ty:ty)*| $body:block) => {{
            let app = Rc::clone(&app);
            let weak = ui.as_weak();
            state.$setter(move |$($arg: $ty),*| {
                #[allow(unused_variables)]
                let Some($ui) = weak.upgrade() else { return };
                #[allow(unused_mut, unused_variables)]
                let mut $a = app.borrow_mut();
                $body
            });
        }};
    }

    on!(on_navigate, |a, ui, page: SharedString| {
        ui.global::<LauncherState>().set_page(page);
    });

    on!(on_log_in, |a, ui, user: SharedString, pass: SharedString| {
        let body = json!({"username": user.as_str(), "password": pass.as_str()});
        let server = a.cfg.server.clone();
        a.auth.run(move || http::request("POST", &server, "/api/login", Body::Json(&body), ""));
    });
    on!(on_create_account, |a, ui, user: SharedString, pass: SharedString| {
        let body = json!({"username": user.as_str(), "password": pass.as_str()});
        let server = a.cfg.server.clone();
        a.auth.run(move || http::request("POST", &server, "/api/register", Body::Json(&body), ""));
    });

    on!(on_choose_iso, |a, ui| {
        a.dialog.run(|| {
            rfd::FileDialog::new()
                .set_title("Choose your NHL Legacy disc image")
                .add_filter("Disc image", &["iso", "ISO"])
                .pick_file()
                .map(|p| ("iso".to_string(), p))
        });
    });
    on!(on_choose_install_folder, |a, ui| {
        a.dialog.run(|| {
            rfd::FileDialog::new().set_title("Choose where to install the game").pick_folder().map(|p| ("dir".to_string(), p))
        });
    });
    on!(on_browse_runner, |a, ui| {
        a.dialog.run(|| {
            rfd::FileDialog::new()
                .set_title("Choose a Proton 'proton' script or a 'wine' program")
                .pick_file()
                .map(|p| ("runner".to_string(), p))
        });
    });
    on!(on_browse_proton_dir, |a, ui| {
        a.dialog.run(|| {
            rfd::FileDialog::new()
                .set_title("Choose a Proton folder, or a folder of Protons")
                .pick_folder()
                .map(|p| ("proton_dir".to_string(), p))
        });
    });
    on!(on_proton_dir_edited, |a, ui, text: SharedString| {
        a.set_proton_dir(text.to_string());
    });
    on!(on_iso_edited, |a, ui, text: SharedString| {
        a.cfg.last_iso = text.to_string();
        a.cfg.save();
    });
    on!(on_install, |a, ui| {
        let s = ui.global::<LauncherState>();
        let (iso, dir) = (s.get_iso_path().to_string(), s.get_install_to().to_string());
        if !iso.is_empty() && !dir.is_empty() {
            a.cfg.last_iso = iso.clone();
            a.cfg.save();
            a.start_install(iso, dir);
        }
    });
    on!(on_move_install, |a, ui| {
        if a.game_running() || a.busy_with_game_files() {
            a.toast("Close the game and wait for the downloads before moving it");
            return;
        }
        a.dialog.run(|| {
            rfd::FileDialog::new()
                .set_title("Choose the folder to move the game to")
                .pick_folder()
                .map(|p| ("move".to_string(), p))
        });
    });
    on!(on_use_folder, |a, ui| {
        let s = ui.global::<LauncherState>();
        let dir = s.get_install_to().to_string();
        if Path::new(&dir).join(paths::GAME_EXE).is_file() {
            a.cfg.install_dir = dir.clone();
            a.cfg.save();
            s.set_page("Play".into());
            a.toast(format!("Using {dir}"));
        } else {
            a.toast(format!("No {} in that folder", paths::GAME_EXE));
        }
    });
    on!(on_get_rosters, |a, ui| {
        if a.game_running() {
            return;
        }
        a.sync_rosters_now();
        a.start_art_sync();
    });
    on!(on_set_classic_rosters, |a, ui, on: bool| {
        a.cfg.classic_rosters = on;
        a.cfg.save();
        ui.global::<LauncherState>().set_classic_rosters(on);
        a.apply_pack_choices();
        let waiting = a.packs_changed;
        a.toast(match (on, waiting) {
            (true, false) => "Using the original 2014-15 rosters - offline only",
            (true, true) => "Switching to the 2014-15 rosters once the download or game finishes",
            (false, _) => "Using the 2026-27 rosters",
        });
    });
    on!(on_set_latest_art, |a, ui, on: bool| {
        a.cfg.latest_art = on;
        a.cfg.save();
        ui.global::<LauncherState>().set_latest_art(on);
        a.apply_pack_choices();
        if !on {
            a.toast("Back to the game's own photos, logos and jerseys - online still works");
        }
    });

    on!(on_play_online, |a, ui| {
        a.start_game_online();
    });
    on!(on_report_problem, |a, ui| {
        a.report_problem();
    });

    on!(on_refresh_profile, |a, ui| {
        a.stats_for = None;
    });
    on!(on_open_leaderboard, |a, ui| {
        let _ = open::that_detached(&a.cfg.server);
    });

    on!(on_accept_friend, |a, ui, name: SharedString| {
        a.friend_action("POST", name.to_string());
    });
    on!(on_remove_friend, |a, ui, name: SharedString| {
        a.friend_action("DELETE", name.to_string());
    });
    on!(on_add_friend, |a, ui, name: SharedString| {
        a.friend_action("POST", name.trim().to_string());
    });
    on!(on_refresh_friends, |a, ui| {
        a.friends_at = None;
    });

    on!(on_set_graphic, |a, ui, key: SharedString, index: i32| {
        a.set_graphic(&key, index);
    });
    on!(on_set_runner, |a, ui, index: i32| {
        let setting = match index {
            i if i >= 1 && (i as usize) <= a.runners.len() => a.runners[i as usize - 1].setting(),
            i if i >= 1 => return, // the custom entry: unchanged
            _ => "auto".into(),
        };
        a.cfg.runner = setting;
        a.cfg.save();
    });
    on!(on_check_updates, |a, ui| {
        a.start_update();
    });
    on!(on_set_auto_update, |a, ui, on: bool| {
        a.cfg.auto_update = on;
        a.cfg.save();
    });
    on!(on_sign_out, |a, ui| {
        // Ends the sign-in on the server too (fire and forget: signed out here either way).
        let (server, token) = (a.cfg.server.clone(), a.cfg.token.clone());
        std::thread::spawn(move || http::request("POST", &server, "/api/logout", Body::Json(&json!({})), &token));
        a.cfg.token.clear();
        a.cfg.save();
        a.stats_for = None;
    });
    on!(on_change_password, |a, ui, current: SharedString, fresh: SharedString, again: SharedString| {
        if fresh != again {
            a.toast("The new passwords don't match");
            return;
        }
        let body = json!({"password": current.as_str(), "new_password": fresh.as_str()});
        let work = a.api("POST", "/api/password".into(), Some(body));
        a.password.run(work);
    });

    // The tick.
    let timer = slint::Timer::default();
    let weak = ui.as_weak();
    let mut pushed = Pushed::default();
    timer.start(slint::TimerMode::Repeated, Duration::from_millis(100), move || {
        let Some(ui) = weak.upgrade() else { return };
        let mut a = app.borrow_mut();
        tick(&mut a, &ui, &mut pushed);
        if a.quit {
            let _ = slint::quit_event_loop();
        }
    });
    timer
}

fn tick(a: &mut App, ui: &AppWindow, pushed: &mut Pushed) {
    let s = ui.global::<LauncherState>();
    let page = s.get_page().to_string();

    a.finish_update();
    a.finish_art_sync();

    // File dialogs.
    if let Some(Some((kind, path))) = a.dialog.take() {
        let text = path.to_string_lossy().into_owned();
        match kind.as_str() {
            "iso" => {
                s.set_iso_path(text.clone().into());
                a.cfg.last_iso = text;
                a.cfg.save();
            }
            "dir" => s.set_install_to(text.into()),
            "move" => a.start_move(&path),
            "proton_dir" => {
                s.set_proton_dir(text.clone().into());
                a.set_proton_dir(text);
            }
            _ => {
                a.cfg.runner = text;
                a.cfg.save();
            }
        }
    }

    // Moving the game.
    match a.moving.take() {
        Some(Ok((dir, note))) => {
            let text = dir.to_string_lossy().into_owned();
            a.cfg.install_dir = text.clone();
            a.cfg.save();
            s.set_install_to(text.clone().into());
            a.toast(if note.is_empty() { format!("Moved to {text}") } else { format!("Moved to {text}; {note}") });
        }
        Some(Err(e)) => a.toast(format!("Not moved: {e}")),
        None => {}
    }
    s.set_moving(a.moving.busy());

    // Account.
    if let Some(r) = a.auth.take() {
        if r.ok() {
            a.cfg.token = r.str("token");
            let name = r.str("username");
            if !name.is_empty() {
                a.cfg.username = name;
            }
            a.cfg.offline = false;
            a.cfg.save();
            s.set_page("Play".into());
            let user = a.cfg.username.clone();
            a.toast(format!("Signed in as {user}"));
        } else {
            a.toast(r.error);
        }
    }
    if let Some(r) = a.password.take() {
        if r.ok() {
            a.cfg.token = r.str("token");
            a.cfg.save();
            a.password_changes += 1;
            a.toast("Password changed - every other PC is signed out");
        } else if !a.signed_out(&r) {
            a.toast(r.error);
        }
    }

    // Install.
    let (iso, install_to) = (s.get_iso_path().to_string(), s.get_install_to().to_string());
    a.finish_install(&install_to, &iso);
    if std::mem::take(&mut a.page_after_install) {
        s.set_page("Play".into());
    }
    {
        let st = a.install.lock().unwrap();
        s.set_installing(st.running);
        if st.running {
            let step = if st.stage > 0 {
                format!("Step {} of {}: {}", st.stage, st.stage_count, st.stage_text)
            } else {
                st.stage_text.clone()
            };
            s.set_install_step(step.into());
            s.set_install_progress(st.overall());
            let secs = st.started.map(|t| t.elapsed().as_secs()).unwrap_or(0);
            let item = if st.item.is_empty() { String::new() } else { format!("{}   ", st.item) };
            s.set_install_detail(
                format!("{item}{}:{:02} elapsed - keep RinkSide open until it says you're ready", secs / 60, secs % 60).into(),
            );
        }
        if s.get_install_log().len() != st.log.len() {
            s.set_install_log(st.log.clone().into());
        }
    }
    s.set_install_failure(a.install_failure.clone().into());
    let installed = a.cfg.installed();
    s.set_installed(installed);
    s.set_current_install(a.cfg.install_dir.clone().into());
    if installed {
        let pack = packs::installed_pack(&a.install_path());
        let in_use = if pack.is_empty() { "the game's own (2014-15)".to_string() } else { pack };
        if s.get_rosters_in_use() != in_use.as_str() {
            s.set_rosters_in_use(in_use.into());
        }
    }
    match a.roster.take() {
        Some(Ok(true)) => a.toast(format!("Rosters installed: {}", packs::installed_pack(&a.install_path()))),
        Some(Err(e)) => a.toast(format!("Rosters not updated: {e}")),
        _ => {}
    }
    if a.packs_changed {
        a.apply_pack_choices();
    }
    s.set_latest_art(a.cfg.latest_art);
    s.set_classic_rosters(a.cfg.classic_rosters);
    s.set_rosters_busy(a.roster.busy() || a.art.busy());

    // Play.
    a.finish_game_start();
    let running = a.game_running();
    s.set_game_running(running);
    s.set_launch_busy(a.launch.busy() || a.art.busy() || a.roster.busy() || a.moving.busy());
    s.set_server_host(a.cfg.server_host().into());
    if let Some(r) = a.report.take() {
        if !a.signed_out(&r) {
            let msg = if r.ok() { format!("Report sent ({}) - thanks!", r.str("report")) } else { r.error };
            a.toast(msg);
        }
    }
    s.set_report_busy(a.report.busy());

    // Account state.
    let signed_in = !a.cfg.token.is_empty();
    s.set_signed_in(signed_in);
    s.set_username(a.cfg.username.clone().into());
    s.set_initial(initial(&a.cfg.username).into());

    // Profile: loaded on the Profile page (and Play, which shows the rating),
    // again after Refresh.
    if signed_in && (page == "Profile" || page == "Play") && a.stats_for.as_deref() != Some(a.cfg.username.as_str()) && !a.stats.busy() {
        let path = format!("/api/players/{}", http::url_path(&a.cfg.username));
        let work = a.api("GET", path, None);
        a.stats.run(work);
        a.stats_for = Some(a.cfg.username.clone());
    }
    if let Some(r) = a.stats.take() {
        if r.ok() {
            s.set_profile(profile::profile(&r.body, &a.cfg.username));
            s.set_recent(model(profile::recent_games(&r.body, &a.cfg.username)));
        } else if !a.signed_out(&r) {
            a.toast(r.error);
        }
    }
    if !signed_in && s.get_profile().loaded {
        s.set_profile(Profile::default());
        s.set_recent(model(Vec::new()));
    }
    s.set_profile_busy(a.stats.busy());

    // Friends.
    a.poll_friends(s.get_friends_open() && page != "Account");
    if let Some(r) = a.friend_action.take() {
        if !r.ok() {
            if !a.signed_out(&r) {
                a.toast(r.error);
            }
        } else if r.str("status") == "requested" {
            a.toast("Friend request sent");
        }
        a.friends_at = None; // refresh now
    }
    if pushed.friends != a.friends_body {
        let body = &a.friends_body;
        let friends: Vec<Friend> = body
            .get("friends")
            .and_then(Value::as_array)
            .map(|list| {
                list.iter()
                    .map(|f| {
                        let name = f.get("username").and_then(Value::as_str).unwrap_or("");
                        Friend { name: name.into(), initial: initial(name).into(),
                        online: f.get("online").and_then(Value::as_bool).unwrap_or(false),
                        status: f.get("status").and_then(Value::as_str).unwrap_or("").into() }
                    })
                    .collect()
            })
            .unwrap_or_default();
        s.set_friends_online(friends.iter().filter(|f| f.online).count() as i32);
        s.set_friends(model(friends));
        let incoming = string_list(body, "incoming");
        s.set_incoming_requests(incoming.len() as i32);
        s.set_incoming(strings(incoming));
        s.set_outgoing(strings(string_list(body, "outgoing")));
        s.set_friends_loaded(body.is_object());
        pushed.friends = a.friends_body.clone();
    }
    if pushed.online != (a.online_body.clone(), a.friends_body.clone()) {
        let me = a.cfg.username.to_lowercase();
        let among = |key: &str, name: &str| {
            let n = name.to_lowercase();
            a.friends_body.get(key).and_then(Value::as_array).is_some_and(|list| {
                list.iter().any(|v| v.as_str().or_else(|| v.get("username").and_then(Value::as_str))
                    .is_some_and(|f| f.to_lowercase() == n))
            })
        };
        let players: Vec<OnlinePlayer> = a
            .online_body
            .get("players")
            .and_then(Value::as_array)
            .map(|list| {
                list.iter()
                    .filter_map(|p| {
                        let name = p.get("username").and_then(Value::as_str)?;
                        let relation = if name.to_lowercase() == me {
                            "You"
                        } else if among("friends", name) {
                            "Friend"
                        } else if among("outgoing", name) {
                            "Request sent"
                        } else if among("incoming", name) {
                            "Wants to be friends"
                        } else {
                            ""
                        };
                        Some(OnlinePlayer {
                            name: name.into(),
                            initial: initial(name).into(),
                            in_game: p.get("in_game").and_then(Value::as_bool).unwrap_or(false),
                            status: p.get("status").and_then(Value::as_str).unwrap_or("").into(),
                            relation: relation.into(),
                        })
                    })
                    .collect()
            })
            .unwrap_or_default();
        s.set_online_players(model(players));
        pushed.online = (a.online_body.clone(), a.friends_body.clone());
    }
    if !signed_in && s.get_friends_loaded() {
        a.friends_body = Value::Null;
    }
    s.set_friends_busy(a.friends.busy());
    s.set_friend_action_busy(a.friend_action.busy());

    // Settings.
    if installed && page == "Settings" {
        let gs = a.game_settings().clone();
        let fps = gs.int("fps_cap", -1); // uncapped unless chosen (nhl_settings.h)
        let effect = gs.str("ffx_effect", "bilinear");
        let (w, h) = (gs.int("window_width", 1920), gs.int("window_height", 1080));
        // As the game reads it (nhl_settings.h LoadDisplayMode): display_mode, else the old switch.
        let display = match gs.int("display_mode", -1) {
            m @ 0..=2 => m,
            _ => gs.bool("fullscreen", false) as i32,
        };
        let key = format!("{fps}/{display}/{w}x{h}/{}/{effect}/{}/{}", gs.int("supersampling", 1),
                          gs.int("anisotropic", 5), gs.bool("fxaa", false));
        if pushed.settings != key {
            s.set_fps_index(FPS_CAPS.iter().position(|&c| c == fps).unwrap_or(0) as i32);
            s.set_display_index(display);
            let mut sizes: Vec<String> = WINDOW_SIZES.iter().map(|(w, h)| format!("{w} x {h}")).collect();
            let size_index = match WINDOW_SIZES.iter().position(|&s| s == (w, h)) {
                Some(i) => i,
                None => {
                    sizes.push(format!("{w} x {h}"));
                    sizes.len() - 1
                }
            };
            s.set_window_sizes(strings(sizes));
            s.set_window_size_index(size_index as i32);
            s.set_render_index((gs.int("supersampling", 1) >= 2) as i32);
            let names = App::upscale_names(&effect);
            let effect_index = EFFECTS.iter().position(|&e| e == effect).unwrap_or(names.len() - 1);
            s.set_upscale_names(strings(names));
            s.set_upscale_index(effect_index as i32);
            let aniso = gs.int("anisotropic", 5);
            s.set_aniso_index(if (0..=5).contains(&aniso) { aniso } else { 5 });
            s.set_aa_index(gs.bool("fxaa", false) as i32);
            pushed.settings = key;
        }
    }
    let runner_key = format!("{}
{}", a.cfg.runner, a.cfg.proton_dir);
    if !cfg!(windows) && pushed.runner != runner_key {
        let (names, index) = a.runner_choices();
        s.set_runner_names(strings(names));
        s.set_runner_index(index);
        s.set_runner_note(a.runner_note().into());
        pushed.runner = runner_key;
    }
    s.set_update_busy(a.update.busy());
    s.set_update_note(a.update_note.clone().into());
    s.set_password_busy(a.password.busy());
    s.set_password_changes(a.password_changes);

    // The status line.
    let activity = if a.update.busy() {
        format!("Updating... {}%", a.update_progress.load(Ordering::Relaxed) / 10)
    } else if a.moving.busy() {
        let (done, total) = (a.move_done.load(Ordering::Relaxed), a.move_total.load(Ordering::Relaxed));
        if total > 0 {
            format!("Moving the game... {}%", done * 100 / total)
        } else {
            "Moving the game...".into()
        }
    } else if (a.art.busy() || a.launch.busy()) && a.art_total.load(Ordering::Relaxed) > 0 {
        format!(
            "Downloading player photos and team logos... {} of {}",
            a.art_done.load(Ordering::Relaxed),
            a.art_total.load(Ordering::Relaxed)
        )
    } else {
        String::new()
    };
    s.set_activity(activity.into());
    let toast = if a.toast_at.elapsed() < TOAST_FOR { a.toast.clone() } else { String::new() };
    if s.get_toast() != toast.as_str() {
        s.set_toast(toast.into());
    }
    if std::env::var_os("NHLLAUNCHER_DEMO").is_some() {
        demo(&s);
    }
}

/// NHLLAUNCHER_DEMO=1: sample data on every page, for reviewing the design
/// without a server or an install.
fn demo(s: &LauncherState) {
    use crate::RecentGame;
    // NHLLAUNCHER_DEMO=signedout: installed, nobody signed in (whatever
    // launcher.json says).
    if std::env::var("NHLLAUNCHER_DEMO").as_deref() == Ok("signedout") {
        s.set_signed_in(false);
        s.set_username("".into());
        s.set_incoming_requests(0);
        s.set_installed(true);
        s.set_current_install(r"D:\Games\NHL Legacy".into());
        s.set_server("https://nhllegacy.duckdns.org".into());
        return;
    }
    s.set_signed_in(true);
    s.set_username("RinkRat".into());
    s.set_initial("R".into());
    s.set_installed(true);
    s.set_current_install(r"D:\Games\NHL Legacy".into());
    s.set_install_to(r"D:\Games\NHL Legacy".into());
    s.set_iso_path(r"D:\Dumps\NHL Legacy.iso".into());
    s.set_rosters_in_use("RinkSide 2025-26 (Oct 20)".into());
    // NHLLAUNCHER_DEMO=fresh: just installed, before the rosters arrive.
    if std::env::var("NHLLAUNCHER_DEMO").as_deref() == Ok("fresh") {
        s.set_rosters_in_use("the game's own (2014-15)".into());
    }
    // NHLLAUNCHER_DEMO=classic: the game's own rosters, offline only.
    if std::env::var("NHLLAUNCHER_DEMO").as_deref() == Ok("classic") {
        s.set_classic_rosters(true);
        s.set_rosters_in_use("the game's own (2014-15)".into());
    }
    s.set_server_host("nhllegacy.duckdns.org".into());
    s.set_profile(Profile {
        loaded: true, username: "RinkRat".into(), joined: "2025-09-14".into(), elo: 1184,
        rank: "Starter".into(), rank_index: 2, placed: true, placement: "".into(),
        wins: 23, losses: 14, draws: 3, games: 40, goals_for: 131, goals_against: 102,
    });
    let game = |o: &str, elo: i32, score: &str, result: i32, e: &str, tone: i32| RecentGame {
        opponent: o.into(), opponent_elo: elo, score: score.into(), result, elo_text: e.into(), elo_tone: tone,
    };
    s.set_recent(model(vec![
        game("mapleleafs_fan", 1210, "4  -  2", 1, "1184  +14", 1),
        game("bigbadbruins", 1120, "1  -  3", 2, "1170  -11", 2),
        game("habs4life", 990, "2  -  2", 3, "Unranked", 0),
        game("oilerz", 1302, "5  -  4", 1, "1181  +19", 1),
    ]));
    s.set_friends(model(vec![
        Friend { name: "bigbadbruins".into(), initial: "B".into(), online: true,
                 status: "Queue: Ranked".into() },
        Friend { name: "habs4life".into(), initial: "H".into(), online: false, status: "".into() },
        Friend { name: "oilerz".into(), initial: "O".into(), online: true, status: "Playing Versus".into() },
    ]));
    s.set_friends_online(2);
    s.set_online_players(model(vec![
        OnlinePlayer { name: "bigbadbruins".into(), initial: "B".into(), in_game: true,
                       status: "Queue: Ranked".into(), relation: "Friend".into() },
        OnlinePlayer { name: "RinkRat".into(), initial: "R".into(), in_game: false,
                       status: "In launcher".into(), relation: "You".into() },
        OnlinePlayer { name: "sniper99".into(), initial: "S".into(), in_game: true,
                       status: "Playing Team Play".into(), relation: "".into() },
        OnlinePlayer { name: "twigs".into(), initial: "T".into(), in_game: false,
                       status: "In launcher".into(), relation: "".into() },
    ]));
    s.set_friends_loaded(true);
    s.set_incoming(strings(vec!["sens_army".into()]));
    s.set_incoming_requests(1);
    s.set_outgoing(strings(vec!["canucks99".into()]));
}
