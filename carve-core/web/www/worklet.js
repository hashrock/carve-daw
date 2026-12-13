// The audio side of the playground: carve-web.wasm in an AudioWorklet. The
// page compiles the module and posts it here; this instantiates it, keeps one
// Player (lib.rs) for the generator on show, feeds it the page's MIDI and the
// loop's notes, runs it through the page's chain of ported effects, and
// copies each 128-frame block out.
//
// A help page can add a second source: another generator with its own part of
// the loop, mixed into the effects with the first (a band under the EQ) or
// beside them, dry (the kick a ducked pad makes room for). Its player has no
// effects; its block is copied into the first's buffers (lib.rs cw_mix).
//
// A new module (the page saw a rebuild) replaces the instance in place: the
// player is made again from the same generator and patch, so a rebuild costs
// the notes that were sounding and nothing else.

class CarveProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    this.w = null;
    this.player = 0;
    this.appType = null;
    this.patch = {};
    this.bpm = 120;
    this.loop = { on: false, steps: 16, events: [] };
    this.loopPos = 0; // samples into the loop
    this.held = new Set(); // the loop's sounding notes, for its note-offs
    // The loop's note-ons and note-offs ([note, on]) since the page last
    // heard: it lights the pads they hit, as a hand on them does.
    this.lit = [];
    this.chain = []; // [{ type, values, bypass }]: the effects after the generator
    this.chainTypes = null; // the types the player's chain was built with
    // The second source: { appType, patch, beside } or null, its player, its
    // part of the loop and its sounding notes.
    this.second = null;
    // The page's own sample for a sampler: { left, right, rate, root }, or
    // null for the player's built-in one. Handed to every player made for
    // a sampler.
    this.sample = null;
    // The page's own font for an SF2 player (an .sf2's bytes), or null for
    // the built-in one, and the preset it chose ({ bank, program }, or null
    // for the font's first). Handed to every player made for one.
    this.font = null;
    this.preset = null;
    // The page's own loop for a break slicer: { left, right, rate, slices
    // (seconds), beats }, or null for the player's built-in one. Handed to
    // every player made for one.
    this.loopFile = null;
    this.player2 = 0;
    this.events2 = [];
    this.held2 = new Set();
    this.port.onmessage = (e) => {
      try {
        this.receive(e.data);
      } catch (err) {
        this.report("error", String(err));
      }
    };
    if (options.processorOptions?.module) this.load(options.processorOptions.module);
  }

  report(type, message) {
    this.port.postMessage({ type, message });
  }

  load(module) {
    try {
      const instance = new WebAssembly.Instance(module, {});
      this.dropPlayer();
      if (this.w && this.player2) this.w.cw_drop(this.player2);
      this.player2 = 0;
      this.w = instance.exports;
      // All 64 factory tables, about a second: once here, rather than a
      // stall on the audio thread the first time a patch picks each one.
      this.w.cw_warm_tables();
      this.report("loaded", "wasm loaded");
      if (this.appType) this.makePlayer();
      if (this.second) this.makeSecond();
    } catch (err) {
      this.report("error", `could not load the wasm: ${err}`);
    }
  }

  // Bytes into the wasm's memory: [pointer, length], freed by the caller.
  put(text) {
    const bytes = utf8(text);
    const p = this.w.cw_alloc(bytes.length);
    new Uint8Array(this.w.memory.buffer, p, bytes.length).set(bytes);
    return [p, bytes.length];
  }

  error() {
    const bytes = new Uint8Array(this.w.memory.buffer, this.w.cw_error_ptr(), this.w.cw_error_len());
    return decodeURIComponent(escape(String.fromCharCode(...bytes)));
  }

  dropPlayer() {
    if (this.w && this.player) this.w.cw_drop(this.player);
    this.player = 0;
    this.chainTypes = null;
    this.unlightHeld();
  }

  unlightHeld() {
    for (const n of this.held) this.lit.push([n, false]);
    this.held.clear();
  }

  // What the loop played since the last call, to the page.
  reportLit() {
    if (!this.lit.length) return;
    this.port.postMessage({ type: "loopNotes", notes: this.lit });
    this.lit = [];
  }

  makeSecond() {
    if (this.w && this.player2) this.w.cw_drop(this.player2);
    this.player2 = 0;
    this.held2.clear();
    if (!this.w || !this.second) return;
    const [tp, tl] = this.put(this.second.appType);
    const [pp, pl] = this.put(JSON.stringify(this.second.patch));
    this.player2 = this.w.cw_new(tp, tl, pp, pl, sampleRate, this.bpm);
    this.w.cw_dealloc(tp, tl);
    this.w.cw_dealloc(pp, pl);
    if (!this.player2) this.report("error", this.error());
  }

  // The chain into the player: built again when its types change, otherwise
  // only the values and bypasses move (an effect keeps its state, as an
  // insert does in the app when a knob turns).
  setEffects(chain) {
    this.chain = chain;
    if (!this.player) return;
    const types = chain.map((e) => e.type).join("|");
    if (types !== this.chainTypes) {
      this.w.cw_effects_clear(this.player);
      for (const e of chain) {
        const [tp, tl] = this.put(e.type);
        const index = this.w.cw_effect_add(this.player, tp, tl);
        this.w.cw_dealloc(tp, tl);
        if (index < 0) this.report("error", this.error());
      }
      this.chainTypes = types;
    }
    chain.forEach((e, i) => {
      const bytes = e.values.length * 4;
      const p = this.w.cw_alloc(Math.max(4, bytes));
      new Float32Array(this.w.memory.buffer, p, e.values.length).set(e.values);
      if (this.w.cw_effect_set(this.player, i, p, e.values.length, e.bypass ? 1 : 0) !== 0) this.report("error", this.error());
      this.w.cw_dealloc(p, Math.max(4, bytes));
    });
  }

  makePlayer() {
    if (!this.w) return;
    this.dropPlayer();
    const [tp, tl] = this.put(this.appType);
    const [pp, pl] = this.put(JSON.stringify(this.patch));
    this.player = this.w.cw_new(tp, tl, pp, pl, sampleRate, this.bpm);
    this.w.cw_dealloc(tp, tl);
    this.w.cw_dealloc(pp, pl);
    if (!this.player) return this.report("error", this.error());
    this.setEffects(this.chain);
    this.applySample();
    this.applyFont();
    this.applyLoop();
    this.report("ok", "");
  }

  // The page's font and preset into an SF2 player (lib.rs cw_set_font,
  // cw_set_preset), then its presets back to the page.
  applyFont() {
    if (!this.player || this.appType !== "carveSoundFont") return;
    if (this.font) {
      const bytes = new Uint8Array(this.font);
      const p = this.w.cw_alloc(bytes.length);
      new Uint8Array(this.w.memory.buffer, p, bytes.length).set(bytes);
      const result = this.w.cw_set_font(this.player, p, bytes.length);
      this.w.cw_dealloc(p, bytes.length);
      if (result !== 0) {
        this.font = null;
        this.report("error", this.error());
      }
    }
    if (this.preset && this.w.cw_set_preset(this.player, this.preset.bank, this.preset.program) !== 0) this.preset = null;
    this.reportPresets();
  }

  reportPresets() {
    const lp = this.w.cw_alloc(4);
    const p = this.w.cw_font_presets(this.player, lp);
    const len = new Uint32Array(this.w.memory.buffer, lp, 1)[0];
    this.w.cw_dealloc(lp, 4);
    if (!p) return;
    // No TextDecoder in a worklet (see utf8 below): a character a byte, then
    // UTF-8 undone, in pieces small enough to spread.
    const bytes = new Uint8Array(this.w.memory.buffer, p, len);
    let raw = "";
    for (let i = 0; i < bytes.length; i += 4096) raw += String.fromCharCode(...bytes.subarray(i, i + 4096));
    this.report("presets", decodeURIComponent(escape(raw)));
  }

  // The page's sample into a sampler's player (lib.rs cw_set_sample). Only
  // a type that plays one takes it; the rest are left alone.
  applySample() {
    if (!this.player || !this.sample || this.appType !== "carveSampler") return;
    const { left, right, rate, root } = this.sample;
    const bytes = left.length * 4;
    const lp = this.w.cw_alloc(bytes);
    new Float32Array(this.w.memory.buffer, lp, left.length).set(left);
    let rp = 0;
    if (right) {
      rp = this.w.cw_alloc(bytes);
      new Float32Array(this.w.memory.buffer, rp, right.length).set(right);
    }
    if (this.w.cw_set_sample(this.player, lp, rp, left.length, rate, root) !== 0) this.report("error", this.error());
    this.w.cw_dealloc(lp, bytes);
    if (rp) this.w.cw_dealloc(rp, bytes);
  }

  // The page's loop into a break slicer's player (lib.rs cw_set_loop).
  applyLoop() {
    if (!this.player || !this.loopFile || this.appType !== "carveBreak") return;
    const { left, right, rate, slices, beats } = this.loopFile;
    const bytes = left.length * 4;
    const lp = this.w.cw_alloc(bytes);
    new Float32Array(this.w.memory.buffer, lp, left.length).set(left);
    let rp = 0;
    if (right) {
      rp = this.w.cw_alloc(bytes);
      new Float32Array(this.w.memory.buffer, rp, right.length).set(right);
    }
    const sb = Math.max(8, slices.length * 8);
    const sp = this.w.cw_alloc(sb);
    new Float64Array(this.w.memory.buffer, sp, slices.length).set(slices);
    if (this.w.cw_set_loop(this.player, lp, rp, left.length, rate, sp, slices.length, beats) !== 0) this.report("error", this.error());
    this.w.cw_dealloc(lp, bytes);
    if (rp) this.w.cw_dealloc(rp, bytes);
    this.w.cw_dealloc(sp, sb);
  }

  setPatch(patch) {
    this.patch = patch;
    if (!this.player) return this.makePlayer();
    const [pp, pl] = this.put(JSON.stringify(patch));
    const result = this.w.cw_set_patch(this.player, pp, pl);
    this.w.cw_dealloc(pp, pl);
    if (result !== 0) this.report("error", this.error());
    else this.report("ok", "");
  }

  midi(status, d1, d2, offset = 0) {
    if (this.player) this.w.cw_midi(this.player, status, d1, d2, offset);
  }

  receive(m) {
    switch (m.type) {
      case "module": return this.load(m.module);
      case "generator":
        this.appType = m.appType;
        this.patch = m.patch;
        return this.makePlayer();
      case "patch": return this.setPatch(m.patch);
      case "sample":
        this.sample = m.sample;
        // Back to the built-in sound: a fresh player has it.
        if (!m.sample) return this.makePlayer();
        return this.applySample();
      case "loopFile":
        this.loopFile = m.loop;
        // Back to the built-in loop: a fresh player has it.
        if (!m.loop) return this.makePlayer();
        return this.applyLoop();
      case "font":
        this.font = m.bytes;
        this.preset = null;
        // Back to the built-in font: a fresh player has it.
        if (!m.bytes) return this.makePlayer();
        return this.applyFont();
      case "preset":
        this.preset = { bank: m.bank, program: m.program };
        if (this.player && this.appType === "carveSoundFont") {
          if (this.w.cw_set_preset(this.player, m.bank, m.program) !== 0) this.report("error", this.error());
          this.reportPresets();
        }
        return;
      case "sing":
        if (this.player && this.w.cw_sing(this.player, m.index) !== 0) this.report("error", this.error());
        return;
      case "effects": return this.setEffects(m.chain);
      case "bpm":
        this.bpm = m.bpm;
        if (this.player && this.w.cw_set_bpm(this.player, m.bpm) !== 0) this.report("error", this.error());
        if (this.player2 && this.w.cw_set_bpm(this.player2, m.bpm) !== 0) this.report("error", this.error());
        return;
      case "second":
        this.second = m.second;
        return this.makeSecond();
      case "midi": return this.midi(m.data[0], m.data[1] ?? 0, m.data[2] ?? 0);
      case "loop":
        if (!m.loop.on) this.releaseLoop(0);
        this.loop = m.loop;
        this.events2 = m.loop.events2 ?? [];
        if (m.restart) this.loopPos = 0;
        return;
      case "panic":
        this.releaseLoop(0);
        for (let n = 0; n < 128; n++) this.midi(0x80, n, 0);
        this.midi(0xb0, 123, 0);
        return;
    }
  }

  releaseLoop(offset) {
    for (const n of this.held) this.midi(0x80, n, 0, offset);
    this.unlightHeld();
    if (this.player2) for (const n of this.held2) this.w.cw_midi(this.player2, 0x80, n, 0, offset);
    this.held2.clear();
  }

  // The loop's notes in the next `frames` samples, at their offsets. Steps
  // are sixteenths; an event is { step, note, velocity, length } (in steps).
  scheduleLoop(frames) {
    const loop = this.loop;
    if (!this.looping()) return;
    const stepLength = (sampleRate * 60) / this.bpm / 4;
    const loopLength = stepLength * loop.steps;
    const main = (status, note, velocity, offset) => {
      this.midi(status, note, velocity, offset);
      this.lit.push([note, status === 0x90]);
    };
    const parts = [[loop.events, this.held, main]];
    if (this.player2) parts.push([this.events2, this.held2, (s, d1, d2, o) => this.w.cw_midi(this.player2, s, d1, d2, o)]);
    for (let i = 0; i < frames; i++) {
      const pos = (this.loopPos + i) % loopLength;
      const prev = (pos - 1 + loopLength) % loopLength;
      for (const [events, held, midi] of parts) {
        for (const e of events) {
          const on = e.step * stepLength;
          const off = (on + e.length * stepLength) % loopLength;
          if (crossed(prev, pos, off) && held.delete(e.note)) midi(0x80, e.note, 0, i);
          if (crossed(prev, pos, on)) {
            if (held.has(e.note)) midi(0x80, e.note, 0, i);
            midi(0x90, e.note, e.velocity, i);
            held.add(e.note);
          }
        }
      }
    }
    this.loopPos = (this.loopPos + frames) % loopLength;
  }

  looping() {
    return this.loop.on && (this.loop.events.length > 0 || (this.player2 && this.events2.length > 0));
  }

  process(_inputs, outputs) {
    const out = outputs[0];
    const frames = out[0].length;
    if (!this.player) {
      for (const ch of out) ch.fill(0);
      this.reportLit();
      return true;
    }
    // Where the loop is, for the effects that follow the song (the Ducker
    // keys from its beats): read before scheduleLoop moves it on.
    const playing = this.looping();
    this.w.cw_set_transport(this.player, playing ? 1 : 0, playing ? this.loopPos / sampleRate : 0);
    this.scheduleLoop(frames);
    this.reportLit();
    if (this.player2) {
      const m = this.w.cw_render(this.player2, frames), beside = this.second.beside ? 1 : 0;
      const mem2 = this.w.memory.buffer;
      new Float32Array(mem2, this.w.cw_mix(this.player, beside, 0), m).set(new Float32Array(mem2, this.w.cw_left(this.player2), m));
      new Float32Array(mem2, this.w.cw_mix(this.player, beside, 1), m).set(new Float32Array(mem2, this.w.cw_right(this.player2), m));
    }
    const n = this.w.cw_render(this.player, frames);
    const mem = this.w.memory.buffer;
    out[0].set(new Float32Array(mem, this.w.cw_left(this.player), n));
    if (out[1]) out[1].set(new Float32Array(mem, this.w.cw_right(this.player), n));
    return true;
  }
}

// A worklet has no TextEncoder or TextDecoder: UTF-8 by hand.
function utf8(text) {
  const binary = unescape(encodeURIComponent(text));
  const bytes = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
  return bytes;
}

// Whether a point `t` of the loop lies in (prev, pos]: the sample at `pos`
// is the first at or past it. Wraps at the loop's end.
function crossed(prev, pos, t) {
  return prev < pos ? prev < t && t <= pos : t > prev || t <= pos;
}

registerProcessor("carve", CarveProcessor);
