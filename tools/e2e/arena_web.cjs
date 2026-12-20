// Run from the repo root with Node, playwright-core, Chrome and Python.
// Local-only, no game, accounts, production requests or observer credentials.
const fs = require("node:fs"),
  path = require("node:path"),
  http = require("node:http");
const { spawnSync } = require("node:child_process");
const { chromium } = require("playwright-core");
const root = path.resolve("online/matchserver/web");
const out = path.resolve("out/arena-preview");
fs.mkdirSync(out, { recursive: true });
// Synthetic rush drill, in rink metres. Positions and their derivatives are
// supplied independently of facing so defenders can backskate.
function sample(t) {
  const players = [],
    poses = [];
  const lanes = [
    [1, 3],
    [2, -4],
    [-3, -8],
    [-5, 1],
    [-10, 6],
  ];
  const rush = 11 * Math.sin(t * 0.6);
  function player(side, n, x, z, vx, vz, direction, scale) {
    players.push([side, n, x, z]);
    poses.push([0, vx, 0, vz, 0, Math.sin(direction / 2), 0, Math.cos(direction / 2), n === 18 ? 1 : 0, scale]);
  }
  for (let side = 0; side < 2; side++) {
    const d = side ? -1 : 1;
    player(side, 18, -26.2 * d, Math.sin(t) * 0.55, 0, Math.cos(t) * 0.55, side ? Math.PI : 0, 1);
    lanes.forEach(([x, z], i) => {
      const a = t * 1.35 + i + side * 1.4;
      const heading = (side ? Math.PI : 0) + 0.36 * Math.sin(a);
      player(
        side,
        i,
        rush + x * d + (side ? 4 : -3) + 1.65 * Math.sin(a),
        d * z + Math.cos(a) * 1.33,
        6.6 * Math.cos(t * 0.6) + 2.2275 * Math.cos(a),
        -1.7955 * Math.sin(a),
        heading,
        1 + (i - 2) * 0.024,
      );
    });
  }
  // Carry, pass through the slot, then shoot at the right crease.
  const pts = [
    [0, 0, 3.8],
    [0.9, 5.8, 3.2],
    [1.5, 9.7, -4],
    [2.4, 10.1, -5],
    [3, 20, -2],
    [3.23, 26.5, 0.23],
    [3.61, 21, 8],
    [4.6, 8, 6],
    [5.4, -1, 2],
    [7, -12, -3],
    [8.6, -16, 2],
    [9.5, -8, 3.8],
    [10.47, 0, 3.8],
  ];
  const j = pts.findIndex((row) => row[0] > t),
    [s, x, z] = pts[j - 1],
    [e, x2, z2] = pts[j];
  const f = (t - s) / (e - s),
    lift = j === 5 || j === 6 ? 0.53 : 0;
  return {
    players,
    poses,
    puck: [x + (x2 - x) * f, 0.04 + lift * Math.sin(Math.PI * f), z + (z2 - z) * f],
    velocity: [(x2 - x) / (e - s), (lift * Math.PI * Math.cos(Math.PI * f)) / (e - s), (z2 - z) / (e - s)],
    score: [3, 2],
    period: 2,
    clock: 754 - t,
  };
}
function batch(i) {
  return { t: i * 30, hz: 20, samples: Array.from({ length: 10 }, (_, n) => sample(((i * 10 + n) % 209) / 20)) };
}

// Exercise the real producer validation and SSE serialization.
const feed = spawnSync(
  "python",
  [
    "-c",
    `
import json,sys
sys.path.insert(0, 'online/matchserver')
from spectate import RinkFeed
feed=RinkFeed("local-fixture")
for batch in json.load(sys.stdin):
    feed.ingest("42",json.dumps(batch).encode())
for _,event in feed.due("42",0,0):
    print(event.decode().split("data: ")[1].strip())
`,
  ],
  {
    input: JSON.stringify(Array.from({ length: 42 }, (_, i) => batch(i))),
    encoding: "utf8",
    maxBuffer: 4 * 1024 * 1024,
  },
);
if (feed.status !== 0) throw Error(feed.stderr);
const frames = feed.stdout
  .trim()
  .split(/\r?\n/)
  .map((v) => JSON.parse(v));
