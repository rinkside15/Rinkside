// RinkSide spectator. Metres, Y up, X along the ice. All artwork is generated locally.
import * as T from "./three-r180.js";

const L = 30.48,
  W = 12.95,
  R = 8.53,
  goal = 27.13,
  pi = Math.PI;
const clamp = (x, a, b) => Math.min(b, Math.max(a, x));
const mix = (a, b, t) => a + (b - a) * t;
const angle = (a, b, t) => a + Math.atan2(Math.sin(b - a), Math.cos(b - a)) * t;
const vec = (x = 0, y = 0, z = 0) => new T.Vector3(x, y, z);
const colors = {
  ANA: "e64b16",
  BOS: "17181b",
  BUF: "103d87",
  CAR: "bc1630",
  CBJ: "11294d",
  CGY: "ca1929",
  CHI: "c81c36",
  COL: "792643",
  DAL: "006746",
  DET: "ce1126",
  EDM: "123363",
  FLA: "b82235",
  LA: "15171b",
  LAK: "15171b",
  MIN: "134735",
  MTL: "bc1534",
  NJ: "c21129",
  NJD: "c21129",
  NSH: "edab12",
  NYI: "08519a",
  NYR: "0642a0",
  OTT: "17181d",
  PHI: "df4e17",
  PIT: "191923",
  SEA: "123347",
  SJ: "00696e",
  SJS: "00696e",
  STL: "004291",
  TB: "12387e",
  TBL: "12387e",
  TOR: "073779",
  UTA: "182b42",
  VAN: "003d7d",
  VGK: "424647",
  WPG: "123361",
  WSH: "bb1232",
};
export function clubColor(code, side) {
  return "#" + (colors[code] || (side ? "cb193b" : "103f79"));
}
function surface(width, height, paint) {
  const canvas = document.createElement("canvas");
  canvas.width = width;
  canvas.height = height;
  paint(canvas.getContext("2d"), width, height);
  const map = new T.CanvasTexture(canvas);
  map.colorSpace = T.SRGBColorSpace;
  map.anisotropy = 4;
  return map;
}
function iceArt(home, ink) {
  return surface(3072, 1536, (c, w, h) => {
    c.fillStyle = "#edf4fc";
    c.fillRect(0, 0, w, h);
    c.translate(w / 2, h / 2);
    c.scale(w / (2 * L), h / (2 * W));
    const red = "#c84256",
      blue = "#2a66b4";
    function line(x, z, a, b, color, width = 0.055) {
      c.beginPath();
      c.moveTo(x, z);
      c.lineTo(a, b);
      c.strokeStyle = color;
      c.lineWidth = width;
      c.stroke();
    }
    function circle(x, z, r, color, fill = false, width = 0.054) {
      c.beginPath();
      c.arc(x, z, r, 0, pi * 2);
      if (fill) {
        c.fillStyle = color;
        c.fill();
      } else {
        c.lineWidth = width;
        c.strokeStyle = color;
        c.stroke();
      }
    }
    const label = (s, x, y, size, color) => {
      c.fillStyle = color;
      c.font = "900 " + size + "px Arial";
      c.textAlign = "center";
      c.textBaseline = "middle";
      c.fillText(s, x, y);
    };
    line(0, -W, 0, W, red, 0.31);
    for (let z = -W; z < W; z += 0.38) line(0, z, 0, z + 0.16, "#f4f7fb", 0.14);
    for (const d of [-1, 1]) {
      const gx = goal * d;
      line(d * 7.62, -W, d * 7.62, W, blue, 0.31);
      line(gx, -W, gx, W, red, 0.055);
      c.save();
      c.scale(d, 1);
      c.beginPath();
      c.moveTo(goal, -1.22);
      c.lineTo(goal - 1.35, -1.22);
      c.quadraticCurveTo(goal - 2.35, 0, goal - 1.35, 1.22);
      c.lineTo(goal, 1.22);
      c.closePath();
      c.fillStyle = "#87cdf4";
      c.fill();
      c.lineWidth = 0.05;
      c.strokeStyle = red;
      c.stroke();
      c.restore();
      for (const k of [-1, 1]) {
        line(gx, 3.35 * k, d * L, 4.27 * k, red);
        const x = d * 21.03,
          z = k * 6.71;
        circle(x, z, 4.57, red);
        for (const a of [-1, 1])
          for (const b of [-1, 1]) {
            line(x + a * 0.3, z + b * 0.23, x + a * 1.5, z + b * 0.23, red);
            line(x + a * 0.3, z + b * 0.23, x + a * 0.3, z + b * 1.12, red);
            line(x + a * 0.86, z + b * 4.48, x + a * 0.86, z + b * 5.07, red);
          }
        for (const dot of [x, d * 6.1]) {
          circle(dot, z, 0.305, red, true);
          for (const b of [-1, 1]) line(dot + b * 0.185, z - 0.19, dot + b * 0.185, z + 0.19, "#fff", 0.043);
        }
        label("R I N K S I D E", d * 13.3, k * 6.7, 0.65, "#91a1b5");
      }
    }
    circle(0, 0, 4.57, blue, false, 0.085);
    circle(0, 0, 3.9, "#e6eef7", true);
    circle(0, 0, 3.65, ink, false, 0.19);
    circle(0, 0, 3.32, ink, false, 0.04);
    label(home || "HOME", 0, -0.08, home.length > 3 ? 1.24 : 1.74, ink);
    label("R I N K S I D E", 0, 1.22, 0.39, ink);
    circle(0, 0, 0.155, blue, true);
    // Floodlights wash the offensive zones. Layer long skate cuts with
    // shorter, broken arcs from stops and turns.
    for (const x of [-21, -7, 7, 21])
      for (const z of [-6, 6]) {
        const bloom = c.createRadialGradient(x, z, 0, x, z, 8.4);
        bloom.addColorStop(0, "#ffffff87");
        bloom.addColorStop(1, "#ffffff00");
        c.fillStyle = bloom;
        c.fillRect(x - 9, z - 9, 18, 18);
      }
    for (const d of [-1, 1]) {
      const rim = c.createLinearGradient(0, (W - 2.5) * d, 0, W * d);
      rim.addColorStop(0, "#21355600");
      rim.addColorStop(1, "#21355663");
      c.fillStyle = rim;
      c.fillRect(-L, (W - 2.5) * d, 2 * L, d * 2.5);
    }
    let seed = 2341;
    const random = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
    for (let i = 0; i < 5500; i++) {
      const x = (random() - 0.5) * 62,
        z = (random() - 0.5) * 27,
        t = random() * pi * 2,
        r = 0.7 + random() * 3;
      c.beginPath();
      c.arc(x, z, r, t, t + random() * 1.1);
      c.lineWidth = 0.014;
      c.strokeStyle = i % 3 ? "#ffffff72" : "#32558020";
      c.stroke();
    }
    for (let i = 0; i < 23500; i++) {
      const x = (random() - 0.5) * 62,
        z = (random() - 0.5) * 27,
        t = random() * pi * 2,
        r = random() * 2.8;
      line(x, z, x + Math.cos(t) * r, z + Math.sin(t) * r, i % 4 ? "#ffffff51" : "#47669215", 0.012);
    }
  });
}

