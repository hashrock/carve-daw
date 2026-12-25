// A UTAU voicebank read in the page, from files the visitor chose. What is
// here finds the files and decodes them; carve-core (utau.rs, through
// singer.js) reads their text, and picks and places the recordings, as it does
// for the app. For Japanese banks (single sounds, connected ones and CVVC); an
// English or a Korean one is only recognised, to say so.
//
// No DOM here: check.mjs runs it in node.

// Names are compared as text, and macOS writes が as two characters.
const nfc = (s) => s.normalize("NFC");
const clamp = (x, lo, hi) => Math.min(hi, Math.max(lo, x));

// UTF-8 when it is valid UTF-8, or else the Shift_JIS Windows' UTAU wrote.
export function decodeText(bytes) {
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(bytes);
  } catch {
    return new TextDecoder("shift_jis").decode(bytes);
  }
}

const problems = {
  arpasing: "英語 (ARPAsing) のボイスバンクです。このページで歌えるのは日本語のボイスバンクだけです。アプリでは歌えます。",
  korean: "韓国語のボイスバンクです。このページで歌えるのは日本語のボイスバンクだけです。アプリでは歌えます。",
};

export class Voicebank {
  name = "";
  entries = []; // { alias, path, offset, consonant, cutoff, preutter, overlap }, in ms
  problem = ""; // why the page cannot sing it
  #files = new Map(); // path, without case -> the file
  #singer;
  #bank;

  // `files` is [{ path, file }], the path from the chosen folder down, and a
  // file anything with arrayBuffer(). free() lets the bank go.
  static async load(singer, files) {
    const bank = new Voicebank();
    const sorted = files.map(({ path, file }) => ({ path: nfc(path), file }));
    for (const { path, file } of sorted) bank.#files.set(path.toLowerCase(), file);

    const root = sorted[0]?.path.split("/")[0] ?? "";
    const read = async (file) => (file ? nfc(decodeText(new Uint8Array(await file.arrayBuffer()))) : "");
    const text = (name) => read(bank.#files.get(`${root}/${name}`.toLowerCase()));
    bank.name = singer.nameIn(await text("character.txt")) || root;

    // The folder's own first, then its subfolders' by name, each with its
    // own subfolders after it; two levels down at most.
    const folderOf = (path) => path.slice(0, path.lastIndexOf("/") + 1);
    const otos = sorted.filter(({ path }) => /\/oto\.ini$/i.test(path) && path.split("/").length <= 4);
    otos.sort((a, b) => folderOf(a.path).localeCompare(folderOf(b.path), "ja", { numeric: true }));

    bank.#singer = singer;
    bank.#bank = singer.readBank({
      otos: await Promise.all(otos.map(async ({ path, file }) => ({ folder: folderOf(path).slice(root.length + 1), text: await read(file) }))),
      prefixMap: await text("prefix.map"),
      characterYaml: await text("character.yaml"),
    });
    const { kind, entries } = singer.describe(bank.#bank);
    bank.entries = entries.map(({ oto, wav, ...entry }) => ({ ...entry, path: folderOf(otos[oto].path) + wav }));
    bank.problem = entries.length ? problems[kind] ?? ""
      : "oto.ini が見つかりませんでした。oto.ini の入っているフォルダー (またはその上のフォルダー) を選んでください。zip のままのときは、先に展開してください。";
    return bank;
  }

  free() {
    this.#singer.freeBank(this.#bank);
    this.#bank = 0;
  }

  // The recording an entry names, or undefined if the folder lacks it.
  fileOf(entry) {
    return this.#files.get(entry.path.toLowerCase());
  }

  // The parts that sing each of `notes` ([{ lyric, midi, lengthMs }], each
  // straight after the one before), in ms from the note's start: the note's
  // own recording, then a CVVC bank's step into the next. None where the bank
  // cannot sing it.
  layOut(notes) {
    const asked = notes.map(({ lyric, midi, lengthMs }) => ({ lyric: nfc(lyric), midi, lengthMs }));
    return this.#singer.layOut(this.#bank, asked).map((parts) => parts.map((part) => ({ ...part, entry: this.entries[part.entry] })));
  }
}

//==============================================================================
// WAV, read here and not by decodeAudioData, which resamples: the vocoder
// wants the samples as recorded.

export function readWav(buffer) {
  const v = new DataView(buffer);
  const tag = (at) => String.fromCharCode(...new Uint8Array(buffer, at, 4));
  if (buffer.byteLength < 12 || tag(0) !== "RIFF" || tag(8) !== "WAVE") throw new Error("WAV ではありません");
  let format = null;
  for (let at = 12; at + 8 <= buffer.byteLength;) {
    const id = tag(at), size = v.getUint32(at + 4, true), body = at + 8;
    if (id === "fmt " && body + 16 <= buffer.byteLength) {
      format = { code: v.getUint16(body, true), channels: v.getUint16(body + 2, true), rate: v.getUint32(body + 4, true), bits: v.getUint16(body + 14, true) };
      if (format.code === 0xfffe && size >= 26 && body + 26 <= buffer.byteLength) format.code = v.getUint16(body + 24, true);
    } else if (id === "data" && format) {
      const { code, channels, rate, bits } = format, bytes = bits / 8;
      const sample = {
        "1/8": (p) => (v.getUint8(p) - 128) / 128,
        "1/16": (p) => v.getInt16(p, true) / 32768,
        "1/24": (p) => ((v.getInt8(p + 2) << 16) | v.getUint16(p, true)) / 8388608,
        "1/32": (p) => v.getInt32(p, true) / 2147483648,
        "3/32": (p) => v.getFloat32(p, true),
      }[`${code}/${bits}`];
      if (!sample || !channels || !rate) throw new Error("読めない形式の WAV です");
      const frames = Math.floor(Math.min(size, buffer.byteLength - body) / (bytes * channels));
      const mono = new Float64Array(frames);
      for (let c = 0; c < channels; c++)
        for (let n = 0; n < frames; n++) mono[n] += sample(body + (n * channels + c) * bytes) / channels;
      return { samples: mono, rate, ms: (1000 * frames) / rate };
    }
    at = body + size + (size & 1);
  }
  throw new Error("音の入っていない WAV です");
}

// The samples from `from` to `to` ms.
export function cut(wav, from, to) {
  const at = (ms) => clamp(Math.round((ms * wav.rate) / 1000), 0, wav.samples.length);
  return wav.samples.slice(at(from), Math.max(at(from), at(to)));
}
