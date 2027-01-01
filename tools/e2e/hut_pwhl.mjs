// Against the dedicated out/pwhl-hut preview only. Each run uses new test clubs.
import assert from "node:assert/strict";
import { readFileSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { join } from "node:path";

const root = fileURLToPath(new URL("../../out/pwhl-hut/", import.meta.url));
const require = createRequire(join(root, "package.json"));
const { Client } = require("pg");
const read = path => readFileSync(join(root, path), "utf8").trim();
const db = new Client({ host: "127.0.0.1", port: 25493, database: "postgres", user: "preview", password: read("pgpw") });
const headers = { "X-Observer-Key": read("key"), "Content-Type": "application/json" };
const site = "http://127.0.0.1:21803";
async function post(what, body) {
  const res = await fetch("http://127.0.0.1:21802/nhl14/hut/" + what,
    { method: "POST", headers, body: JSON.stringify(body), signal: AbortSignal.timeout(10000) });
  const text = await res.text();
  assert.equal(res.status, 200, what + ": " + text);
  return JSON.parse(text);
}
const report = {};
await db.connect();
try {
  const base = read("../../online/zamboni/ZamboniUltimateTeam/Static/fcc12_playercards.sql");
  const staged = read("server/hut/Static/fcc12_playercards.sql");
  assert.equal(staged, base, "The preview must use the unmodified server card set");
  assert.equal(read("server/web/hut.html"), read("../../online/matchserver/web/hut.html"));
  assert.match(read("server/web/hut.html"), /hut-pwhl\/cards\.js/);
  for (const asset of ["p16654", "p16412", "t482"]) {
    const res = await fetch(site + "/hut-picture/hut-pwhl/" + asset + ".png");
    assert.equal(res.status, 200);
    assert.equal(res.headers.get("content-type"), "image/png");
    assert.equal(Buffer.from(await res.arrayBuffer()).toString("hex", 0, 8), "89504e470d0a1a0a");
  }
  const { rows } = await db.query("SELECT f.* FROM fcc_playercards f JOIN fcc_leagues l USING(teamid) WHERE l.leagueid=16 ORDER BY rating DESC");
  assert.equal(rows.length, 298);
  assert.equal(new Set(rows.map(r => r.teamid)).size, 12);
  assert(rows.every(r => r.legacy === 0));
  const byId = new Map(rows.map(r => [r.carddbid, r]));
  assert.equal(rows.length, byId.size);
  const goalies = rows.filter(r => r.fieldpos === 5);
  assert.equal(goalies.length, 38);
  assert.deepEqual(goalies.slice(0, 3).map(r => r.rating), [93, 92, 91]);
  assert.equal(goalies[0].lastname, "Desbiens");
  report.cards = rows.length;
  report.goalies = goalies.length;
  report.leaders = goalies.slice(0, 3).map(r => [r.lastname, r.rating]);
  const packs = (await (await fetch(site + "/api/hut/packs")).json()).packs;
  const pulls = [];
  const start = 100000000 + Math.floor(Math.random() * 900000000);
  for (let i = 0; i < 25; i++) {
    const user = start + i, name = "Preview" + user;
    await db.query("INSERT INTO known_users VALUES ($1,$1,$2,1)", [user, name]);
    await db.query("INSERT INTO hut_gamer_info (user_id,team_name,team_abbreviation) VALUES ($1,'Preview','TST')", [user]);
    await db.query("INSERT INTO hut_general_info (user_id,pucks) VALUES ($1,50000)", [user]);
    await db.query("INSERT INTO hut_version_info VALUES ($1,1,1,1)", [user]);
    await db.query("INSERT INTO hut_cards (user_id,db_id,team_id,sub_type,rating,deck_type,state_id) VALUES ($1,1460,18,5,93,7,1)", [user]);
    const { id, cost } = packs.find(p => p.name === (i === 0 ? "Legacy Pack" : "Jumbo Pack"));
    const { cards } = await post("open", { user, pack: id, cost, order: "preview-" + user });
    const pwhl = cards.filter(c => byId.has(c[0]));
    if (!i) assert.equal(pwhl.length, 0);
    if (!pwhl.length) continue;
    await post("keep", { user, card: 0 });
    const club = await (await fetch(site + "/api/hut/club/" + name)).json();
    for (const c of pwhl) {
      const r = byId.get(c[0]);
      assert.deepEqual(c, [r.carddbid, r.fieldpos, r.rating, r.rare, r.teamid, r.firstname + " " + r.lastname]);
      assert(club.cards.some(x => x[0] === c[0] && x[6] === 0));
      pulls.push(c);
    }
    if (pulls.length >= 4) break;
  }
  assert(pulls.length > 0, "No PWHL pulls in 24 Jumbo packs");
  report.kept = pulls;

  // Exercise the actual server's lineup calculation and reload in a club with only this issue.
  const user = start + 26;
  await db.query("INSERT INTO hut_general_info (user_id,pucks) VALUES ($1,0)", [user]);
  await db.query("INSERT INTO hut_squad_info (user_id,squad_name,active) VALUES ($1,'PWHL',true)", [user]);
  await db.query(`INSERT INTO hut_cards (user_id,db_id,team_id,sub_type,rating,rare_flag,deck_type,state_id,
      uses_remaining,injury_games,attributes)
    SELECT $1,carddbid,teamid,fieldpos,rating,rare,7,1,255,0,ARRAY[attribute1,attribute2,attribute3,attribute4,attribute5]
    FROM fcc_playercards WHERE carddbid = ANY($2::int[])`, [user, Array.from(byId.keys())]);
  const squad = await post("lineup", { user });
  assert.equal(squad.cards.length, rows.length);
  await post("dress", { user, op: "best", v: squad.v });
  const saved = await post("lineup", { user });
  assert.equal(new Set(saved.places.slice(0, 20)).size, 20);
  const pair = saved.places.slice(18, 20).map(id => saved.cards.find(c => c.id === id).db);
  assert.deepEqual(pair.sort(), [16390, 16412]);
  assert.equal(saved.goalies, 93);
  assert(saved.offence > 70 && saved.defence > 70);
  report.lineup = { goalies: saved.goalies, offence: saved.offence, defence: saved.defence };
} finally {
  await db.end();
}

const browser = await require("playwright-core").chromium.launch({ channel: "msedge", headless: true });
try {
  const page = await browser.newPage({ viewport: { width: 1200, height: 840 } });
  const errors = [];
  page.on("pageerror", err => errors.push(err.message));
  page.on("response", res => { if (!res.ok()) errors.push(res.url()); });
  await page.goto(site + "/pwhl.html");
  assert.equal(await page.locator(".hc.pwhl").count(), 298);
  assert.equal(await page.locator(".hc.pwhl .shape").count(), 4);
  assert.equal(await page.locator(".hc.pwhl .watermark img").count(), 298);
  const checkFrames = async wide => {
    const cards = page.locator(wide ? ".wc.pwhl" : ".hc.pwhl");
    assert.equal(await cards.count(), 298);
    const frames = await cards.evaluateAll((els, wide) => els.map(c => {
      const style = getComputedStyle(c);
      return [c.querySelectorAll('img[src^="hut-pwhl/t"]').length, c.classList.contains("rare"),
        wide ? style.borderTopColor : style.getPropertyValue("--edge").trim()];
    }), wide);
    assert(frames.every(([n]) => n === 1), "One crest per player");
    assert(frames.some(([, rare]) => rare) && frames.some(([, rare]) => !rare));
    for (const [, rare, edge] of frames) {
      assert.equal(edge, wide ? (rare ? "rgb(207, 162, 252)" : "rgb(117, 117, 117)") : (rare ? "#b786fb" : "#757575"));
    }
  };
  await checkFrames(false);
  await page.evaluate(async () => {
    await Promise.all(Array.from(document.images, img => { img.loading = "eager"; return img.decode(); }));
  });
  await page.selectOption("#position", "5");
  assert.equal(await page.locator(".hc").count(), 38);
  await page.screenshot({ path: join(root, "goalies.png"), clip: { x: 0, y: 0, width: 1200, height: 474 } });
  await page.fill("#search", "desbiens");
  assert.equal(await page.locator(".hc .num b").innerText(), "93");
  await page.selectOption("#view", "wide");
  assert.equal(await page.locator(".wc.pwhl").count(), 1);
  await page.fill("#search", "");
  await page.selectOption("#position", "");
  await checkFrames(true);
  await page.selectOption("#team", "482");
  assert.equal(await page.locator(".wc.pwhl").count(), 27);
  await page.screenshot({ path: join(root, "lineup.png"), clip: { x: 0, y: 0, width: 1200, height: 572 } });
  assert.deepEqual(errors, []);
  report.gallery = "both sizes, one crest, grey common and shiny rare frames, portraits, search and filters passed";
} finally {
  await browser.close();
}
writeFileSync(join(root, "result.json"), JSON.stringify(report, null, 2) + "\n");
console.log(report);