// The glass, crowd, dasher and ribbon screens share the same rounded perimeter.
function wall(offset, low, high, stretch) {
  const points = new T.Shape();
  const l = L + offset,
    w = W + offset,
    r = R + offset;
  for (let i = 0; i < 4; i++) {
    const a = (i * pi) / 2;
    points.absarc(i === 0 || i === 3 ? l - r : r - l, i < 2 ? w - r : r - w, r, a, a + pi / 2, false);
  }
  const path = points.getPoints(20);
  path.push(path[0]);
  const positions = [],
    uv = [],
    idx = [];
  let distance = 0;
  path.forEach((p, i) => {
    if (i) distance += p.distanceTo(path[i - 1]);
    positions.push(p.x, low, p.y, p.x, high, p.y);
    uv.push(distance / stretch, 0, distance / stretch, 1);
    const j = i * 2;
    if (i) idx.push(j - 2, j, j - 1, j, j + 1, j - 1);
  });
  const geo = new T.BufferGeometry();
  geo.setAttribute("position", new T.Float32BufferAttribute(positions, 3));
  geo.setAttribute("uv", new T.Float32BufferAttribute(uv, 2));
  geo.setIndex(idx);
  geo.computeVertexNormals();
  return geo;
}
function stands(ink) {
  // Raked rows with aisle lights and fans in home colours. The upper decks
  // are lit only by the LED ribbon, so the ice stays the brightest surface.
  return surface(2048, 384, (c, w, h) => {
    let seed = 8274;
    const rand = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
    const choose = (a) => a[Math.floor(rand() * a.length)];
    function ellipse(x, y, rx, ry, col) {
      c.beginPath();
      c.ellipse(x, y, rx, ry, 0, 0, 2 * pi);
      c.fillStyle = col;
      c.fill();
    }
    c.fillStyle = "#101320";
    c.fillRect(0, 0, w, h);
    for (let row = 0; row < 6; row++) {
      const y = row * 62 + 8;
      c.fillStyle = "#272b36";
      c.fillRect(0, y + 6, w, 56);
      for (let step = 0; step < 3; step++) {
        c.fillStyle = "#111825";
        c.fillRect(0, y + step * 20, 104, 18);
        c.fillStyle = "#dfbe9e";
        c.fillRect(6, y + step * 20, 14, 3);
        c.fillRect(84, y + step * 20, 14, 3);
      }
      for (let x = 123; x < w - 12; x += 46) {
        const cx = x + rand() * 9,
          cy = y + rand() * 17;
        const shirt = choose([
          ink,
          ink,
          "#27354c",
          "#152033",
          "#6f7b8b",
          "#bfc6ce",
          "#253751",
          "#26313a",
          "#6c252d",
        ]);
        c.fillStyle = "#0b101b";
        c.beginPath();
        c.roundRect(x - 21, y + 27, 44, 52, 9);
        c.fill();
        if (rand() < 0.056) continue;
        const skin = choose(["#c28361", "#985f47", "#e4b594", "#ba8368", "#f1bea3"]);
        const hair = choose(["#432d26", "#995f3e", "#251c17", "#211913", "#18171e"]);
        ellipse(cx, cy + 39, 22, 18, shirt);
        c.fillStyle = shirt;
        c.fillRect(cx - 18, cy + 39, 36, 39);
        ellipse(cx, cy + 22, 10, 8, "#0f1621");
        ellipse(cx, cy + 14, 9, 12, skin);
        ellipse(cx, cy + 10, 10, 9, hair);
        c.fillStyle = "#5d3c3b";
        c.fillRect(cx - 6, cy + 16, 4, 2);
        c.fillRect(cx + 3, cy + 16, 4, 2);
        if (rand() < 0.37) {
          ellipse(cx, cy + 7, 11, 8, shirt);
          ellipse(cx, cy + 12, 14, 3, shirt);
        }
        if (rand() < 0.43) {
          ellipse(cx, cy + 43, 8, 9, "#d7dbe2");
          ellipse(cx, cy + 43, 5, 6, ink);
        }
        for (const d of [-1, 1]) {
          const raised = rand() < 0.11;
          const ex = cx + d * (18 + rand() * 8),
            ey = raised ? cy - 3 : cy + 58;
          c.beginPath();
          c.moveTo(cx + 13 * d, cy + 32);
          c.lineTo(ex, ey);
          c.strokeStyle = shirt;
          c.lineWidth = 10;
          c.stroke();
          ellipse(ex, ey, 4, 6, skin);
        }
        const shade = c.createLinearGradient(cx - 22, cy + 9, cx + 18, cy + 62);
        shade.addColorStop(0, "#02051208");
        shade.addColorStop(1, "#020512bf");
        c.fillStyle = shade;
        c.fillRect(cx - 23, cy - 5, 46, 77);
      }
    }
    for (let i = 0; i < 23000; i++) {
      c.fillStyle = rand() < 0.5 ? "#08091340" : "#ffffff22";
      c.fillRect(rand() * w, rand() * h, 2, 2);
    }
  });
}
function banner(ribbon) {
  return surface(2048, 96, (c, w, h) => {
    c.fillStyle = ribbon ? "#bd1234" : "#ffffff";
    c.fillRect(0, 0, w, h);
    c.textAlign = "center";
    c.textBaseline = "middle";
    ["RINKSIDE", "///   H O C K E Y", "RINKSIDE", "PLAY   •   LIVE"].forEach((label, i) => {
      c.fillStyle = ribbon ? "#fff" : i % 2 ? "#b51236" : "#172539";
      c.font = "italic 900 " + (i % 2 ? 44 : 69) + "px Arial";
      c.fillText(label, 256 + i * 512, 49);
    });
  });
}

