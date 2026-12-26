// What the song's visual rows show at a moment, and how their effects move it:
// the rules of src/model/VisualSampler.cpp and of VisualRenderer.cpp's
// motionAt and VisualScene::build. No drawing: that is scene.js's.

import { fittedTo } from "./portrait.js";

const CONTENT = {
  "visual-sampler": "pictures", "visual-piano-roll": "roll", "visual-spectrum": "spectrum",
  "visual-text": "text", "visual-colour": "colour", "visual-portrait": "portrait",
};
export const contentOf = (row) => CONTENT[row.type];

export const clamp = (v, low, high) => Math.min(high, Math.max(low, v));

// ---------------------------------------------------------------- a clip's look

export const EFFECTS = ["none", "shake", "bounce", "zoom", "flash", "spin", "strobe", "wobble"];
export const INTERVALS = ["bar", "1/2", "1/4", "1/8"];
export const TINTS = ["auto", "white", "pink", "orange", "yellow", "green", "cyan", "violet"];
export const STYLES = ["bars", "mirror", "line"], ALIGNS = ["left", "centre", "right"], FITS = ["whole", "fill"];
export const RATES = ["1/16", "1/8", "1/4", "8fps", "12fps", "source"], PLAYS = ["loop", "once", "pingpong"];
export const COLOUR = "ff20202a";

// VisualLook::defaultPlaceOf: its middle down the frame and its height, of the
// frame's. Upright, clear of what a phone lays over a short video.
const PLACES = {
  roll: { upright: [0.47, 0.4], wide: [0.5, 0.5] },
  spectrum: { upright: [0.74, 0.1], wide: [0.86, 0.18] },
  text: { upright: [0.2, 0.06], wide: [0.14, 0.1] },
};
const SMALLEST = 0.02, MOST_BEATS = 64;
// A character's height, of the frame's: over 1, it is nearer and cut off.
const PORTRAIT_SIZE = 0.62, SMALLEST_PORTRAIT = 0.3, LARGEST_PORTRAIT = 2;

// Which character a clip shows, null for none chosen. A song is handed on, and
// those who draw them mostly forbid handing them on, so it has no more of one
// than this to know its file by.
export function characterOf(props) {
  const { portraitHash: hash = "", portraitPath: path = "", portraitFile: file = "", portraitName: name = "" } = props;
  return hash ? { hash, path, file, name, bytes: Number(props.portraitBytes) || 0, key: `${hash}\n${path}` } : null;
}

// A clip's properties, as the song has them, read as the app reads them: what
// is not there, or says nothing it knows, is at its default.
export function lookOf(content, props, portrait) {
  const unit = (key, usual) => (props[key] === undefined ? usual : clamp(parseFloat(props[key]) || 0, 0, 1));
  const among = (keys, key, usual) => (keys.includes(props[key]) ? props[key] : usual);
  const [position, size] = PLACES[content]?.[portrait ? "upright" : "wide"] ?? [0.5, 0.3];
  const effect = among(EFFECTS, "visualEffect", "none");
  return {
    effect,
    interval: among(INTERVALS, "visualInterval", effect === "strobe" ? "1/8" : "1/4"),
    amount: unit("amount", 0.5),
    opacity: unit("opacity", 1),
    position: unit("visualPosition", position),
    size: content === "portrait" ? clamp(parseFloat(props.visualSize ?? PORTRAIT_SIZE) || 0, SMALLEST_PORTRAIT, LARGEST_PORTRAIT) : Math.max(SMALLEST, unit("visualSize", size)),
    character: content === "portrait" ? characterOf(props) : null,
    across: unit("visualAcross", 0.5),
    tint: among(TINTS, "visualTint", "auto"),
    style: among(STYLES, "visualStyle", "bars"),
    align: among(ALIGNS, "visualAlign", "centre"),
    rate: among(RATES, "rate", "1/8"),
    play: among(PLAYS, "playMode", "loop"),
    fit: among(FITS, "visualFit", "whole"),
    source: props.visualSource ?? "",
    beats: clamp(parseInt(props.visualBeats, 10) || 0, 0, MOST_BEATS),
    lyrics: props.visualLyrics === undefined || !/^(0|false|no)?$/i.test(props.visualLyrics.trim()),
    text: props.visualText ?? "",
    font: props.visualFont ?? "",
    weight: clamp(parseInt(props.visualWeight ?? 700, 10) || 0, 100, 900),
    outline: unit("visualOutline", 0.5),
    shadow: unit("visualShadow", 0),
    colour: props.visualColour || COLOUR,
  };
}

// ---------------------------------------------------------------- the effects

