// The last theme, before the first paint, so the window never flashes the
// other one. app.js takes over once the Rust side sends the saved choice.
try {
  var pref = localStorage.getItem("rs-theme") || "light";
  var dark = pref === "dark" || (pref === "system" && matchMedia("(prefers-color-scheme: dark)").matches);
  document.documentElement.dataset.theme = dark ? "dark" : "light";
} catch (e) {}
// Linux has no system call for rounded windows: the window is transparent
// there (tauri.linux.conf.json) and the page draws its own rounded edge.
if (/Linux/.test(navigator.platform)) document.documentElement.classList.add("linux");
