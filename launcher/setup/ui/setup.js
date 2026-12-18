// The setup window. The Rust side (src/main.rs) sends one state object
// whenever anything changes (the "state" event); this draws it, and every
// button, field and switch goes back as call(action, args).

(() => {
  "use strict";

  const TAURI = window.__TAURI__;
  const bridge = TAURI
    ? { invoke: TAURI.core.invoke, listen: TAURI.event.listen, win: TAURI.window.getCurrentWindow() }
    : null;
  const $ = (s) => document.querySelector(s);
  const win = bridge && bridge.win;

  let S = null;
  let lastJson = "";

  function call(action, args = {}) {
    if (!bridge) return Promise.resolve();
    return bridge.invoke("call", { action, args }).then(apply).catch((e) => console.error("call", action, e));
  }
  function apply(next) {
    if (!next) return;
    const json = JSON.stringify(next);
    if (json === lastJson) return;
    lastJson = json;
    S = next;
    render();
  }

  // Only touch what changed, so focus, hover and running animations are left alone.
  function setText(el, v) { v = String(v ?? ""); if (el.textContent !== v) el.textContent = v; }
  function show(el, on) { if (el.hidden === !!on) el.hidden = !on; }
  // A switch flips at once; the Rust side's answer confirms it.
  const held = (el) => el._hold && el._hold > Date.now();

  // --- Theme: the launcher's setting, or the system's for "system" ---------------
  const darkQuery = matchMedia("(prefers-color-scheme: dark)");
  function applyTheme() {
    const pref = (S && S.theme) || "light";
    const dark = pref === "dark" || (pref === "system" && darkQuery.matches);
    document.documentElement.dataset.theme = dark ? "dark" : "light";
  }
  darkQuery.addEventListener("change", applyTheme);

  // --- Controls -------------------------------------------------------------
  $("#winMin").addEventListener("click", () => win && win.minimize());
  $("#winClose").addEventListener("click", () => win && win.close());

  const folder = $("#folder");
  folder.addEventListener("input", () => call("folder", { value: folder.value }));
  folder.addEventListener("keydown", (e) => { if (e.key === "Enter") call("install"); });
  $("#browse").addEventListener("click", () => call("browse"));
  for (const id of ["desktop", "menu"]) {
    const el = $("#" + id);
    el.setAttribute("role", "switch");
    el.addEventListener("click", () => {
      const on = el.getAttribute("aria-checked") !== "true";
      el.setAttribute("aria-checked", String(on));
      el._hold = Date.now() + 900;
      call(id, { on });
    });
  }
  $("#install").addEventListener("click", () => call("install"));
  $("#cancel").addEventListener("click", () => call("cancel"));
  $("#again").addEventListener("click", () => call("show_form"));
  $("#open").addEventListener("click", () => call("open_installed"));

  function setSwitch(el, on, enabled) {
    el.disabled = !enabled;
    if (!held(el)) el.setAttribute("aria-checked", String(!!on));
  }

  function render() {
    applyTheme();
    const installed = S.screen === "installed";
    const form = S.screen === "form";
    const working = S.screen === "working";
    show($("#formPage"), !installed);
    show($("#installedPage"), installed);

    if (document.activeElement !== folder && folder.value !== S.folder) folder.value = S.folder;
    folder.disabled = !form;
    $("#folderField").classList.toggle("off", !form);
    $("#browse").disabled = !form;
    setText($("#menuLabel"), S.menu_label);
    setSwitch($("#desktop"), S.desktop_shortcut, form);
    setSwitch($("#menu"), S.menu_shortcut, form);

    show($("#error"), form && S.error);
    setText($("#errorText"), S.error);

    show($("#working"), working);
    setText($("#status"), S.status);
    setText($("#percent"), Math.round(S.progress * 100) + "%");
    $("#meter").style.width = (S.progress * 100).toFixed(1) + "%";

    show($("#formActions"), form);
    setText($("#installText"), S.error ? "Try again" : "Install");
    $("#install").disabled = !S.folder.trim();

    setText($("#installedAt"), S.installed_at);
    $("#installedAt").title = S.installed_at;
  }

  if (!bridge) {
    document.body.classList.remove("booting");
    return;
  }
  bridge.listen("state", (e) => apply(e.payload));
  bridge.invoke("snapshot").then((s) => {
    apply(s);
    // Shown once it has drawn, then faded in.
    requestAnimationFrame(() => requestAnimationFrame(() => {
      if (win && win.show) win.show();
      document.body.classList.remove("booting");
    }));
  });
})();
