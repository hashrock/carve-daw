// The files a song plays that are not in it, given by whoever looks at the
// page: found by name, decoded here, and handed to what plays. They stay in
// this browser.

import { pixelsOf, readGif } from "./gif.js";
import { isBare, isSfz, readSfz } from "./sfz.js";
import { bankNamed, banksIn, plain, readBank } from "./voicebank.js";

const encode = (text) => new TextEncoder().encode(text);
export const nameOf = (key) => key.split(/[/\\]/).at(-1);
export const isSound = (name) => /\.(wav|aiff?|aifc|flac|mp3|ogg|m4a|aac|caf|opus)$/i.test(name);
export const isPicture = (name) => /\.(png|jpe?g|webp|gif|avif|bmp|heic)$/i.test(name);
export const isFont = (name) => /\.sf2$/i.test(name);

// Every file the song names: key → { name, font, bank, sfz, picture, rows }. A
// voicebank is a folder, and an SFZ comes with one.
export function wanted(song) {
  const out = new Map();
  for (const row of song.rows) {
    const picture = row.family === "visual";
    for (const { key } of [...row.sounds, ...row.clips]) {
      if (!key) continue;
      if (!out.has(key)) out.set(key, { name: nameOf(key), font: row.type === "soundfont", bank: row.type === "utau", sfz: row.type === "sfz", picture, rows: new Set() });
      out.get(key).rows.add(row.id);
    }
  }
  return out;
}

export class Media {
  // `engine()`: the page's wasm, which reads a WAV as the app does.
  constructor(engine) {
    this.engine = engine;
    this.given = 0;
    this.held = new Map(); // key → { blob, sound | font | picture, seconds, peaks, presets }, or { bank }, or { sfz }
  }

  has(key) { return this.held.has(key); }
  get(key) { return this.held.get(key); }
  clear() { this.held.clear(); }
  // Whether it is for the engine: a picture is not.
  isHeard(key) { return this.has(key) && !this.held.get(key).picture; }
  // Here, with every recording asked of it.
  whole(key) { return this.has(key) && !this.held.get(key).bank?.short; }

  // `bank`: { name, text, files } (voicebank.js), or without the files for one
  // brought back from the browser's copy. Throws when it is none.
  addBank(key, bank) {
    const problem = this.engine().bankProblem(bank.text);
    if (problem === null) throw new Error(new TextDecoder().decode(this.engine().error()));
    this.held.set(key, { bank: { ...bank, english: problem === "english", short: false, version: ++this.given } });
  }

