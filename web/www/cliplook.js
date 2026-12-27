// How the chosen clips of a visual row look: the first of them playing its
// effect, then its settings, each set on all that are chosen
// (src/app/VisualClipPanel.h, in its order). What a setting is when it is not
// there is visuals.js's lookOf's to say; one put back to that is taken out.

import { newId } from "./draw.js";
import { button, Gesture, menu, slider } from "./gesture.js";
import { PlaceHandle } from "./place.js";
import { css, FPS, hasFont, Scene, secondsAt, beatAt, weightsOf } from "./scene.js";
import { BANDS } from "./spectrum.js";
import { EFFECTS, INTERVALS, PLAYS, RATES, STYLES, TINTS, ALIGNS, FITS, contentOf, lookOf, withOnly } from "./visuals.js";
import { words } from "./words.js";

const BEATS = [0, 2, 4, 8, 16, 32]; // 0: as suits the frame
// Those a song may be made with, of which the ones here are offered; all there
// are is a question the browser puts to the user.
const FONTS = [
  "Hiragino Sans", "Hiragino Kaku Gothic ProN", "Hiragino Maru Gothic ProN", "Hiragino Mincho ProN", "Yu Gothic", "YuGothic", "Yu Mincho", "YuMincho", "Meiryo", "BIZ UDPGothic", "BIZ UDPMincho",
  "Noto Sans JP", "Noto Serif JP", "Noto Sans CJK JP", "Helvetica Neue", "Avenir Next", "Futura", "Arial", "Arial Black", "Segoe UI", "Impact", "Georgia", "Times New Roman", "Courier New",
];
const MORE = "\n"; // no font's name
let fonts = null, isAll = false; // those of the device's that are known of, and whether they are all

const percent = (v) => `${Math.round(v * 100)} %`;

// Something moving to see a spectrum's look by: the preview plays nothing.
function standIn(seconds) {
  const beat = Math.exp(-4 * (seconds % 0.5));
  return Float32Array.from({ length: BANDS }, (_, i) => {
    const x = i / BANDS;
    return Math.min(1, Math.max(0, 0.35 + 0.18 * Math.sin(x * 19 + seconds * 5) + 0.12 * Math.sin(x * 47 - seconds * 8) + beat * 0.45 * (1 - x)));
  });
}

// What is moved on a picture, for a PlaceHandle: a clip's words or character,
// where `scene` has it.
export function thingOf(scene, song, row, clip) {
  const content = contentOf(row), bounds = scene && ["text", "portrait"].includes(content) ? scene.boundsOf(clip.id) : null;
  if (!bounds) return null;
  const look = lookOf(content, clip.look, song.portrait);
  return { bounds, frame: [scene.width, scene.height], across: look.across, down: look.position };
}
// Halfway, a character's place goes unsaid, and so does across for words.
export const placeProps = (row, { across, down }) => ({ visualAcross: across === 0.5 ? null : across, visualPosition: down === 0.5 && contentOf(row) === "portrait" ? null : down });

