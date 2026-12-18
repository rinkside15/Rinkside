//! Ctrl+C on a standalone relay (Program.cs: CancelKeyPress, Stop, "Shutting down..."): a clean
//! stop, not a kill. Windows: CTRL_BREAK to the relay's own process group (the console event
//! .NET also reports as CancelKeyPress); elsewhere SIGINT.

use crate::client::Game;
use crate::harness::{until, R, T};
use crate::lobby::addr;
use crate::relay::{free_port, Exe, Relay};
use std::net::{Ipv4Addr, SocketAddr};
use std::time::Duration;

fn interrupt(r: &Relay) -> bool {
    #[cfg(windows)]
    unsafe {
        use windows_sys::Win32::System::Console::{GenerateConsoleCtrlEvent, CTRL_BREAK_EVENT};
        GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, r.pid()) != 0
    }
    #[cfg(not(windows))]
    {
        std::process::Command::new("kill").args(["-INT", &r.pid().to_string()]).status().is_ok_and(|s| s.success())
    }
}

pub fn ctrlc(t: &mut T, exe: &Exe) -> R {
    let dir = super::ticklog::scratch(t, "ctrlc");
    let port = free_port();
    let args: Vec<String> = ["30", "4", &port.to_string(), "2", "true"].iter().map(|s| s.to_string()).collect();
    let env = [("NHL_DEDICATED_TICKLOG", dir.display().to_string())];
    let mut r = t.keep(Relay::spawn_group(exe, &args, &env, port));
    let mut g = Game::new(addr(2), SocketAddr::from((Ipv4Addr::LOCALHOST, port)), 7);
    t.check(until(10000, || { g.connect(); g.pump(); g.accepted }), "a player is connected when Ctrl+C comes")?;
    t.check(interrupt(&r), "the interrupt was sent to the relay's process group")?;
    let code = r.wait_exit(Duration::from_secs(10));
    t.check(code == Some(0), format!("Ctrl+C ends the relay with exit code 0 ({code:?})"))?;
    t.check(r.out.all().iter().any(|l| l == "Shutting down..."), "stdout says Shutting down...")?;
    t.check(r.log_has("Server stopped"), "the log says Server stopped (the relay's own stop path ran)")?;
    g.pump();
    t.check(g.disconnected, "the connected player got a Disconnect")?;
    let f = super::ticklog::files(&dir, 0);
    t.check(f.len() == 1, "one tick log was written")?;
    let lines = super::ticklog::read_lines(&f[0]);
    t.check(lines.last().is_some_and(|l| l.contains(r#""k":"end""#)), "its end line is on disk")?;
    Ok(())
}
