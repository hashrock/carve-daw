// The characters songs show, whose files this browser has (src/app/Portraits.h).
// A song only says which one it is, so its file is asked for once and then kept
// here, for every song that has it. It goes nowhere else: not into a song that
// is saved, nor one packed with its files. Nor does what is chosen of it: which
// layers are its mouths and eyes, whom to name for it, where it was last put.

import { findPortraits, isPortraitFile } from "./portrait.js";
import { forgetCharacter, forgetPortrait, forgetPortraits, keepCharacter, keepPortrait, keptCharacters, keptPortrait, keptPortraits } from "./store.js";
import { characterOf } from "./visuals.js";
import { plain } from "./voicebank.js";

const hex = (bytes) => [...new Uint8Array(bytes)].map((b) => b.toString(16).padStart(2, "0")).join("");
const lastOf = (path) => path.split(/[/\\]/).at(-1);
// More than any that is handed out: they are ten megabytes or so.
const LARGEST = 512 << 20;
export const isCharacterFile = (path, blob) => isPortraitFile(path) && blob instanceof Blob && blob.size <= LARGEST;
const hashOf = async (blob) => hex(await crypto.subtle.digest("SHA-256", await blob.arrayBuffer()));
// The one a new row is given: the last chosen.
const USUAL = "carve.portrait";

// What a clip says of one, to be it.
export const referenceOf = ({ hash, path, file, name, bytes }) => ({ portraitHash: hash, portraitPath: path, portraitFile: file, portraitName: name, portraitBytes: bytes });
export const NOBODY = { portraitHash: null, portraitPath: null, portraitFile: null, portraitName: null, portraitBytes: null };

// Those a song names: key → { character, clips }, the clips' ids.
export function charactersIn(song) {
  const out = new Map();
  for (const row of song.rows)
    if (row.type === "visual-portrait")
      for (const clip of row.clips) {
        const character = characterOf(clip.look);
        if (!character) continue;
        if (!out.has(character.key)) out.set(character.key, { character, clips: [] });
        out.get(character.key).clips.push(clip.id);
      }
  return out;
}

// A Worker with a drawing in it (portrait.js), asked for one look after another.
class Drawing {
  constructor(message) {
    this.worker = new Worker("portrait.js", { type: "module" });
    this.waiting = [];
    this.worker.onmessage = ({ data }) => {
      const { resolve, reject } = this.waiting.shift();
      if (data.picture) resolve(data);
      else reject(new Error(data.problem));
    };
    this.worker.onerror = () => this.waiting.splice(0).forEach(({ reject }) => reject(new Error("unread")));
    this.first = this.#ask(message);
  }
  #ask(message) {
    return new Promise((resolve, reject) => {
      this.waiting.push({ resolve, reject });
      this.worker.postMessage(message);
    });
  }
  // → { picture, about }
  wear(look) { return this.#ask({ look }); }
  close() { this.worker.terminate(); }
}

export class Portraits {
  // `wasm`: a promise of the module. `changed()`: one can be drawn now, or can
  // not. `failed(problem, file)`: why one cannot (portrait.js). `notKept(e)`.
  constructor(wasm, { changed, failed, notKept }) {
    Object.assign(this, { wasm, changed, failed, notKept });
    this.files = new Map(); // hash → { name, blob }, or null for one only in the browser's store
    this.characters = new Map(); // key → characterOf's, with { look, credit, size, across, down }
    this.opened = new Map(); // key → { picture, done, problem }: null until it is read, and where it cannot be
  }

  get isEmpty() { return !this.files.size; }
  // By name, for a list of them.
  all() { return [...this.characters.values()].sort((a, b) => a.name.localeCompare(b.name)); }

  async load() {
    for (const hash of await keptPortraits()) if (!this.files.has(hash)) this.files.set(hash, null);
    for (const c of await keptCharacters()) if (this.files.has(c.hash) && !this.characters.has(c.key)) this.characters.set(c.key, c);
  }
  async forget() {
    await forgetPortraits();
    this.files.clear();
    this.characters.clear();
    this.opened.clear();
  }

  // One taken off the list is not known, though another out of its zip has the
  // file kept. A file with none in the list is from before there was one.
  isKnown({ key, hash }) { return this.characters.has(key) || (this.files.has(hash) && ![...this.characters.values()].some((c) => c.hash === hash)); }
  missing(song) { return [...charactersIn(song).values()].filter(({ character }) => !this.isKnown(character)); }

  // portrait.js's picture of one, once it is read.
  get({ key }) { return this.opened.get(key)?.picture ?? null; }
  problem({ key }) { return this.opened.get(key)?.problem ?? null; }

