// Headless check of the wasm the page loads (node check.mjs <wasm> [native.f32 type preset rate]):
// every factory preset of every generator renders sound through
// cw_render_phrase, the worklet's own calls (cw_new / cw_midi / cw_render)
// make sound, and, given a native render of one preset (examples/phrase.rs),
// the wasm's matches it. Not bit for bit: carve-core calls the platform's libm
// (sin, exp...) as the C++ does, and wasm's is not Apple's or glibc's, so
// the two differ in the last bits (about -120 dBFS); past -100 dBFS fails.
// Every effect generators.json lists is ported, changes the sound when on and
// not when bypassed, and its graphs (the Filter's response, the shapers'
// curves) draw.
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const [wasmPath, nativePath, cmpType, cmpPreset, cmpRate] = process.argv.slice(2);
const { exports: w } = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmPath)), {});
const json = JSON.parse(readFileSync(join(here, "www/generators.json"), "utf8"));
const generators = json.generators;

const enc = new TextEncoder();
function put(s) {
  const b = enc.encode(s);
  const p = w.cw_alloc(b.length);
  new Uint8Array(w.memory.buffer, p, b.length).set(b);
  return [p, b.length];
}
function error() {
  return new TextDecoder().decode(new Uint8Array(w.memory.buffer, w.cw_error_ptr(), w.cw_error_len()));
}
function phrase(type, settings, rate) {
  const [tp, tl] = put(type), [pp, pl] = put(JSON.stringify(settings));
  const lenPtr = w.cw_alloc(8);
  const out = w.cw_render_phrase(tp, tl, pp, pl, rate, lenPtr);
  if (!out) throw new Error(`${type}: ${error()}`);
  const n = new Uint32Array(w.memory.buffer, lenPtr, 1)[0];
  return new Float32Array(w.memory.buffer, out, n).slice();
}
const peak = (a) => a.reduce((m, x) => Math.max(m, Math.abs(x)), 0);

let failed = 0;
for (const g of generators) {
  for (const p of g.presets) {
    const pk = peak(phrase(g.type, p.settings, 48000));
    if (!(pk > 1e-3) || !Number.isFinite(pk)) { console.log(`FAIL ${g.type} / ${p.name}: peak ${pk}`); failed++; }
  }
  // As the worklet drives it.
  const [tp, tl] = put(g.type), [pp, pl] = put(JSON.stringify(g.presets[0].settings));
  const player = w.cw_new(tp, tl, pp, pl, 48000, 120);
  if (!player) { console.log(`FAIL ${g.type}: ${error()}`); failed++; continue; }
  w.cw_midi(player, 0x90, g.type === "carveWavetable" ? 60 : 36, 100, 0);
  let pk = 0;
  for (let b = 0; b < 200; b++) {
    const n = w.cw_render(player, 128);
    pk = Math.max(pk, peak(new Float32Array(w.memory.buffer, w.cw_left(player), n)));
  }
  w.cw_drop(player);
  console.log(`${g.type}: ${g.presets.length} presets, worklet path peak ${pk.toFixed(3)}`);
  if (!(pk > 1e-3)) failed++;
}

// An effect after the Drum Synth's kick, as the worklet runs it: the left
// channel of 200 blocks, with the effect at `values`.
function throughEffect(type, values, bypass) {
  const g = generators.find((g) => g.type === "carveDrumSynth");
  const [tp, tl] = put(g.type), [pp, pl] = put(JSON.stringify(g.presets[0].settings));
  const player = w.cw_new(tp, tl, pp, pl, 48000, 120);
  if (type) {
    const [ep, el] = put(type);
    if (w.cw_effect_add(player, ep, el) !== 0) throw new Error(`${type}: ${error()}`);
    const vp = w.cw_alloc(values.length * 4);
    new Float32Array(w.memory.buffer, vp, values.length).set(values);
    if (w.cw_effect_set(player, 0, vp, values.length, bypass ? 1 : 0) !== 0) throw new Error(`${type}: ${error()}`);
  }
  w.cw_midi(player, 0x90, 36, 110, 0);
  const out = [];
  for (let b = 0; b < 200; b++) {
    const n = w.cw_render(player, 128);
    out.push(...new Float32Array(w.memory.buffer, w.cw_left(player), n));
  }
  w.cw_drop(player);
  return out;
}

