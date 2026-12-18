//! The microphones on this PC, for voice chat's input device setting (the game's
//! `voice_input_device`, online/client/social/voice.h). The game matches the name against its
//! Windows audio endpoints' friendly names, so these are the same names.

use std::process::Command;

use crate::launch::hide_console;

/// The connected, enabled microphones' names ("Microphone (USB Audio)"), as Windows
/// shows them in Sound settings. Empty when they can't be listed.
#[cfg(windows)]
pub fn microphones() -> Vec<String> {
    // Capture endpoints are SWD\MMDEVAPI\{0.0.1.*} (render ones {0.0.0.*}); Status OK is
    // a connected, enabled device.
    let script = "[Console]::OutputEncoding=[Text.Encoding]::UTF8; \
        Get-PnpDevice -Class AudioEndpoint -PresentOnly | \
        Where-Object { $_.Status -eq 'OK' -and $_.InstanceId -like 'SWD\\MMDEVAPI\\{0.0.1.*' } | \
        ForEach-Object { $_.FriendlyName }";
    let mut cmd = Command::new("powershell");
    cmd.args(["-NoProfile", "-NonInteractive", "-Command", script]);
    hide_console(&mut cmd);
    lines(cmd)
}

/// Linux: the PulseAudio / PipeWire sources (not the monitors of outputs), by the
/// description Wine's audio driver gives the game too.
#[cfg(not(windows))]
pub fn microphones() -> Vec<String> {
    let mut cmd = Command::new("pactl");
    cmd.args(["list", "sources"]).env("LC_ALL", "C");
    let mut names: Vec<String> = Vec::new();
    for line in lines(cmd) {
        let line = line.trim();
        if let Some(name) = line.strip_prefix("Description:") {
            let name = name.trim();
            if !name.starts_with("Monitor of ") {
                names.push(name.to_string());
            }
        }
    }
    names
}

fn lines(mut cmd: Command) -> Vec<String> {
    let Ok(out) = cmd.output() else { return Vec::new() };
    let mut names: Vec<String> = String::from_utf8_lossy(&out.stdout)
        .lines()
        .map(|l| l.trim().to_string())
        .filter(|l| !l.is_empty())
        .collect();
    names.dedup();
    names
}