const up = vec(0, 1, 0);
function mesh(parent, geo, mat, x = 0, y = 0, z = 0) {
  const m = new T.Mesh(geo, mat);
  m.position.set(x, y, z);
  parent.add(m);
  return m;
}
function makeArena(scene, home, ink) {
  const boundary = new T.Shape();
  for (let i = 0; i < 4; i++) {
    const a = (i * pi) / 2;
    boundary.absarc(i === 0 || i === 3 ? L - R : R - L, i < 2 ? W - R : R - W, R, a, a + pi / 2, false);
  }
  const sheet = new T.ShapeGeometry(boundary, 20),
    uv = sheet.attributes.uv;
  for (let i = 0; i < uv.count; i++) uv.setXY(i, 0.5 + uv.getX(i) / (2 * L), 0.5 + uv.getY(i) / (2 * W));
  const ice = mesh(
    scene,
    sheet,
    new T.MeshStandardMaterial({
      map: iceArt(home, ink),
      roughness: 0.48,
      metalness: 0.028,
      transparent: true,
      opacity: 0.885,
    }),
  );
  ice.renderOrder = -2;
  ice.rotation.x = -pi / 2;
  ice.receiveShadow = true;
  function band(offset, low, high, color, texture = null, period = 20, opacity = 1) {
    if (texture) texture.wrapS = T.RepeatWrapping;
    return mesh(
      scene,
      wall(offset, low, high, period),
      new T.MeshBasicMaterial({
        color,
        map: texture,
        transparent: opacity < 1,
        opacity,
        depthWrite: opacity === 1,
      }),
    );
  }
  // The low reverse side closes the near edge in elevated camera views.
  band(0.025, -0.2, 0.39, 0x334050).material.side = T.DoubleSide;
  band(0.025, 0.39, 0.44, 0xa61a35).material.side = T.DoubleSide;
  band(0, 0, 0.16, 0xf8bb23);
  band(0, 0.16, 1.05, 0xffffff, banner(false));
  band(0, 1.05, 1.13, 0xcd1431);
  band(0, 1.13, 3, 0xa7d7ef, null, 1, 0.12);
  band(0, 2.98, 3, 0x8492a6);
  const glass = surface(256, 256, (c) => {
    const grad = c.createLinearGradient(0, 0, 256, 210);
    grad.addColorStop(0, "#cff5ff07");
    grad.addColorStop(0.53, "#def7ff42");
    grad.addColorStop(0.55, "#ffffff0d");
    grad.addColorStop(1, "#91cfe411");
    c.fillStyle = grad;
    c.fillRect(0, 0, 256, 256);
    c.fillStyle = "#45566a";
    c.fillRect(0, 0, 4, 256);
    c.fillStyle = "#b8d6e4";
    c.fillRect(4, 0, 2, 256);
    c.fillStyle = "#333d51";
    c.fillRect(0, 206, 8, 50);
  });
  band(-0.015, 1.12, 3, 0xffffff, glass, 1.89, 0.78);
  band(0.7, 0, 1.2, 0x131d2c);
  band(1.9, -0.2, 2, 0x263349);
  const crowd = stands(ink),
    ribbon = banner(true);
  for (let row = 0; row < 6; row++) {
    const h = 1 + row * 2.8,
      o = 2 + row * 4;
    band(o, h - 1, h + 2.8, row < 2 ? 0x939dab : 0x657082, crowd, 27);
    band(o + 3, h + 0.7, h + 3.5, 0x525d72, crowd, 24);
    band(o, h + 2.8, h + 3, 0x101625);
    if (row % 2 === 1) band(o - 0.02, h + 2.23, h + 2.79, 0xffffff, ribbon, 18);
  }
  mesh(scene, new T.PlaneGeometry(130, 100), new T.MeshBasicMaterial({ color: 0x151d29 }), 0, -5, 0).rotation.x =
    -pi / 2;
  const net = surface(128, 128, (c) => {
    c.strokeStyle = "#fafafa";
    c.lineWidth = 1.6;
    for (let x = -128; x <= 256; x += 10)
      for (const s of [-1, 1]) {
        c.beginPath();
        c.moveTo(x, 0);
        c.lineTo(x + 128 * s, 128);
        c.stroke();
      }
  });
  const cord = new T.MeshBasicMaterial({ map: net, transparent: true, side: T.DoubleSide, depthWrite: false });
  const pipe = new T.MeshStandardMaterial({ color: 0xce162c }),
    post = new T.CylinderGeometry(0.036, 0.036, 1, 10);
  function tube(a, b) {
    const m = mesh(scene, post, pipe);
    m.position.lerpVectors(a, b, 0.5);
    m.scale.y = a.distanceTo(b);
    m.quaternion.setFromUnitVectors(up, b.clone().sub(a).normalize());
  }
  for (const d of [-1, 1]) {
    const x = d * goal,
      back = x + d * 1.07,
      top = x + d * 0.63;
    for (const z of [-0.915, 0.915]) {
      tube(vec(x, 0, z), vec(x, 1.22, z));
      tube(vec(x, 1.22, z), vec(top, 1.22, z));
      tube(vec(x, 0.03, z), vec(back, 0.03, z));
      tube(vec(back, 0.03, z), vec(top, 1.22, z));
      const side = new T.PlaneGeometry(1.07, 1.22),
        p = side.attributes.position;
      p.setX(d > 0 ? 1 : 0, d * 0.095);
      mesh(scene, side, cord, (x + back) / 2, 0.61, z);
    }
    for (const [a, y] of [
      [x, 1.22],
      [top, 1.22],
      [back, 0.03],
    ])
      tube(vec(a, y, -0.915), vec(a, y, 0.915));
    const rear = mesh(scene, new T.PlaneGeometry(1.83, 1.297), cord, (top + back) / 2, 0.61);
    rear.rotation.order = "YXZ";
    rear.rotation.y = pi / 2;
    rear.rotation.x = -d * 0.345;
    mesh(scene, new T.PlaneGeometry(0.63, 1.83), cord, (x + top) / 2, 1.22).rotation.x = pi / 2;
  }
}

