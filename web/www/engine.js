// The wasm (web/src/lib.rs) as an object, for the page, its AudioWorklet and
// check.mjs. Text goes in and out as UTF-8 bytes: a worklet has no
// TextEncoder.

const encode = (text) => new TextEncoder().encode(text);

export class Engine {
  constructor(module) {
    this.w = (module instanceof WebAssembly.Module ? new WebAssembly.Instance(module, {}) : module).exports;
    this.app = 0;
  }

  // For the page: Chrome has no wasm past 8 MB made at once there, only in
  // Workers.
  static async made(module) {
    return new Engine(await WebAssembly.instantiate(module, {}));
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
  // To save packed with its files: `places` is JSON, where each is put.
  packed(places) { return this.#given(this.#with(places, (p, n) => this.w.wa_doc_packed(p, n))); }
  #text(xml) { return this.#given(this.w.wa_doc_text(xml)); }
  #given(at) {
    return at ? this.#bytes(at, this.w.wa_text_len()) : null;
  }

  // A WAV's or AIFF's sound as the app reads it, { channels, rate }; null for
  // another kind of file.
  readSound(bytes) {
    const count = this.#with(bytes, (p, n) => this.w.wa_sound_read(p, n));
    if (!count) return null;
    const frames = this.w.wa_audio_len() / count, at = this.w.wa_audio();
    return { channels: Array.from({ length: count }, (_, c) => new Float32Array(this.w.memory.buffer, at + c * frames * 4, frames).slice()), rate: this.w.wa_audio_rate() };
  }

  // From here on, what plays.
  start(rate) {
    if (this.app) this.w.wa_drop(this.app);
    this.app = this.w.wa_new(rate);
  }
  // The files songs name (web/src/files.rs), heard from the next open or
  // update. `file`: { channels, rate }, or { font } with an SF2's bytes,
  forgetFiles() { this.w.wa_files_forget(this.app); }
  dropFile(key) { this.#with(key, (p, n) => this.w.wa_file_drop(this.app, p, n)); }
  // or { bank } with a voicebank's text (voicebank.js), or { sfz } with an
  // SFZ's (sfz.js) and its `samples`, [key, { channels, rate }] each.
  giveFile(key, { channels, rate, font, bank, sfz, samples }) {
    if (sfz) {
      for (const [name, sound] of samples) this.giveFile(name, sound);
      return this.#with(key, (p, n) => this.#with(sfz, (q, m) => this.w.wa_file_sfz(this.app, p, n, q, m))) === 1;
    }
    if (bank) return this.#with(key, (p, n) => this.#with(bank, (q, m) => this.w.wa_file_bank(this.app, p, n, q, m))) === 1;
    if (font) return this.#with(key, (p, n) => this.#with(font, (q, m) => this.w.wa_file_font(this.app, p, n, q, m))) === 1;
    const { length } = channels[0], bytes = this.w.wa_alloc(channels.length * length * 4);
    channels.forEach((samples, c) =>
      new Uint8Array(this.w.memory.buffer).set(new Uint8Array(samples.buffer, samples.byteOffset, length * 4), bytes + c * length * 4));
    this.#with(key, (p, n) => this.w.wa_file_sound(this.app, p, n, bytes, channels.length * length * 4, channels.length, rate));
    this.w.wa_dealloc(bytes, channels.length * length * 4);
    return true;
  }
  // The English dictionary, which every singer of this instance then reads by.
  giveDictionary(text) { this.#with(text, (p, n) => this.w.wa_dictionary(p, n)); }
  // Whether a voicebank's text is one: "english" for one that needs the
  // dictionary, "" for another, null for none (see error()).
  bankProblem(text) {
    const at = this.#with(text, (p, n) => this.w.wa_bank_problem(p, n));
    return at ? new TextDecoder().decode(this.#bytes(at, this.w.wa_text_len())) : null;
  }
  // What an SFZ's text says (web/src/sfz.rs's describe).
  readSfz(text) {
    const at = this.#with(text, (p, n) => this.w.wa_sfz(p, n));
    if (!at) throw new Error(new TextDecoder().decode(this.error()));
    return JSON.parse(new TextDecoder().decode(this.#bytes(at, this.w.wa_text_len())));
  }
  // What a .ust, or a .ustx, says (ust.js), or null when it is none.
  readUst(text, project) {
    const at = this.#with(text, (p, n) => this.w.wa_ust(p, n, project ? 1 : 0));
    return at ? JSON.parse(new TextDecoder().decode(this.#bytes(at, this.w.wa_text_len()))) : null;
  }
  // What is chosen as text for the clipboard, or null (web/src/clipboard.rs).
  copy(what) {
    const at = this.#with(encode(JSON.stringify(what)), (p, n) => this.w.wa_doc_copy(p, n));
    return at ? new TextDecoder().decode(this.#bytes(at, this.w.wa_text_len())) : null;
  }
  // The pitch a UTAU singer's pattern is sung at (web/src/line.rs).
  sungLine(row, pattern, from, step, count) {
    const encoded = [row, pattern].map(encode);
    const at = this.#with(encoded[0], (p, n) => this.#with(encoded[1], (q, m) => this.w.wa_doc_line(p, n, q, m, from, step, count)));
    return at ? JSON.parse(new TextDecoder().decode(this.#bytes(at, this.w.wa_text_len()))) : null;
  }
  // Every part's notes over the song, and the pitch those of `sources` are sung at
  // (web/src/video.rs). `mouths`: with what whoever sings them does.
  parts(sources, mouths = false) { return JSON.parse(new TextDecoder().decode(this.#given(this.#with(encode(sources.join("\n")), (p, n) => this.w.wa_doc_parts(p, n, mouths ? 1 : 0))))); }
  // A plugin's knobs that can be automated: [id, property, min, max, default].
  params(type) {
    const at = this.#with(encode(type), (p, n) => this.w.wa_params(p, n));
    return JSON.parse(new TextDecoder().decode(this.#bytes(at, this.w.wa_text_len())));
  }
  // The notes the UTAU singers are short of, as JSON's bytes: [serial, bank,
  // recording, request] each. Made by another instance (below), given here.
  asks() { return this.#given(this.w.wa_asks(this.app)); }
  giveSung(serial, { audio, rate, hz }) {
    const bytes = new Uint8Array(audio.buffer, audio.byteOffset, audio.byteLength);
    this.#with(bytes, (p, n) => this.w.wa_sung(this.app, serial, p, n, rate, hz));
  }

  // An instance that sings (sing.js).
  hasRecording(name) { return this.#with(encode(name), (p, n) => this.w.wa_sing_has(p, n)) === 1; }
  giveRecording(name, file) { return this.#with(encode(name), (p, n) => this.#with(file, (q, m) => this.w.wa_sing_give(p, n, q, m))) === 1; }
  sing(name, request) {
    if (!this.#with(encode(name), (p, n) => this.#with(request, (q, m) => this.w.wa_sing(p, n, q, m)))) return null;
    return { audio: new Float32Array(this.w.memory.buffer, this.w.wa_audio(), this.w.wa_audio_len()).slice(), rate: this.w.wa_audio_rate(), hz: this.w.wa_audio_hz() };
  }

  // Whether what is opened or updated next is heard through its mastering chain.
  mastering(on) { this.w.wa_mastering(this.app, on ? 1 : 0); }
  // Whether a UTAU row without its voicebank is sung by a Modelled Voice.
  standIn(on) { this.w.wa_stand_in(this.app, on ? 1 : 0); }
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
