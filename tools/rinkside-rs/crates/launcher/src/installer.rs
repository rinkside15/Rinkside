//! Runs the installer (nhl-legacy-builder beside the launcher) and follows its
//! output: "[stage] n/count text" starts a step, "  12.3%  45.6 MB/s  <file>"
//! (redrawn with \r) is that step's progress, "ERROR: ..." is why it stopped.

use std::io::Read;
use std::path::PathBuf;
use std::process::{Command, Stdio};
use std::sync::{Arc, Mutex};
use std::time::Instant;

#[derive(Default)]
pub struct InstallState {
    pub running: bool,
    /// Set when a run ends; the UI takes it once.
    pub finished: bool,
    pub exit_code: i32,
    pub stage: u32,
    pub stage_count: u32,
    pub stage_text: String,
    /// The current step's progress, 0..1.
    pub progress: f32,
    /// The file the progress line names.
    pub item: String,
    pub error: String,
    pub log: String,
    pub started: Option<Instant>,
}

/// The installer's steps (copy off the disc, install RinkSide's files, unpack
/// the archives), weighted by how long they usually take.
const STAGE_SHARE: [f32; 3] = [0.35, 0.05, 0.60];

impl InstallState {
    /// One bar for the whole install.
    pub fn overall(&self) -> f32 {
        let p = self.progress.clamp(0.0, 1.0);
        if self.stage == 0 || self.stage_count == 0 {
            return 0.0;
        }
        if self.stage_count as usize == STAGE_SHARE.len() && self.stage as usize <= STAGE_SHARE.len() {
            let done: f32 = STAGE_SHARE[..self.stage as usize - 1].iter().sum();
            return done + STAGE_SHARE[self.stage as usize - 1] * p;
        }
        ((self.stage - 1) as f32 + p) / self.stage_count as f32
    }

    fn take_line(&mut self, line: &str) {
        let trimmed = line.trim_start();
        if let Some(pct) = trimmed.split('%').next().filter(|_| trimmed.contains('%')).and_then(|n| n.trim().parse::<f32>().ok()) {
            self.progress = pct / 100.0;
            if let Some(at) = line.find("MB/s") {
                self.item = line[at + 4..].trim().to_string();
            }
            return;
        }
        if let Some(rest) = line.strip_prefix("[stage] ") {
            let (counts, text) = rest.split_once(' ').unwrap_or((rest, ""));
            if let Some((n, count)) = counts.split_once('/') {
                if let (Ok(n), Ok(count)) = (n.parse(), count.parse()) {
                    self.stage = n;
                    self.stage_count = count;
                    self.stage_text = text.to_string();
                    self.item.clear();
                    self.progress = 0.0;
                    return;
                }
            }
        }
        if line.is_empty() {
            return;
        }
        if let Some(e) = line.strip_prefix("ERROR: ") {
            self.error = e.to_string();
        }
        self.log.push_str(line);
        self.log.push('\n');
    }
}

fn read_lines(mut pipe: impl Read, state: Arc<Mutex<InstallState>>) {
    let mut buf = [0u8; 4096];
    let mut line = Vec::new();
    loop {
        let n = match pipe.read(&mut buf) {
            Ok(0) | Err(_) => break,
            Ok(n) => n,
        };
        for &b in &buf[..n] {
            if b == b'\r' || b == b'\n' {
                let text = String::from_utf8_lossy(&line).into_owned();
                state.lock().unwrap().take_line(&text);
                line.clear();
            } else {
                line.push(b);
            }
        }
    }
    if !line.is_empty() {
        state.lock().unwrap().take_line(&String::from_utf8_lossy(&line));
    }
}

/// Starts an install of `iso` into `dir` in the background.
pub fn start(state: &Arc<Mutex<InstallState>>, builder: PathBuf, iso: String, dir: String, runner: String) {
    {
        let mut s = state.lock().unwrap();
        *s = InstallState {
            running: true,
            stage_count: 3,
            stage_text: "Checking your disc image".into(),
            exit_code: -1,
            started: Some(Instant::now()),
            ..Default::default()
        };
    }
    let state = Arc::clone(state);
    std::thread::spawn(move || {
        let mut cmd = Command::new(&builder);
        cmd.args(["install", "--iso", &iso, "--out", &dir]);
        if !cfg!(windows) {
            cmd.args(["--runner", &runner]);
        }
        cmd.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
        rinkside_core::launch::hide_console(&mut cmd);
        rinkside_core::launch::outside_appimage(&mut cmd);
        let mut child = match cmd.spawn() {
            Ok(c) => c,
            Err(_) => {
                let mut s = state.lock().unwrap();
                s.error = format!(
                    "couldn't start {} (it must sit next to the launcher)",
                    builder.file_name().unwrap_or_default().to_string_lossy()
                );
                s.exit_code = 1;
                s.running = false;
                s.finished = true;
                return;
            }
        };
        let out = child.stdout.take().expect("piped");
        let err = child.stderr.take().expect("piped");
        let (s1, s2) = (Arc::clone(&state), Arc::clone(&state));
        let readers = [std::thread::spawn(move || read_lines(out, s1)), std::thread::spawn(move || read_lines(err, s2))];
        for r in readers {
            let _ = r.join();
        }
        let code = child.wait().ok().and_then(|s| s.code()).unwrap_or(1);
        let mut s = state.lock().unwrap();
        s.exit_code = code;
        s.running = false;
        s.finished = true;
    });
}

#[cfg(test)]
mod tests {
    use super::InstallState;

    #[test]
    fn follows_the_builder_output() {
        let mut s = InstallState::default();
        s.take_line("[stage] 1/3 Copying the game from your disc");
        assert_eq!((s.stage, s.stage_count), (1, 3));
        assert_eq!(s.stage_text, "Copying the game from your disc");
        s.take_line("   50.0%    120.5 MB/s  media/big1.big      ");
        assert!((s.progress - 0.5).abs() < 1e-6);
        assert_eq!(s.item, "media/big1.big");
        assert!((s.overall() - 0.175).abs() < 1e-6);
        s.take_line("ERROR: Not enough free disk space at the install destination.");
        assert_eq!(s.error, "Not enough free disk space at the install destination.");
        assert!(s.log.contains("ERROR"));
    }
}
