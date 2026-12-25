// utau.rs's functions in carve_web.wasm, by name. Used by the page (the
// voicebank, the pitch line, playing the phrase), its workers (the synthesis)
// and check.mjs.

// Only what utau.rs reads of the notes: the page keeps their parts there too.
const phrase = (notes, i, style) => ({ notes: notes.map(({ midi, lengthMs }) => ({ midi, lengthMs })), i, style });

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

  // `use` called with JSON lent to it, where it is and how long.
  #ask(value, use) {
    const json = new TextEncoder().encode(JSON.stringify(value));
    return this.#lend(json, (at) => use(at, json.length));
  }

  #told(length) {
    if (length < 0) throw this.#error();
    return JSON.parse(new TextDecoder().decode(new Uint8Array(this.w.memory.buffer, this.w.cu_text(), length)));
  }

  // A voicebank, from { otos, prefixMap, characterYaml }: the files' text,
  // an oto.ini's as { folder, text }.
  // freeBank() lets it go.
  readBank(files) {
    const p = this.#ask(files, (at, n) => this.w.cu_bank_new(at, n));
    if (!p) throw this.#error();
    return p;
  }

  freeBank(bank) { this.w.cu_bank_free(bank); }

  describe(bank) { return this.#told(this.w.cu_bank_describe(bank)); }

  layOut(bank, notes) { return this.#told(this.#ask(notes, (at, n) => this.w.cu_bank_lay_out(bank, at, n))); }

  // The singer's name in a character.txt, or "".
  nameIn(character) { return this.#told(this.#ask(character, (at, n) => this.w.cu_name(at, n))); }

  // A part of note `i` as sing() asks for it: { from, to } of its recording
  // (`fileMs` long) to cut out, and the request. `style` is the knobs.
  requestFor(part, notes, i, style, fileMs) {
    return this.#told(this.#ask({ part, entry: part.entry, ...phrase(notes, i, style), fileMs }, (at, n) => this.w.cu_request(at, n)));
  }

  // A recording taken apart (Float64Array, mono); free() lets it go.
  analyse(samples, rate) {
    const p = this.#lend(samples, (at) => this.w.cu_analyse(at, samples.length, rate));
    if (!p) throw this.#error();
    return p;
  }

  free(recording) { this.w.cu_free(recording); }

  sing(recording, request) {
    return this.#output(this.#ask(request, (at, n) => this.w.cu_sing(recording, at, n)));
  }

  // Note `i`'s pitch as MIDI notes, `count` of them from `fromMs`.
  line(notes, i, style, fromMs, stepMs, count) {
    return this.#output(this.#ask(phrase(notes, i, style), (at, n) => this.w.cu_line(at, n, fromMs, stepMs, count)));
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
