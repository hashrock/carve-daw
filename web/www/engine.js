// The wasm (web/src/lib.rs) as an object, for the page, its AudioWorklet and
// check.mjs. Text goes in and out as UTF-8 bytes: a worklet has no
// TextEncoder.

export class Engine {
  constructor(module) {
    this.w = new WebAssembly.Instance(module, {}).exports;
    this.app = 0;
  }

  // Calls `use` with bytes put where the wasm can read them.
  #with(bytes, use) {
    const p = this.w.wa_alloc(bytes.length);
    new Uint8Array(this.w.memory.buffer, p, bytes.length).set(bytes);
    const result = use(p, bytes.length);
    this.w.wa_dealloc(p, bytes.length);
    return result;
  }

  #bytes(at, length) {
    return new Uint8Array(this.w.memory.buffer, at, length).slice();
  }

  // Why the last call that failed did.
  error() {
    return this.#bytes(this.w.wa_error(), this.w.wa_error_len());
  }

  // The song being edited (web/src/document.rs). False on failure: see error().
  openDocument(song) { return this.#with(song, (p, n) => this.w.wa_doc_open(p, n)) === 1; }
  edit(ops, step) { return this.#with(ops, (p, n) => this.#with(step, (q, m) => this.w.wa_doc_edit(p, n, q, m))) === 1; }
  end() { this.w.wa_doc_do(0); }
  cancel() { this.w.wa_doc_do(1); }
  undo() { this.w.wa_doc_do(2); }
  redo() { this.w.wa_doc_do(3); }
  markSaved() { this.w.wa_doc_do(4); }
  status() {
    const bits = this.w.wa_doc_status();
    return { canUndo: !!(bits & 1), canRedo: !!(bits & 2), unsaved: !!(bits & 4) };
  }
  // The song to draw, as JSON's bytes; to save or play, as a .carve's.
  view() { return this.#text(0); }
  file() { return this.#text(1); }
  #text(xml) {
    const at = this.w.wa_doc_text(xml);
    return at ? this.#bytes(at, this.w.wa_text_len()) : null;
  }

  // From here on, what plays.
  start(rate) {
    if (this.app) this.w.wa_drop(this.app);
    this.app = this.w.wa_new(rate);
  }
  open(song) { return this.#with(song, (p, n) => this.w.wa_open(this.app, p, n)) === 1; }
  update(song) { return this.#with(song, (p, n) => this.w.wa_update(this.app, p, n)) === 1; }
  key(id, note, velocity) { return this.#with(id, (p, n) => this.w.wa_key(this.app, p, n, note, velocity)) === 1; }
  play() { return this.w.wa_play(this.app) === 1; }
  stop() { return this.w.wa_stop(this.app) === 1; }
  seek(beat) { return this.w.wa_seek(this.app, beat) === 1; }
  loop(from, to) { return this.w.wa_set_loop(this.app, from, to) === 1; }
  position() { return this.w.wa_position(this.app); }
  isPlaying() { return this.w.wa_is_playing(this.app) === 1; }
  peak(id) { return this.#with(id, (p, n) => this.w.wa_peak(this.app, p, n)); }

  // A block, as two views to copy from before the next call.
  process(frames) {
    this.w.wa_process(this.app, frames);
    const { buffer } = this.w.memory;
    return [0, 1].map((side) => new Float32Array(buffer, this.w.wa_block(side), frames));
  }

  // The whole song, interleaved stereo; null on failure.
  export(rate) {
    const at = this.w.wa_export(this.app, rate);
    return at ? new Float32Array(this.w.memory.buffer, at, this.w.wa_audio_len()).slice() : null;
  }
}
