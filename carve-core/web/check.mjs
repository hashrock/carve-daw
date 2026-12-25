// Headless check of the wasm the page loads (node check.mjs <wasm> [native.f32 type preset rate]):
// every factory preset of every generator renders sound through
// cw_render_phrase, the worklet's own calls (cw_new / cw_midi / cw_render)
// make sound, a sampler plays a sample handed to it (cw_set_sample), the SF2
// player lists and plays its built-in font's presets and reads a font handed
// to it (cw_set_font, cw_set_preset, cw_font_presets), the break slicer
// plays its built-in loop and one handed to it (cw_set_loop), the Modelled
// Voice sings its phrases (cw_sing), and, given a native render of one preset (examples/phrase.rs),
// the wasm's matches it. Not bit for bit: carve-core calls the platform's libm
// (sin, exp...) as the C++ does, and wasm's is not Apple's or glibc's, so
// the two differ in the last bits (about -120 dBFS); past -100 dBFS fails.
// Every effect generators.json lists is ported, changes the sound when on and
// not when bypassed, and its graphs (the Filter's response, the shapers'
// curves, the dynamics' transfer curves, the Ducker's shape) draw. The UTAU
// page's own code reads a voicebank made here and sings a phrase from it.
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const [wasmPath, nativePath, cmpType, cmpPreset, cmpRate] = process.argv.slice(2);
const module = new WebAssembly.Module(readFileSync(wasmPath));
const { exports: w } = new WebAssembly.Instance(module, {});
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
  // The voice has no live keys on the page: it sings a phrase.
  if (g.phrases) w.cw_sing(player, 0);
  else w.cw_midi(player, 0x90, g.type === "carveWavetable" ? 60 : 36, 100, 0);
  let pk = 0;
  for (let b = 0; b < 200; b++) {
    const n = w.cw_render(player, 128);
    pk = Math.max(pk, peak(new Float32Array(w.memory.buffer, w.cw_left(player), n)));
  }
  w.cw_drop(player);
  console.log(`${g.type}: ${g.presets.length} presets, worklet path peak ${pk.toFixed(3)}`);
  if (!(pk > 1e-3)) failed++;
}

// A sampler takes the page's own sample (worklet.js applySample): a quiet
// sine an octave below its root plays an octave down; a type that plays no
// sample refuses one.
{
  const sample = (type) => {
    const g = generators.find((g) => g.type === type);
    const [tp, tl] = put(type), [pp, pl] = put(JSON.stringify(g.presets[0].settings));
    const player = w.cw_new(tp, tl, pp, pl, 48000, 120);
    const frames = 44100, lp = w.cw_alloc(frames * 4);
    new Float32Array(w.memory.buffer, lp, frames).set(Float32Array.from({ length: frames }, (_, i) => 0.25 * Math.sin((2 * Math.PI * 440 * i) / 44100)));
    const result = w.cw_set_sample(player, lp, 0, frames, 44100, 69);
    w.cw_dealloc(lp, frames * 4);
    return [player, result];
  };
  const [player, result] = sample("carveSampler");
  w.cw_midi(player, 0x90, 57, 127, 0);
  let pk = 0;
  const left = [];
  for (let b = 0; b < 40; b++) {
    const n = w.cw_render(player, 128);
    const block = new Float32Array(w.memory.buffer, w.cw_left(player), n);
    pk = Math.max(pk, peak(block));
    left.push(...block);
  }
  w.cw_drop(player);
  // Its pitch from the rising zero crossings: 220 Hz, give or take the
  // window's ends.
  let ups = 0;
  for (let i = 1; i < left.length; i++) if (left[i - 1] < 0 && left[i] >= 0) ups++;
  const hz = (ups * 48000) / left.length;
  const [other, refused] = sample("carveSlate");
  w.cw_drop(other);
  console.log(`carveSampler with the page's sample: peak ${pk.toFixed(3)}, ${hz.toFixed(0)} Hz; a Slate refuses one ${refused !== 0}`);
  if (result !== 0 || !(Math.abs(pk - 0.25) < 0.01) || !(Math.abs(hz - 220) < 10) || refused === 0) failed++;
}