const dry = throughEffect(null, []);
const effectSettings = {
  carveBitcrusher: { bits: 3, rateHz: 2000 }, carveFilter: { frequency: 100, highPass: 1 },
  // Tone. The kick is the same in both channels, so the Stereo Imager is
  // heard here only through its side filter's absence: check it changes
  // nothing it should not (below) rather than that it changes the sound.
  carveDistortion: { driveDb: 24 }, carveSaturation: { driveDb: 18 }, carveOvertop: { depth: 100 },
};
// Width and the side's high pass act on L-R only: a mono source comes
// through untouched, which is what to check for these.
const sideOnly = new Set(["carveStereoImager"]);
for (const e of json.effects ?? []) {
  const [tp, tl] = put(e.type);
  if (!w.cw_fx_supported(tp, tl)) { console.log(`FAIL ${e.type}: listed, but carve-core has no port`); failed++; continue; }
  const values = e.params.map((p) => effectSettings[e.type]?.[p.property] ?? p.default);
  const wet = throughEffect(e.type, values, false), bypassed = throughEffect(e.type, values, true);
  const changed = wet.some((x, i) => x !== dry[i]), same = bypassed.every((x, i) => x === dry[i]);
  if (sideOnly.has(e.type)) {
    const untouched = wet.every((x, i) => Math.abs(x - dry[i]) < 1e-6);
    console.log(`${e.type}: a mono source comes through ${untouched}, bypassed is the dry sound ${same}`);
    if (!untouched || !same) failed++;
  } else {
    console.log(`${e.type}: changes the sound ${changed}, bypassed is the dry sound ${same}`);
    if (!changed || !same || !wet.every(Number.isFinite)) failed++;
  }

  for (const item of e.layout.items.filter((i) => i.kind === "graph")) {
    const transfer = item.axes === "amplitude";
    const xs = transfer ? [-0.5, 0, 0.5] : [100, 1000, 10000];
    const [np, nl] = put(item.text);
    const pv = w.cw_alloc(values.length * 4), px = w.cw_alloc(12), py = w.cw_alloc(12);
    new Float32Array(w.memory.buffer, pv, values.length).set(values);
    new Float32Array(w.memory.buffer, px, 3).set(xs);
    const ok = w.cw_fx_graph(tp, tl, np, nl, pv, values.length, 48000, px, py, 3);
    const ys = Array.from(new Float32Array(w.memory.buffer, py, 3));
    const unit = transfer ? " out for -0.5 / 0 / 0.5 in" : " dB at 100 / 1k / 10k Hz";
    console.log(`${e.type} graph ${item.text}: ${ok ? ys.map((y) => y.toFixed(2)).join(" / ") + unit : "none"}`);
    // A shaper's curve passes through zero and rises.
    if (transfer && (Math.abs(ys[1]) > 1e-3 || !(ys[0] < ys[1] && ys[1] < ys[2]))) failed++;
    // The setting is a high pass at 100 Hz: -3 dB there, flat above.
    if (!ok || (e.type === "carveFilter" && (Math.abs(ys[0] + 3.01) > 0.05 || Math.abs(ys[2]) > 0.01))) failed++;
  }
}

if (nativePath) {
  const g = generators.find((g) => g.type === cmpType);
  const p = g.presets.find((p) => p.name === cmpPreset);
  const wasm = phrase(cmpType, p.settings, Number(cmpRate));
  const nb = readFileSync(nativePath);
  const native = new Float32Array(nb.buffer, nb.byteOffset, nb.byteLength / 4);
  let differ = 0, maxDiff = 0;
  for (let i = 0; i < Math.max(wasm.length, native.length); i++) {
    if (!Object.is(wasm[i], native[i])) { differ++; maxDiff = Math.max(maxDiff, Math.abs(wasm[i] - native[i])); }
  }
  const db = maxDiff > 0 ? (20 * Math.log10(maxDiff)).toFixed(1) + " dBFS" : "none";
  console.log(`${cmpType} / ${cmpPreset}: ${wasm.length} samples, ${differ} differ from the native render (largest ${db})`);
  if (wasm.length !== native.length || maxDiff > 1e-5) failed++;
}

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
