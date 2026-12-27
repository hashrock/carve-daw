// The video of a song made from a .ust, in a few choices: its notes going by,
// who sings them, words and something behind. They are the app's Quick Video's
// rows (src/model/QuickVideo.cpp) and a title, so it opens there as the same.

import { setFace } from "./icons.js";
import { nameOf } from "./media.js";
import { placeOf } from "./faces.js";
import { referenceOf } from "./portraits.js";
import { css } from "./scene.js";
import { fileProps } from "./sounds.js";
import { characterOf, COLOUR } from "./visuals.js";
import { newId } from "./draw.js";
import { words } from "./words.js";

const COLOUR_KEY = "carve.video.colour";
// Over the singer's head: in the middle, the notes would go by in front of the
// mouth there is to watch. The title then goes over them.
const OVER = { roll: { visualPosition: 0.27, visualSize: 0.28 }, title: { visualPosition: 0.075, visualSize: 0.045 } };

const rowOf = (song, mark) => song.rows.find((r) => r.quickVideo === mark);
export const characterIn = (song) => characterOf(rowOf(song, "portrait")?.clips[0]?.look ?? {});

// What puts `character` in the song's video, or null for nobody. One that was
// there stays where it has been put.
export function characterOps(song, character) {
  const roll = rowOf(song, "roll"), others = Object.entries(OVER).map(([mark, place]) => [rowOf(song, mark)?.clips ?? [], place]), row = rowOf(song, "portrait");
  const isAt = (look, place) => Object.entries(place).every(([key, v]) => Math.abs(parseFloat(look[key]) - v) < 1e-4);
  const clips = (of, set) => (of.length ? [{ op: "clips", change: of.map((c) => [c.id, set]) }] : []);
  if (!character) {
    return row ? [{ op: "removeGenerator", id: row.id }, ...others.flatMap(([of, place]) => clips(of.filter((c) => isAt(c.look, place)), { visualPosition: null, visualSize: null }))] : [];
  }
  if (row) return clips(row.clips, referenceOf(character));
  const id = newId(), isFree = ({ look }) => look.visualPosition === undefined && look.visualSize === undefined;
  const look = { ...referenceOf(character), ...placeOf(character), visualSource: roll?.clips[0]?.look.visualSource || null };
  return [
    // Right behind the notes, with the mark the app finds it by.
    { op: "addGenerator", id, name: "Character", kind: "visual-portrait", ...(roll && { at: song.rows.indexOf(roll) + 1 }) },
    { op: "generator", id, set: { quickVideo: "portrait" } },
    { op: "clips", add: [{ id: newId(), generatorId: id, start: 0, length: song.length, ...Object.fromEntries(Object.entries(look).filter(([, v]) => v !== null)) }] },
    ...others.flatMap(([of, place]) => clips(of.filter(isFree), place)),
  ];
}

const el = (tag, props = {}, ...children) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
};
const partsOf = (song) => song.rows.filter((r) => r.family === "instrument");
const isSung = (r) => r.sings && r.clips.some((c) => r.patterns[c.pattern]?.notes.some((n) => n[4]));

// The choices, beside the video's preview (film.js).
export class VideoSettings {
  // `host`: song(), title(), media, characters (faces.js), edit(ops, step), end(),
  // pickPicture(done), materials().
  constructor(host) {
    this.host = host;
    const w = words.ustVideo, button = (text, act, props = {}) => el("button", { type: "button", textContent: text, onclick: act, ...props });
    const field = (label, ...what) => el("div", { className: "field" }, el("span", { textContent: label }), ...what);
    this.text = el("textarea", { rows: 2, placeholder: w.noText, oninput: () => this.set({ text: this.text.value }, "film-text"), onblur: () => host.end() });
    this.source = el("select", { ariaLabel: w.part, onchange: () => this.set({ source: this.source.value }) });
    this.lyrics = el("input", { type: "checkbox", onchange: () => this.set({ lyrics: this.lyrics.checked }) });
    this.character = button("", () => host.characters.menu(this.character, characterIn(host.song()), (character) => host.edit(characterOps(host.song(), character))), { className: "file", ariaHasPopup: "menu" });
    this.picture = button("", () => host.pickPicture((picture) => this.set({ picture })), { className: "file" });
    this.unpicture = button("", () => this.set({ picture: "" }), { title: w.noPicture, ariaLabel: w.noPicture });
    setFace(this.unpicture, "close");
    const typed = () => `ff${this.colour.value.slice(1)}`;
    this.colour = el("input", {
      type: "color", ariaLabel: w.colour, oninput: () => this.set({ colour: typed(), picture: "" }, "film-colour"),
      onchange: () => {
        localStorage.setItem(COLOUR_KEY, typed());
        host.end();
      },
    });
    this.fields = [
      field(w.materials, button(w.change, () => host.materials())),
      field(w.text, this.text),
      field(w.part, this.source, el("label", {}, this.lyrics, w.lyrics)),
      field(w.character, this.character),
      field(w.background, this.picture, this.unpicture, this.colour),
    ];
  }

  // The title and who sings, until something else is typed.
  usualText() {
    const song = this.host.song(), singers = partsOf(song).filter(isSung), r = singers.find((s) => !s.mute) ?? singers[0];
    const singer = r && this.host.media.get(r.sounds[0]?.key)?.bank?.name;
    return [this.host.title(), singer && words.ustVideo.singer(singer)].filter(Boolean).join("\n");
  }

  // The song's, or what it would be.
  now() {
    const { video, rows } = this.host.song();
    if (video) return video;
    const singers = rows.filter(isSung);
    return { portrait: true, source: (singers.find((r) => !r.mute) ?? singers[0])?.id ?? "", lyrics: true, picture: "", colour: localStorage.getItem(COLOUR_KEY) ?? COLOUR, text: this.usualText() };
  }

  set(change, step = "") {
    const { portrait, source, lyrics, picture, colour, text } = { ...this.now(), ...change }, song = this.host.song();
    const row = rowOf(song, "portrait"), singer = change.source === undefined ? null : row;
    this.host.edit([
      { op: "quickVideo", set: { portrait, source, lyrics, picture: picture ? fileProps(picture) : null, colour: colour || COLOUR, text } },
      // A title made while there is somebody is out of the way at once.
      ...(row && !rowOf(song, "title") && text.trim() ? [{ op: "clips", change: [["quickVideo-title-clip", OVER.title]] }] : []),
      ...(singer ? [{ op: "clips", change: singer.clips.map((c) => [c.id, { visualSource: source || null }]) }] : []),
    ], step);
  }

  refresh() {
    const { host } = this, song = host.song(), video = this.now(), w = words.ustVideo, character = characterIn(song);
    if (document.activeElement !== this.text) this.text.value = video.text;
    this.source.replaceChildren(new Option(w.all, ""), ...partsOf(song).map((r) => new Option(r.name, r.id)));
    this.source.value = video.source;
    this.lyrics.checked = video.lyrics;
    this.lyrics.disabled = !video.source;
    this.character.textContent = character?.name ?? w.pickCharacter;
    if (video.picture && !host.media.get(video.picture)?.picture) setFace(this.picture, "warning", nameOf(video.picture));
    else this.picture.textContent = video.picture ? nameOf(video.picture) : w.pickPicture;
    this.unpicture.hidden = !video.picture;
    this.colour.value = css(video.colour || COLOUR);
  }
}