// The SF2 player: its built-in font's presets, each played; then a font
// written here (one looped sine at 441 Hz on key 69) handed over, read by the
// player's own SF2 reader, playing an octave down on key 57; and bytes that
// are no font, and a Slate, refusing one.
{
  const fontPresets = (player) => {
    const lp = w.cw_alloc(4), p = w.cw_font_presets(player, lp);
    const len = new Uint32Array(w.memory.buffer, lp, 1)[0];
    w.cw_dealloc(lp, 4);
    return p ? JSON.parse(new TextDecoder().decode(new Uint8Array(w.memory.buffer, p, len))) : null;
  };
  const make = (type) => {
    const [tp, tl] = put(type), [pp, pl] = put("{}");
    return w.cw_new(tp, tl, pp, pl, 48000, 120);
  };
  const play = (player, note) => {
    w.cw_midi(player, 0x90, note, 110, 0);
    const left = [];
    for (let b = 0; b < 60; b++) {
      const n = w.cw_render(player, 128);
      left.push(...new Float32Array(w.memory.buffer, w.cw_left(player), n));
    }
    w.cw_midi(player, 0x80, note, 0, 0);
    for (let b = 0; b < 400; b++) w.cw_render(player, 128);
    let ups = 0;
    for (let i = 1; i < left.length; i++) if (left[i - 1] < 0 && left[i] >= 0) ups++;
    return { pk: peak(left), hz: (ups * 48000) / left.length };
  };
  const hand = (player, bytes) => {
    const p = w.cw_alloc(bytes.length);
    new Uint8Array(w.memory.buffer, p, bytes.length).set(bytes);
    const result = w.cw_set_font(player, p, bytes.length);
    w.cw_dealloc(p, bytes.length);
    return result;
  };

  const player = make("carveSoundFont");
  const builtIn = fontPresets(player);
  const names = builtIn.presets.map((p) => p.name).join(", ");
  let quiet = 0;
  for (const p of builtIn.presets) {
    w.cw_set_preset(player, p.bank, p.program);
    if (!(play(player, 60).pk > 0.02)) quiet++;
  }
  const handed = hand(player, sf2Sine());
  const mine = fontPresets(player);
  const { pk, hz } = play(player, 57);
  const garbage = hand(player, new TextEncoder().encode("RIFF....not a font at all"));
  const stillMine = fontPresets(player).presets[0]?.name;
  w.cw_drop(player);
  const slate = make("carveSlate");
  const slateRefuses = hand(slate, sf2Sine()) !== 0 && fontPresets(slate) === null;
  w.cw_drop(slate);
  console.log(`carveSoundFont: built-in ${names} (${quiet} quiet); a handed font: ${mine?.presets.map((p) => p.name)}, ` +
              `peak ${pk.toFixed(3)}, ${hz.toFixed(0)} Hz; garbage refused ${garbage !== 0}; a Slate refuses one ${slateRefuses}`);
  if (builtIn.presets.length !== 4 || quiet > 0 || handed !== 0 || mine?.presets.length !== 1 || mine.presets[0].name !== "JS sine"
      || mine.bank !== 0 || mine.program !== 5 || !(pk > 0.1) || !(Math.abs(hz - 220.5) < 10) || garbage === 0
      || stillMine !== "JS sine" || !slateRefuses) failed++;
}

