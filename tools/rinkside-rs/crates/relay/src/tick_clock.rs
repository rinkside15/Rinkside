//! When ticks run. The default loop (Dedicated.MainLoop): deadlines one period apart; it sleeps
//! until about 1 ms before the next and runs every tick that is due, so after a stall the missed
//! ones run back to back. The precise clock (TickClock.cs, NHL_DEDICATED_TICKCLOCK=1): sleeps
//! until 0.3 ms before the tick and spins the rest; a tick half a period or more late re-anchors
//! the schedule instead of catching up.
//!
//! Rust's sleep on Windows uses a high-resolution waitable timer, so the default loop wakes
//! within about a millisecond, where .NET's Thread.Sleep(1) waits a whole 15.6 ms timer tick.

use std::thread;
use std::time::{Duration, Instant};

pub struct DefaultLoop {
    start: Instant,
    period_ms: f64,
    next_ms: f64,
}

impl DefaultLoop {
    pub fn new(start: Instant, period_ms: f64) -> DefaultLoop {
        DefaultLoop { start, period_ms, next_ms: start.elapsed().as_secs_f64() * 1000.0 }
    }

    /// The deadline of the tick about to run (telemetry measures input arrival against it).
    pub fn deadline_ms(&self) -> f64 {
        self.next_ms
    }

    /// Waits until a tick is due. Returns false (without waiting) if `stop` turned true.
    pub fn wait(&mut self, stop: &dyn Fn() -> bool) -> bool {
        loop {
            if stop() {
                return false;
            }
            let now = self.start.elapsed().as_secs_f64() * 1000.0;
            if now >= self.next_ms {
                return true;
            }
            let ms = ((self.next_ms - now) as i64 - 1).max(1);
            thread::sleep(Duration::from_millis(ms as u64));
        }
    }

    pub fn ran(&mut self) {
        self.next_ms += self.period_ms;
    }
}

pub struct Precise {
    period: f64,
    anchor: Instant,
    ticks: u64,
    due: Instant,
}

const SPIN: Duration = Duration::from_micros(300);

impl Precise {
    pub fn new(period_ms: f64) -> Precise {
        let now = Instant::now();
        Precise { period: period_ms / 1000.0, anchor: now, ticks: 0, due: now }
    }

    /// Waits for the next tick; returns how many ms late it started when that re-anchored the
    /// schedule, else 0.
    pub fn wait_next(&mut self) -> f64 {
        let spin_from = self.due.checked_sub(SPIN).unwrap_or(self.due);
        while let Some(d) = spin_from.checked_duration_since(Instant::now()) {
            thread::sleep(d);
        }
        while Instant::now() < self.due {
            std::hint::spin_loop();
        }
        let now = Instant::now();
        let mut late = 0.0;
        if now.duration_since(self.due).as_secs_f64() >= self.period / 2.0 {
            late = now.duration_since(self.due).as_secs_f64() * 1000.0;
            self.anchor = now;
            self.ticks = 0;
        }
        self.ticks += 1;
        // Whole periods from the anchor: adding a rounded period each tick would drift.
        self.due = self.anchor + Duration::from_secs_f64(self.ticks as f64 * self.period);
        late
    }
}

/// The tick thread above normal priority (the precise clock), as the C# relay sets it.
pub fn raise_priority() {
    #[cfg(windows)]
    unsafe {
        use windows_sys::Win32::System::Threading::{GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_ABOVE_NORMAL};
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    }
}