// How far into which round of `interval` a beat is, { index, phase }: the
// rounds begin again at every bar line, and the bars at every change of
// signature (effectRoundAt). `signatures`: [beat, numerator, denominator].
export function roundAt(signatures, beat, interval) {
  // A frame on the beat can come out of the tempo a hair before it, which
  // would be the end of the round before.
  const HAIR = 1e-6;
  beat = Math.max(0, beat) + HAIR;
  let before = 0, from = 0, bar = 4; // rounds in the stretches gone by; 4/4 until the first change
  const within = (until) => {
    const length = { bar, "1/2": 2, "1/4": 1, "1/8": 0.5 }[interval], roundsIn = (beats) => Math.ceil(beats / length - HAIR);
    if (beat >= until) {
      const bars = Math.floor((until - from) / bar + HAIR);
      before += bars * roundsIn(bar) + Math.max(0, roundsIn(until - from - bars * bar));
      return null;
    }
    const bars = Math.floor((beat - from) / bar), barStart = from + bars * bar;
    const rounds = Math.floor((beat - barStart) / length), start = barStart + rounds * length;
    const end = Math.min(start + length, barStart + bar, until);
    return { index: before + bars * roundsIn(bar) + rounds, phase: clamp((beat - HAIR - start) / Math.max(HAIR, end - start), 0, 1) };
  };
  for (const [at, numerator, denominator] of signatures) {
    if (at > from) {
      const found = within(at);
      if (found) return found;
      from = at;
    }
    bar = (numerator * 4) / denominator;
  }
  return within(Infinity);
}

// -1 to 1 for a whole number: which way a shake throws the picture, the same
// for the same frame of the same song.
function jitter(n) {
  n ^= n >>> 16;
  n = Math.imul(n, 0x7feb352d);
  n ^= n >>> 15;
  n = Math.imul(n, 0x846ca68b);
  n ^= n >>> 16;
  return (n & 0xffff) / 32767.5 - 1;
}
// What a shake's direction is drawn from: two clips up at once shake apart.
export const seedOf = (frame, startBeat) => (Math.imul(frame, 2654435761) + Math.trunc(startBeat * 97)) >>> 0;

// juce::roundToInt: a half goes to the even one.
const roundToEven = (v) => (Math.abs(v % 1) === 0.5 ? 2 * Math.round(v / 2) : Math.round(v));

// What an effect does to a picture at a moment of a round, in the frame's
// pixels; `radians` clockwise, `flash` white over the frame.
export function motionAt({ effect, amount }, { index, phase }, seed) {
  const motion = { x: 0, y: 0, scale: 1, radians: 0, flash: 0, hidden: false };
  // Everything hits as the round starts and is over as the next does: the
  // power says how much sooner it seems to be.
  const settling = (power) => (1 - phase) ** power;
  if (effect === "shake") {
    const reach = (6 + 60 * amount) * settling(2), angle = jitter(seed) * Math.PI;
    motion.x = reach * Math.cos(angle);
    motion.y = reach * Math.sin(angle);
  } else if (effect === "bounce") motion.y = -Math.sin(Math.PI * phase) * (20 + 140 * amount);
  else if (effect === "zoom") motion.scale = 1 + (0.1 + 0.6 * amount) * settling(3);
  else if (effect === "flash") motion.flash = (0.3 + 0.7 * amount) * settling(5);
  else if (effect === "spin") {
    // A quarter, a half, one or two whole turns a round, on from the rounds
    // before, so that it is square to the frame again on the beat.
    const turns = 2 ** clamp(roundToEven((amount - 0.5) * 4), -2, 1);
    motion.radians = (((index + phase) * turns) % 1) * 2 * Math.PI;
  } else if (effect === "strobe") motion.hidden = Math.floor(phase * (amount > 0.5 ? 4 : 2)) % 2 !== 0;
  else if (effect === "wobble") motion.radians = Math.cos(2 * Math.PI * phase) * (0.05 + 0.35 * amount);
  return motion;
}

// Which frame of an animation is up, `beats` and `seconds` after its clip
// begins. `delays`: how long each stays; empty where it does not say.
export function frameAt({ frames: { length: count }, delays }, { rate, play }, beats, seconds) {
  if (count <= 1) return 0;
  let step;
  if (rate === "source" && delays.length) {
    const total = delays.reduce((a, b) => a + b, 0), loops = Math.floor(seconds / total);
    let left = seconds - loops * total, i = 0;
    while (i + 1 < count && left >= delays[i]) left -= delays[i++];
    step = loops * count + i;
  } else step = Math.floor({ "1/16": beats * 4, "1/8": beats * 2, "1/4": beats, "8fps": seconds * 8 }[rate] ?? seconds * 12);
  step = Math.max(0, step);
  if (play === "loop") return step % count;
  if (play === "once") return Math.min(step, count - 1);
  const phase = step % (2 * (count - 1));
  return phase < count ? phase : 2 * (count - 1) - phase;
}

// ---------------------------------------------------------------- the layers