function hockeyKit(club, side, ink, trim) {
  return surface(1024, 512, (c, w, h) => {
    const main = side ? "#f5f7fa" : ink,
      contrast = side ? ink : "#fafafc";
    function stripe(y, height, color) {
      c.fillStyle = color;
      c.fillRect(0, y, w, height);
    }
    stripe(0, h, main);
    stripe(0, 80, ink);
    stripe(81, 6, trim);
    stripe(393, 12, trim);
    stripe(414, 42, contrast);
    stripe(463, 8, trim);
    stripe(495, 17, ink);
    // Lathe seams lie along the left sleeve, away from either crest.
    c.textAlign = "center";
    c.textBaseline = "middle";
    const name = club || (side ? "AWAY" : "HOME");
    c.save();
    c.translate(256, 238);
    c.scale(1, 0.91);
    c.beginPath();
    c.moveTo(-96, -85);
    c.lineTo(96, -85);
    c.lineTo(81, 48);
    c.lineTo(0, 104);
    c.lineTo(-81, 48);
    c.closePath();
    c.strokeStyle = trim;
    c.lineWidth = 15;
    c.stroke();
    c.fillStyle = contrast;
    c.fill();
    c.fillStyle = main;
    c.font = "italic 1000 96px Arial";
    c.fillText(name, 0, -8, 158);
    c.restore();
    c.fillStyle = contrast;
    c.font = "900 47px Arial";
    c.fillText(name, 768, 139, 251);
    c.font = "900 176px Arial";
    c.fillText(name[0], 768, 265);
    for (let k = 0; k < 36; k++) {
      const x = (k * w) / 36;
      c.beginPath();
      c.moveTo(x, 160);
      c.lineTo(x + 9 * Math.sin(k), 512);
      c.lineWidth = 6;
      c.strokeStyle = "#0000000b";
      c.stroke();
    }
    for (let j = 0; j < h; j += 4) stripe(j, 1, "#0000000a");
  });
}
// The two shoulder slopes, loose hem and tapered waist share a jersey UV
// layout. Offsetting the UVs keeps both sides legible through player turns.
function sweater() {
  const points = [
    [0.49, -0.5],
    [0.51, -0.41],
    [0.49, -0.28],
    [0.465, -0.13],
    [0.462, 0.02],
    [0.49, 0.2],
    [0.53, 0.29],
    [0.535, 0.37],
    [0.47, 0.437],
    [0.32, 0.48],
    [0.208, 0.5],
  ];
  const g = new T.LatheGeometry(
    points.map(([x, y]) => new T.Vector2(x, y)),
    24,
    -pi / 2,
    2 * pi,
  );
  const uv = g.attributes.uv;
  for (let i = 0; i < uv.count; i++) uv.setY(i, points[i % points.length][1] + 0.5);
  return g;
}
// Reuse instance buffers for all skaters. Local +Z is the chest direction.
function players(scene, kits, home, away) {
  const mat = new T.MeshStandardMaterial({ roughness: 0.61 });
  const batches = [
    new T.BoxGeometry(),
    new T.SphereGeometry(0.5, 12, 9),
    new T.CylinderGeometry(0.5, 0.5, 1, 12),
    sweater(),
    sweater(),
    new T.RoundedBoxGeometry(1, 1, 1, 1, 0.17),
  ].map((g, i) => {
    const side = i - 3;
    const jersey = i === 3 || i === 4;
    const m = new T.InstancedMesh(
      g,
      jersey
        ? new T.MeshStandardMaterial({
            map: hockeyKit(side ? away : home, side, kits[side], side ? "#a7b6c6" : "#bac7d6"),
            roughness: 0.9,
          })
        : mat,
      jersey ? 16 : 1024,
    );
    m.castShadow = true;
    m.frustumCulled = false;
    m.instanceMatrix.setUsage(T.DynamicDrawUsage);
    scene.add(m);
    return m;
  });
  // Share the live pose buffers with a second pass under the translucent ice.
  // The compressed reflection is deliberately fainter than the contact shadow.
  const reflections = batches.map((b) => {
    const mirror = new T.InstancedMesh(b.geometry, new T.MeshBasicMaterial({ color: 0x444957 }), 1);
    mirror.instanceMatrix = b.instanceMatrix;
    mirror.scale.y = -0.71;
    mirror.frustumCulled = false;
    scene.add(mirror);
    return mirror;
  });
  const stamp = surface(128, 128, (c) => {
    const g = c.createRadialGradient(64, 64, 0, 64, 64, 64);
    g.addColorStop(0, "#132337b0");
    g.addColorStop(1, "#1b284200");
    c.fillStyle = g;
    c.fillRect(0, 0, 128, 128);
  });
  const shades = new T.InstancedMesh(
    new T.PlaneGeometry(),
    new T.MeshBasicMaterial({
      map: stamp,
      transparent: true,
      depthWrite: false,
    }),
    64,
  );
  shades.frustumCulled = false;
  scene.add(shades);
  const root = new T.Object3D(),
    part = new T.Object3D(),
    color = new T.Color();
  const black = 0x131821,
    white = 0xf7fbff,
    steel = 0x91a5b6;
  function add(i, c) {
    const m = batches[i];
    part.updateMatrix();
    m.setMatrixAt(m.count, part.matrix.premultiply(root.matrix));
    m.setColorAt(m.count++, color.set(c));
  }
  function solid(i, c, x, y, z, w, h, l, pitch = 0) {
    part.position.set(x, y, z);
    part.scale.set(w, h, l);
    part.rotation.set(pitch, 0, 0);
    add(i, c);
  }
  function link(a, b, w, c, kind = 2, depth = w) {
    part.position.lerpVectors(a, b, 0.5);
    part.scale.set(w, a.distanceTo(b), depth);
    part.quaternion.setFromUnitVectors(up, b.clone().sub(a).normalize());
    add(kind, c);
  }
  function shadow(x, z, w, l) {
    part.position.set(x, 0.008, z);
    part.rotation.set(-pi / 2, 0, 0);
    part.scale.set(w, l, 1);
    part.updateMatrix();
    shades.setMatrixAt(shades.count++, part.matrix);
  }
  function skate(p, club, trim) {
    const { x, z, yaw, pace, phase, goalie, side, size } = p;
    root.position.set(x, p.y, z);
    root.rotation.set(0, yaw, 0);
    root.scale.setScalar(size);
    root.updateMatrix();
    const shirt = side ? white : club,
      stripe = side ? club : white,
      pants = side ? club : 0x121c2b;
    const butterfly = goalie ? p.save : 0;
    const lean = goalie ? 0.31 : 0.34 + pace * 0.32;
    const hips = (goalie ? 0.735 - 0.32 * butterfly : 0.87 - pace * 0.107) + 0.018 * pace * Math.cos(phase * 2);
    const sway = goalie ? 0 : Math.sin(phase) * pace * 0.066;
    const chest = vec(sway, hips + 0.557 * Math.cos(lean), 0.557 * Math.sin(lean));
    shadow(x, z, 1.32, 1.06);
    for (const d of [-1, 1]) {
      // Push, glide and recover with opposing feet. The knee follows the
      // hip-ankle midpoint, bending farther forward as the skater crouches.
      const step = goalie ? 0 : Math.sin(phase) * d * pace;
      const hip = vec(0.127 * d, hips, 0);
      const lift = Math.max(0, -Math.cos(phase) * d) * pace * 0.135;
      const foot = vec(
        d * (goalie ? 0.485 + 0.34 * butterfly : 0.167 + Math.max(0, -step) * 0.25),
        0.139 + lift,
        goalie ? -0.08 : -0.08 + step * 0.4,
      );
      const knee = hip.clone().lerp(foot, 0.5);
      knee.z += Math.sqrt(Math.max(0.016, 0.176 - hip.distanceToSquared(foot) * 0.25));
      knee.x += d * 0.042;
      link(hip, knee, 0.262, pants, 2, 0.288);
      link(hip.clone().lerp(knee, 0.69), hip.clone().lerp(knee, 0.77), 0.27, trim, 2, 0.3);
      solid(1, shirt, knee.x, knee.y, knee.z, 0.211, 0.229, 0.236);
      link(knee, foot, 0.186, shirt, 2, 0.193);
      for (const [t, col, width] of [
        [0.2, stripe, 0.145],
        [0.39, trim, 0.065],
        [0.49, stripe, 0.05],
      ])
        link(knee.clone().lerp(foot, t), knee.clone().lerp(foot, t + width), 0.193, col, 2, 0.199);
      const fx = foot.x,
        fy = foot.y,
        fz = foot.z;
      solid(5, black, fx, fy + 0.036, fz - 0.019, 0.151, 0.218, 0.196, -0.12);
      solid(5, black, fx, fy - 0.014, fz + 0.056, 0.151, 0.114, 0.343);
      solid(0, steel, fx, fy - 0.074, fz + 0.064, 0.061, 0.04, 0.281);
      solid(0, 0x354458, fx, fy - 0.107, fz + 0.064, 0.018, 0.055, 0.305);
      for (let k = 0; k < 3; k++)
        solid(0, white, fx, fy + 0.045 + k * 0.022, fz + 0.117 - k * 0.013, 0.096, 0.013, 0.02);
      if (goalie) {
        const tilt = butterfly * d * 1.12;
        const padX = d * (0.37 + 0.13 * butterfly),
          padY = 0.44 - 0.21 * butterfly;
        function pad(col, dy, dz, w, h, l) {
          part.position.set(padX - Math.sin(tilt) * dy, padY + Math.cos(tilt) * dy, 0.317 + dz);
          part.rotation.set(0.12, 0, tilt);
          part.scale.set(w, h, l);
          add(5, col);
        }
        pad(white, 0, 0, 0.31, 0.85, 0.188);
        for (const at of [-0.31, -0.23, 0.05, 0.13, 0.21, 0.29]) pad(0xd7e1eb, at, 0.099, 0.285, 0.013, 0.015);
        pad(club, 0.18, 0.105, 0.28, 0.078, 0.017);
        pad(club, -0.235, 0.106, 0.28, 0.036, 0.016);
      }
    }
    solid(1, pants, 0, hips - 0.018, 0, 0.555, 0.369, 0.436);
    solid(
      3 + side,
      white,
      sway * 0.54,
      hips + 0.252 * Math.cos(lean),
      0.252 * Math.sin(lean),
      goalie ? 0.648 : 0.589,
      0.736,
      0.451,
      lean,
    );
    const neck = chest.clone().add(vec(0, 0.083, 0.053));
    solid(2, black, neck.x, neck.y, neck.z, 0.29, 0.088, 0.246, lean);
    const hx = neck.x,
      hy = neck.y + 0.14,
      hz = neck.z + 0.125;
    const helmet = goalie ? white : shirt;
    solid(1, 0xb77651, hx, hy - 0.015, hz, 0.229, 0.28, 0.226);
    solid(1, helmet, hx, hy + 0.051, hz - 0.037, 0.315, 0.256, 0.345);
    solid(5, helmet, hx, hy + 0.074, hz + 0.064, 0.295, 0.074, 0.188);
    for (const d of [-1, 1]) {
      solid(5, helmet, hx + d * 0.122, hy - 0.014, hz - 0.036, 0.047, 0.127, 0.127, 0.08);
      solid(0, black, hx + d * 0.117, hy - 0.086, hz + 0.018, 0.019, 0.097, 0.025, -0.41);
      solid(0, black, hx + d * 0.061, hy + 0.173, hz - 0.032, 0.022, 0.01, 0.116);
    }
    solid(5, 0x253449, hx, hy + 0.004, hz + 0.121, 0.224, 0.061, 0.066);
    if (goalie) {
      for (let j = 0; j < 5; j++) solid(0, steel, hx, hy + 0.037 - j * 0.044, hz + 0.158, 0.236, 0.012, 0.022);
      for (const d of [-1, 0, 1]) solid(0, steel, hx + d * 0.083, hy - 0.05, hz + 0.154, 0.017, 0.2, 0.023);
    }
    const sweep = Math.sin(phase) * pace * 0.062;
    const upper = vec(-0.275, hips + 0.253, 0.43 + sweep);
    const tip = goalie ? vec(0.34, 0.067, 0.775) : vec(0.57 + p.reach, 0.054, 1.29 + sweep);
    const lower = upper.clone().lerp(tip, 0.411);
    for (const d of [-1, 1]) {
      const shoulder = chest.clone().add(vec(0.27 * d, 0, 0));
      const elbow = shoulder.clone().add(vec(d * 0.116, -0.26, d < 0 ? -0.08 : 0.167));
      const hand = goalie ? vec(d * 0.54, hips + 0.217, 0.49) : d < 0 ? upper : lower;
      solid(1, club, shoulder.x, shoulder.y, shoulder.z, 0.249, 0.213, 0.253);
      link(shoulder, elbow, 0.203, shirt);
      link(elbow, hand, 0.165, shirt);
      link(elbow.clone().lerp(hand, 0.1), elbow.clone().lerp(hand, 0.28), 0.177, stripe);
      link(elbow.clone().lerp(hand, 0.33), elbow.clone().lerp(hand, 0.4), 0.173, trim);
      link(elbow.clone().lerp(hand, 0.65), hand, 0.205, goalie ? white : pants);
      solid(5, goalie ? white : pants, hand.x, hand.y, hand.z, goalie ? 0.302 : 0.184, 0.183, 0.221, 0.68);
      for (const k of [-1, 0, 1])
        solid(5, goalie ? club : 0x24364d, hand.x + k * 0.052, hand.y, hand.z + 0.086, 0.046, 0.142, 0.059, 0.59);
    }
    const grip = goalie ? vec(0.54, hips + 0.217, 0.49) : upper;
    link(grip.clone().lerp(tip, -0.12), tip, goalie ? 0.067 : 0.036, black, 0);
    link(grip.clone().lerp(tip, -0.12), grip, 0.042, white);
    link(grip.clone().lerp(tip, 0.6), grip.clone().lerp(tip, 0.76), 0.04, goalie ? white : 0x357b90);
    if (goalie) link(grip.clone().lerp(tip, 0.31), tip, 0.127, white, 0, 0.047);
    link(tip, tip.clone().add(vec(-0.31, 0, 0.164)), 0.04, black, 0, 0.082);
  }
  return {
    start() {
      for (const b of batches) b.count = 0;
      shades.count = 0;
    },
    skate,
    shadow,
    finish() {
      for (const b of batches) {
        b.instanceMatrix.needsUpdate = true;
        if (b.instanceColor) b.instanceColor.needsUpdate = true;
      }
      reflections.forEach((m, i) => {
        m.count = batches[i].count;
      });
      shades.instanceMatrix.needsUpdate = true;
    },
  };
}

