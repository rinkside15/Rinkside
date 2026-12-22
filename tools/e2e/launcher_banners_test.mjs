// E2E: the banners on the launcher's Profile page, and a random banner for every 5 EASHL games. The real launcher, signed in
// to a real match server, with a stand-in Blaze that says how many EASHL games the player has. No game needed.
//
//   node tools/e2e/launcher_banners_test.mjs <launcher exe> <run dir> [<rinkside-match exe>]
//
// Without the match server's exe it runs online/matchserver/matchserver.py. Windows drives the launcher over the
// WebView2 DevTools protocol; Linux over WebKitWebDriver (package webkit2gtk-driver), so run it under xvfb-run
// without a screen.
//
// What could go wrong, each checked: Redeem lit before one is earned, or dead once it is; a double click
// redeeming twice; the reel stopping on another banner than the server gave; the redeemed one still locked, or
// lost after a restart; the page wider than the window; "Use this one" not reaching the server; a locked banner that can be put on; a broken or
// missing picture; Blaze down shown as "0 games"; the secret banner listed.
//
// <run dir> gets result.txt (PASS/FAIL lines), shot-*.png, cfg\, matchserver.db. About 40 s.
import { spawn, spawnSync } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import net from "node:net";
import path from "node:path";
import { fileURLToPath } from "node:url";

const [exeArg, dirArg, serverExe] = process.argv.slice(2);
if (!exeArg || !dirArg) throw new Error("usage: launcher_banners_test.mjs <launcher exe> <run dir> [<rinkside-match exe>]");
const exe = path.resolve(exeArg), dir = path.resolve(dirArg);
const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const windows = process.platform === "win32";
if (fs.existsSync(dir) && fs.readdirSync(dir).length && !fs.existsSync(path.join(dir, "result.txt"))) throw new Error(`${dir} isn't empty`);
fs.rmSync(dir, { recursive: true, force: true });
const cfg = path.join(dir, "cfg");
fs.mkdirSync(cfg, { recursive: true });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const results = [];
const step = (name, ok, detail = "") => {
  const line = `${ok ? "PASS" : "FAIL"}  ${name}${detail !== "" ? `  (${detail})` : ""}`;
  results.push(line);
  console.log(line);
};
async function until(what, fn, ms = 15000) {
  const end = Date.now() + ms;
  let last;
  while (Date.now() < end) {
    try { last = await fn(); if (last) return last; } catch (e) { last = e; }
    await sleep(150);
  }
  throw new Error(`never happened: ${what} (${last instanceof Error ? last.message : JSON.stringify(last)})`);
}
const freePort = () => new Promise((r) => { const s = net.createServer().listen(0, "127.0.0.1", () => { const { port } = s.address(); s.close(() => r(port)); }); });

// --- Blaze's stand-in: games < 0 is a Blaze that is down ---
let games = 4;
const blaze = http.createServer((req, res) => {
  if (!/\/players\/[^/]+\/otp$/.test(req.url)) { res.writeHead(404).end(); return; }
  if (games < 0) { res.writeHead(500).end(); return; }
  res.writeHead(200, { "Content-Type": "application/json" }).end(JSON.stringify({ games, wins: games, losses: 0, otl: 0, points: 9, goals: 6, assists: 3, level: 2 }));
}).listen(0, "127.0.0.1");
await new Promise((r) => blaze.on("listening", r));

const started = [];
const start = (cmd, args, opts = {}) => {
  const log = fs.openSync(path.join(dir, `${path.basename(cmd).replace(/\W+/g, "-")}.log`), "a");
  const p = spawn(cmd, args, { stdio: ["ignore", log, log], ...opts });
  started.push(p);
  return p;
};