// The break slicer: its built-in loop's slices each sound; then a loop
// handed over (a 441 Hz sine in its first half, silence in its second, cut
// in two) plays the sine on slice 1 (note 36) and silence on slice 2: at
// 441 Hz as recorded, an octave up when its 2 s are to last a beat at 60 bpm
// (Repitch); and a Slate refuses one.
{
  const make = (type) => {
    const [tp, tl] = put(type), [pp, pl] = put("{}");
    return w.cw_new(tp, tl, pp, pl, 48000, 60);
  };
  const play = (player, note) => {
    w.cw_midi(player, 0x90, note, 127, 0);
    const left = [];
    for (let b = 0; b < 60; b++) {
      const n = w.cw_render(player, 128);
      left.push(...new Float32Array(w.memory.buffer, w.cw_left(player), n));
    }
    w.cw_midi(player, 0x80, note, 0, 0);
    for (let b = 0; b < 40; b++) w.cw_render(player, 128);
    let ups = 0;
    for (let i = 1; i < left.length; i++) if (left[i - 1] < 0 && left[i] >= 0) ups++;
    return { pk: peak(left), hz: (ups * 48000) / left.length };
  };
  const hand = (player, beats) => {
    const frames = 88200, lp = w.cw_alloc(frames * 4), sp = w.cw_alloc(16);
    new Float32Array(w.memory.buffer, lp, frames).set(Float32Array.from({ length: frames }, (_, i) => (i < 44100 ? 0.5 * Math.sin((2 * Math.PI * 441 * i) / 44100) : 0)));
    new Float64Array(w.memory.buffer, sp, 2).set([0, 1]);
    const result = w.cw_set_loop(player, lp, 0, frames, 44100, sp, 2, beats);
    w.cw_dealloc(lp, frames * 4);
    w.cw_dealloc(sp, 16);
    return result;
  };

  const player = make("carveBreak");
  let silent = 0;
  for (let s = 0; s < 16; s++) if (!(play(player, 36 + s).pk > 1e-3)) silent++;
  const asRecorded = hand(player, 0);
  const sine = play(player, 36), rest = play(player, 37);
  const faster = hand(player, 1);
  const up = play(player, 36);
  w.cw_drop(player);
  const other = make("carveSlate");
  const refused = hand(other, 0);
  w.cw_drop(other);
  console.log(`carveBreak: ${16 - silent}/16 built-in slices sound; the page's loop: slice 1 peak ${sine.pk.toFixed(3)} at ${sine.hz.toFixed(0)} Hz, slice 2 peak ${rest.pk.toFixed(4)}, repitched ${up.hz.toFixed(0)} Hz; a Slate refuses one ${refused !== 0}`);
  if (silent || asRecorded !== 0 || faster !== 0 || !(Math.abs(sine.pk - 0.5) < 0.02) || !(Math.abs(sine.hz - 441) < 10) || !(rest.pk < 1e-4)
      || !(Math.abs(up.hz - 882) < 15) || refused === 0) failed++;
}

// The Modelled Voice sings each of its phrases (cw_sing) through to the end,
// at the pitches it was given; all notes off silences it; a type that sings
// no phrases refuses.
{
  const g = generators.find((g) => g.type === "carveVocalModel");
  const make = (type) => {
    const [tp, tl] = put(type), [pp, pl] = put(JSON.stringify(generators.find((x) => x.type === type).presets[0].settings));
    return w.cw_new(tp, tl, pp, pl, 48000, 120);
  };
  const player = make("carveVocalModel");
  const results = g.phrases.map((phrase, index) => {
    if (w.cw_sing(player, index) !== 0) return { name: phrase.name, pk: 0 };
    const blocks = Math.ceil((phrase.seconds * 48000) / 128);
    let pk = 0, last = 0;
    for (let b = 0; b < blocks; b++) {
      const n = w.cw_render(player, 128);
      const block = peak(new Float32Array(w.memory.buffer, w.cw_left(player), n));
      pk = Math.max(pk, block);
      if (block > 1e-3) last = b;
    }
    return { name: phrase.name, pk, until: (last * 128) / 48000, seconds: phrase.seconds };
  });
  // Stopped half way through a phrase.
  w.cw_sing(player, 0);
  for (let b = 0; b < 300; b++) w.cw_render(player, 128);
  w.cw_midi(player, 0xb0, 123, 0, 0);
  let after = 0;
  // The room rings on for a while (an RT60 of 2.3 s): from 1.6 s after.
  for (let b = 0; b < 900; b++) {
    const n = w.cw_render(player, 128);
    if (b > 600) after = Math.max(after, peak(new Float32Array(w.memory.buffer, w.cw_left(player), n)));
  }
  w.cw_drop(player);
  const other = make("carveSlate");
  const refused = w.cw_sing(other, 0);
  w.cw_drop(other);
  console.log(`carveVocalModel: ${results.map((r) => `${r.name} peak ${r.pk.toFixed(3)} to ${r.until?.toFixed(2)}s`).join(", ")}; after all notes off ${after.toExponential(1)}; a Slate refuses ${refused !== 0}`);
  if (results.some((r) => !(r.pk > 1e-2) || !(r.pk < 2) || !(r.until > r.seconds - 2.0)) || !(after < 1e-3) || refused === 0) failed++;
}

