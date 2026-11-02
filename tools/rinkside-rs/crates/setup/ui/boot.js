// Before the first paint. The window stays hidden until the first state
// (with the launcher's light or dark setting) has drawn.
// Linux has no system call for rounded windows: the window is transparent
// there (tauri.linux.conf.json) and the page draws its own rounded edge.
if (/Linux/.test(navigator.platform)) document.documentElement.classList.add("linux");
