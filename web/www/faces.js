// The characters this browser has, to choose from, and what is chosen of each:
// which layers are its mouths and eyes, and whom to name for it. A menu and a
// pane over the page (src/app/PortraitChooser.cpp, PortraitSettings.cpp).

import { button } from "./gesture.js";
import { menuAt, topDialog } from "./menu.js";
import { findPortraits, fittedTo, isPlainNote, notesIn, plainName } from "./portrait.js";
import { isCharacterFile, NOBODY, referenceOf } from "./portraits.js";
import { characterOf } from "./visuals.js";
import { decodeText } from "./voicebank.js";
import { words } from "./words.js";

const FACES = 8, SHUT = 5, OPEN_EYES = 6; // a, i, u, e, o and shut; the eyes open and shut
const FACE_PIXELS = 220, LARGEST_NOTE = 32 << 20, DEEPEST = 16;
const el = (tag, props = {}, ...children) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
};
const partOf = ({ mouths, open, shut }, face) => (face < OPEN_EYES ? mouths[face] : face === OPEN_EYES ? open : shut);
const withPart = ({ mouths, open, shut }, face, part) =>
  face < OPEN_EYES ? { mouths: mouths.with(face, part), open, shut } : { mouths, open: face === OPEN_EYES ? part : open, shut: face === OPEN_EYES ? shut : part };

// What a face can be made of, as a menu: the ones it was guessed from, and of a
// drawing in layers all the others. `about`: portrait.js's.
export function layerMenu({ parts, mouths, eyes, isPictures }, look, face, act) {
  const inLayers = !isPictures, w = words.faces, current = partOf(look, face), inside = parts.map(() => []), top = [];
  // The front ones first, as drawing programs list them.
  for (let i = parts.length; --i >= 0; ) (parts[i].parent < 0 ? top : inside[parts[i].parent]).push(i);
  const item = (part, text = plainName(parts[part].name)) => ({ text, checked: part === current, act: () => act(part) });
  const tree = (list, depth) => list.map((part) => (parts[part].isGroup && depth < DEEPEST ? { text: plainName(parts[part].name), items: [item(part, w.allOf(plainName(parts[part].name))), null, ...tree(inside[part], depth + 1)] } : item(part)));
  const group = face < OPEN_EYES ? mouths : eyes, near = group >= 0 ? inside[group].filter((part) => inLayers || !parts[part].isGroup) : [];
  return [
    { text: w.none, checked: current < 0, act: () => act(-1) },
    ...(near.length ? [null, ...near.map((part) => item(part))] : []),
    // A drawing's mouths may be anywhere in it; a folder's are in its folder.
    ...(inLayers ? [null, { text: w.others, items: tree(top, 0) }] : []),
  ];
}

export class Characters {
  // `host`: portraits, song(), edit(ops), pick(accept, multiple, done), say(text, note).
  constructor(pane, host) {
    Object.assign(this, { pane, host, portraits: host.portraits, open: null });
    pane.addEventListener("keydown", (e) => e.stopPropagation()); // the song's keys are not the pane's
    // Wherever the keys go, as a face pressed gives them to a menu that then
    // closes; not while there is one, which closes first.
    addEventListener("keydown", (e) => {
      if (e.key !== "Escape" || e.isComposing || !this.open || document.querySelector(".menu")) return;
      e.stopImmediatePropagation();
      e.preventDefault(); // nor is it for a dialog this is over
      const reader = pane.querySelector(".reader");
      if (reader) reader.remove();
      else this.close();
    }, true);
  }

  // What a clip's character is, and what there is to say of it.
  stateOf(character) {
    const w = words.portraits;
    if (!character) return { chosen: null, missing: null, note: "" };
    if (!this.portraits.isKnown(character)) return { chosen: null, missing: character, note: words.look.missing(character.file || character.name) };
    const problem = this.portraits.problem(character);
    return { chosen: this.portraits.characters.get(character.key) ?? character, missing: null, note: problem ? (w[problem] ?? w.unread)(character.file) : this.portraits.get(character) ? "" : w.reading };
  }

  // ------------------------------------------------------------ choosing one

