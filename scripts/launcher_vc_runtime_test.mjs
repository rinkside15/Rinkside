// E2E: the Visual C++ runtime a release carries reaches only PCs that need it. Runs the real
// launcher (a copy, as a packaged release) against a mock update server twice:
//
//   node scripts/launcher_vc_runtime_test.mjs <launcher exe> <run dir> <Microsoft.VC143.CRT folder>
//
//   has-runtime: Windows' System32 has a recent runtime. The update downloads none of the
//     four DLLs and copies none into the game folder; Play downloads nothing either.
//   no-runtime:  RINKSIDE_SYSTEM32 points at an empty folder (a PC without the runtime).
//     The update downloads all four into payload/ and copies them beside the game; with
//     them deleted from the game folder, Play downloads them again before starting it.
//
// <run dir>/<scenario>/ gets app\ (the launcher + payload\manifest.toml), cfg\, install\
// (an nhllegacy.exe that exits at once), requests.txt (what the mock server was asked) and
// shot-*.png; <run dir>/result.txt the checks.
import { spawn, spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import http from "node:http";
import path from "node:path";

const [exe, dir, crt] = process.argv.slice(2);
if (!exe || !dir || !crt) throw new Error("usage: launcher_vc_runtime_test.mjs <launcher exe> <run dir> <VC143.CRT folder>");
const src = path.join(path.dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1")), "launcher_report_e2e");
fs.rmSync(dir, { recursive: true, force: true });
fs.mkdirSync(dir, { recursive: true });
const DLLS = ["msvcp140.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll"];
const VERSION = "9.9.9";

const results = [];
const step = (name, ok, detail = "") => {
  const line = `${ok ? "PASS" : "FAIL"}  ${name}${detail ? `  (${detail})` : ""}`;
  results.push(line);
  console.log(line);
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const waitFor = async (what, ms) => {
  for (let t = 0; t < ms; t += 250) {
    if (await what()) return true;
    await sleep(250);
  }
  return false;
};

// The mock server: an update channel whose release is the four runtime DLLs.
const bytes = Object.fromEntries(DLLS.map((d) => [d, fs.readFileSync(path.join(crt, d))]));
const sha = (b) => crypto.createHash("sha256").update(b).digest("hex");
const manifest = {
  version: VERSION, published: new Date().toISOString(),
  files: DLLS.map((d) => ({ path: `payload/${d}`, sha256: sha(bytes[d]), size: bytes[d].length })),
  install: Object.fromEntries(DLLS.map((d) => [`payload/${d}`, d])),
};
let requests = [];
const server = http.createServer((req, res) => {
  requests.push(`${req.method} ${req.url}`);
  const dll = DLLS.find((d) => req.url === `/updates/${VERSION}/payload/${d}`);
  if (dll) return res.writeHead(200, { "content-type": "application/octet-stream" }).end(bytes[dll]);
  if (req.url === "/updates/manifest.json") return res.writeHead(200, { "content-type": "application/json" }).end(JSON.stringify(manifest));
  res.writeHead(200, { "content-type": "application/json" }).end("{}");
});
await new Promise((r) => server.listen(0, "127.0.0.1", r));
const serverUrl = `http://127.0.0.1:${server.address().port}`;
const dllGets = () => requests.filter((r) => r.includes(`/updates/${VERSION}/payload/`)).length;
const has = (folder) => DLLS.filter((d) => fs.existsSync(path.join(folder, d)));

async function scenario(name, extraEnv) {
  const base = path.join(dir, name), app = path.join(base, "app"), cfg = path.join(base, "cfg"), install = path.join(base, "install");
  for (const d of [path.join(app, "payload"), cfg, install]) fs.mkdirSync(d, { recursive: true });
  const launcher = path.join(app, "RinkSide.exe");
  fs.copyFileSync(exe, launcher);
  fs.writeFileSync(path.join(app, "payload", "manifest.toml"), `[tool]\nversion = "0.0.1"\n`);
  const r = spawnSync("rustc", ["-O", path.join(src, "ok_game.rs"), "-o", "nhllegacy.exe"], { cwd: install, encoding: "utf8" });
  if (r.status !== 0) throw new Error(`rustc: ${r.stderr}`);
  fs.writeFileSync(path.join(cfg, "launcher.json"), JSON.stringify({
    install_dir: install, server: serverUrl, token: "e2e-token", username: "e2e_player",
    auto_update: true, latest_art: false, classic_rosters: true, theme: "light",
  }));
  requests = [];
  const port = 9300 + Math.floor(Math.random() * 600);
  const proc = spawn(launcher, [], {
    env: { ...process.env, ...extraEnv, RINKSIDE_CONFIG_DIR: cfg, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port}` },
    stdio: "ignore",
  });
  const log = () => { try { return fs.readFileSync(path.join(cfg, "logs", "launcher.log"), "utf8"); } catch { return ""; } };
  let ws, seq = 0;
  const pending = new Map();
  const send = (method, params = {}) => new Promise((resolve, reject) => {
    const id = ++seq;
    pending.set(id, { resolve, reject });
    ws.send(JSON.stringify({ id, method, params }));
  });
  const js = async (expr) => {
    const v = await send("Runtime.evaluate", { expression: `(async () => { ${expr} })()`, awaitPromise: true, returnByValue: true });
    if (v.exceptionDetails) throw new Error(v.exceptionDetails.exception?.description || v.exceptionDetails.text);
    return v.result.value;
  };
  const play = async () => {
    const sel = JSON.stringify(`#playCta [data-act="play_offline"]`);
    await waitFor(() => js(`const b = document.querySelector(${sel}); return !!b && !b.disabled;`), 15000);
    const starts = (log().match(/game started: /g) || []).length;
    await js(`document.querySelector(${sel}).click();`);
    return waitFor(() => (log().match(/game started: /g) || []).length > starts, 15000);
  };
  try {
    let target;
    for (let i = 0; i < 60 && !target; i++) {
      await sleep(500);
      try { target = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find((t) => t.type === "page"); } catch {}
    }
    if (!target) throw new Error("the launcher's WebView never answered on the debugging port");
    ws = new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((ok, e) => { ws.onopen = ok; ws.onerror = e; });
    ws.onmessage = (m) => {
      const msg = JSON.parse(m.data);
      const p = pending.get(msg.id);
      if (p) { pending.delete(msg.id); msg.error ? p.reject(new Error(msg.error.message)) : p.resolve(msg.result); }
    };
    await send("Emulation.setDeviceMetricsOverride", { width: 1280, height: 860, deviceScaleFactor: 1, mobile: false });
    step(`${name}: update checked`, await waitFor(() => requests.includes("GET /updates/manifest.json"), 15000));
    await sleep(3000); // the update's downloads and copies
    if (name === "has-runtime") {
      step(`${name}: update downloads none of the runtime DLLs`, dllGets() === 0, `${dllGets()} downloads`);
      step(`${name}: none in payload or the game folder`, has(path.join(app, "payload")).length === 0 && has(install).length === 0);
      step(`${name}: Play starts the game`, await play());
      step(`${name}: Play downloads nothing`, dllGets() === 0 && has(install).length === 0 && !/Visual C\+\+ runtime/.test(log()));
    } else {
      step(`${name}: update downloads all four into payload`, dllGets() === 4 && has(path.join(app, "payload")).length === 4, `${dllGets()} downloads`);
      step(`${name}: update copies them beside the game`, has(install).length === 4 &&
        DLLS.every((d) => sha(fs.readFileSync(path.join(install, d))) === sha(bytes[d])));
      for (const d of DLLS) fs.rmSync(path.join(install, d));
      const before = dllGets();
      step(`${name}: Play (game folder emptied) starts the game`, await play());
      step(`${name}: Play downloaded all four into the game folder first`, dllGets() - before === 4 && has(install).length === 4 &&
        DLLS.every((d) => sha(fs.readFileSync(path.join(install, d))) === sha(bytes[d])) &&
        /downloaded 4 Visual C\+\+ runtime DLLs into the game folder[\s\S]*game started: /.test(log()), `${dllGets() - before} downloads`);
      const again = dllGets();
      step(`${name}: Play again (copies there) downloads nothing`, (await play()) && dllGets() === again);
    }
    const { data } = await send("Page.captureScreenshot", { format: "png" });
    fs.writeFileSync(path.join(base, "shot-launcher.png"), Buffer.from(data, "base64"));
  } catch (e) {
    step(`${name}: run`, false, e.message);
  } finally {
    proc.kill();
    fs.writeFileSync(path.join(base, "requests.txt"), requests.join("\n") + "\n");
    await sleep(1000);
  }
}

await scenario("has-runtime", {});
const empty = path.join(dir, "empty-system32");
fs.mkdirSync(empty, { recursive: true });
await scenario("no-runtime", { RINKSIDE_SYSTEM32: empty });
server.close();

const fails = results.filter((l) => l.startsWith("FAIL")).length;
results.push(`${fails ? "FAILED" : "PASSED"}: ${results.length - fails}/${results.length}`);
fs.writeFileSync(path.join(dir, "result.txt"), results.join("\n") + "\n");
console.log(results.at(-1));
process.exit(fails ? 1 : 0);
