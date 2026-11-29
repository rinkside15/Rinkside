//! Standalone Ctrl+C (Program.cs: Console.CancelKeyPress with e.Cancel = true, then Stop()):
//! the signal is swallowed and `on_interrupt` asks the relay to stop; the process then exits
//! normally once the relay has stopped.

use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

static HIT: AtomicBool = AtomicBool::new(false);

#[cfg(windows)]
unsafe extern "system" fn handler(kind: u32) -> i32 {
    // CTRL_C_EVENT 0, CTRL_BREAK_EVENT 1: the two .NET reports as CancelKeyPress.
    if kind <= 1 {
        HIT.store(true, Ordering::SeqCst);
        1
    } else {
        0
    }
}

#[cfg(unix)]
extern "C" fn handler(_: libc::c_int) {
    HIT.store(true, Ordering::SeqCst);
}

pub fn on_interrupt(f: impl Fn() + Send + 'static) {
    #[cfg(windows)]
    unsafe {
        windows_sys::Win32::System::Console::SetConsoleCtrlHandler(Some(handler), 1);
    }
    #[cfg(unix)]
    unsafe {
        libc::signal(libc::SIGINT, handler as extern "C" fn(libc::c_int) as libc::sighandler_t);
    }
    // The handler may only set a flag (it runs on a foreign thread / in signal context).
    std::thread::spawn(move || loop {
        std::thread::sleep(Duration::from_millis(20));
        if HIT.swap(false, Ordering::SeqCst) {
            f();
        }
    });
}
