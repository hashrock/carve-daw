// The chosen clips' own settings, at the playlist's right: the app's
// (src/app/ClipPropertiesPanel.h), with the same rules. A pattern clip has its
// length, transpose and offset, and its pattern's length; an audio clip its
// start, length, offset and file; a visual one how it
// looks (cliplook.js). Of several, the first is shown and what they
// can have in common is set on all.

import { ClipLook } from "./cliplook.js";
import { button } from "./gesture.js";
import { visualName } from "./preview.js";
import { contentOf } from "./visuals.js";
import { words } from "./words.js";

const SHORTEST = 1 / 16, SHORTEST_SECONDS = 0.1; // beats; seconds of a file
const neat = (v, by = 100) => String(Math.round(v * by) / by);

export class ClipDetails {
  // `host`: edit, song(), media, playlist (seconds, beatOf), setPatternLength
  // (row, id, beats), relocate(clip), and cliplook.js's.
  constructor(root, host) {
    this.root = root;
    this.host = host;
    this.built = "";
    this.clips = [];
    this.parts = [];
  }

  // `clips`: [{ row, clip }], in the song's order.
  show(clips) {
    // Patterns first, as in the app: what else is chosen still moves with them.
    const kind = ["pattern", "audio", "visual"].find((k) => clips.some((c) => c.clip.kind === k));
    this.clips = clips.filter((c) => c.clip.kind === kind);
    // Those that have the first one's settings.
    if (kind === "visual") this.clips = this.clips.filter((c) => contentOf(c.row) === contentOf(this.clips[0].row));
    // Built again only for another choice: a field being typed in stays.
    const what = JSON.stringify([kind, this.clips.map((c) => c.clip.id)]);
    if (what !== this.built) {
      this.built = what;
      this.parts = [];
      this.look?.close();
      this.look = null;
      this.root.replaceChildren(...this[`_${kind}`]());
    }
    this.parts.forEach((refresh) => refresh());
  }

  // None are chosen.
  hide() {
    this.look?.close();
    this.look = null;
    this.built = "";
  }

  get #first() { return this.clips[0].clip; }
  #change(set) { this.host.edit([{ op: "clips", change: this.clips.map(({ clip }) => [clip.id, set(clip)]) }]); }

