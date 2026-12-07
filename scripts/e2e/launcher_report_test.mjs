// E2E: a game Windows can't start (0xC0000142) is logged by the launcher and sent by
// "Report a problem", and a launcher whose window can't open still reports. Driven in the
// real launcher (WebView2 over the DevTools protocol) against a mock server.
//
//   node scripts/e2e/launcher_report_test.mjs <launcher exe> <run dir>
//
// <run dir> gets install\ (nhllegacy.exe built from scripts/e2e/launcher_report_e2e: it imports
// a DLL whose DllMain fails, so Windows stops it with a real 0xC0000142, plus an empty
// dxgi.dll standing in for a mod leftover), cfg\ (RINKSIDE_CONFIG_DIR: signed in to the mock
// server, classic rosters so Play starts the game with no syncs), report-*.txt (what the
// mock server received), shot-*.png and result.txt.
//
// Checks: Play leaves a launcher.log line with the code and its name and the runtime DLL
// list and ordered diagnostic DLL events, with two independent process-attach markers;
// the notice names the DLL and the error and points at Report a problem; Report a problem sends
// with no game log, and the report carries the code, the DLL list (System32's msvcp140.dll,
// the stray dxgi.dll) and the log; with a WebView2 folder that doesn't exist the launcher
// sends a "window failed" report and shows a message box instead of vanishing.
import { spawn, spawnSync } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import path from "node:path";

