// utau.rs's functions in carve_web.wasm, by name. Used by the page (the
// pitch line, playing the phrase), its workers (the synthesis) and check.mjs.

export class Singer {
  constructor(module) {
    this.w = new WebAssembly.Instance(module, {}).exports;
  }

  #error() {
    const { memory, cw_error_ptr, cw_error_len } = this.w;
    return new Error(new TextDecoder().decode(new Uint8Array(memory.buffer, cw_error_ptr(), cw_error_len())));
  }

  // `data` copied into the wasm for the length of a call.
  #lend(data, use) {
    const p = this.w.cw_alloc(data.byteLength);
    try {
      new Uint8Array(this.w.memory.buffer, p, data.byteLength).set(new Uint8Array(data.buffer, data.byteOffset, data.byteLength));
      return use(p);
    } finally {
      this.w.cw_dealloc(p, data.byteLength);
    }
  }

  #output(length) {
    if (length < 0) throw this.#error();
    return new Float32Array(this.w.memory.buffer, this.w.cu_output(), length).slice();
  }

  // A recording taken apart (Float64Array, mono); free() lets it go.
  analyse(samples, rate) {
    const p = this.#lend(samples, (at) => this.w.cu_analyse(at, samples.length, rate));
    if (!p) throw this.#error();
    return p;
  }

  free(recording) { this.w.cu_free(recording); }

  sing(recording, request) {
    const json = new TextEncoder().encode(JSON.stringify(request));
    return this.#output(this.#lend(json, (at) => this.w.cu_sing(recording, at, json.length)));
  }

  // The note's pitch as MIDI notes, `count` of them from `fromMs`.
  line(request, fromMs, stepMs, count) {
    const json = new TextEncoder().encode(JSON.stringify(request));
    return this.#output(this.#lend(json, (at) => this.w.cu_line(at, json.length, fromMs, stepMs, count)));
  }

  // The notes' sounds ([{ audio, rate, startSec }]) played as the app does.
  play(sounds, rate, seconds, gain) {
    this.w.cu_phrase_clear();
    for (const s of sounds) this.#lend(s.audio, (at) => this.w.cu_phrase_add(at, s.audio.length, s.rate, s.startSec));
    try {
      return this.#output(this.w.cu_phrase_play(rate, seconds, gain));
    } finally {
      this.w.cu_phrase_clear();
    }
  }
}