const game = {
  playing: true,
  id: 42,
  rink: true,
  mode: "Team Play",
  capacity: 12,
  players: [],
  score: { home: "DAL", away: "WPG", away_score: 2, home_score: 3, period: "2nd", clock: "12:34" },
};
const server = http.createServer((req, res) => {
  const url = req.url.split("?")[0];
  if (url === "/api/rink/42/stream") {
    res.writeHead(200, { "Content-Type": "text/event-stream" });
    let i = 0;
    function send() {
      const b = frames[i % frames.length];
      res.write("data: " + JSON.stringify({ ...b, t: i++ * 30 }) + "\n\n");
    }
    send();
    const timer = setInterval(send, 500);
    res.on("close", () => clearInterval(timer));
    return;
  }
  if (url.startsWith("/api/"))
    return res.end(JSON.stringify(url.includes("lobbies") ? { games: [game], rooms: [], queues: [] } : {}));
  const file = path.resolve(root, "." + (url === "/" ? "/index.html" : url));
  if (!file.startsWith(root + path.sep) || !fs.statSync(file, { throwIfNoEntry: false })?.isFile()) {
    res.writeHead(404);
    res.end();
    return;
  }
  res.setHeader(
    "Content-Type",
    file.endsWith(".js")
      ? "text/javascript"
      : file.endsWith(".html")
        ? "text/html; charset=UTF-8"
        : file.endsWith(".svg")
          ? "image/svg+xml"
          : "application/octet-stream",
  );
  fs.createReadStream(file).pipe(res);
});
async function check() {
  const browser = await chromium.launch({
    channel: "chrome",
    headless: true,
    args: ["--enable-unsafe-swiftshader", "--use-angle=swiftshader", "--disable-background-networking"],
  });
  try {
    const page = await browser.newPage({ viewport: { width: 1440, height: 1024 } });
    const errors = [];
    await page.route("**/*", (r) =>
      r.request().url().startsWith("http://127.0.0.1:") ? r.continue() : r.fulfill({ status: 204 }),
    );
    page.on("pageerror", (err) => errors.push(err.message));
    page.setDefaultTimeout(15000);
    const address = "http://127.0.0.1:" + server.address().port + "/#lobbies";
    await page.goto(address, { waitUntil: "domcontentloaded" });
    const open = async () => {
      await page.locator("[data-rink]").click();
      await page.waitForFunction(() => document.querySelector("#rinkLine").innerText.includes("WPG"));
    };
    await open();
    const stage = page.locator("#rinkStage");
    for (let mode of ["broadcast", "end", "wide", "ice", "free"]) {
      await page.locator('[data-view="' + mode + '"]').click();
      await page.waitForTimeout(450);
      await stage.screenshot({ path: path.join(out, mode + ".png") });
    }
    await page.locator("#rinkFull").click();
    await page.waitForFunction(() => document.fullscreenElement !== null);
    await page.locator("#rinkFull").click();
    await page.locator("#rinkClose").click();
    // Real loopback WebRTC with a synthetic window. Never capture the desktop.
    // Exercise first frame, frozen feed, retry, explicit switch and teardown.
    await page.evaluate(() => {
      const realFetch = window.fetch;
      window.deletes = 0;
      window.fetch = async (url, opts) => {
        if (url === "/broadcast/available") return new Response(null, {status:204});
        if (typeof url !== "string" || !url.startsWith("/broadcast/game-42/whep"))
          return realFetch(url, opts);
        if (opts.method === "DELETE") {
          window.deletes++;
          clearInterval(window.paint);
          window.sender.close();
          return new Response(null, {status:204});
        }
        const pc = window.sender = new RTCPeerConnection();
        const canvas = document.createElement("canvas");
        canvas.width = 640;
        canvas.height = 360;
        const ctx = canvas.getContext("2d");
        window.paint = setInterval(() => {
          ctx.fillStyle = "#101218";
          ctx.fillRect(0,0,640,360);
          ctx.fillStyle = "white";
          ctx.font = "24px sans-serif";
          ctx.fillText("WebRTC test feed   " + Math.round(performance.now()), 140,180);
        }, 80);
        pc.addTrack(canvas.captureStream(15).getVideoTracks()[0]);
        await pc.setRemoteDescription({type:"offer",sdp:opts.body});
        await pc.setLocalDescription(await pc.createAnswer());
        if (pc.iceGatheringState !== "complete")
          await new Promise(resolve => {
            pc.onicegatheringstatechange = () => {
              if (pc.iceGatheringState === "complete") resolve();
            };
          });
        return new Response(pc.localDescription.sdp, {
          status:201, headers:{Location:"/game-42/whep/11111111-1111-1111-1111-111111111111"}
        });
      };
    });
    await open();
    await page.locator("#gameVideo").waitFor();
    await stage.screenshot({path:path.join(out,"webrtc.png")});
    await page.evaluate(() => clearInterval(window.paint));
    await page.waitForFunction(() => window.deletes === 1 && !document.querySelector("#gameVideo").srcObject);
    await page.locator("#rinkScene").waitFor();
    await stage.screenshot({path:path.join(out,"stream-fallback.png")});
    await page.locator("#gameFeed").click();
    await page.locator("#gameVideo").waitFor();
    await page.locator('[data-view="ice"]').click();
    await page.waitForFunction(() => window.deletes === 2);
    await page.locator("#gameFeed").click();
    await page.locator("#gameVideo").waitFor();
    await page.locator("#rinkClose").click();
    await page.waitForFunction(() => window.deletes === 3);
    await page.reload({waitUntil:"domcontentloaded"});
    await page.setViewportSize({ width: 390, height: 844 });
    await open();
    await stage.screenshot({ path: path.join(out, "phone.png") });
    await page.locator("#rinkClose").click();
    await page.addInitScript(() => {
      const get = HTMLCanvasElement.prototype.getContext;
      HTMLCanvasElement.prototype.getContext = function (name, ...args) {
        return name.startsWith("webgl") ? null : get.call(this, name, ...args);
      };
    });
    await page.reload({ waitUntil: "domcontentloaded" });
    await open();
    await page.locator("#rinkDots circle").first().waitFor();
    await stage.screenshot({ path: path.join(out, "overhead.png") });
    if (errors.length) throw Error(errors.join("\n"));
    console.log("Camera, fullscreen, reopen, mobile and WebGL fallback screenshots in", out);
  } finally {
    await browser.close();
  }
}
server.listen(0, "127.0.0.1", () =>
  check()
    .catch((e) => {
      console.error(e);
      process.exitCode = 1;
    })
    .finally(() => server.close()),
);
