// The effects carve-core has ported (carve-core/src/effects), for the pages:
// their parameters in the order the wasm takes them, and their editor graphs
// from a wasm instance of the page's own (the audio one is in the worklet).
// Shared by the playground (app.js) and the help pages (help/help.js).

import { compileWasm } from "./audio.js";

let wasm = null;
const encoder = new TextEncoder();

// The graphs need the wasm on this thread: instantiate it once.
export async function loadEffectWasm(module) {
  wasm = new WebAssembly.Instance(module ?? (await compileWasm()), {}).exports;
}

// An effect's patch (its PLUGIN properties, absent = default) as the values
// its port takes: one per parameter, in the order of the app's table.
export const valuesOf = (effect, patch) => effect.params.map((p) => Number(patch[p.property] ?? p.default));

function put(bytes) {
  const p = wasm.cw_alloc(bytes.length);
  new Uint8Array(wasm.memory.buffer, p, bytes.length).set(bytes);
  return [p, bytes.length];
}

function putFloats(values) {
  const bytes = values.length * 4;
  const p = wasm.cw_alloc(bytes);
  new Float32Array(wasm.memory.buffer, p, values.length).set(values);
  return [p, bytes];
}

// A ported type's graph over xs, or null (no wasm yet, or no such graph).
export function effectGraph(type, name, values, sampleRate, xs) {
  if (!wasm) return null;
  const [tp, tl] = put(encoder.encode(type));
  const [np, nl] = put(encoder.encode(name));
  const [pp, pl] = putFloats(values);
  const [xp, xl] = putFloats(xs);
  const yp = wasm.cw_alloc(xs.length * 4);
  const ok = wasm.cw_fx_graph(tp, tl, np, nl, pp, values.length, sampleRate, xp, yp, xs.length);
  const ys = ok ? new Float32Array(wasm.memory.buffer, yp, xs.length).slice() : null;
  for (const [p, l] of [[tp, tl], [np, nl], [pp, pl], [xp, xl], [yp, xs.length * 4]]) wasm.cw_dealloc(p, l);
  return ys;
}

export function isPorted(type) {
  if (!wasm) return false;
  const [tp, tl] = put(encoder.encode(type));
  const ok = wasm.cw_fx_supported(tp, tl) !== 0;
  wasm.cw_dealloc(tp, tl);
  return ok;
}