// A one-preset SF2: a looped 441 Hz sine (100 samples a cycle at 44.1 kHz),
// root key 69, as bank 0 program 5, "JS sine".
function sf2Sine() {
  const out = [];
  const u8 = (...v) => out.push(...v);
  const u16 = (v) => u8(v & 255, (v >> 8) & 255);
  const u32 = (v) => { u16(v & 0xffff); u16((v >>> 16) & 0xffff); };
  const name = (s) => { for (let i = 0; i < 20; i++) u8(i < s.length ? s.charCodeAt(i) : 0); };
  const chunk = (id, body) => { for (const c of id) u8(c.charCodeAt(0)); u32(body.length); out.push(...body); };
  // Each piece is built on its own and then placed.
  const piece = (f) => { const saved = out.splice(0); f(); const body = out.splice(0); out.push(...saved); return body; };
  const frames = 800;
  const smpl = piece(() => {
    for (let i = 0; i < frames; i++) u16(Math.round(Math.sin((2 * Math.PI * i) / 100) * 20000) & 0xffff);
    for (let i = 0; i < 46; i++) u16(0);
  });
  const pdta = piece(() => {
    for (const c of "pdta") u8(c.charCodeAt(0));
    chunk("phdr", piece(() => { name("JS sine"); u16(5); u16(0); u16(0); u32(0); u32(0); u32(0);
                               name("EOP"); u16(0); u16(0); u16(1); u32(0); u32(0); u32(0); }));
    chunk("pbag", piece(() => { u16(0); u16(0); u16(1); u16(0); }));
    chunk("pmod", piece(() => { for (let i = 0; i < 10; i++) u8(0); }));
    chunk("pgen", piece(() => { u16(41); u16(0); u16(0); u16(0); }));
    chunk("inst", piece(() => { name("sine"); u16(0); name("EOI"); u16(1); }));
    chunk("ibag", piece(() => { u16(0); u16(0); u16(2); u16(0); }));
    chunk("imod", piece(() => { for (let i = 0; i < 10; i++) u8(0); }));
    chunk("igen", piece(() => { u16(54); u16(1); u16(53); u16(0); u16(0); u16(0); }));
    chunk("shdr", piece(() => { name("sine"); u32(0); u32(frames); u32(0); u32(frames); u32(44100); u8(69, 0); u16(0); u16(1);
                               name("EOS"); for (let i = 0; i < 26; i++) u8(0); }));
  });
  const sdta = piece(() => { for (const c of "sdta") u8(c.charCodeAt(0)); chunk("smpl", smpl); });
  const riff = piece(() => { for (const c of "sfbk") u8(c.charCodeAt(0)); chunk("LIST", sdta); chunk("LIST", pdta); });
  chunk("RIFF", riff);
  return Uint8Array.from(out);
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
    // A loop playing from its start, as the worklet says (the Ducker keys
    // from its beats).
    w.cw_set_transport(player, 1, (b * 128) / 48000);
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
  // Dynamics and EQ: a low shelf down 12 dB, under the kick.
  carveEq: { loGain: -12 },
};
// Width and the side's high pass act on L-R only: a mono source comes
// through untouched, which is what to check for these.
const sideOnly = new Set(["carveStereoImager"]);