  // `sfz`: what readSfz made.
  addSfz(key, sfz) { this.held.set(key, { sfz }); }
  readSfz(files, path, progress) { return readSfz(this.engine(), files, path, (bytes) => this.#sound(bytes), progress); }
  async #sound(bytes) { return this.engine().readSound(bytes) ?? (await decodeInBrowser(bytes)); }

  // The song's SFZ instruments among `files`: [[key, sfz]].
  async matchSfz(song, files, progress) {
    const missing = [...wanted(song)].filter(([key, w]) => w.sfz && !this.has(key)), out = [];
    const texts = files.filter((f) => isSfz(f.path));
    const found = this.#nearest(missing, texts, (f) => f.path);
    if (!found.size && missing.length === 1 && texts.length === 1) found.set(missing[0][0], texts[0].path);
    for (const [key, path] of found) {
      const sfz = await this.readSfz(files, path, progress);
      if (!isBare(sfz)) out.push([key, sfz]);
    }
    return out;
  }

  // The song's voicebanks among `files`: [[key, bank]].
  async matchBanks(song, files) {
    const missing = [...wanted(song)].filter(([key, w]) => w.bank && !this.whole(key));
    const out = [];
    if (!missing.length) return out;
    for (const [key, { name }] of missing) {
      const folder = bankNamed(files, name);
      if (folder !== null) out.push([key, await readBank(files, folder)]);
    }
    const all = banksIn(files);
    if (!out.length && missing.length === 1 && all.length === 1) out.push([missing[0][0], await readBank(files, all[0])]);
    return out;
  }

  // Reads `blob` as the file the song calls `key`. Throws when it cannot be.
  async add(key, blob) {
    if (isPicture(nameOf(key))) {
      // One of a zip's is no Blob yet.
      const whole = blob instanceof Blob ? blob : new Blob([await blob.arrayBuffer()]);
      const moving = /\.gif$/i.test(key) ? await readGif(new Uint8Array(await whole.arrayBuffer())) : null;
      const first = moving ? await createImageBitmap(new ImageData(pixelsOf(moving, 0), moving.width, moving.height)) : await createImageBitmap(whole);
      return void this.held.set(key, { blob, picture: moving ?? first, thumb: thumbOf(first) });
    }
    const bytes = new Uint8Array(await blob.arrayBuffer());
    if (isFont(nameOf(key))) this.held.set(key, { blob, font: bytes, presets: presetsOf(bytes) });
    else {
      const sound = await this.#sound(bytes);
      if (!sound.channels[0]?.length) throw new Error("no sound in it");
      this.held.set(key, { blob, sound, seconds: sound.channels[0].length / sound.rate, peaks: peaksOf(sound) });
    }
  }

  // Which of `files` ([{ path, blob }]) is which of the song's still missing.
  // The same name decides, then how much of the folders is the same; an only
  // file for an only gap needs neither, but for its kind.
  match(song, files) {
    const missing = [...wanted(song)].filter(([key, w]) => !w.bank && !w.sfz && !this.has(key));
    const isKind = (w, name) => (w.picture ? isPicture : w.font ? isFont : isSound)(name);
    const found = this.#nearest(missing, files, (f) => f.blob);
    if (!found.size && missing.length === 1 && files.length === 1 && isKind(missing[0][1], files[0].path))
      found.set(missing[0][0], files[0].blob);
    return found;
  }
  #nearest(missing, files, of) {
    const found = new Map();
    for (const [key, { name }] of missing) {
      const parts = plain(key).split("/").reverse();
      let best = 0;
      for (const file of files) {
        const other = plain(file.path).split("/").reverse();
        let same = 0;
        while (same < parts.length && parts[same] === other[same]) same++;
        if (same > best && plain(name) === other[0]) {
          best = same;
          found.set(key, of(file));
        }
      }
    }
    return found;
  }

  // What a player is told: a copy, the page draws from its own.
  message(key) {
    const { sound, font, bank, sfz } = this.held.get(key);
    if (sfz) return { key: encode(key), sfz: sfz.text, samples: sfz.samples.map(([name, s]) => [encode(`${key}\n${name}`), s]) };
    return { key: encode(key), ...(bank ? { bank: bank.text } : font ? { font } : sound) };
  }
}

// Small, for its clips on the playlist.
const THUMB = 96;
function thumbOf(picture) {
  const small = new OffscreenCanvas(Math.max(1, Math.round((picture.width * THUMB) / picture.height)), THUMB), g = small.getContext("2d");
  g.imageSmoothingQuality = "high";
  g.drawImage(picture, 0, 0, small.width, THUMB);
  return small;
}

// At the file's own rate where that can be told, so it is not resampled.
async function decodeInBrowser(bytes) {
  const rate = rateOf(bytes);
  let context;
  try {
    context = new OfflineAudioContext(1, 1, rate);
  } catch {
    context = new OfflineAudioContext(1, 1, 48000);
  }
  const buffer = await context.decodeAudioData(bytes.slice().buffer);
  return { channels: Array.from({ length: Math.min(2, buffer.numberOfChannels) }, (_, c) => buffer.getChannelData(c).slice()), rate: buffer.sampleRate };
}
function rateOf(b) {
  const text = (at, n) => String.fromCharCode(...b.subarray(at, at + n));
  if (text(0, 4) === "fLaC") return (b[18] << 12) | (b[19] << 4) | (b[20] >> 4);
  if (text(0, 4) === "OggS" && text(29, 6) === "vorbis") return b[40] | (b[41] << 8) | (b[42] << 16);
  // An MP3's first frame, past its tags.
  let at = text(0, 3) === "ID3" ? 10 + ((b[6] << 21) | (b[7] << 14) | (b[8] << 7) | b[9]) : 0;
  for (const most = at + 4096; at < most; at++)
    if (b[at] === 0xff && (b[at + 1] & 0xe6) === 0xe2) {
      const rate = [44100, 48000, 32000][(b[at + 2] >> 2) & 3];
      if (rate) return rate / { 3: 1, 2: 2, 0: 4 }[(b[at + 1] >> 3) & 3];
    }
  return 48000;
}

// The loudest of each stretch, to draw: a hundred a second at most.
function peaksOf({ channels: [samples], rate }) {
  const each = Math.max(1, Math.floor(rate / 100), Math.floor(samples.length / 200000)), out = new Float32Array(Math.ceil(samples.length / each));
  for (let i = 0; i < samples.length; i++) {
    const v = Math.abs(samples[i]), at = (i / each) | 0;
    if (v > out[at]) out[at] = v;
  }
  return out;
}

// An SF2's presets, [bank, program, name], in order: its "phdr" chunk alone.
export function presetsOf(bytes) {
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const id = (at) => String.fromCharCode(...bytes.subarray(at, at + 4));
  const out = [];
  if (bytes.length < 12 || id(0) !== "RIFF" || id(8) !== "sfbk") throw new Error("not an SF2 font");
  for (let at = 12; at + 8 <= bytes.length; ) {
    const size = v.getUint32(at + 4, true);
    if (id(at) === "LIST") {
      at += 12; // into it
      continue;
    }
    if (id(at) === "phdr")
      // The last says only where the list ends.
      for (let p = at + 8; p + 76 <= Math.min(bytes.length, at + 8 + size); p += 38) {
        const name = String.fromCharCode(...bytes.subarray(p, p + 20)).split("\0")[0].trim();
        out.push([v.getUint16(p + 22, true), v.getUint16(p + 20, true), name]);
      }
    at += 8 + size + (size & 1);
  }
  if (!out.length) throw new Error("an SF2 font with no presets");
  return out.sort((a, b) => a[0] - b[0] || a[1] - b[1]);
}