// Past the song's end, in beats, for the rows of a video made in one go: its
// last picture stays while the sound rings out.
const OUTLASTS = 64;

// The visual rows from the back to the front, which is from the bottom row up:
// [{ content, drawn, hits: [{ id, start, end, key, look }] }]. They answer to each
// other's solo alone.
export function layersOf(song) {
  const rows = song.rows.filter(contentOf), anySolo = rows.some((r) => r.solo);
  return rows.toReversed().map((r) => {
    const content = contentOf(r);
    const hits = r.clips.map((c) => {
      const end = c.start + c.length;
      return { id: c.id, start: c.start, end: r.quickVideo && end >= song.length - 1e-6 ? end + OUTLASTS : end, key: c.key, look: lookOf(content, c.look, song.portrait) };
    });
    return { content, drawn: !r.mute && (!anySolo || r.solo), hits: hits.sort((a, b) => a.start - b.start) };
  });
}
export const shownAt = (hits, beat) => hits.filter((h) => h.start <= beat && beat < h.end);

// The song with the rows `video` would give it (web/src/video.rs's put), to
// show it before it is made.
export function withVideo(song, video) {
  const length = song.length || (song.bars[0]?.[1] ?? 4);
  // A character the app put in one stays, for as long as the song is.
  const rows = song.rows.filter((r) => !r.quickVideo || contentOf(r) === "portrait").map((r) =>
    r.quickVideo && r.clips.length ? { ...r, clips: r.clips.with(-1, { ...r.clips.at(-1), length: Math.max(r.clips.at(-1).length, length - r.clips.at(-1).start) }) } : r);
  const row = (type, look, key = "") => ({ type, quickVideo: "new", clips: [{ start: 0, length, key, look }] });
  const front = [row("visual-piano-roll", { visualSource: video.source, visualLyrics: video.lyrics ? "1" : "0" })];
  if (video.text.trim()) front.unshift(row("visual-text", { visualText: video.text }));
  const first = rows.findIndex(contentOf), at = first < 0 ? rows.length : first;
  const back = video.picture ? row("visual-sampler", { visualFit: "fill" }, video.picture) : row("visual-colour", { visualColour: video.colour });
  return { ...song, length, portrait: video.portrait, rows: [...rows.slice(0, at), ...front, ...rows.slice(at), back] };
}

// The song with one clip of a visual row alone, to see its look by
// (VisualClipPanel::buildOverlayPreview): { song, from, seconds }, from where
// and for how long to go round. A picture for a bar at 120, so that every
// interval comes round as it does on a song's beat; the others where they are.
const BEHIND_WORDS = "ff74747e"; // over black an edge and a shadow could be turned all the way with nothing to see
export function withOnly(song, row, clip) {
  const isPicture = contentOf(row) === "pictures", alone = isPicture ? { ...clip, start: 0, length: 1e9 } : clip;
  const rows = [{ ...row, mute: false, solo: false, quickVideo: "", clips: [alone] }];
  if (contentOf(row) === "text") rows.push({ type: "visual-colour", clips: [{ start: clip.start, length: clip.length, key: "", look: { visualColour: BEHIND_WORDS } }] });
  return { song: { ...song, rows, ...(isPicture && { bpm: 120, tempoChanges: [], signatures: [] }) }, from: alone.start, seconds: isPicture ? 2 : 4 };
}

// What scene.js draws from, for the page and, sent to it, for the Worker that
// writes the file. `parts(sources)`: web/src/video.rs's; `pictureOf(key)`: an
// ImageBitmap or gif.js's animation, or nothing while it is not here;
// `characterIn(character)`, portrait.js's picture, likewise.
export function sceneJob(song, parts, pictureOf, characterIn = () => null) {
  const layers = layersOf(song), hits = (content) => layers.filter((l) => l.drawn && l.content === content).flatMap((l) => l.hits);
  const rolls = hits("roll"), sources = [...new Set(rolls.map((h) => h.look.source).filter(Boolean))];
  const height = song.portrait ? 1280 : 720;
  const portraits = new Map(hits("portrait").map((h) => [h, h.look.character && characterIn(h.look.character)]).filter(([, p]) => p).map(([h, p]) => [h, fittedTo(p, Math.round(h.look.size * height))]));
  const first = song.tempoChanges[0]?.[0] === 0 ? song.tempoChanges[0][1] : song.bpm;
  return {
    portrait: song.portrait,
    layers,
    parts: rolls.length || portraits.size ? parts(sources, portraits.size > 0) : [],
    portraits,
    pictures: new Map(hits("pictures").map((h) => [h.key, pictureOf(h.key)]).filter(([, picture]) => picture)),
    tempo: { bpm: first, changes: song.tempoChanges.filter(([beat]) => beat > 0) },
    signatures: song.signatures,
  };
}
