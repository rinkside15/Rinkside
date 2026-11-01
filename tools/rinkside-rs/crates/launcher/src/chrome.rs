//! The frameless window's title bar and edges (ui/chrome.slint) as native
//! window moves, so Windows snap and Linux window managers keep working.
//! Shared by the launcher and setup (setup includes this file).

use slint::winit_030::winit::window::ResizeDirection;
use slint::winit_030::WinitWindowAccessor;

pub fn start_drag(window: &slint::Window) {
    window.with_winit_window(|w| {
        let _ = w.drag_window();
    });
}

pub fn start_resize(window: &slint::Window, direction: i32) {
    let dir = match direction {
        0 => ResizeDirection::North,
        1 => ResizeDirection::NorthEast,
        2 => ResizeDirection::East,
        3 => ResizeDirection::SouthEast,
        4 => ResizeDirection::South,
        5 => ResizeDirection::SouthWest,
        6 => ResizeDirection::West,
        _ => ResizeDirection::NorthWest,
    };
    window.with_winit_window(|w| {
        let _ = w.drag_resize_window(dir);
    });
}

/// Windows 11 rounds a frameless window's corners only when asked (Windows 10
/// ignores the request). False until the native window exists.
#[cfg(windows)]
pub fn round_corners(window: &slint::Window) -> bool {
    use slint::winit_030::winit::platform::windows::{CornerPreference, WindowExtWindows};
    window.with_winit_window(|w| w.set_corner_preference(CornerPreference::Round)).is_some()
}

#[cfg(not(windows))]
pub fn round_corners(_window: &slint::Window) -> bool {
    true
}

/// Wires a window's WindowChrome global: `$global` is that crate's generated
/// WindowChrome type. Returns a timer keeping the maximized state current
/// (it also rounds the corners once the native window is up).
macro_rules! wire_chrome {
    ($ui:expr, $global:ty) => {{
        use slint::ComponentHandle;
        let chrome = $ui.global::<$global>();
        let weak = $ui.as_weak();
        chrome.on_minimize(move || {
            if let Some(ui) = weak.upgrade() {
                ui.window().set_minimized(true);
            }
        });
        let weak = $ui.as_weak();
        chrome.on_toggle_maximize(move || {
            if let Some(ui) = weak.upgrade() {
                let w = ui.window();
                w.set_maximized(!w.is_maximized());
            }
        });
        chrome.on_close(move || {
            let _ = slint::quit_event_loop();
        });
        let weak = $ui.as_weak();
        chrome.on_start_drag(move || {
            if let Some(ui) = weak.upgrade() {
                crate::chrome::start_drag(ui.window());
            }
        });
        let weak = $ui.as_weak();
        chrome.on_start_resize(move |dir| {
            if let Some(ui) = weak.upgrade() {
                crate::chrome::start_resize(ui.window(), dir);
            }
        });
        // Maximizing by snap or double-click happens outside our buttons.
        let weak = $ui.as_weak();
        let timer = slint::Timer::default();
        let mut rounded = false;
        timer.start(slint::TimerMode::Repeated, std::time::Duration::from_millis(200), move || {
            if let Some(ui) = weak.upgrade() {
                if !rounded {
                    rounded = crate::chrome::round_corners(ui.window());
                }
                let maximized = ui.window().is_maximized();
                let chrome = ui.global::<$global>();
                if chrome.get_maximized() != maximized {
                    chrome.set_maximized(maximized);
                }
            }
        });
        timer
    }};
}
pub(crate) use wire_chrome;