  // A beat as bars into the song, and back: a clip over a change of signature
  // is as many bars long as it covers.
  #barsAt(beat) {
    const { bars } = this.host.song(), i = Math.max(0, bars.findLastIndex((b) => b[0] <= beat + 1e-6));
    return i + (beat - bars[i][0]) / bars[i][1];
  }
  #beatAt(position) {
    const { bars } = this.host.song(), i = Math.min(bars.length - 1, Math.floor(position + 1e-9));
    return bars[i][0] + (position - i) * bars[i][1];
  }
  #signature() {
    const [, n, d] = this.host.song().signatures.findLast((s) => s[0] <= this.#first.start + 1e-6) ?? [0, 4, 4];
    return { text: `${n}/${d}`, beats: (n * 4) / d };
  }

  #title(name) {
    const el = document.createElement("strong");
    this.parts.push(() => (el.textContent = el.title = this.clips.length > 1 ? words.clip.many(this.clips.length) : name()));
    return el;
  }
  #text(tag, of) {
    const el = document.createElement(tag);
    this.parts.push(() => {
      el.textContent = of();
      el.hidden = !el.textContent;
    });
    return el;
  }
  // One number, typed or stepped: what it reads as, and what it is then set to.
  #field(name, unit, { step, min = -Infinity, max = Infinity, places = 100, single = false }, read, write) {
    const label = document.createElement("label"), input = document.createElement("input");
    Object.assign(input, { type: "number", step: "any", disabled: single && this.clips.length > 1 });
    input.setAttribute("aria-label", name);
    const shown = () => neat(read(), places);
    const refresh = () => (input.value = shown());
    const set = (v) => {
      if (Number.isFinite(v) && neat(v, places) !== shown()) write(Math.min(max, Math.max(min, v)));
      refresh();
    };
    input.addEventListener("focus", () => input.select());
    input.addEventListener("change", () => set(parseFloat(input.value)));
    input.addEventListener("keydown", (e) => {
      const by = { ArrowUp: step, ArrowDown: -step }[e.key];
      if (by) set((parseFloat(input.value) || 0) + by);
      else if (e.key === "Escape") refresh();
      if (e.key === "Enter" || e.key === "Escape") input.blur();
      else if (!by) return;
      e.preventDefault();
    });
    // The buttons a finger can press, too.
    const by = (sign, text) => {
      const b = button(text, `${name} ${text}`, () => set(read() + sign * step));
      b.disabled = input.disabled;
      return b;
    };
    label.append(Object.assign(document.createElement("span"), { textContent: name }), by(-1, "−"), input, by(1, "+"), Object.assign(document.createElement("small"), { textContent: unit }));
    this.parts.push(() => document.activeElement !== input && refresh());
    return label;
  }
  #group(title, ...parts) {
    const el = document.createElement("section");
    el.append(this.#text("h3", typeof title === "string" ? () => title : title), ...parts);
    return el;
  }

  // Where what it plays begins, in seconds from the song's start; below 0, that
  // much of its head is left out (PlaylistItem::moveHeadTo).
  #offset() {
    const { playlist } = this.host, isAudio = this.#first.kind === "audio";
    const read = () => {
      const c = this.#first;
      return isAudio ? playlist.seconds(c.start) - c.offset : playlist.seconds(c.start - c.offset);
    };
    const write = (to) => {
      const c = this.#first;
      if (isAudio) {
        const covered = c.offset + c.seconds, head = Math.max(to, SHORTEST_SECONDS - covered), offset = Math.max(0, -head);
        return this.#change(() => ({ start: playlist.beatOf(Math.max(0, head)), ...((offset || c.offset) && { offset, length: covered - offset }) }));
      }
      const head = Math.max(playlist.beatOf(to), SHORTEST - c.offset - c.length), offset = Math.max(0, -head);
      this.#change(() => ({ start: Math.max(0, head), offset: offset || null, ...(c.own && { length: c.length + c.offset - offset }) }));
    };
    const field = this.#field(words.clip.offset, words.clip.seconds, { step: 0.01, places: 1000, single: true }, read, write);
    field.title = words.clip.offsetHint;
    return field;
  }

  _pattern() {
    const w = words.clip, pattern = () => this.clips[0].row.patterns[this.#first.pattern];
    const placed = () => this.clips[0].row.clips.filter((c) => c.pattern === this.#first.pattern).length;
    const length = this.#field(w.length, w.bars, { step: 1, min: 1 / 64 }, () => this.#barsAt(this.#first.start + this.#first.length) - this.#barsAt(this.#first.start), (bars) =>
      this.#change((c) => ({ length: Math.max(SHORTEST, this.#beatAt(this.#barsAt(c.start) + bars) - c.start) })));
    const match = button(w.match, w.match, () => this.#change(() => ({ length: null })));
    this.parts.push(() => (match.disabled = !this.clips.some(({ clip }) => clip.own && Math.abs(clip.length - clip.played) > 1e-6)));
    return [
      this.#title(() => this.#first.name || "Pattern"),
      this.#group(w.this, length, this.#text("p", () => {
        const times = this.#first.length / Math.max(SHORTEST, this.#first.played);
        return times > 1.001 ? w.repeats(neat(times)) : times < 0.999 ? w.cut : "";
      }), match, this.#field(w.transpose, w.semitones, { step: 1, min: -48, max: 48, places: 1 }, () => this.#first.transpose, (v) => this.#change(() => ({ transpose: Math.round(v) || null }))), this.#offset()),
      this.#group(() => w.pattern(placed()), this.#field(w.length, w.bars, { step: 1, min: 1 / 64 }, () => pattern().length / this.#signature().beats, (bars) =>
        this.host.setPatternLength(this.clips[0].row, this.#first.pattern, Math.max(SHORTEST, bars * this.#signature().beats))), this.#text("p", () => w.patternNote(this.#signature().text, neat(pattern().length)))),
    ];
  }

  _audio() {
    const w = words.clip, file = () => this.host.media.get(this.#first.key);
    const relocate = button(w.relocate, w.relocateHint, () => this.host.relocate(this.#first));
    relocate.disabled = this.clips.length > 1;
    return [
      this.#title(() => this.#first.name),
      this.#group(w.audio, this.#text("p", () => (file() ? "" : w.missing)),
        this.#field(w.start, w.beats, { step: 1, min: 0, places: 1000, single: true }, () => this.#first.start, (start) => this.#change(() => ({ start }))),
        this.#field(w.length, w.seconds, { step: 0.1, min: SHORTEST_SECONDS }, () => this.#first.seconds, (length) =>
          this.#change((c) => ({ length: Math.min(length, Math.max(SHORTEST_SECONDS, (this.host.media.get(c.key)?.seconds ?? Infinity) - c.offset)) }))),
        this.#text("p", () => (file()?.seconds ? w.inFile(neat(file().seconds)) : "")), this.#offset(), relocate),
    ];
  }

  _visual() {
    const w = words.clip, song = () => this.host.song(), { row } = this.clips[0];
    this.look = new ClipLook(this.host, () => this.clips);
    this.parts.push(() => this.look.refresh());
    const looks = document.createElement("section");
    looks.className = "looks";
    looks.append(...this.look.elements);
    const relocate = button(w.relocate, w.relocateHint, () => this.host.relocate(this.#first)), isFile = contentOf(row) === "pictures";
    relocate.disabled = this.clips.length > 1;
    return [
      this.#title(() => visualName(song(), this.clips[0].row, this.#first) || w.picture),
      looks,
      this.#group(w.this, ...(isFile ? [this.#text("p", () => (this.host.media.has(this.#first.key) ? "" : w.missing))] : []),
        this.#field(w.start, w.beats, { step: 1, min: 0, places: 1000, single: true }, () => this.#first.start, (start) => this.#change(() => ({ start }))),
        this.#field(w.length, w.beats, { step: 1, min: SHORTEST, places: 1000 }, () => this.#first.length, (length) => this.#change(() => ({ length }))),
        ...(isFile ? [relocate] : [])),
    ];
  }
}