  // Reads those the song shows, and lets go of the others.
  want(song) {
    const shown = charactersIn(song);
    for (const key of [...this.opened.keys()]) if (!shown.has(key)) this.opened.delete(key);
    for (const [key, { character }] of shown) {
      if (this.opened.has(key) || !this.isKnown(character)) continue;
      const entry = { picture: null, done: null, problem: null }, isMine = () => this.opened.get(key) === entry;
      this.opened.set(key, entry);
      entry.done = this.#open(character).then(
        (picture) => {
          // Another look may have been chosen while it was read.
          entry.picture ??= picture;
          if (isMine()) this.#list(character);
        },
        (e) => {
          entry.problem = e.message;
          if (isMine()) this.failed(e.message, character.file || character.name);
        },
      ).then(() => isMine() && this.changed());
    }
  }
  // When all that can be drawn can be.
  ready() { return Promise.all([...this.opened.values()].map((o) => o.done)); }

  // Its file, { name, blob }, or null.
  async fileOf({ hash }) { return this.files.get(hash) ?? (await keptPortrait(hash)); }

  // Its drawing, to try looks on; to be closed.
  async study(character) {
    const file = await this.fileOf(character), source = file && (await findPortraits(file.blob, file.name)).find((s) => s.path === character.path);
    if (!source) throw new Error("unread");
    return this.#drawing(file.blob, source, this.characters.get(character.key)?.look ?? null);
  }
  async #drawing(blob, source, look) { return new Drawing({ module: await this.wasm, blob, source, look }); }

  async #open(character) {
    const drawing = await this.study(character);
    try {
      return (await drawing.first).picture;
    } finally {
      drawing.close();
    }
  }

  #list(character) {
    if (!this.characters.has(character.key)) this.#choose({ ...character, look: null, credit: character.name, size: 0.62, across: 0.5, down: 0.5 });
    return this.characters.get(character.key);
  }
  #choose(chosen) {
    this.characters.set(chosen.key, chosen);
    keepCharacter(chosen.key, chosen).catch(this.notKept);
  }
  // What of { credit, size, across, down } is another now.
  set(key, change) { if (this.characters.has(key)) this.#choose({ ...this.characters.get(key), ...change }); }
  // `picture`: what it looks like so.
  wear(key, look, picture) {
    this.set(key, { look });
    if (this.opened.has(key)) this.opened.get(key).picture = picture;
    this.changed();
  }

  get usual() { return this.characters.get(localStorage.getItem(USUAL)) ?? null; }
  set usual(character) { character ? localStorage.setItem(USUAL, character.key) : localStorage.removeItem(USUAL); }

  // Whom to name beside a video of the song.
  credits(song) { return [...new Set([...charactersIn(song).keys()].map((key) => this.characters.get(key)?.credit.trim()).filter(Boolean))]; }

  // One of a file's (portrait.js's findPortraits), for the list. Throws why it
  // cannot be read.
  async add(name, blob, source) {
    const drawing = await this.#drawing(blob, source, null);
    let picture;
    try {
      ({ picture } = await drawing.first);
    } finally {
      drawing.close();
    }
    const character = this.#keep(name, blob, source, await hashOf(blob));
    if (!this.get(character)) this.opened.set(character.key, { picture, done: null, problem: null });
    return character;
  }
  #keep(name, blob, source, hash) {
    this.files.set(hash, { name, blob });
    keepPortrait(hash, name, blob).then(() => this.files.has(hash) && this.files.set(hash, null), this.notKept);
    return this.#list({ hash, path: source.path, file: name, name: source.name, bytes: blob.size, key: `${hash}\n${source.path}` });
  }

  // Off the list. Its file goes when no other is out of it.
  async remove({ key, hash }) {
    if (this.usual?.key === key) this.usual = null;
    this.characters.delete(key);
    this.opened.delete(key);
    await forgetCharacter(key);
    if ([...this.characters.values()].some((c) => c.hash === hash)) return;
    this.files.delete(hash);
    await forgetPortrait(hash);
  }

  // Looks among `files` ([{ path, blob }]) for those the song misses. → { left:
  // the files that are none, found: how many, ops: what then changes in the
  // song, several: [{ name, sources, take(source) → more ops }], each a file
  // with more than one, none of them the song's }.
  async give(song, files) {
    const missing = this.missing(song), out = { left: files, found: 0, ops: [], several: [] };
    const given = files.filter((f) => isCharacterFile(f.path, f.blob));
    if (!missing.length || !given.length) return out;
    const hashes = new Map(), used = new Set();
    const hashed = async (f) => hashes.get(f) ?? hashes.set(f, await hashOf(f.blob)).get(f);
    for (const { character, clips } of missing) {
      // The very same one wherever it is, before one of its name: that may be a
      // later version. An only file for an only gap needs neither.
      let file = null;
      for (const f of given) if (!file && f.blob.size === character.bytes && (await hashed(f)) === character.hash) file = f;
      file ??= given.find((f) => plain(lastOf(f.path)) === plain(character.file)) ?? (missing.length === 1 && given.length === 1 ? given[0] : null);
      if (!file) continue;
      const name = lastOf(file.path), sources = await findPortraits(file.blob, name), hash = await hashed(file);
      const take = (source) => {
        const found = this.#keep(name, file.blob, source, hash);
        return found.key === character.key ? [] : [{ op: "clips", change: clips.map((id) => [id, referenceOf(found)]) }];
      };
      if (!sources.length) continue;
      used.add(file);
      const source = sources.find((s) => s.path === character.path) ?? (sources.length === 1 ? sources[0] : null);
      if (!source) out.several.push({ name, sources, take });
      else {
        out.found++;
        out.ops.push(...take(source));
      }
    }
    out.left = files.filter((f) => !used.has(f));
    return out;
  }
}
