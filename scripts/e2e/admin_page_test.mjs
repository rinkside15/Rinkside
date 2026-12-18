// E2E: the website's admin dashboard (/admin, online/matchserver/web/admin.html) loads for an
// admin, in real headless Chrome over the DevTools protocol, against a throwaway match server.
//
//   node scripts/e2e/admin_page_test.mjs <run dir> [chrome exe]
//
// Starts online/matchserver on 127.0.0.1 with a temp database and an admins file holding one
// Discord id, registers that admin and a non-admin, then opens /admin signed in as each (the
// site keeps its session in localStorage "rs-session"). Checks: no script error on the page,
// the admin sees the dashboard (header, Overview tiles, their name) and every tab opens, the
// non-admin sees the "isn't on the admin list" gate, signed out sees the sign-in gate.
// Writes <run dir>\shot-*.png and result.txt; exits 1 when a check fails.
import { spawn } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import os from "node:os";

const [dir, chromeArg] = process.argv.slice(2);
if (!dir) throw new Error("usage: admin_page_test.mjs <run dir> [chrome exe]");
const chrome = chromeArg || "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe";
const repo = path.resolve(path.dirname(new URL(import.meta.url).pathname.replace(/^\/(\w:)/, "$1")), "..", "..");
fs.rmSync(dir, { recursive: true, force: true });
fs.mkdirSync(dir, { recursive: true });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const results = [];
const step = (name, ok, detail = "") => {
  const line = `${ok ? "PASS" : "FAIL"}  ${name}${detail ? `  (${detail})` : ""}`;
  results.push(line);
  console.log(line);
};

// The match server: prints "<base> <admin token> <other token>" once up, stops when stdin closes.
const server = spawn("py", ["-c", `
import os, sys, json, tempfile, urllib.request
sys.path.insert(0, ${JSON.stringify(path.join(repo, "online", "matchserver"))})
import matchserver
matchserver.PASSWORD_COST = 2**4
tmp = tempfile.mkdtemp()
admins = os.path.join(tmp, "admins.txt")
open(admins, "w").write("42\\n")
s = matchserver.MatchServer(os.path.join(tmp, "t.db"), "127.0.0.1", 0, server_key="k", tunnel_port=0,
                            admins_file=admins)
s.start()
base = f"http://127.0.0.1:{s.http_port}"
def register(name):
    req = urllib.request.Request(base + "/api/register", json.dumps({"username": name, "password": "correct horse"}).encode(),
                                 {"Content-Type": "application/json"})
    return json.load(urllib.request.urlopen(req))["token"]
admin, other = register("Admin"), register("Other")
with s.accounts._db as db:
    db.execute("UPDATE users SET discord_id = '42' WHERE username = 'Admin'")
print(base, admin, other, flush=True)
sys.stdin.read()
s.stop()
`], { stdio: ["pipe", "pipe", "inherit"] });
const [base, adminToken, otherToken] = await new Promise((resolve, reject) => {
  let out = "";
  server.stdout.on("data", (d) => { out += d; if (out.includes("\n")) resolve(out.trim().split(/\s+/)); });
  server.on("exit", (c) => reject(new Error(`match server exited (${c})`)));
});

const port = 9300 + Math.floor(Math.random() * 600);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), "admin-e2e-"));
const browser = spawn(chrome, ["--headless=new", `--remote-debugging-port=${port}`, `--user-data-dir=${profile}`,
  "--window-size=1400,1000", "--no-first-run", "about:blank"], { stdio: "ignore" });

let ws, seq = 0;
const pending = new Map();
const errors = [];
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
// Opens /admin with this session (null: signed out) and waits for the page to settle.
const open = async (token) => {
  await send("Page.navigate", { url: base + "/admin.html" });
  await sleep(500);
  await js(`${token ? `localStorage.setItem("rs-session", JSON.stringify({ token: ${JSON.stringify(token)} }));`
            : `localStorage.removeItem("rs-session");`}`);
  errors.length = 0;
  await send("Page.navigate", { url: base + "/admin" });
  await sleep(2500);
};
const visible = (sel) => js(`const e = document.querySelector(${JSON.stringify(sel)}); return !!e && !e.hidden && e.getClientRects().length > 0;`);

try {
  let target;
  for (let i = 0; i < 40 && !target; i++) {
    await sleep(250);
    try { target = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find((t) => t.type === "page"); } catch {}
  }
  if (!target) throw new Error("Chrome's DevTools never came up");
  ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id); pending.delete(msg.id);
      msg.error ? p.reject(new Error(msg.error.message)) : p.resolve(msg.result);
    } else if (msg.method === "Runtime.exceptionThrown") {
      errors.push(msg.params.exceptionDetails.exception?.description || msg.params.exceptionDetails.text);
    }
  };
  await send("Page.enable");
  await send("Runtime.enable");

  await open(adminToken);
  await shot("admin");
  step("admin: no script error", errors.length === 0, errors.join(" | ").slice(0, 300));
  step("admin: dashboard shows", await visible("#top") && await visible("#app"));
  step("admin: name in the header", (await js(`return document.querySelector("#me").textContent;`)) === "Admin");
  step("admin: overview tiles filled", (await js(`return document.querySelectorAll("#tiles > *").length;`)) > 0);
  for (const tab of ["matches", "players", "log"]) {
    await js(`document.querySelector('[data-tab="${tab}"]').click();`);
    await sleep(800);
    await shot(`admin-${tab}`);
    step(`admin: ${tab} tab opens`, await visible(`[data-panel="${tab}"]`) && errors.length === 0, errors.join(" | ").slice(0, 300));
  }

  await open(otherToken);
  await shot("not-admin");
  step("not an admin: told so", await visible("#gate") &&
       (await js(`return document.querySelector("#gateText").textContent;`)).includes("isn't on the admin list"));

  await open(null);
  await shot("signed-out");
  step("signed out: sign-in gate", await visible("#gate") && await visible("#gateBtn"));
} catch (e) {
  step("run", false, e.message);
} finally {
  try { ws?.close(); } catch {}
  browser.kill();
  server.stdin.end();
  await sleep(500);
  if (server.exitCode === null) server.kill();
  fs.rmSync(profile, { recursive: true, force: true });
}
const ok = results.every((l) => l.startsWith("PASS"));
results.push(ok ? "PASS" : "FAIL");
fs.writeFileSync(path.join(dir, "result.txt"), results.join("\n") + "\n");
console.log(ok ? `PASS (${dir})` : `FAIL (${dir})`);
process.exit(ok ? 0 : 1);
