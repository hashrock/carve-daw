// The characters songs show, whose files this browser has (src/app/Portraits.h).
// A song only says which one it is, so its file is asked for once and then kept
// here, for every song that has it. It goes nowhere else: not into a song that
// is saved, nor one packed with its files.

import { findPortraits, isPortraitFile } from "./portrait.js";
import { forgetPortraits, keepPortrait, keptPortrait, keptPortraits } from "./store.js";
import { characterOf } from "./visuals.js";
import { plain } from "./voicebank.js";

const hex = (bytes) => [...new Uint8Array(bytes)].map((b) => b.toString(16).padStart(2, "0")).join("");
const lastOf = (path) => path.split(/[/\\]/).at(-1);
// More than any that is handed out: they are ten megabytes or so.
const LARGEST = 512 << 20;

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

export class Portraits {
  // `wasm`: a promise of the module. `changed()`: one can be drawn now, or can
  // not. `failed(problem, file)`: why one cannot (portrait.js). `notKept(e)`.
  constructor(wasm, { changed, failed, notKept }) {
    Object.assign(this, { wasm, changed, failed, notKept });
    this.files = new Map(); // hash → { name, blob }, or null for one only in the browser's store
    this.opened = new Map(); // key → { picture, done }: null until it is read, and where it cannot be
  }

  get isEmpty() { return !this.files.size; }

  async load() { for (const hash of await keptPortraits()) if (!this.files.has(hash)) this.files.set(hash, null); }
  async forget() {
    await forgetPortraits();
    this.files.clear();
    this.opened.clear();
  }

  missing(song) { return [...charactersIn(song).values()].filter(({ character }) => !this.files.has(character.hash)); }

  // portrait.js's picture of one, once it is read.
  get({ key }) { return this.opened.get(key)?.picture ?? null; }

  // Reads those the song shows, and lets go of the others.
  want(song) {
    const shown = charactersIn(song);
    for (const key of [...this.opened.keys()]) if (!shown.has(key)) this.opened.delete(key);
    for (const [key, { character }] of shown) {
      if (this.opened.has(key) || !this.files.has(character.hash)) continue;
      const entry = { picture: null, done: null };
      this.opened.set(key, entry);
      entry.done = this.#open(character).then((picture) => (entry.picture = picture), (e) => this.opened.get(key) === entry && this.failed(e.message, character.file || character.name)).then(() => this.opened.get(key) === entry && this.changed());
    }
  }
  // When all that can be drawn can be.
  ready() { return Promise.all([...this.opened.values()].map((o) => o.done)); }

  async #open({ hash, path }) {
    const { name, blob } = this.files.get(hash) ?? (await keptPortrait(hash)) ?? {};
    const source = blob && (await findPortraits(blob, name)).find((s) => s.path === path);
    if (!source) throw new Error("unread");
    const worker = new Worker("portrait.js", { type: "module" });
    try {
      return await new Promise((resolve, reject) => {
        worker.onmessage = ({ data }) => (data.picture ? resolve(data.picture) : reject(new Error(data.problem)));
        worker.onerror = () => reject(new Error("unread"));
        this.wasm.then((module) => worker.postMessage({ module, blob, source }), reject);
      });
    } finally {
      worker.terminate();
    }
  }

  // Looks among `files` ([{ path, blob }]) for those the song misses. → { left:
  // the files that are none, found: how many, ops: what then changes in the
  // song, several: a file with more than one, none of them the song's }.
  async give(song, files) {
    const missing = this.missing(song), out = { left: files, found: 0, ops: [], several: null };
    const given = files.filter((f) => isPortraitFile(f.path) && f.blob instanceof Blob && f.blob.size <= LARGEST);
    if (!missing.length || !given.length) return out;
    const hashes = new Map(), used = new Set();
    const hashOf = async (f) => hashes.get(f) ?? hashes.set(f, hex(await crypto.subtle.digest("SHA-256", await f.blob.arrayBuffer()))).get(f);
    for (const { character, clips } of missing) {
      // The very same one wherever it is, before one of its name: that may be a
      // later version. An only file for an only gap needs neither.
      let file = null;
      for (const f of given) if (!file && f.blob.size === character.bytes && (await hashOf(f)) === character.hash) file = f;
      file ??= given.find((f) => plain(lastOf(f.path)) === plain(character.file)) ?? (missing.length === 1 && given.length === 1 ? given[0] : null);
      if (!file) continue;
      const name = lastOf(file.path), sources = await findPortraits(file.blob, name);
      const source = sources.find((s) => s.path === character.path) ?? (sources.length === 1 ? sources[0] : null);
      if (!source) {
        if (sources.length) (out.several = name), used.add(file);
        continue;
      }
      used.add(file);
      const hash = await hashOf(file);
      this.files.set(hash, { name, blob: file.blob });
      keepPortrait(hash, name, file.blob).then(() => this.files.has(hash) && this.files.set(hash, null), this.notKept);
      out.found++;
      if (hash === character.hash && source.path === character.path) continue;
      const set = { portraitHash: hash, portraitPath: source.path, portraitFile: name, portraitName: source.name, portraitBytes: file.blob.size };
      out.ops.push({ op: "clips", change: clips.map((id) => [id, set]) });
    }
    out.left = files.filter((f) => !used.has(f));
    return out;
  }
}
