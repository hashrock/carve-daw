// ?mode=ust-sing's band over the song: who sings it, how high, and with the
// backing or without. The song is the only one that knows; this shows it.

import { setFace } from "./icons.js";
import { nameOf } from "./media.js";
import { words } from "./words.js";

const MOST = 24; // semitones, up or down

export const singersOf = (song) => song.rows.filter((r) => r.type === "utau");
const sungClips = (r) => r.clips.filter((c) => c.pattern);
export const heightOf = (r) => sungClips(r)[0]?.transpose ?? 0;

// All that `r` sings, `by` semitones higher. Clips that were apart stay so.
export function heightOps(r, by) {
  const clips = sungClips(r), all = clips.map((c) => (c.transpose ?? 0) + by);
  if (!clips.length || all.some((t) => Math.abs(t) > MOST)) return [];
  return [{ op: "clips", change: clips.map((c, i) => [c.id, { transpose: all[i] || null }]) }];
}

const backings = (song) => song.rows.filter((r) => r.type === "audio" && r.clips.length);
export function backingToggleOps(song) {
  const mute = backings(song).some((r) => !r.mute) ? 1 : 0;
  return backings(song).map((r) => ({ op: "generator", id: r.id, set: { mute } }));
}

const el = (tag, props = {}, ...children) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
};

export class Voices {
  // `host`: song(), media, chosen(): the row that is, choose(id), edit(ops),
  // use(row, key): sings with a voicebank that is here, add(row, asZip): with
  // another, lack(): what to say of one that is not here, or "".
  constructor(root, host) {
    Object.assign(this, { root, host });
    const w = words.voices, button = (text, act, props = {}) => el("button", { type: "button", textContent: text, onclick: act, ...props });
    const group = (name, ...children) => {
      const g = el("div", { className: "cluster", role: "group", ariaLabel: name }, el("span", { className: "caption", textContent: name }), ...children);
      g.setAttribute("role", "group");
      return g;
    };
    this.lack = el("span", { className: "lack" });
    this.who = el("select", { ariaLabel: w.part, onchange: () => host.choose(this.who.value) });
    this.banks = el("span", { className: "banks" });
    this.down = button("", () => this.#raise(-1), { title: w.down, ariaLabel: w.down });
    this.up = button("", () => this.#raise(1), { title: w.up, ariaLabel: w.up });
    setFace(this.down, "minus");
    setFace(this.up, "plus");
    this.height = button("", () => this.#raise(-heightOf(this.row)), { title: w.asWritten });
    this.backing = button(w.backing, () => host.edit(backingToggleOps(host.song())), { title: w.backingHint });
    this.sound = el("div", { className: "cluster" }, this.backing);
    root.replaceChildren(this.lack, group(w.singer, this.who, this.banks, button(w.folder, () => host.add(this.row, false)), button(w.zip, () => host.add(this.row, true))), group(w.height, this.down, this.height, this.up), this.sound);
  }

  // The singer chosen in the song, or else the first.
  get row() {
    const all = this.host.song() ? singersOf(this.host.song()) : [];
    return all.find((r) => r.id === this.host.chosen()) ?? all[0] ?? null;
  }
  #raise(by) {
    const ops = heightOps(this.row, by);
    if (ops.length) this.host.edit(ops);
  }

  refresh() {
    const song = this.host.song(), { row } = this;
    this.root.hidden = !row;
    if (!row) return;
    const all = singersOf(song), key = row.sounds[0]?.key, height = heightOf(row);
    this.lack.textContent = this.host.lack();
    this.lack.hidden = !this.lack.textContent;
    this.who.hidden = all.length < 2;
    this.who.replaceChildren(...all.map((r) => el("option", { value: r.id, textContent: r.name })));
    this.who.value = row.id;
    const here = [...this.host.media.held].filter(([, { bank }]) => bank).map(([key]) => key).join("\n");
    if (here !== this.here) {
      this.here = here;
      // Kept as they are otherwise: one that was just pressed has the keyboard.
      this.banks.replaceChildren(...here.split("\n").filter(Boolean).map((key) => {
        const b = el("button", { type: "button", textContent: nameOf(key), onclick: () => this.host.use(this.row, key) });
        b.dataset.key = key;
        return b;
      }));
    }
    for (const b of this.banks.children) b.setAttribute("aria-pressed", b.dataset.key === key);
    this.height.textContent = height > 0 ? `+${height}` : height ? `−${-height}` : "0";
    this.down.disabled = !heightOps(row, -1).length;
    this.up.disabled = !heightOps(row, 1).length;
    const has = backings(song);
    this.sound.hidden = !has.length;
    this.backing.setAttribute("aria-pressed", has.some((r) => !r.mute));
  }
}
