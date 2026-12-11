// Screenshots of the screens for the README, rendered headless from sim/screens.wasm.js.
//   node sim/shots.js [outdir]        (default docs/img; needs only Node, no packages)
// Rebuild the simulator first (sim/build.sh) so the pictures match the current screens.c.
"use strict";
const fs = require("fs"), zlib = require("zlib"), path = require("path");
const root = path.join(__dirname, ".."), out = process.argv[2] || path.join(root, "docs", "img");
const b64 = fs.readFileSync(path.join(__dirname, "screens.wasm.js"), "utf8").match(/SCREENS_WASM_B64 = "([^"]+)"/)[1];
const mod = new WebAssembly.Module(Buffer.from(b64, "base64"));
const W = 1280, H = 480, IN_HOME = 200;

// what to show: a screen by name (screen_select), inputs to send, frames to run, and how the car is going
const PULL = { boost: 14.2, rpm: 4300, mph: 48 }, CRUISE = { boost: -3, rpm: 2100, mph: 66 };
const SHOTS = [
  { file: "home.png", keys: [IN_HOME] },
  { file: "boost.png", select: "boost", ramp: true },
  { file: "fuel.png", select: "fuel", car: CRUISE, frames: 4000 },     // 400 s at cruise fills the trip and minute bars
  { file: "car.png", select: "car", frames: 40 },
  { file: "power.png", select: "power", frames: 40 },
  { file: "codes.png", select: "trouble codes", frames: 60 },
  { file: "settings.png", select: "settings" },
];

const crcT = []; for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crcT[n] = c >>> 0; }
function crc32(b) { let x = ~0; for (const v of b) x = crcT[(x ^ v) & 255] ^ (x >>> 8); return (~x) >>> 0; }
function chunk(type, data) {
  const len = Buffer.alloc(4), crc = Buffer.alloc(4), td = Buffer.concat([Buffer.from(type), data]);
  len.writeUInt32BE(data.length); crc.writeUInt32BE(crc32(td)); return Buffer.concat([len, td, crc]);
}
function png(rgba, file) {                                   // 8-bit RGB, no filter
  const raw = Buffer.alloc((W * 3 + 1) * H);
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    const s = 4 * (y * W + x), d = y * (W * 3 + 1) + 1 + 3 * x; raw[d] = rgba[s]; raw[d + 1] = rgba[s + 1]; raw[d + 2] = rgba[s + 2];
  }
  const ih = Buffer.alloc(13); ih.writeUInt32BE(W, 0); ih.writeUInt32BE(H, 4); ih[8] = 8; ih[9] = 2;
  fs.writeFileSync(file, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk("IHDR", ih),
    chunk("IDAT", zlib.deflateSync(raw, { level: 9 })), chunk("IEND", Buffer.alloc(0))]));
}

const wasi = new Proxy({}, { get: () => () => 52 });      // as in index.html: the module asks for nothing it needs
function cput(x, p, s) { const m = new Uint8Array(x.memory.buffer); for (let i = 0; i < s.length; i++) m[p + i] = s.charCodeAt(i); m[p + s.length] = 0; }
// sim_set fields are listed above sim_set in sim/sim.c; a warm car, 6:42 PM, with the simulator's three trouble codes
function setcar(x, c) {
  const v = Object.assign({}, PULL, c);
  x.sim_set(0, 1); x.sim_set(1, v.boost); [194, 212, 186, 104].forEach((t, i) => x.sim_set(2 + i, t));
  x.sim_set(6, 1); x.sim_set(7, 18); x.sim_set(8, 42); x.sim_set(9, v.mph); x.sim_set(10, v.rpm); x.sim_set(11, 1);
  x.sim_set(12, 62); x.sim_set(13, 36); x.sim_set(14, 0); x.sim_set(18, 68); x.sim_set(19, 0);
}

fs.mkdirSync(out, { recursive: true });
for (const s of SHOTS) {
  const x = new WebAssembly.Instance(mod, { wasi_snapshot_preview1: wasi }).exports;
  if (x._initialize) x._initialize();
  x.sim_init(); cput(x, x.sim_status_buf(), "OBD 10/s");
  let t = 0;
  const run = (n, c) => { for (let i = 0; i < n; i++) { setcar(x, c || s.car); x.sim_frame(t); t += 0.1; } };
  if (s.ramp) for (let i = 0; i < 40; i++) run(1, { boost: -9 + i * 0.6, rpm: 1500 + i * 100, mph: 20 + i });   // leaves a peak above the reading
  if (s.select) { cput(x, x.sim_scratch(), s.select); if (!x.sim_select()) throw new Error("no screen " + s.select); }
  run(5); for (const k of s.keys || []) { x.sim_input(k); run(3); }
  run(s.frames || 20);
  setcar(x, s.car); const p = x.sim_frame(t);
  png(new Uint8Array(x.memory.buffer, p, W * H * 4), path.join(out, s.file));
  console.log(path.join(out, s.file));
}
