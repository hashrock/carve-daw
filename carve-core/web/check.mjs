// Headless check of the wasm the page loads (node check.mjs <wasm> [native.f32 type preset rate]):
// every factory preset of every generator renders sound through
// cw_render_phrase, the worklet's own calls (cw_new / cw_midi / cw_render)
// make sound, and, given a native render of one preset (examples/phrase.rs),
// the wasm's matches it. Not bit for bit: carve-core calls the platform's libm
// (sin, exp...) as the C++ does, and wasm's is not Apple's or glibc's, so
// the two differ in the last bits (about -120 dBFS); past -100 dBFS fails.
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const [wasmPath, nativePath, cmpType, cmpPreset, cmpRate] = process.argv.slice(2);
const { exports: w } = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmPath)), {});
const generators = JSON.parse(readFileSync(join(here, "www/generators.json"), "utf8")).generators;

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