  menu(from, current, chosen) {
    const w = words.faces, at = from.getBoundingClientRect(), listed = this.portraits.all();
    menuAt(at, [
      ...(current ? [{ text: w.settings, act: () => this.showFaces(current.key) }, null] : []),
      ...listed.map((c) => ({ text: c.name, checked: c.key === current?.key, act: () => chosen(c) })),
      ...(listed.length ? [null] : []),
      { text: w.fromFile, act: () => this.#pick(at, null, (character) => {
        chosen(character);
        this.showFaces(character.key);
      }) },
      { text: w.nobody, disabled: !current, act: () => chosen(null) },
      ...(current ? [{ text: w.takeOff(current.name), act: () => this.#takeOff(current) }] : []),
    ]);
  }

  // On those clips, `null` for none; and for the next new one.
  put(ids, character) {
    this.portraits.usual = character;
    const change = [];
    for (const row of this.host.song().rows)
      for (const clip of row.clips) {
        if (!ids.includes(clip.id)) continue;
        // Where it was last put, unless this clip has a place for one.
        const isNew = character && !characterOf(clip.look) && clip.look.visualSize === undefined;
        change.push([clip.id, { ...(character ? referenceOf(character) : NOBODY), ...(isNew && placeOf(character)) }]);
      }
    if (change.length) this.host.edit([{ op: "clips", change }]);
  }

  // The file of one the song shows: any other found in its place takes it.
  locate(from, character) {
    this.#pick(from.getBoundingClientRect(), character.path, (found) => {
      const change = this.host.song().rows.flatMap((r) => r.clips.filter((c) => c.look && characterOf(c.look)?.key === character.key).map((c) => [c.id, referenceOf(found)]));
      this.host.edit(found.key === character.key ? [] : [{ op: "clips", change }]);
    });
  }

  #pick(at, wanted, done) {
    this.host.pick(".zip,.psd,.psb", false, async ([file]) => {
      const { say } = this.host, w = words.portraits;
      if (!isCharacterFile(file.name, file)) return say(w.unread(file.name));
      const add = async (source) => {
        say(w.reading, true);
        try {
          const character = await this.portraits.add(file.name, file, source);
          say(null);
          done(character);
        } catch (e) {
          say((w[e.message] ?? w.unread)(file.name));
        }
      };
      const sources = await findPortraits(file, file.name), same = wanted === null ? null : sources.find((s) => s.path === wanted);
      if (!sources.length) say(w.unread(file.name));
      else if (same || sources.length === 1) add(same ?? sources[0]);
      else this.which(at, sources, add);
    });
  }
  // Of several in one file.
  which(at, sources, act) { menuAt(at, [{ text: words.faces.which, disabled: true }, ...sources.map((s) => ({ text: s.name, act: () => act(s) }))]); }

  async #takeOff(character) {
    if (!confirm(words.faces.takesOff(character.name))) return;
    if (this.open?.key === character.key) this.close();
    await this.portraits.remove(character).catch((e) => this.host.say(e.message));
    this.portraits.changed();
  }

  // --------------------------------------------------------------- its faces

  close() {
    this.open?.drawing?.then((d) => d.close(), () => {});
    this.open = null;
    this.pane.hidden = true;
    this.pane.replaceChildren();
  }

  async showFaces(key) {
    if (this.open?.key === key) return;
    this.close();
    const character = this.portraits.characters.get(key);
    if (!character) return;
    const w = words.faces, open = (this.open = { key, about: null, picture: null, look: null, wearing: 0 }), isMine = () => this.open === open;
    this.figure = el("canvas", { className: "figure" });
    this.faces = Array.from({ length: FACES }, (_, face) => {
      const b = el("button", { type: "button", disabled: true, onclick: () => this.#choose(face, b) }, el("canvas"), el("span", { textContent: w.names[face] }), el("small"));
      return b;
    });
    this.note = el("p", { className: "warns", textContent: words.portraits.reading });
    const credit = el("input", { value: character.credit, title: w.creditHint, ariaLabel: w.credit, oninput: () => this.portraits.set(key, { credit: credit.value }), onkeydown: (e) => e.key === "Enter" && !e.isComposing && credit.blur() });
    const readme = button(w.readme, w.readme, () => this.#read(readme, open.notes));
    readme.disabled = true;
    this.pane.replaceChildren(
      el("header", {}, el("strong", { textContent: character.name }), button(w.done, w.done, () => this.close())),
      el("div", { className: "inside" }, this.figure, el("div", { className: "chosen" }, el("p", { textContent: w.hint }), el("div", { className: "grid" }, ...this.faces))),
      this.note,
      el("label", { title: w.creditHint }, w.credit, credit, readme),
    );
    this.pane.setAttribute("aria-label", character.name);
    (topDialog() ?? document.body).append(this.pane);
    this.pane.hidden = false;
    this.portraits.fileOf(character).then((file) => notesIn(file.blob, file.name)).then((notes) => {
      open.notes = notes;
      readme.disabled = !notes.length;
    }, () => {});
    try {
      open.drawing = this.portraits.study(character);
      const { picture, about } = await (await open.drawing).first;
      if (!isMine()) return;
      Object.assign(open, { picture, about, look: character.look ?? about.look });
      this.#show();
    } catch (e) {
      if (isMine()) this.note.textContent = (words.portraits[e.message] ?? words.portraits.unread)(character.file);
    }
  }

  async #choose(face, at) {
    const { open } = this;
    menuAt(at.getBoundingClientRect(), layerMenu(open.about, open.look, face, async (part) => {
      const look = withPart(open.look, face, part), mine = ++open.wearing, was = open.look;
      open.look = look;
      try {
        const { picture, about } = await (await open.drawing).wear(look);
        if (this.open !== open || mine !== open.wearing) return;
        Object.assign(open, { picture, about });
        this.portraits.wear(open.key, look, picture);
      } catch {
        // Nothing would be left of it.
        if (mine === open.wearing) open.look = was;
      }
      if (this.open === open) this.#show();
    }));
  }

  #show() {
    const { picture, about, look } = this.open, w = words.faces;
    this.note.textContent = look.mouths.every((m) => m < 0) ? w.noMouths : about.isApproximate ? w.approximate : "";
    // Around what moves, which is the face; all of the figure when nothing does.
    const [left, top, right, bottom] = picture.moving, side = Math.round(1.25 * Math.max(right - left, bottom - top)), whole = side <= 0;
    const at = whole ? [0, 0, picture.width, picture.height] : [Math.max(0, (left + right - side) / 2), Math.max(0, (top + bottom - side) / 2), Math.min(picture.width, (left + right + side) / 2), Math.min(picture.height, (top + bottom + side) / 2)];
    // No more pixels than are seen.
    const small = fittedTo(picture, Math.max(1, (picture.height * FACE_PIXELS) / (at[3] - at[1]))), scale = small.height / picture.height;
    const figure = new OffscreenCanvas(small.width, small.height), g = figure.getContext("2d"), put = (pixels, x, y, width, height) => g.putImageData(new ImageData(pixels, width, height), x, y);
    const draw = (canvas, [l, t, r, b]) => {
      Object.assign(canvas, { width: Math.max(1, Math.round(r - l)), height: Math.max(1, Math.round(b - t)) });
      canvas.getContext("2d").drawImage(figure, l, t, r - l, b - t, 0, 0, canvas.width, canvas.height);
    };
    put(small.body, 0, 0, small.width, small.height);
    draw(this.figure, [0, 0, small.width, small.height]);
    this.faces.forEach((b, face) => {
      const [canvas, , layer] = b.children, part = partOf(look, face), [x, y, x2, y2] = small.moving;
      // The mouths with the eyes open, and the eyes with the mouth shut.
      if (small.faces.length) put(small.faces[face < OPEN_EYES ? face : face === OPEN_EYES ? SHUT : small.faces.length / 2 + SHUT], x, y, x2 - x, y2 - y);
      draw(canvas, at.map((v) => v * scale));
      layer.textContent = about.parts[part] ? plainName(about.parts[part].name) : w.none;
      b.title = `${w.names[face]}: ${layer.textContent}`;
      b.disabled = false;
    });
  }

  // ----------------------------------------------------------- what it says

  #read(from, notes) {
    if (notes.length === 1) return this.#note(notes[0]);
    menuAt(from.getBoundingClientRect(), notes.map((n) => ({ text: n.path.split("/").join(" / "), act: () => this.#note(n) })));
  }
  async #note(note) {
    const name = note.path.split("/").at(-1), bytes = note.size <= LARGEST_NOTE ? await note.bytes().catch(() => null) : null;
    if (bytes && !isPlainNote(note.path)) {
      // Another program's to open, and never this page's: it is somebody's.
      const link = el("a", { href: URL.createObjectURL(new Blob([bytes], { type: "application/octet-stream" })), download: name });
      link.click();
      return void setTimeout(() => URL.revokeObjectURL(link.href), 10000);
    }
    const reader = el("div", { className: "reader" }, el("header", {}, el("strong", { textContent: name }), button(words.faces.back, words.faces.back, () => reader.remove())), el("pre", { tabIndex: 0, textContent: bytes ? decodeText(bytes) : words.cannotRead(name, "") }));
    this.pane.append(reader);
  }
}

// Where a character was last put, as a clip has it.
export const placeOf = ({ size, across, down }) => ({ visualSize: size, visualAcross: across === 0.5 ? null : across, visualPosition: down === 0.5 ? null : down });
