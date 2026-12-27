// What a song is made of, gathered before it is made: a dialog with a place for
// each thing, that takes files dropped anywhere on it, in or out of folders and
// zips, and puts each where it belongs by what it is.

import { setFace } from "./icons.js";
import { isPicture, isSound, nameOf } from "./media.js";
import { findPortraits, isPortraitFile } from "./portrait.js";
import { backingAmong, isUst, readUsts, singerName } from "./ust.js";
import { banksIn, readBank, within } from "./voicebank.js";
import { words } from "./words.js";
import { unzip } from "./zip.js";

const isZip = (path) => /\.zip$/i.test(path);
export const isJunk = (path) => /(^|\/)(__MACOSX\/|\.)/.test(path);
// A character's parts in folders of their own. Only its zip can be read as one.
const isPart = (path) => /(^|\/)[口目]\//.test(path.normalize("NFC"));

// A zip's files, as they would be from a folder of its name, unpacked as each
// is read.
export async function filesIn({ path, blob }) {
  const folder = path.replace(/\.zip$/i, "");
  return (await unzip(blob)).filter((f) => !isJunk(f.path)).map((f) => ({ path: `${folder}/${f.path}`, blob: { name: nameOf(f.path), size: f.size, arrayBuffer: async () => (await f.bytes()).buffer } }));
}

// Of a voicebank's folder, as banksIn has it, the part that is its own. One with
// no character.txt is taken from as far up as its oto.ini could be looked for
// from, where all else that came with it may be too.
function ownFolder(folder, files) {
  const paths = files.map((f) => f.path.replaceAll("\\", "/")).filter((p) => within(folder, p)), up = (p) => p.split("/").slice(0, -1);
  const lead = folder ? `${folder}/` : "";
  if (paths.some((p) => p.slice(lead.length).toLowerCase() === "character.txt")) return folder;
  const marks = paths.filter((p) => /(^|\/)(oto\.ini|prefix\.map)$/i.test(p)).map(up);
  let deep = 0;
  while (deep < marks[0].length && marks.every((m) => m[deep] === marks[0][deep])) deep++;
  return marks[0].slice(0, deep).join("/");
}

// `files` ([{ path, blob }]) by what they are: { usts, sounds, pictures }, files;
// banks: [{ folder, files }]; characters: [{ name, blob, sources }]
// (portrait.js's findPortraits); others: the names of what is none of them.
export async function sortMaterials(files) {
  const out = { usts: [], sounds: [], pictures: [], banks: [], characters: [], others: [] };
  const sort = async (files) => {
    files = files.filter((f) => !isJunk(f.path));
    const folders = banksIn(files).map((folder) => ownFolder(folder, files));
    for (const folder of folders) out.banks.push({ folder, files: files.filter((f) => within(folder, f.path)) });
    // A voicebank has pictures and drawings of its own, which are its singer's.
    for (const file of files.filter((f) => !folders.some((folder) => within(folder, f.path)))) {
      const { path } = file, name = nameOf(path);
      if (isUst(path)) out.usts.push(file);
      else if (isSound(path)) out.sounds.push(file);
      else if (isPicture(path) && !isPart(path)) out.pictures.push(file);
      else if (isPortraitFile(path)) {
        // One out of a zip is no Blob yet.
        const blob = file.blob instanceof Blob ? file.blob : new Blob([await file.blob.arrayBuffer()]);
        const inside = isZip(path) ? await filesIn({ path, blob }) : [];
        const isMixed = banksIn(inside).length || inside.some((f) => isUst(f.path) || isSound(f.path));
        const sources = isMixed ? [] : await findPortraits(blob, name);
        if (sources.length) out.characters.push({ name, blob, sources });
        else if (inside.length) await sort(inside);
        else out.others.push(name);
      } else out.others.push(name);
    }
  };
  await sort(files);
  return out;
}

const el = (tag, props = {}, ...children) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
};
const AUDIO = "audio/*,.wav,.aif,.aiff,.flac,.mp3,.ogg,.m4a";

