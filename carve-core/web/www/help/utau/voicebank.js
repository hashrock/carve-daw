// A UTAU voicebank read in the page, from files the visitor chose: its
// oto.ini files and prefix.map, which recording sings a lyric, and where each
// recording of a phrase falls. The app's rules, from src/voice/Voicebank.cpp
// and src/voice/UtauLayout.cpp, for Japanese banks (single sounds, connected
// ones and CVVC); an English or a Korean one is only recognised, to say so.
//
// No DOM here: check.mjs runs it in node.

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

const VOWELS = {
  a: "あかさたなはまやらわがざだばぱぁゃゎゕ",
  i: "いきしちにひみりゐぎじぢびぴぃ",
  u: "うくすつぬふむゆるぐずづぶぷぅゅゔ",
  e: "えけせてねへめれゑげぜでべぺぇゖ",
  o: "おこそとのほもよろをごぞどぼぽぉょ",
  n: "ん",
};
const toHiragana = (s) => s.replace(/[ァ-ヶ]/g, (c) => String.fromCharCode(c.charCodeAt(0) - 0x60));

// The vowel a lyric ends on ("a".."o", "n" for ん), or "".
export function vowelOf(lyric) {
  const text = lyric.trim();
  if (/^[a-z]+$/i.test(text)) return /[aeioun]$/i.test(text) ? text.at(-1).toLowerCase() : "";
  const last = [...toHiragana(text)].filter((c) => c !== "ー" && c !== "っ").at(-1);
  return Object.keys(VOWELS).find((v) => last && VOWELS[v].includes(last)) ?? "";
}

// Romaji and the kana it spells: "row: a i u e o", "." for none.
const ROMAJI = new Map();
for (const line of `
  k かきくけこ|g がぎぐげご|s さしすせそ|z ざじずぜぞ|t たちつてと|d だぢづでど|n なにぬねの|h はひふへほ|b ばびぶべぼ
  p ぱぴぷぺぽ|m まみむめも|r らりるれろ|y や.ゆ.よ|w わ...を`.split(/[\n|]/)) {
  const [row, kana] = line.trim().split(" ");
  if (kana) [...kana].forEach((k, i) => k !== "." && ROMAJI.set(row + "aiueo"[i], k));
}
for (const [row, first] of Object.entries({ ky: "き", gy: "ぎ", sh: "し", sy: "し", j: "じ", jy: "じ", zy: "じ", ch: "ち", ty: "ち", cy: "ち", dy: "ぢ", ny: "に", hy: "ひ", by: "び", py: "ぴ", my: "み", ry: "り" })) {
  ROMAJI.set(row + "a", first + "ゃ").set(row + "u", first + "ゅ").set(row + "o", first + "ょ");
  if (!["sy", "jy", "zy", "ty", "cy", "dy"].includes(row)) ROMAJI.set(row + "e", first + "ぇ");
}
for (const pair of "a:あ i:い u:う e:え o:お shi:し chi:ち tsu:つ fu:ふ ji:じ fa:ふぁ fi:ふぃ fe:ふぇ fo:ふぉ va:ゔぁ vi:ゔぃ vu:ゔ ve:ゔぇ vo:ゔぉ wi:うぃ we:うぇ ye:いぇ tsa:つぁ tsi:つぃ tse:つぇ tso:つぉ thi:てぃ dhi:でぃ twu:とぅ dwu:どぅ".split(" ")) ROMAJI.set(...pair.split(":"));