// Where a graph is read, by its axes, and how its values read.
const probes = {
  frequency: { xs: [100, 1000, 10000], unit: (y) => `${y.toFixed(2)} dB`, at: "100 / 1k / 10k Hz" },
  amplitude: { xs: [-0.5, 0, 0.5], unit: (y) => y.toFixed(2), at: "-0.5 / 0 / 0.5 in" },
  level: { xs: [-36, -12, 0], unit: (y) => `${y.toFixed(2)} dB`, at: "-36 / -12 / 0 dB in" },
  time: { xs: [0, 0.05, 0.45], unit: (y) => y.toFixed(3), at: "0 / 50 / 450 ms" },
};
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
    const probe = probes[item.axes];
    const xs = probe.xs;
    const [np, nl] = put(item.text);
    const pv = w.cw_alloc(values.length * 4), px = w.cw_alloc(12), py = w.cw_alloc(12);
    new Float32Array(w.memory.buffer, pv, values.length).set(values);
    new Float32Array(w.memory.buffer, px, 3).set(xs);
    const ok = w.cw_fx_graph(tp, tl, np, nl, pv, values.length, 48000, px, py, 3);
    const ys = Array.from(new Float32Array(w.memory.buffer, py, 3));
    console.log(`${e.type} graph ${item.text}: ${ok ? ys.map(probe.unit).join(" / ") + " at " + probe.at : "none"}`);
    const near = (a, b, tolerance) => Math.abs(a - b) <= tolerance;
    const expected = {
      // A high pass at 100 Hz: -3 dB there, flat above.
      carveFilter: () => near(ys[0], -3.01, 0.05) && near(ys[2], 0, 0.01),
      // The limiter at its defaults: unchanged below the ceiling, held at it.
      carveLimiter: () => near(ys[0], -36, 1e-4) && near(ys[2], -0.3, 1e-4),
      // The shelf at 80 Hz: on its way down at 100 Hz, nothing at the top.
      carveEq: () => ys[0] < -3 && near(ys[2], 0, 0.5),
      // A note pulls the level down, and a beat later it is back.
      carveDucker: () => near(ys[0], 1, 1e-6) && ys[1] < 0.5 && near(ys[2], 1, 1e-6),
    }[e.type];
    // A shaper's curve passes through zero and rises.
    const shaper = () => Math.abs(ys[1]) <= 1e-3 && ys[0] < ys[1] && ys[1] < ys[2];
    if (!ok || (expected && !expected()) || (item.axes === "amplitude" && !shaper())) failed++;
  }
}