export class Materials {
  // `host`: words: { title, hint, make, many: whether voicebanks add up } of what it is for; slots: which
  // there are; engine(): a promise of the page's wasm; now(): what the song is made
  // of, as `given` has it, or null without one; pick(accept, multiple, done,
  // folder); characters (faces.js); addCharacter(name, blob, source);
  // make(given, isFresh) → whether it was made; resume(); say(text, note).
  constructor(dialog, host) {
    Object.assign(this, { dialog, host, given: {}, isFresh: true, busy: 0 });
    const w = { ...words.materials, ...host.words }, button = (text, act, props = {}) => el("button", { type: "button", textContent: text, onclick: act, ...props });
    const take = (files) => this.take([...files].map((f) => ({ path: f.webkitRelativePath || f.name, blob: f })));
    const picks = (accept, many = false, folder = false) => () => host.pick(accept, many, take, folder);
    const ways = {
      ust: [[w.pick, picks("", true)]], // a phone greys out the kinds it has no name for
      banks: [[w.folder, picks("", false, true)], [w.zip, picks(".zip")]],
      backing: [[w.pick, picks(AUDIO)]],
      character: [[w.pick, (e) => host.characters.menu(e.currentTarget, this.#of("character") ?? null, (character) => this.set({ character }))]],
      picture: [[w.pick, picks("image/*")]],
    };
    this.slots = Object.fromEntries(host.slots.map((id) => [id, ways[id]]).map(([id, ways]) => {
      const what = el("span", { className: "what" }), off = button("", () => this.set({ [id]: null }), { title: w.off, ariaLabel: `${w.slots[id]}: ${w.off}`, className: "off" });
      setFace(off, "close");
      const root = el("div", { className: "slot" }, el("strong", { textContent: w.slots[id] }), what, el("div", { className: "ways" }, ...ways.map(([text, act]) => button(text, act)), off));
      root.dataset.slot = id;
      return [id, { root, what, off }];
    }));
    this.status = el("output");
    this.go = button(w.make, () => this.#make(), { className: "primary", id: "materials-make" });
    this.resume = button(w.resume, () => (dialog.close(), host.resume()));
    const close = button("", () => dialog.close(), { title: w.close, ariaLabel: w.close, className: "close" });
    setFace(close, "close");
    dialog.replaceChildren(el("h2", {}, w.title, close), el("p", { textContent: w.hint }), ...Object.values(this.slots).map((s) => s.root), this.status, el("div", { className: "ends" }, this.resume, this.go));
    const over = (on) => dialog.classList.toggle("over", on);
    dialog.addEventListener("dragover", () => over(true));
    for (const kind of ["dragleave", "drop"]) dialog.addEventListener(kind, () => over(false));
  }

  get isOpen() { return this.dialog.open; }

  // `isFresh`: for a song of its own, not to change what this one is made of.
  open(isFresh = false) {
    Object.assign(this, { given: {}, isFresh });
    this.say(null);
    if (!this.isOpen) this.dialog.showModal();
    this.refresh();
  }
  say(text) { this.status.textContent = text ?? ""; }

  set(given) {
    Object.assign(this.given, given);
    this.refresh();
  }
  // What was given, null for what was taken off, or what the song has.
  #of(id) { return this.given[id] === undefined ? (this.isFresh ? null : this.host.now()?.[id]) : this.given[id]; }

  refresh() {
    if (!this.isOpen) return;
    const w = words.materials, ust = this.#of("ust");
    for (const [id, { root, what, off }] of Object.entries(this.slots)) {
      const it = this.#of(id);
      root.classList.toggle("has", Boolean(it));
      what.textContent = !it ? w.none[id] : id === "banks" ? it.map((b) => b.name).join(", ") : it.name;
      off.hidden = !it || id === "ust";
    }
    if (!this.#of("banks") && ust?.singers?.length) this.slots.banks.what.textContent = w.wants(ust.singers.join(", "));
    this.go.textContent = this.isFresh || this.given.ust ? this.host.words.make : w.change;
    this.go.disabled = !ust || this.busy > 0;
    this.resume.hidden = !this.isFresh || !this.host.now();
  }

  // Each file to its place. What cannot be used is said by name.
  async take(files) {
    const w = words.materials, unread = [];
    this.busy++;
    this.say(w.looking);
    this.refresh();
    try {
      const engine = await this.host.engine(), found = await sortMaterials(files);
      unread.push(...found.others);
      if (found.usts.length) {
        const { parts, unreadable } = await readUsts(engine, found.usts);
        unread.push(...unreadable);
        if (parts.length) this.set({ ust: { name: found.usts.map((f) => nameOf(f.path)).filter((n) => !unreadable.includes(n)).join(", "), files: found.usts, singers: [...new Set(parts.map((p) => singerName(p.singer)).filter(Boolean))] } });
      }
      const banks = [];
      for (const { folder, files } of found.banks) {
        const bank = await readBank(files, folder), name = nameOf(folder) || bank.name || "UTAU";
        if (engine.bankProblem(bank.text) === null) unread.push(name);
        else banks.push({ name, bank });
      }
      // To choose from, all that are brought; or else the last.
      if (banks.length) this.set({ banks: this.host.words.many ? [...(this.given.banks ?? []).filter((b) => !banks.some((other) => other.name === b.name)), ...banks] : banks });
      const backing = backingAmong(found.sounds);
      if (backing) this.set({ backing: { name: nameOf(backing.path), blob: backing.blob } });
      const [picture] = found.pictures;
      if (!this.slots.picture) unread.push(...found.pictures.map((f) => nameOf(f.path)), ...found.characters.map((c) => c.name));
      else if (picture) this.set({ picture: { name: nameOf(picture.path), blob: picture.blob } });
      this.say(unread.length ? w.unread(unread.length > 4 ? `${unread.slice(0, 3).join(", ")} … (${unread.length})` : unread.join(", ")) : null);
      const [drawn] = this.slots.character ? found.characters : [];
      if (drawn?.sources.length === 1) await this.#read(drawn, drawn.sources[0]);
      else if (drawn) this.host.characters.which(this.slots.character.root.getBoundingClientRect(), drawn.sources, (source) => this.#read(drawn, source));
    } catch (e) {
      this.say(words.cannotRead(files.length === 1 ? nameOf(files[0].path) : "", e.message));
    }
    this.busy--;
    this.refresh();
  }
  async #read({ name, blob }, source) {
    const said = this.status.textContent;
    this.say(words.portraits.reading);
    try {
      this.set({ character: await this.host.addCharacter(name, blob, source) });
      this.say(said);
    } catch (e) {
      this.say((words.portraits[e.message] ?? words.portraits.unread)(name));
    }
  }

  async #make() {
    this.busy++;
    this.say(words.materials.making);
    this.refresh();
    try {
      const isMade = await this.host.make(this.given, this.isFresh), said = this.status.textContent;
      if (isMade) this.dialog.close();
      this.say(null);
      // What went wrong on the way is still to be seen.
      if (isMade && said !== words.materials.making) this.host.say(said, true);
    } catch (e) {
      this.say(e.message);
    }
    this.busy--;
    this.refresh();
  }
}
