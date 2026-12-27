// The video of a song made from a .ust: its notes going by,
// who sings them, words and something behind. They are the app's Quick Video's
// rows (src/model/QuickVideo.cpp) and a title, so it opens there as the same.

import { placeOf } from "./faces.js";
import { referenceOf } from "./portraits.js";
import { fileProps } from "./sounds.js";
import { characterOf, COLOUR } from "./visuals.js";
import { newId } from "./draw.js";
import { words } from "./words.js";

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

const isSung = (r) => r.sings && r.clips.some((c) => r.patterns[c.pattern]?.notes.some((n) => n[4]));
const singerIn = (song) => {
  const singers = song.rows.filter(isSung);
  return singers.find((r) => !r.mute) ?? singers[0];
};

// The title and who sings, until something else is typed.
export function usualText(song, title, media) {
  const singer = media.get(singerIn(song)?.sounds[0]?.key)?.bank?.name;
  return [title, singer && words.ustVideo.singer(singer)].filter(Boolean).join("\n");
}

// The video's rows, made or changed by what is in `change`: { portrait, source,
// lyrics, picture, colour, text }. `text`: what they say when they are made.
export function videoOps(song, change, text) {
  const usual = { portrait: true, source: singerIn(song)?.id ?? "", lyrics: true, picture: "", colour: COLOUR, text };
  const { portrait, source, lyrics, picture, colour, text: said } = { ...(song.video ?? usual), ...change };
  return [
    { op: "quickVideo", set: { portrait, source, lyrics, picture: picture ? fileProps(picture) : null, colour: colour || COLOUR, text: said } },
    // A title made while there is somebody is out of the way at once.
    ...(rowOf(song, "portrait") && !rowOf(song, "title") && said.trim() ? [{ op: "clips", change: [["quickVideo-title-clip", OVER.title]] }] : []),
  ];
}
