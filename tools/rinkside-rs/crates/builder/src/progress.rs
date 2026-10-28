//! The one-line progress display. The launcher reads these lines too: "  12.3%
//! 45.6 MB/s  <file>" redrawn with \r is the current step's progress, and
//! "[stage] n/count text" starts the next step.

use std::io::Write;
use std::time::{Duration, Instant};

pub const STAGE_COUNT: u32 = 3;

pub fn stage(n: u32, text: &str) {
    println!("[stage] {n}/{STAGE_COUNT} {text}");
    let _ = std::io::stdout().flush();
}

#[derive(Default)]
pub struct ProgressLine {
    start: Option<Instant>,
    last_draw: Option<Instant>,
}

impl ProgressLine {
    pub fn update(&mut self, done: u64, total: u64, current: &str) {
        let now = Instant::now();
        let start = *self.start.get_or_insert(now);
        // Throttled, but the 100% state is always drawn.
        if let Some(last) = self.last_draw {
            if done < total && now - last < Duration::from_millis(100) {
                return;
            }
        }
        self.last_draw = Some(now);
        let pct = if total == 0 { 100.0 } else { 100.0 * done as f64 / total as f64 };
        let secs = (now - start).as_secs_f64();
        let mbps = if secs > 0.01 { done as f64 / (1024.0 * 1024.0) / secs } else { 0.0 };
        // Under a typical 120-column console: long names keep their end.
        const MAX_NAME: usize = 60;
        let chars: Vec<char> = current.chars().collect();
        let name: String = if chars.len() > MAX_NAME {
            format!("...{}", chars[chars.len() - (MAX_NAME - 3)..].iter().collect::<String>())
        } else {
            current.to_string()
        };
        print!("\r  {pct:5.1}%  {mbps:7.1} MB/s  {name:<MAX_NAME$}");
        let _ = std::io::stdout().flush();
    }

    pub fn finish(&mut self) {
        if self.last_draw.is_some() {
            println!();
            let _ = std::io::stdout().flush();
        }
    }
}