const [exe, dir] = process.argv.slice(2);
if (!exe || !dir) throw new Error("usage: launcher_report_test.mjs <launcher exe> <run dir>");
const src = path.join(path.dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1")), "launcher_report_e2e");
const cfg = path.join(dir, "cfg"), install = path.join(dir, "install");
fs.rmSync(dir, { recursive: true, force: true });
fs.mkdirSync(cfg, { recursive: true });
fs.mkdirSync(install, { recursive: true });

const results = [];
const step = (name, ok, detail = "") => {
  const line = `${ok ? "PASS" : "FAIL"}  ${name}${detail ? `  (${detail})` : ""}`;
  results.push(line);
  console.log(line);
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// The game that can't start. Instrument the fixture copy so two process attaches are
// independently observable even though neither start reaches main().
const fixture = fs.readFileSync(path.join(src, "dllinit_fail.rs"), "utf8").replace(
  "    (reason != DLL_PROCESS_ATTACH) as i32",
  `    if reason == DLL_PROCESS_ATTACH {
        use std::io::Write;
        if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open("dll-starts.txt") {
            let _ = writeln!(f, "{}", std::process::id());
        }
        if std::path::Path::new("recover-on-second-start").exists()
            && std::fs::read_to_string("dll-starts.txt").unwrap_or_default().lines().count() >= 2 {
            return 1;
        }
    }
    (reason != DLL_PROCESS_ATTACH) as i32`
);
fs.writeFileSync(path.join(install, "dllinit_fail.rs"), fixture);
fs.writeFileSync(path.join(install, "fake_game.rs"), fs.readFileSync(path.join(src, "fake_game.rs"), "utf8").replace(
  "fn main() {",
  'fn main() { if std::path::Path::new("recover-on-second-start").exists() { std::thread::sleep(std::time::Duration::from_secs(60)); }'
));
for (const [file, args] of [["dllinit_fail.rs", ["--crate-type", "cdylib", "-o", "dllinit_fail.dll"]], ["fake_game.rs", ["-o", "nhllegacy.exe"]]]) {
  const r = spawnSync("rustc", ["-O", path.join(install, file), ...args], { cwd: install, encoding: "utf8" });
  if (r.status !== 0) throw new Error(`rustc ${file}: ${r.stderr}`);
}
for (const f of fs.readdirSync(install)) if (f.endsWith(".pdb")) fs.rmSync(path.join(install, f));
fs.writeFileSync(path.join(install, "dxgi.dll"), "");

// The mock server: 200 {} for everything, and it keeps what /api/reports gets.
const reports = [];
const server = http.createServer((req, res) => {
  let body = "";
  req.on("data", (c) => (body += c));
  req.on("end", () => {
    if (req.method === "POST" && req.url === "/api/reports") {
      reports.push(body);
      fs.writeFileSync(path.join(dir, `report-${reports.length}.txt`), body);
      res.writeHead(200, { "content-type": "application/json" }).end(JSON.stringify({ report: `r${reports.length}` }));
      return;
    }
    res.writeHead(200, { "content-type": "application/json" }).end("{}");
  });
});
await new Promise((r) => server.listen(0, "127.0.0.1", r));
const serverUrl = `http://127.0.0.1:${server.address().port}`;
fs.writeFileSync(path.join(cfg, "launcher.json"), JSON.stringify({
  install_dir: install, server: serverUrl, token: "e2e-token", username: "e2e_player",
  auto_update: false, latest_art: false, classic_rosters: true, theme: "light",
}));

const launcherLog = () => {
  try { return fs.readFileSync(path.join(cfg, "logs", "launcher.log"), "utf8"); } catch { return ""; }
};
const waitFor = async (what, ms) => {
  for (let t = 0; t < ms; t += 250) {
    if (await what()) return true;
    await sleep(250);
  }
  return false;
};

// --- 1. The game can't start; Report a problem sends it ------------------------------
const port = 9300 + Math.floor(Math.random() * 600);
let app = spawn(exe, [], {
  env: { ...process.env, RINKSIDE_CONFIG_DIR: cfg, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port}` },
  stdio: "ignore",
});
let ws, seq = 0;
const pending = new Map();
const send = (method, params = {}) => new Promise((resolve, reject) => {
  const id = ++seq;
  pending.set(id, { resolve, reject });
  ws.send(JSON.stringify({ id, method, params }));
});
const js = async (expr) => {
  const r = await send("Runtime.evaluate", { expression: `(async () => { ${expr} })()`, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
  return r.result.value;
};
const shot = async (name) => {
  const { data } = await send("Page.captureScreenshot", { format: "png" });
  fs.writeFileSync(path.join(dir, `shot-${name}.png`), Buffer.from(data, "base64"));
};
const toast = () => js(`return document.querySelector("#toastText").textContent;`);

try {
  let target;
  for (let i = 0; i < 60 && !target; i++) {
    await sleep(500);
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json`)).json();
      target = list.find((t) => t.type === "page");
    } catch {}
  }
  if (!target) throw new Error("the launcher's WebView never answered on the debugging port");
  ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r, e) => { ws.onopen = r; ws.onerror = e; });
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    const p = pending.get(msg.id);
    if (!p) return;
    pending.delete(msg.id);
    msg.error ? p.reject(new Error(msg.error.message)) : p.resolve(msg.result);
  };
  await send("Emulation.setDeviceMetricsOverride", { width: 1280, height: 860, deviceScaleFactor: 1, mobile: false });
  step("launcher.log: start line", await waitFor(() => /RinkSide \S+ started on Windows/.test(launcherLog()), 5000));

  const playSel = `#playCta [data-act="play_offline"]`;
  step("Play offline button shows", await waitFor(() => js(`const b = document.querySelector(${JSON.stringify(playSel)}); return !!b && !b.disabled;`), 10000));
  await js(`document.querySelector(${JSON.stringify(playSel)}).click();`);
  const ended = await waitFor(() => /game ended after .* with code 0xC0000142 STATUS_DLL_INIT_FAILED/.test(launcherLog()), 15000);
  step("launcher.log: game ended with 0xC0000142 and its name", ended);
  step("launcher.log: runtime DLL list with System32's msvcp140.dll and the stray dxgi.dll",
    /msvcp140\.dll: .*System32\\msvcp140\.dll \(version 14\./i.test(launcherLog()) && /dxgi\.dll: .*install\\dxgi\.dll/i.test(launcherLog()));
  step("launcher.log: completed DLL diagnosis", await waitFor(() => /--- end DLL diagnosis ---/.test(launcherLog()), 25000));
  // The loader's own error names the DLL; its copy's path, version and size come from the load events
  // (load order alone would name dllinit_fail.dll's own dependency, vcruntime140.dll, loaded after it).
  const lastDll = /failing DLL: .*dllinit_fail\.dll \(version [^,]+, \d+ bytes\)/i;
  step("launcher.log: the failing DLL is dllinit_fail.dll, with path, version and size", lastDll.test(launcherLog()));
  // The diagnosis breaks on each DLL's entry point: the last "DLL init" before the exit is the failing one
  // (Windows itself tells a debugger nothing; the fixture prints nothing either).
  const lastInit = (t) => (t.match(/DLL init: (.*)/g) || []).pop() || "";
  step("launcher.log: the last DLL init before the exit is dllinit_fail.dll",
    /dllinit_fail\.dll/i.test(lastInit(launcherLog())) && /DLL init: [\s\S]*EXIT_PROCESS 0xC0000142/.test(launcherLog()), lastInit(launcherLog()));
  step("launcher.log: diagnostic exit and full DLL list",
    /EXIT_PROCESS 0xC0000142/.test(launcherLog()) && /full DLL load list \(in order\):[\s\S]*dllinit_fail\.dll/i.test(launcherLog()));
  const starts = fs.existsSync(path.join(install, "dll-starts.txt")) ? fs.readFileSync(path.join(install, "dll-starts.txt"), "utf8").trim().split(/\r?\n/) : [];
  step("game started exactly twice with distinct process IDs", starts.length === 2 && new Set(starts).size === 2, starts.join(", "));
  step("launcher.log: one normal start and one diagnostic start",
    (launcherLog().match(/game started: /g) || []).length === 1 && (launcherLog().match(/diagnostic game started \(pid /g) || []).length === 1);
  step("notice names the error and points at Report a problem",
    await waitFor(async () => /couldn't start \(error 0xC0000142: a DLL the game loads failed to start\)\.[\s\S]*Press Report a problem/.test(await toast()), 3000),
    await toast());
  step("notice names dllinit_fail.dll", /dllinit_fail\.dll/i.test(await toast()));
  await shot("1-startup-failure-notice");

  await js(`document.querySelector("#reportBtn").click();`);
  step("Report a problem sends with no game log", await waitFor(() => reports.length === 1, 10000));
  const r = reports[0] || "";
  step("report: header (user, server, no game log)", r.startsWith(`launcher: user e2e_player, server ${serverUrl}, log none\n`), r.split("\n")[0]);
  step("report: launcher version and Windows build", /--- launcher ---\nlauncher \d+\.\d+\.\d+ on Windows 10\.0\.\d+/.test(r));
  step("report: runtime DLLs", /msvcp140\.dll: .*System32/i.test(r) && /dxgi\.dll: .*install\\dxgi\.dll/i.test(r) && /game folder DLLs: dllinit_fail\.dll, dxgi\.dll/.test(r));
  step("report: launcher.log with the 0xC0000142 line", /--- launcher\.log ---[\s\S]*code 0xC0000142 STATUS_DLL_INIT_FAILED/.test(r));
  step("report: the failing DLL is dllinit_fail.dll, with path, version and size", lastDll.test(r));
  step("report: diagnostic DLL load and exit events", /LOAD_DLL .*dllinit_fail\.dll/i.test(r) && /EXIT_PROCESS 0xC0000142/.test(r));
  step("report: the last DLL init is dllinit_fail.dll", /dllinit_fail\.dll/i.test(lastInit(r)));
  step("report: no session token in it", !r.includes("e2e-token"));
  step("notice: Report sent", await waitFor(async () => /Report sent \(r1\)/.test(await toast()), 3000), await toast());
  await shot("2-report-sent");

  // A transient failure: exactly the same executable succeeds on the diagnostic retry.
  // Retain both markers separately so the failure case stays independently verifiable.
  fs.renameSync(path.join(install, "dll-starts.txt"), path.join(install, "failed-dll-starts.txt"));
  fs.writeFileSync(path.join(install, "recover-on-second-start"), "");
  const beforeRecovery = launcherLog().length;
  await js(`document.querySelector(${JSON.stringify(playSel)}).click();`);
  step("successful retry: detaches after 15 seconds", await waitFor(() => /the second start worked; detached after 15 s/.test(launcherLog().slice(beforeRecovery)), 25000));
  step("successful retry: notice says the second start worked", await waitFor(async () => /The second start worked/.test(await toast()), 3000));
  const recoveryStarts = fs.readFileSync(path.join(install, "dll-starts.txt"), "utf8").trim().split(/\r?\n/);
  const recoveredPid = Number(recoveryStarts.at(-1));
  let alive = false;
  try { process.kill(recoveredPid, 0); alive = true; } catch {}
  step("successful retry: two starts and detached game is alive", recoveryStarts.length === 2 && new Set(recoveryStarts).size === 2 && alive, recoveryStarts.join(", "));
  await shot("3-second-start-worked");
  if (alive) process.kill(recoveredPid);
  fs.rmSync(path.join(install, "recover-on-second-start"));
} catch (e) {
  step("run", false, e.message);
} finally {
  app.kill();
}
await sleep(1000);

// --- 2. The launcher's window can't open ---------------------------------------------
// A WebView2 folder that doesn't exist: the same failure as a missing or broken runtime.
app = spawn(exe, [], {
  env: { ...process.env, RINKSIDE_CONFIG_DIR: cfg, WEBVIEW2_BROWSER_EXECUTABLE_FOLDER: path.join(dir, "no-webview2") },
  stdio: "ignore",
});
const before = reports.length;
const sent = await waitFor(() => reports.length > before, 20000);
step("window failure: a report is sent", sent);
const w = reports[before] || "";
step("window failure: report names it and carries launcher.log",
  w.startsWith("launcher: window failed to open: ") && w.includes("--- launcher.log ---"), w.split("\n")[0]);
step("window failure: launcher.log line", /window failed: /.test(launcherLog()));
step("window failure: launcher waits on its message box (didn't vanish)", await waitFor(() => app.exitCode === null, 1000) && app.exitCode === null);
app.kill();

server.close();
const fails = results.filter((l) => l.startsWith("FAIL")).length;
results.push(`${fails ? "FAILED" : "PASSED"}: ${results.length - fails}/${results.length}`);
fs.writeFileSync(path.join(dir, "result.txt"), results.join("\n") + "\n");
console.log(results.at(-1));
process.exit(fails ? 1 : 0);