// "" for anything that is not romaji.
export function romajiToKana(lyric) {
  let rest = lyric.trim().toLowerCase();
  if (!/^[a-z'-]+$/.test(rest)) return "";
  let kana = "";
  while (rest) {
    const size = [3, 2, 1].find((n) => rest.length >= n && ROMAJI.has(rest.slice(0, n)));
    if (size) {
      kana += ROMAJI.get(rest.slice(0, size));
      rest = rest.slice(size);
    } else if (rest[0] === "n") {
      kana += "ん";
      rest = rest.slice(rest[1] === "n" || rest[1] === "'" ? 2 : 1);
    } else if (rest[0] === rest[1] && rest[0] !== "-") {
      kana += "っ";
      rest = rest.slice(1);
    } else if (rest[0] === "-") {
      kana += "ー";
      rest = rest.slice(1);
    } else {
      return "";
    }
  }
  return kana;
}

// The names a lyric's first consonant goes by in a CVVC bank, likeliest first.
export function consonantsOf(lyric) {
  const kana = toHiragana(romajiToKana(lyric) || lyric.trim());
  const syllable = kana.match(/^.[ゃゅょぁぃぅぇぉ]*/u)?.[0];
  if (!syllable) return [];
  if (syllable === "ん") return ["n"];
  const found = [...new Set([...ROMAJI].filter(([, k]) => k === syllable).map(([r]) => r.slice(0, -1)).filter(Boolean))];
  const preferred = (c) => ["sh", "ch", "ts", "j", "f"].includes(c);
  found.sort((a, b) => preferred(b) - preferred(a) || b.length - a.length);
  return [...new Set([...found, ...found.filter((c) => c.length > 1 && c.endsWith("y")).map((c) => c.slice(0, -1))])];
}

export function midiNoteFromName(name) {
  const m = name.trim().toUpperCase().match(/^([A-G])(#?)(-?\d+)$/);
  if (!m) return -1;
  const note = (Number(m[3]) + 1) * 12 + { C: 0, D: 2, E: 4, F: 5, G: 7, A: 9, B: 11 }[m[1]] + (m[2] ? 1 : 0);
  return note >= 0 && note <= 127 ? note : -1;
}

export class Voicebank {
  name = "";
  aliases = new Map(); // alias -> { alias, path, offset, consonant, cutoff, preutter, overlap } in ms
  #files = new Map(); // path, without case -> the file
  #registers = []; // midi note -> [prefix, suffix]

  // `files` is [{ path, file }], the path from the chosen folder down, and a
  // file anything with arrayBuffer().
  static async load(files) {
    const bank = new Voicebank();
    const sorted = files.map(({ path, file }) => ({ path: nfc(path), file }));
    for (const { path, file } of sorted) bank.#files.set(path.toLowerCase(), file);

    const root = sorted[0]?.path.split("/")[0] ?? "";
    const at = (path) => bank.#files.get(path.toLowerCase());
    const read = async (file) => decodeText(new Uint8Array(await file.arrayBuffer()));

    bank.name = root;
    const character = at(`${root}/character.txt`);
    if (character) bank.name = (await read(character)).match(/^\s*name=(.*\S)/im)?.[1].trim() || root;

    // The folder's own first, then its subfolders' by name, each with its
    // own subfolders after it; two levels down at most.
    const folderOf = (path) => path.slice(0, path.lastIndexOf("/") + 1);
    const otos = sorted.filter(({ path }) => /\/oto\.ini$/i.test(path) && path.split("/").length <= 4);
    otos.sort((a, b) => folderOf(a.path).localeCompare(folderOf(b.path), "ja", { numeric: true }));
    for (const { path, file } of otos) bank.#addOto(folderOf(path), await read(file));

    const map = at(`${root}/prefix.map`);
    if (map) {
      for (const line of (await read(map)).split(/\r?\n/)) {
        const [name, prefix = "", suffix = ""] = line.split("\t");
        const note = midiNoteFromName(name);
        if (note >= 0) bank.#registers[note] = [nfc(prefix), nfc(suffix)];
      }
    }
    return bank;
  }

  #addOto(folder, text) {
    for (const line of text.split(/\r?\n/)) {
      const equals = line.indexOf("=");
      if (equals <= 0) continue;
      const path = folder + nfc(line.slice(0, equals).trim()).replaceAll("\\", "/");
      const fields = line.slice(equals + 1).split(",");
      // No alias means the file's own name, as a plain CV bank has it.
      const alias = nfc(fields[0].trim()) || path.slice(path.lastIndexOf("/") + 1).replace(/\.[^.]*$/, "");
      const [offset, consonant, cutoff, preutter, overlap] = [1, 2, 3, 4, 5].map((i) => parseFloat(fields[i]) || 0);
      // The first of a repeated alias wins, as in UTAU.
      if (!this.aliases.has(alias)) this.aliases.set(alias, { alias, path, offset, consonant, cutoff, preutter, overlap });
    }
  }

  // The recording an entry names, or undefined if the folder lacks it.
  fileOf(entry) {
    return this.#files.get(entry.path.toLowerCase());
  }

  // Why the page cannot sing it, or "".
  get problem() {
    if (!this.aliases.size) return "oto.ini が見つかりませんでした。oto.ini の入っているフォルダー (またはその上のフォルダー) を選んでください。zip のままのときは、先に展開してください。";
    const has = (...names) => [48, 55, 60, 67, 72].some((n) => names.every((a) => this.lookup(a, n)));
    if (has("hh ah") || has("- hh")) return "英語 (ARPAsing) のボイスバンクです。このページで歌えるのは日本語のボイスバンクだけです。アプリでは歌えます。";
    if (has("geu", "geo", "eu g", "eo g")) return "韓国語のボイスバンクです。このページで歌えるのは日本語のボイスバンクだけです。アプリでは歌えます。";
    return "";
  }

  // An alias in the note's register (prefix.map), or without one.
  lookup(alias, midi) {
    const [prefix, suffix] = this.#registers[clamp(midi, 0, 127)] ?? ["", ""];
    return this.aliases.get(prefix + alias + suffix) ?? this.aliases.get(alias);
  }

  // The recording that sings `lyric`; `previous` is the lyric it follows
  // straight on from, "" at the start of a phrase.
  resolve(lyric, previous, midi) {
    lyric = nfc(lyric.trim());
    if (!lyric) return undefined;
    const written = (text) => {
      const vowel = vowelOf(previous);
      const names = text.includes(" ") ? [text] : [];
      if (!previous) names.push(`- ${text}`);
      else if (vowel) names.push(`${vowel} ${text}`);
      names.push(text, `- ${text}`, `* ${text}`);
      for (const name of names) {
        const entry = this.lookup(name, midi);
        if (entry) return entry;
      }
    };
    const kana = romajiToKana(lyric);
    return written(lyric) ?? (kana ? written(kana) : undefined);
  }

  // A CVVC bank's step from `lyric`'s vowel into `next`'s consonant.
  resolveVC(lyric, next, midi) {
    lyric = lyric.trim();
    next = nfc(next.trim());
    const vowel = vowelOf(lyric);
    if (!vowel || !next || lyric.includes(" ") || next.includes(" ")) return undefined;
    // A connected recording of the two carries the consonant already.
    if ([next, romajiToKana(next)].some((t) => t && this.lookup(`${vowel} ${t}`, midi))) return undefined;
    for (const c of consonantsOf(next)) {
      const entry = this.lookup(`${vowel} ${c}`, midi);
      if (entry) return entry;
    }
  }
}

//==============================================================================
// Where the recordings of a phrase fall (utau::layoutNote).

const RELEASE_MS = 30, ATTACK_MS = 5;

// UTAU's rule after a short sound: at most half of it is taken.
function scaleToPrevious(part, previousMs) {
  const taken = part.preutter - part.overlap, allowed = previousMs * 0.5;
  if (taken > allowed && taken > 0) {
    const factor = Math.max(0, allowed / taken);
    part.preutter *= factor;
    part.overlap *= factor;
  }
}

const placed = (entry) => ({ entry, anchor: 0, preutter: Math.max(0, entry.preutter), overlap: entry.overlap, end: 0, fadeIn: 0, fadeOut: 0 });

// The parts that sing note `i` of `notes` ([{ lyric, midi, startMs, lengthMs }],
// each straight after the one before), in ms from the note's start: the
// note's own recording, then a CVVC bank's step into the next. Empty when the
// bank cannot sing it.
export function layoutNote(bank, notes, i) {
  const note = notes[i], previous = notes[i - 1], next = notes[i + 1];
  const entry = bank.resolve(note.lyric, previous?.lyric ?? "", note.midi);
  if (!entry) return [];

  const main = placed(entry);
  if (previous) scaleToPrevious(main, previous.lengthMs);
  main.end = note.lengthMs;
  main.fadeOut = Math.min(RELEASE_MS, note.lengthMs * 0.5);
  main.fadeIn = previous ? Math.max(ATTACK_MS, main.overlap) : ATTACK_MS;
  const parts = [main];

  const nextEntry = next && bank.resolve(next.lyric, note.lyric, next.midi);
  if (nextEntry) {
    const head = placed(nextEntry);
    scaleToPrevious(head, note.lengthMs);
    const headStart = note.lengthMs - head.preutter;
    main.end = headStart + head.overlap;
    main.fadeOut = Math.max(0, head.overlap);

    const vcEntry = bank.resolveVC(note.lyric, next.lyric, note.midi);
    if (vcEntry) {
      const vc = placed(vcEntry);
      vc.anchor = Math.max(headStart, note.lengthMs * 0.5);
      scaleToPrevious(vc, vc.anchor);
      vc.end = Math.max(vc.anchor, headStart + head.overlap);
      vc.fadeIn = Math.max(ATTACK_MS, vc.overlap);
      vc.fadeOut = Math.max(ATTACK_MS, head.overlap);
      main.end = vc.anchor - vc.preutter + vc.overlap;
      main.fadeOut = Math.max(0, vc.overlap);
      parts.push(vc);
    }
  }
  main.end = Math.max(main.end, 10);
  return parts;
}

// A part as utau.rs's `sing` asks for it (UtauSinger::prepareAfresh and the
// head of renderNote): the stretch of the recording to cut out, and how to
// sing it. `style` is the knobs (VoiceStyle).
export function requestFor(part, notes, i, style, fileMs) {
  const { entry } = part, note = notes[i], previous = notes[i - 1], next = notes[i + 1];
  // A shortened preutterance enters the recording later by the same amount.
  const shift = Math.max(0, Math.max(0, entry.preutter) - part.preutter);
  const from = entry.offset + shift;
  const to = Math.max(from + 10, entry.cutoff < 0 ? entry.offset - entry.cutoff : fileMs - entry.cutoff);
  const lengthMs = Math.max(10, part.preutter + part.end - part.anchor);
  return {
    from, to,
    request: {
      stretch: 1, consonantMs: Math.max(0, entry.consonant - shift), lengthMs,
      preutterMs: part.preutter, anchorMs: part.anchor,
      fadeInMs: Math.max(0, part.fadeIn), fadeOutMs: Math.min(part.fadeOut, lengthMs), gain: 1,
      ...lineOf(notes, i, style),
      gender: style.gender, breath: style.breath, brightness: style.brightness,
      modulation: style.modulation, normalize: style.normalize,
    },
  };
}

// What the note's pitch line depends on: all utau.rs's cu_line needs.
export function lineOf(notes, i, style) {
  const note = notes[i], before = notes[i - 1]?.midi ?? null, after = notes[i + 1]?.midi ?? null;
  return {
    midi: note.midi, fromMidi: before, beforeMidi: before, afterMidi: after, nextMidi: after,
    nextStartMs: note.lengthMs, noteLengthMs: note.lengthMs,
    portamento: style.portamento, vibrato: style.vibrato, vibratoRate: style.vibratoRate,
    overshoot: style.overshoot, scoop: style.scoop, snap: style.snap,
  };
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