// --- The launcher's window: evaluate, and take a picture ---
let view = null;
const appEnv = { RINKSIDE_CONFIG_DIR: cfg, NHLLAUNCHER_TAB: "Profile" };
async function openWindows() {
  const port = await freePort();
  const app = start(exe, [], { env: { ...process.env, ...appEnv, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port}`, WEBVIEW2_USER_DATA_FOLDER: path.join(dir, "webview") } });
  const target = await until("the launcher's WebView on its debugging port", async () => (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find((t) => t.type === "page"), 30000);
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r, e) => { ws.onopen = r; ws.onerror = e; });
  const pending = new Map();
  let seq = 0;
  ws.onmessage = (m) => { const msg = JSON.parse(m.data), p = pending.get(msg.id); if (p) { pending.delete(msg.id); msg.error ? p[1](new Error(msg.error.message)) : p[0](msg.result); } };
  const send = (method, params = {}) => new Promise((r, e) => { pending.set(++seq, [r, e]); ws.send(JSON.stringify({ id: seq, method, params })); });
  return {
    async js(body) {
      const r = await send("Runtime.evaluate", { expression: `(() => { ${body} })()`, returnByValue: true });
      if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
      return r.result.value;
    },
    shot: async () => (await send("Page.captureScreenshot", { format: "png" })).data,
    size: (width, height) => send("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 1, mobile: false }),
    async close() { ws.close(); app.kill(); await sleep(1500); },
  };
}
async function openLinux() {
  const port = await freePort();
  const driver = start("WebKitWebDriver", [`--port=${port}`], { env: { ...process.env, ...appEnv, TAURI_AUTOMATION: "true", TAURI_WEBVIEW_AUTOMATION: "true" } });
  const ask = async (method, at, body) => {
    const r = await (await fetch(`http://127.0.0.1:${port}${at}`, { method, body: body && JSON.stringify(body) })).json();
    if (r.value && r.value.error) throw new Error(`${r.value.error}: ${r.value.message}`);
    return r.value;
  };
  await until("WebKitWebDriver", () => ask("GET", "/status"));
  const { sessionId } = await ask("POST", "/session", { capabilities: { alwaysMatch: { "webkitgtk:browserOptions": { binary: exe, args: [] } } } });
  return {
    js: (body) => ask("POST", `/session/${sessionId}/execute/sync`, { script: body, args: [] }),
    shot: () => ask("GET", `/session/${sessionId}/screenshot`),
    size: (width, height) => ask("POST", `/session/${sessionId}/window/rect`, { width, height }),
    async close() { await ask("DELETE", `/session/${sessionId}`).catch(() => {}); driver.kill(); await sleep(800); },
  };
}
// Up once the page has drawn and the window has faded in.
const open = async () => { view = await (windows ? openWindows() : openLinux()); await until("the Profile page", () => js(`return !!document.querySelector('.page[data-page="Profile"]:not([hidden])') && !document.body.classList.contains("booting")`), 20000); await sleep(1200); };
const js = (body) => view.js(body);
const shot = async (name) => fs.writeFileSync(path.join(dir, `shot-${name}.png`), Buffer.from(await view.shot(), "base64"));
const text = (sel) => js(`return document.querySelector(${JSON.stringify(sel)}).textContent`);
const redeemButton = () => js(`const b = document.querySelector("#bnRedeemBtn"); return b.offsetParent ? (b.disabled ? "off" : "on") : "hidden"`);
const grid = () => js(`return [...document.querySelectorAll("#bnRandom .bn-card")].map((c) => ({ id: c.dataset.id, locked: c.classList.contains("locked"), off: c.disabled, on: c.classList.contains("on") }))`);
const settled = () => js(`const s = document.querySelector("#bnStage"); return s.classList.contains("won") ? s.querySelector("img").getAttribute("src").replace(/.*\\/|\\.webp$/g, "") : ""`);
const toBanners = async () => { await js(`document.querySelector("#banners").scrollIntoView()`); await sleep(400); };
// The page asks again every 45 s; here at once, past the server's 3 s cache.
const played = async (n) => { games = n; await sleep(3200); await js(`window.__TAURI__.core.invoke("call", { action: "refresh_banners", args: {} })`); };

try {
  // --- The match server, and a player on it ---
  const [port, tunnel, league] = [await freePort(), await freePort(), await freePort()];
  const keyFile = path.join(dir, "observer.key"), db = path.join(dir, "matchserver.db");
  fs.writeFileSync(keyFile, "observer-key-for-the-banner-rig");
  const args = ["--host", "127.0.0.1", "--http-port", port, "--tunnel-port", tunnel, "--league-port", league, "--db", db, "--no-discord-bot",
    "--blaze-api", `http://127.0.0.1:${blaze.address().port}/nhl14`, "--observer-key-file", keyFile].map(String);
  if (serverExe) start(path.resolve(serverExe), args, { cwd: dir });
  else start(windows ? "py" : "python3", [path.join(repo, "online/matchserver/matchserver.py"), ...args], { cwd: dir });
  const base = `http://127.0.0.1:${port}`;
  let token = "";
  const api = async (method, at, body) => {
    const r = await fetch(base + at, { method, headers: { "Content-Type": "application/json", ...(token && { Authorization: `Bearer ${token}` }) }, body: body && JSON.stringify(body) });
    return { status: r.status, body: await r.json() };
  };
  const signup = await until("the match server", async () => { const r = await api("POST", "/api/register", { username: "Banner_Rat_Long", password: "a-rig-password-1" }); return r.status === 200 && r; }, 20000);
  token = signup.body.token;
  fs.writeFileSync(path.join(cfg, "launcher.json"), JSON.stringify({ server: base, token, username: "Banner_Rat_Long", auto_update: false, theme: "light" }));

  // --- Four games: not yet ---
  await open();
  await until("the collection", async () => (await grid()).length > 0);
  step("4 games: 1 more to go, Redeem is off", await text("#bnHead") === "1 more EASHL game to go" && await redeemButton() === "off", await text("#bnHead"));
  const first = await grid();
  step("40 random banners, all locked and none can be put on", first.length === 40 && first.every((b) => b.locked && b.off), first.length);
  step("the secret banner isn't listed", !(await js(`return document.querySelector('[data-id="piracy_screen"]') !== null`)));
  const broken = await js(`return [...document.querySelectorAll(".bn-card")].filter((c) => { const i = c.querySelector("img"); return !i || !i.complete || !i.naturalWidth; }).map((c) => c.dataset.id)`);
  step("every banner has its picture", broken.length === 0, broken.join(", "));
  await shot("0-profile");
  const few = await js(`return [document.querySelectorAll("#bnShort .bn-card").length, document.querySelector("#bnAll").hidden, document.querySelector("#bnMore").textContent].join()`);
  step("a short row until Show all", few === "6,true,Show all 53", few);
  await toBanners();
  await shot("1-not-yet");

  // --- Eleven games: two, one per click whatever the clicking ---
  await played(11);
  await until("two to redeem", async () => await text("#bnHead") === "2 random banners to redeem");
  step("11 games: 2 to redeem, Redeem is on", await redeemButton() === "on");
  await shot("2-ready");
  await js(`const b = document.querySelector("#bnRedeemBtn"); b.click(); b.click(); b.click();`);
  await sleep(500);
  await shot("3-spinning");
  const one = await until("the reel to stop", settled);
  await sleep(1200);
  let server = (await api("GET", "/api/card-backgrounds")).body;
  let held = server.backgrounds.filter((b) => b.stat === "random" && b.unlocked).map((b) => b.id);
  step("three clicks redeemed one, and the reel stopped on it", held.length === 1 && held[0] === one && server.redeem.available === 1, `${held} / ${one}`);
  await shot("4-won");
  await js(`document.querySelector("#bnWear").click()`);
  await until("in use on the server", async () => (await api("GET", "/api/card-backgrounds")).body.equipped === one);
  await until("in use on the page", async () => (await grid()).some((b) => b.id === one && b.on && !b.locked));
  step("Use this one puts it on", (await api("GET", "/api/players/Banner_Rat_Long")).body.card_bg === one);

  await js(`document.querySelector("#bnRedeemBtn").click()`);
  const two = await until("the second one", async () => { const id = await settled(); return id && id !== one && id; });
  server = (await api("GET", "/api/card-backgrounds")).body;
  held = server.backgrounds.filter((b) => b.stat === "random" && b.unlocked).map((b) => b.id);
  step("Redeem another gives a different one, then none are left", held.length === 2 && held.includes(two) && await redeemButton() === "hidden", `${one}, ${two}`);

  // --- Restart: still there. Putting one on from the grid. ---
  await view.close();
  await open();
  await until("the collection", async () => (await grid()).filter((b) => !b.locked).length === 2);
  step("after a restart both are there, and the next one is 4 games away", await text("#bnHead") === "4 more EASHL games to go", await text("#bnHead"));
  await js(`document.querySelector('.bn-card[data-id="${two}"]').click()`);
  await until("the other one in use", async () => (await api("GET", "/api/card-backgrounds")).body.equipped === two);
  step("a click in the collection puts it on", true);
  await js(`document.querySelector("#bnMore").click(); document.querySelector("#bnRandomBox").scrollIntoView()`);
  await sleep(500);
  await shot("5-collection");
  await js(`document.querySelector("#bnChallenge").scrollIntoView()`);
  await sleep(300);
  await shot("6-challenges");

  // --- Blaze down ---
  await played(-1);
  await until("the page to say so", async () => (await text("#bnSub")).includes("couldn't be read"));
  step("Blaze down: says so, Redeem is off, the banners stay", await redeemButton() === "off" && (await grid()).filter((b) => !b.locked).length === 2);

  // --- Nothing past the window's edge, at its own size and its smallest, with the longest username ---
  for (const width of [1200, 960]) {
    await view.size(width, 740);
    await sleep(500);
    const over = await js(`const p = document.querySelector('.page[data-page="Profile"]');
      return Math.max(p.scrollWidth - p.clientWidth, Math.ceil(document.querySelector("#winClose").getBoundingClientRect().right) - innerWidth)`);
    step(`nothing sticks out of a window ${width} wide`, over <= 0, `${over} px`);
    await shot(`6-${width}`);
  }
  await view.size(1200, 740);

  // --- Dark ---
  await js(`document.querySelector("#bnMore").click(); document.documentElement.dataset.theme = "dark"`);
  await played(400);
  await until("plenty to redeem", async () => await redeemButton() === "on");
  await toBanners();
  await shot("7-dark");
} catch (e) {
  step("ran to the end", false, e.message);
  if (view) await shot("failure").catch(() => {});
} finally {
  if (view) await view.close().catch(() => {});
  for (const p of started) if (p.exitCode === null) windows ? spawnSync("taskkill", ["/pid", String(p.pid), "/t", "/f"]) : p.kill();
  blaze.close();
  const failed = results.filter((l) => l.startsWith("FAIL")).length;
  results.push(failed ? `${failed} FAILED` : "ALL PASSED");
  fs.writeFileSync(path.join(dir, "result.txt"), results.join("\n") + "\n");
  console.log(results.at(-1));
  process.exit(failed ? 1 : 0);
}