// The UTAU page (www/help/utau/): a bank made here, of tones and a
// Shift_JIS oto.ini, read, laid out and sung with the page's own code.
{
  const { Voicebank, readWav, cut } = await import("./www/help/utau/voicebank.js");
  const { Singer } = await import("./www/help/utau/singer.js");
  const singer = new Singer(module);
  const check = (what, ok) => { console.log(`UTAU: ${what} ${ok}`); if (!ok) failed++; };

  // 16-bit mono, 0.8 s of a 220 Hz tone with harmonics.
  const rate = 44100, frames = 35280, wavBytes = new DataView(new ArrayBuffer(44 + frames * 2));
  const tag = (at, t) => [...t].forEach((c, i) => wavBytes.setUint8(at + i, c.charCodeAt(0)));
  tag(0, "RIFF"); tag(8, "WAVE"); tag(12, "fmt "); tag(36, "data");
  wavBytes.setUint32(16, 16, true); wavBytes.setUint16(20, 1, true); wavBytes.setUint16(22, 1, true);
  wavBytes.setUint32(24, rate, true); wavBytes.setUint16(34, 16, true); wavBytes.setUint32(40, frames * 2, true);
  for (let i = 0; i < frames; i++) {
    let v = 0;
    for (let h = 1; h <= 8; h++) v += Math.sin((2 * Math.PI * 220 * h * i) / rate) / h;
    wavBytes.setInt16(44 + i * 2, v * 3000, true);
  }

  // "a.wav=- か", then か, "a か", か's own "u k" step, and く, without an alias.
  const oto = [
    ...[..."a.wav=- "].map((c) => c.charCodeAt(0)), 0x82, 0xa9, ...[...",20,80,-700,60,20\r\nb.wav="].map((c) => c.charCodeAt(0)), 0x82, 0xa9,
    ...[...",20,80,-700,60,20\r\nb.wav=a "].map((c) => c.charCodeAt(0)), 0x82, 0xa9, ...[...",20,120,-700,100,40\r\nb.wav=u k,20,60,-300,50,20\r\n"].map((c) => c.charCodeAt(0)),
    0x82, 0xad, ...[...".wav=,20,80,-700,60,20\r\n"].map((c) => c.charCodeAt(0)),
  ];
  const file = (buffer) => ({ arrayBuffer: async () => buffer });
  const bank = await Voicebank.load(singer, [
    { path: "Bank/VCV/oto.ini", file: file(Uint8Array.from(oto).buffer) },
    { path: "Bank/character.txt", file: file(new TextEncoder().encode("image=a.bmp\r\nname=春\r\n").buffer) },
    ...["a.wav", "B.WAV", "く.wav"].map((n) => ({ path: `Bank/VCV/${n}`, file: file(wavBytes.buffer) })),
  ]);
  const name = (lyric, before) => bank.layOut([before, lyric].filter(Boolean).map((lyric) => ({ lyric, midi: 60, lengthMs: 400 }))).at(-1)[0]?.entry.alias;
  check("reads the bank", bank.problem === "" && bank.entries.length === 5 && bank.name === "春");
  check("starts a phrase, follows a vowel, sings romaji and what it lacks not",
    name("か", "") === "- か" && name("か", "さ") === "a か" && name("か", "く") === "か" && name("ka", "sa") === "a か" && name("さ", "") === undefined);

  const notes = [["か", 57], ["か", 64], ["く", 60], ["か", 62]].map(([lyric, midi], i) => ({ lyric, midi, startMs: i * 400, lengthMs: 400 }));
  const parts = bank.layOut(notes);
  check("lays the phrase out", parts.map((p) => p.map((q) => q.entry.alias).join("+")).join("|") === "- か|a か|く+u k|か");
  // The first ends under the second's head: its preutterance before the
  // beat, and its overlap into it.
  check("overlaps the notes", parts[0][0].end === 340 && parts[0][0].fadeOut === 40);

  const style = { gender: 0, breath: 50, brightness: 0, modulation: 0, normalize: 86, vibrato: 0, vibratoRate: 5.5, portamento: 40, snap: 0, overshoot: 0, scoop: 0 };
  const sounds = [];
  for (const [i, ps] of parts.entries()) for (const part of ps) {
    const wav = readWav(await bank.fileOf(part.entry).arrayBuffer());
    const { from, to, request } = singer.requestFor(part, notes, i, style, wav.ms);
    const recording = singer.analyse(cut(wav, from, to), wav.rate);
    sounds.push({ audio: singer.sing(recording, request), rate: wav.rate, startSec: (100 + notes[i].startMs + part.anchor - part.preutter) / 1000 });
    singer.free(recording);
  }
  const phrase = singer.play(sounds, 48000, 1.8, 1);
  // The second note, E4 (329.6 Hz), by its strongest lag (between 240 and 480 Hz:
  // two periods match as well as one).
  const at = Math.round(0.7 * 48000);
  let best = 0, lag = 0;
  for (let l = 100; l < 200; l++) {
    let sum = 0;
    for (let k = 0; k < 4096; k++) sum += phrase[at + k] * phrase[at + k + l];
    if (sum > best) { best = sum; lag = l; }
  }
  check(`sings the notes at their pitch (${(48000 / lag).toFixed(1)} Hz)`, phrase.every(Number.isFinite) && Math.abs(48000 / lag - 329.6) < 3);
  const line = singer.line(notes, 0, style, 0, 100, 5);
  check("draws the line they are sung on", Math.abs(line[1] - 57) < 1e-4 && Math.abs(line[4] - 60.5) < 1e-4);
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