// Cubic interpolation uses measured velocities. Reject impossible tangents
// on hits, quick stops or faceoff resets so the path cannot overshoot a board.
function path(a, b, v, w, t, dt) {
  if (!Number.isFinite(v + w)) return mix(a, b, t);
  const limit = 3 * Math.abs(b - a),
    sign = Math.sign(b - a);
  const tangent = (n) => sign * clamp(n * dt * sign, 0, limit);
  return mix(a, b, t * t * (3 - 2 * t)) + t * (1 - t) * ((1 - t) * tangent(v) - t * tangent(w));
}
function facing(p) {
  if (!p) return null;
  const [x, y, z, w] = p.slice(4, 8),
    norm = x * x + y * y + z * z + w * w;
  if (norm < 0.85 || norm > 1.15) return null;
  // Rotate local forward by the trajectory quaternion, then world Z to rink X.
  return Math.atan2(norm - 2 * (x * x + y * y), -2 * (x * z + w * y));
}
function onIce(x, z) {
  return Math.hypot(Math.max(0, Math.abs(x) - L + R), Math.max(0, Math.abs(z) - W + R)) < R + 0.12;
}
export function createArena(canvas, home, away) {
  const renderer = new T.WebGLRenderer({
    canvas,
    antialias: true,
    alpha: false,
    powerPreference: "high-performance",
  });
  renderer.shadowMap.enabled = true;
  renderer.shadowMap.type = T.PCFSoftShadowMap;
  const scene = new T.Scene(),
    camera = new T.PerspectiveCamera(43, 1, 0.1, 160);
  scene.background = new T.Color(0x121926);
  scene.fog = new T.Fog(0x101523, 43, 100);
  scene.add(new T.HemisphereLight(0xf2f8ff, 0xd5ddea, 1.69));
  const light = new T.DirectionalLight(0xfffaff, 1.07);
  light.position.set(-4, 13, 5);
  scene.add(light);
  light.castShadow = true;
  light.shadow.mapSize.set(2048, 1024);
  Object.assign(light.shadow.camera, { left: -37, right: 37, top: 23, bottom: -23, near: 0.1, far: 90 });
  light.shadow.camera.updateProjectionMatrix();
  light.shadow.normalBias = 0.024;
  light.position.set(-12, 39, 15);
  const rim = new T.DirectionalLight(0xe5f3ff, 0.79);
  rim.position.set(3, 4, -5);
  scene.add(rim);
  const kits = [clubColor(home, 0), clubColor(away, 1)];
  makeArena(scene, home, kits[0]);
  const roster = players(scene, kits, home, away),
    states = new Map();
  const puck = mesh(
    scene,
    new T.CylinderGeometry(0.103, 0.103, 0.06, 20),
    new T.MeshBasicMaterial({ color: 0x03040a }),
  );
  const target = vec(),
    offset = vec(),
    focus = vec();
  let first = true,
    mode = "broadcast",
    yaw = 0,
    pitch = 0.48,
    zoom = 1,
    drag = null;
  const events = new AbortController();
  const listen = (name, fn) => canvas.addEventListener(name, fn, { signal: events.signal });
  listen("pointerdown", (e) => {
    if (mode !== "free") return;
    canvas.setPointerCapture(e.pointerId);
    drag = [e.clientX, e.clientY];
  });
  listen("pointermove", (e) => {
    if (!drag) return;
    yaw -= (e.clientX - drag[0]) * 0.009;
    pitch = clamp(pitch + (e.clientY - drag[1]) * 0.006, 0.11, 1.52);
    drag = [e.clientX, e.clientY];
  });
  listen("lostpointercapture", () => (drag = null));
  listen("wheel", (e) => {
    if (mode === "free") {
      e.preventDefault();
      zoom = clamp(zoom * Math.exp(e.deltaY * 0.001), 0.4, 2.1);
    }
  });
  const resize = new ResizeObserver(() => {
    const w = canvas.clientWidth,
      h = canvas.clientHeight;
    if (!w || !h) return;
    camera.aspect = w / h;
    camera.fov = clamp(43 * Math.max(1, 1.5 / camera.aspect), 43, 76);
    camera.updateProjectionMatrix();
    renderer.setPixelRatio(Math.min(devicePixelRatio, 1.6, 2048 / Math.max(w, h)));
    renderer.setSize(w, h, false);
  });
  resize.observe(canvas);
  function draw(a, b, t, step, dt) {
    roster.start();
    puck.visible = Boolean(a.puck);
    if (a.puck) {
      const end = b.puck || a.puck;
      const snap = Math.hypot(a.puck[0] - end[0], a.puck[2] - end[2]) > Math.max(5, step * 70);
      const point = a.puck.map((x, i) => path(x, end[i], a.velocity?.[i], b.velocity?.[i], snap ? 0 : t, step));
      puck.position.set(point[0], clamp(point[1], 0.04, 12), point[2]);
      roster.shadow(point[0], point[2], 0.36, 0.3);
      target.set(clamp(point[0], -26, 26), 0, clamp(point[2], -11, 11));
    }
    const next = new Map(b.players.map((p, i) => [p[0] * 100 + p[1], i]));
    const seen = new Set();
    for (let i = 0; i < a.players.length && seen.size < 16; i++) {
      const [side, n, x, z] = a.players[i],
        id = side * 100 + n;
      if (!onIce(x, z) || seen.has(id)) continue;
      seen.add(id);
      const k = next.get(id),
        pose = a.poses?.[i],
        future = b.poses?.[k];
      const q = b.players[k] || a.players[i];
      const travel = Math.hypot(q[2] - x, q[3] - z);
      const blend = travel > Math.max(1.7, step * 20) ? 0 : t;
      const goalie = pose ? !!pose[8] : n === 18 || n === 19;
      const speed = pose ? Math.hypot(pose[1], pose[3]) : travel / step;
      const dir = facing(pose),
        dest = facing(future);
      const p = states.get(id) || { phase: n, yaw: Math.atan2(target.x - x, target.z - z) };
      const heading =
        dir !== null
          ? angle(dir, dest ?? dir, blend)
          : speed > 0.45 && !goalie
            ? Math.atan2(q[2] - x, q[3] - z)
            : Math.atan2(target.x - x, target.z - z);
      p.yaw = angle(p.yaw, heading, dir !== null ? 1 : 1 - Math.exp(-dt * 12));
      p.x = path(x, q[2], pose?.[1], future?.[1], blend, step);
      p.z = path(z, q[3], pose?.[3], future?.[3], blend, step);
      p.y = clamp(mix(pose?.[0] || 0, future?.[0] || 0, blend), 0, 0.55);
      p.size = clamp(pose?.[9] || 1, 0.88, 1.15);
      p.pace = clamp(speed / 6, 0, 1);
      p.phase += dt * (3 + p.pace * 7);
      const dx = puck.position.x - p.x,
        dz = puck.position.z - p.z;
      const lateral = dx * Math.cos(p.yaw) - dz * Math.sin(p.yaw);
      const distance = Math.hypot(dx, dz);
      p.reach = clamp(lateral - 0.36, -0.44, 0.2) * clamp(2.5 - distance, 0, 1);
      p.save = mix(p.save || 0, puck.visible ? clamp((6 - distance) / 3.8, 0, 1) : 0, 1 - Math.exp(-dt * 9));
      p.goalie = goalie;
      p.side = side;
      states.set(id, p);
      roster.skate(p, kits[side], side ? 0x9daab9 : 0xd5deec);
    }
    for (const id of states.keys()) if (!seen.has(id)) states.delete(id);
    roster.finish();
    const follow = first || focus.distanceTo(target) > 12 ? 1 : 1 - Math.exp(-dt * 6);
    focus.lerp(target, follow);
    const center = focus.clone();
    if (mode === "ice") {
      center.y = 0.76;
      offset.set(-6.8, 2.24, 7.6);
    } else if (mode === "broadcast") {
      center.x *= 0.89;
      center.z *= 0.71;
      offset.set(-center.x * 0.28, 12.2, 15.8 - center.z * 0.36);
    } else if (mode === "end") {
      center.x = clamp(center.x + 2, -23, 24);
      center.z *= 0.67;
      offset.set(-18, 14, -center.z * 0.65);
    } else if (mode === "wide") {
      center.set(0, 0, 0);
      offset.set(0, 45, 22).multiplyScalar(Math.max(1, 1.7 / camera.aspect));
    } else {
      offset
        .set(Math.sin(yaw) * Math.cos(pitch), Math.sin(pitch), Math.cos(yaw) * Math.cos(pitch))
        .multiplyScalar(15 * zoom);
    }
    camera.position.copy(center).add(offset);
    camera.lookAt(center);
    renderer.render(scene, camera);
    first = false;
  }
  return {
    draw,
    camera(value) {
      mode = value;
      drag = null;
      canvas.style.touchAction = mode === "free" ? "none" : "pan-y";
    },
    dispose() {
      events.abort();
      resize.disconnect();
      scene.traverse((o) => {
        if (o.isInstancedMesh) o.dispose();
        o.geometry?.dispose();
        o.material?.map?.dispose();
        o.material?.dispose();
      });
      light.shadow.dispose();
      renderer.dispose();
    },
  };
}