export class ClipLook {
  // `host`: edit(ops, step), end(), song(), media, job(song) (visuals.js's
  // sceneJob), keepPlace(clip) once a character was put somewhere, and
  // characters (faces.js). `clips()`: [{ row, clip }], of one kind.
  constructor(host, clips) {
    Object.assign(this, { host, clips, parts: [], scene: null, typing: null });
    this.gesture = new Gesture({ edit: host.edit, end: () => this.#ended() });
    this.content = contentOf(clips()[0].row);
    this.elements = this.#build();
  }

  get #first() { return this.clips()[0]; }
  get #look() { return lookOf(this.content, this.#first.clip.look, this.host.song().portrait); }
  #ops(set) { return { op: "clips", change: this.clips().map(({ clip }) => [clip.id, set]) }; }
  #set(set) { this.host.edit([this.#ops(set)]); }
  #ended() {
    this.host.end();
    if (this.content === "portrait") this.host.keepPlace(this.#first.clip);
  }

  // The song, or what is chosen of it, is another; the clips are the same.
  refresh() {
    const { row, clip } = this.#first, song = this.host.song();
    this.shown = withOnly(song, row, clip);
    this.scene = new Scene(this.host.job(this.shown.song));
    // From where there is something to see: a part can be silent for minutes,
    // as a harmony is until the chorus.
    const first = this.scene.firstNote(clip.id);
    if (first !== null) this.shown.from = Math.max(this.shown.from, first - 1);
    this.stage.classList.toggle("upright", song.portrait);
    const [w, h] = [this.scene.width, this.scene.height], wide = song.portrait ? 300 : 424;
    if (this.canvas.width !== wide || this.canvas.height !== Math.round((wide * h) / w)) Object.assign(this.canvas, { width: wide, height: Math.round((wide * h) / w) });
    this.parts.forEach((refresh) => refresh());
    this.handle.refresh();
    this.drawing ||= requestAnimationFrame(() => this.#play());
  }
  // Another choice takes its place.
  close() {
    this.gesture.finish();
    if (this.typing) this.#typed();
    cancelAnimationFrame(this.drawing);
    this.scene = null;
  }

  // Over and over while it can be seen.
  #play() {
    this.drawing = 0;
    if (!this.scene || !this.canvas.isConnected) return;
    this.drawing = requestAnimationFrame(() => this.#play());
    const frame = Math.floor((performance.now() / 1000) * FPS);
    if (frame === this.frame || !this.canvas.offsetParent) return;
    this.frame = frame;
    const { from, seconds } = this.shown, { tempo } = this.scene, start = secondsAt(tempo, from), long = secondsAt(tempo, this.#first.clip.start + Math.min(this.#first.clip.length, 1e4)) - start;
    const past = (performance.now() / 1000) % (this.content === "pictures" ? seconds : Math.min(seconds, Math.max(0.1, long)));
    const g = this.canvas.getContext("2d"), scale = this.canvas.width / this.scene.width;
    g.setTransform(scale, 0, 0, scale, 0, 0);
    this.scene.draw(g, beatAt(tempo, start + past), () => ({ levels: standIn(past) }), start + past);
  }

  // ---------------------------------------------------------------- controls

  #row(name, control, refresh) {
    const label = document.createElement("label");
    label.className = "row";
    label.append(Object.assign(document.createElement("span"), { textContent: name }), control);
    if (refresh) this.parts.push(refresh);
    return label;
  }
  // One of a list. `usual()`: which goes unsaid.
  #list(name, options, read, write, isOff = () => false) {
    const el = menu(name, options, null, (value) => {
      write(value);
      el.blur();
    });
    return this.#row(name, el, () => {
      el.value = String(read(this.#look));
      el.disabled = isOff(this.#look);
    });
  }
  #choice(name, prop, keys, names, field, usual, isOff) {
    return this.#list(name, keys.map((key, i) => [key, names[i]]), (look) => look[field], (key) => this.#set({ [prop]: key === (typeof usual === "function" ? usual() : usual) ? null : key }), isOff);
  }
  // A share of the whole, or of what lies between `least` and `most`.
  #share(name, prop, field, { least = 0, most = 1, usual = null } = {}) {
    const { element, refresh } = slider(this.gesture, {
      label: name,
      read: () => (this.#look[field] - least) / (most - least),
      write: (at) => {
        const v = Math.round((least + at * (most - least)) * 100) / 100;
        this.gesture.say(prop, this.#ops({ [prop]: v === usual ? null : v }));
      },
      text: () => percent(this.#look[field]),
      reset: () => this.#set({ [prop]: null }),
    });
    return this.#row(name, element, refresh);
  }

  #build() {
    const w = words.look, { content } = this;
    this.stage = Object.assign(document.createElement("div"), { className: "stage-of-clip" });
    this.canvas = document.createElement("canvas");
    this.stage.append(this.canvas);
    this.handle = new PlaceHandle(this.stage, {
      thing: () => thingOf(this.scene, this.host.song(), this.#first.row, this.#first.clip),
      move: (place) => this.gesture.say("place", this.#ops(placeProps(this.#first.row, place))),
      take: () => this.gesture.hold(),
    });
    const across = () => this.#share("X", "visualAcross", "across", { usual: 0.5 });
    const own = {
      roll: () => [
        this.#part(w.allParts),
        this.#list(w.lyrics, [["1", w.show], ["0", w.hide]], (look) => (look.lyrics ? 1 : 0), (v) => this.#set({ visualLyrics: v === "1" ? null : 0 }), (look) => !this.#partOf(look)),
        this.#list(w.beats, BEATS.map((n) => [String(n), n ? String(n) : "Auto"]), (look) => look.beats, (n) => this.#set({ visualBeats: Number(n) || null })),
        this.#tint(), this.#share(w.position, "visualPosition", "position"), this.#share(w.size, "visualSize", "size", { least: 0.02 }),
      ],
      spectrum: () => [this.#choice(w.style, "visualStyle", STYLES, w.styles, "style", "bars"), this.#tint(), this.#share(w.position, "visualPosition", "position"), this.#share(w.size, "visualSize", "size", { least: 0.02 })],
      text: () => [
        ...this.#words(), this.#choice(w.align, "visualAlign", ALIGNS, w.aligns, "align", "centre"), this.#tint(),
        across(), this.#share("Y", "visualPosition", "position"), this.#share(w.size, "visualSize", "size", { least: 0.02 }),
        this.#share(w.outline, "visualOutline", "outline", { usual: 0.5 }), this.#share(w.shadow, "visualShadow", "shadow", { usual: 0 }),
      ],
      pictures: () => [this.#choice(w.fit, "visualFit", FITS, w.fits, "fit", "whole")],
      portrait: () => [
        this.#part(w.whoever), ...this.#character(),
        across(), this.#share("Y", "visualPosition", "position", { usual: 0.5 }), this.#share(w.size, "visualSize", "size", { least: 0.3, most: 2 }),
      ],
      colour: () => [this.#colour()],
    }[content]();
    const still = () => !this.host.media.get(this.#first.clip.key)?.picture?.frames;
    return [
      this.stage, ...own,
      this.#choice(w.effect, "visualEffect", EFFECTS, w.effects, "effect", "none"),
      this.#choice(w.interval, "visualInterval", INTERVALS, w.intervals, "interval", () => (this.#look.effect === "strobe" ? "1/8" : "1/4"), (look) => look.effect === "none"),
      this.#share(w.amount, "amount", "amount", { usual: 0.5 }), this.#share(w.opacity, "opacity", "opacity", { usual: 1 }),
      ...(content === "pictures" ? [this.#choice(w.loop, "playMode", PLAYS, w.plays, "play", "loop", still), this.#speed(still)] : []),
    ];
  }

  #tint() { return this.#choice(words.look.colour, "visualTint", TINTS, words.look.tints, "tint", "auto"); }

  // A GIF's own timing is only there in a GIF.
  #speed(still) {
    const row = this.#choice(words.look.speed, "rate", RATES, ["1/16", "1/8", "1/4", "8 fps", "12 fps", "GIF"], "rate", "1/8", still);
    this.parts.push(() => ([...row.querySelector("select").options].at(-1).disabled = !/\.gif$/i.test(this.#first.clip.key)));
    return row;
  }

  // The parts to choose from. One that is gone reads as all of them, as it is
  // drawn.
  #partOf({ source }) { return this.host.song().rows.some((r) => r.id === source && r.family === "instrument") ? source : ""; }
  #part(all) {
    const el = menu(words.look.part, [], null, (id) => {
      this.#set({ visualSource: id || null });
      el.blur();
    });
    return this.#row(words.look.part, el, () => {
      el.replaceChildren(new Option(all, ""), ...this.host.song().rows.filter((r) => r.family === "instrument").map((r) => new Option(r.name || "-", r.id)));
      el.value = this.#partOf(this.#look);
    });
  }

  #colour() {
    const el = Object.assign(document.createElement("input"), { type: "color" });
    let step = null; // all that is tried until one is chosen is one
    el.addEventListener("input", () => this.host.edit([this.#ops({ visualColour: `ff${el.value.slice(1)}` })], (step ??= newId())));
    el.addEventListener("change", () => {
      step = null;
      this.host.end();
    });
    return this.#row(words.look.colour, el, () => (el.value = css(this.#look.colour)));
  }

  // ---------------------------------------------------------------- words

  // All that is typed until it is left is one step.
  #typed() {
    this.typing = null;
    this.host.end();
  }
  #words() {
    const w = words.look, text = Object.assign(document.createElement("textarea"), { rows: 3, ariaLabel: w.text });
    text.addEventListener("input", () => this.host.edit([this.#ops({ visualText: text.value })], (this.typing ??= newId())));
    text.addEventListener("blur", () => this.typing && this.#typed());
    text.addEventListener("keydown", (e) => e.key === "Escape" && !e.isComposing && text.blur());
    this.parts.push(() => this.typing || text.value === this.#look.text || (text.value = this.#look.text));

    const font = menu(w.font, [], null, async (name) => {
      font.blur();
      if (name !== MORE) return this.#set({ visualFont: name || null });
      fonts = (await queryLocalFonts().then((all) => [...new Set(all.map((f) => f.family))], () => null)) ?? fonts;
      isAll = true; // or the user would rather not
      this.parts.forEach((refresh) => refresh());
    });
    const note = Object.assign(document.createElement("p"), { className: "warns", textContent: w.fontMissing });
    const weight = menu(w.weight, [], null, (v) => {
      this.#set({ visualWeight: v === "700" ? null : Number(v) });
      weight.blur();
    });
    let said = null, weights = [];
    const refresh = () => {
      const { font: name, weight: now } = this.#look, isHere = !name || hasFont(name);
      fonts ??= FONTS.filter((f) => hasFont(f));
      const canAsk = !isAll && "queryLocalFonts" in window;
      note.hidden = isHere;
      font.replaceChildren(new Option(w.usualFont, ""), ...[...new Set([...(name ? [name] : []), ...fonts])].map((f) => new Option(f, f)), ...(canAsk ? [new Option(w.moreFonts, MORE)] : []));
      font.value = name;
      font.classList.toggle("warns", !isHere);
      if (said !== name) {
        [said, weights] = [name, weightsOf(name)];
        weight.replaceChildren(...weights.map((v) => new Option(w.weights[v / 100 - 1], v)));
      }
      weight.value = String(weights.reduce((best, v) => (Math.abs(v - now) < Math.abs(best - now) ? v : best)));
      weight.disabled = weights.length < 2;
    };
    return [text, this.#row(w.font, font, refresh), note, this.#row(w.weight, weight)];
  }

  // ---------------------------------------------------------------- a character

  #character() {
    const w = words.look, { characters } = this.host, note = Object.assign(document.createElement("p"), { className: "warns" });
    const now = () => characters.stateOf(this.#look.character); // { chosen, missing, note }
    // For the clip it was chosen for, whatever is chosen by the time it is read.
    const pickFor = () => {
      const chosenFor = this.clips().map(({ clip }) => clip.id);
      return (character) => characters.put(chosenFor, character);
    };
    const which = button("", w.character, () => {
      const { missing, chosen } = now();
      if (missing) characters.locate(which, missing);
      else characters.menu(which, chosen, pickFor());
    });
    const faces = button("", w.faces, () => {
      const { chosen } = now();
      if (chosen) characters.showFaces(chosen.key);
      else characters.menu(faces, null, pickFor());
    });
    this.parts.push(() => {
      const { chosen, missing, note: said } = now();
      note.textContent = said;
      note.hidden = !said;
      which.textContent = which.title = missing ? w.locate : (chosen?.name ?? w.character);
      faces.textContent = missing ? w.another : w.faces;
      faces.hidden = !missing && !chosen;
    });
    const row = Object.assign(document.createElement("div"), { className: "pair" });
    row.append(which, faces);
    return [note, row];
  }
}
