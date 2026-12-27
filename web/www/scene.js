// What a video shows of the song at a moment: its visual rows, one over
// another, moved by their effects. src/visual/VisualRenderer.cpp and
// SongOverlays.cpp, whose numbers these are, on a 2D canvas; for the page's
// preview and the Worker that writes the file. What is shown when is
// visuals.js's.

import { pixelsOf } from "./gif.js";
import { isBlinkingAt, mouthAt, placeOf } from "./portrait.js";
import { BANDS, levelsOf } from "./spectrum.js";
import { clamp, COLOUR, frameAt, motionAt, roundAt, seedOf, shownAt } from "./visuals.js";

export const FPS = 30;
export const sizeOf = (portrait) => (portrait ? [720, 1280] : [1280, 720]);
export const css = (argb) => `#${(argb || COLOUR).slice(-6).padStart(6, "0")}`;

const PINK = [255, 126, 182], ORANGE = [255, 160, 102], YELLOW = [255, 216, 102], GREEN = [142, 232, 154], CYAN = [111, 220, 242], VIOLET = [183, 155, 255];
const PARTS = [PINK, CYAN, YELLOW, VIOLET, GREEN, ORANGE];
const TINTS = { white: [255, 255, 255], pink: PINK, orange: ORANGE, yellow: YELLOW, green: GREEN, cyan: CYAN, violet: VIOLET };

const EDGE_FADE = 0.08;
// Left of the middle: more is seen of what is coming than of what has been.
const NOW_ACROSS = 0.34;

const rgba = ([r, g, b], a) => `rgba(${r}, ${g}, ${b}, ${a})`;
const BLACK = [0, 0, 0], WHITE = [255, 255, 255];

// ---------------------------------------------------------------- the tempo

// `changes`: (beat, BPM), from `bpm` on.
export function secondsAt({ bpm, changes }, beat) {
  let seconds = 0, at = 0, now = bpm;
  for (const [start, next] of changes) {
    if (start >= beat) break;
    seconds += ((start - at) * 60) / now;
    [at, now] = [start, next];
  }
  return seconds + ((beat - at) * 60) / now;
}
export function beatAt({ bpm, changes }, seconds) {
  let at = 0, now = bpm, left = seconds;
  for (const [start, next] of changes) {
    const lasts = ((start - at) * 60) / now;
    if (lasts > left) break;
    left -= lasts;
    [at, now] = [start, next];
  }
  return at + (left * now) / 60;
}

// ---------------------------------------------------------------- words

// The app says how tall a font is, from its highest to its lowest; a canvas
// how large its em is, which in a Japanese font is the same. The app's bold
// of one is Hiragino's W6, 600 as CSS counts, and its regular W3, 300.
// First the font JUCE takes for sans serif: on a Mac, an iPad and Windows.
const FAMILY = `"Lucida Grande", "Helvetica Neue", Verdana, Helvetica, Arial, "Hiragino Sans", "Hiragino Kaku Gothic ProN", "Yu Gothic UI", "Noto Sans CJK JP", "Noto Sans JP", sans-serif`;
const isLatin = (words) => /^[\x00-\xff]*$/.test(words);
const USUAL_OUTLINE = 0.5;

// The dark edge of words `height` tall. Up to the usual strength it only
// darkens, as wide on any words; over it it widens too, by their height, as a
// caption's does.
const edgeOf = (strength, height) => ({
  alpha: Math.min(1, strength <= USUAL_OUTLINE ? 1.1 * strength : 0.55 + 1.8 * (strength - USUAL_OUTLINE)),
  width: 11 + 0.4 * height * Math.max(0, strength - USUAL_OUTLINE),
});

// Whether this device has a font: a canvas says of none that it is missing,
// only draws another.
let measuring = null;
export function hasFont(font, g = (measuring ??= new OffscreenCanvas(1, 1).getContext("2d"))) {
  const wide = (family) => {
    g.font = `100px ${family}`;
    return g.measureText("mmmwwwiiilll 0123").width;
  };
  const name = `"${font.replace(/["\\]/g, "")}"`;
  return ["monospace", "serif", "sans-serif"].some((other) => wide(`${name}, ${other}`) !== wide(other));
}
// The weights a font has, as far as they can be seen: of those drawn alike, the
// one that says most. "" is the usual font, in two (TextFonts.cpp).
export function weightsOf(font) {
  if (!font || !hasFont(font)) return [400, 700];
  const canvas = new OffscreenCanvas(140, 60), g = canvas.getContext("2d", { willReadFrequently: true }), alike = new Map();
  for (let weight = 100; weight <= 900; weight += 100) {
    g.clearRect(0, 0, 140, 60);
    new Words(g, font, weight).fill(g, "Ag永", 4, 46, 44, "#000");
    const seen = g.getImageData(0, 0, 140, 60).data.reduce((sum, v, i) => (i % 4 === 3 ? (sum * 31 + v) >>> 0 : sum), 0);
    alike.set(seen, [...(alike.get(seen) ?? []), weight]);
  }
  return [...alike.values()].map((all) => [400, 700].find((w) => all.includes(w)) ?? (all[0] < 400 ? all.at(-1) : all[0]));
}

// Words in one font and weight; none: the usual ones.
class Words {
  constructor(g, font = "", weight = 700) {
    this.g = g;
    this.measured = new Map();
    // One this device has not is drawn as the usual one, in its two weights.
    if (font && hasFont(font, g)) {
      this.family = `"${font.replace(/["\\]/g, "")}", ${FAMILY}`;
      // The app counts Hiragino's W3 as 400 and W6 as 700.
      this.latin = this.other = /hiragino/i.test(font) && weight >= 400 && weight <= 800 ? weight - 100 : weight;
    } else {
      this.family = FAMILY;
      [this.latin, this.other] = weight > 550 ? [700, 600] : [400, 300];
    }
    g.font = `${this.latin} 100px ${this.family}`;
    const m = g.measureText("x");
    this.em = 100 / (m.fontBoundingBoxAscent + m.fontBoundingBoxDescent || 117);
    this.isNamed = this.family !== FAMILY;
  }
  font(words, height) { return this.isNamed || isLatin(words) ? `${this.latin} ${height * this.em}px ${this.family}` : `${this.other} ${height}px ${this.family}`; }
  // Its ink, from where it is put, 1 tall.
  ink(words) {
    let ink = this.measured.get(words);
    if (!ink) {
      this.g.font = this.font(words, 100);
      const m = this.g.measureText(words);
      this.measured.set(words, (ink = {
        left: -m.actualBoundingBoxLeft / 100, width: (m.actualBoundingBoxLeft + m.actualBoundingBoxRight) / 100,
        top: -m.actualBoundingBoxAscent / 100, bottom: m.actualBoundingBoxDescent / 100,
      }));
    }
    return ink;
  }
  edge(g, words, x, y, height, { alpha, width }, opacity = 1) {
    if (alpha <= 0) return;
    g.font = this.font(words, height);
    g.lineJoin = g.lineCap = "round";
    g.lineWidth = width;
    g.strokeStyle = rgba(BLACK, alpha * opacity);
    g.strokeText(words, x, y);
  }
  fill(g, words, x, y, height, colour) {
    g.font = this.font(words, height);
    g.fillStyle = colour;
    g.fillText(words, x, y);
  }

  // What words and their edge cast, down to the right: { image, x, y }, from
  // where they are put, CAST tall. Blurred small and drawn up to size, which a
  // blur does not show.
  cast(words, height, outline, strength) {
    const { alpha, width } = edgeOf(outline, height), edge = { alpha, width: (width * CAST) / height };
    const ink = this.ink(words), out = edge.width / 2, margin = 2 * CAST_BLUR;
    const x = Math.floor(ink.left * CAST - out) - margin, y = Math.floor(ink.top * CAST - out) - margin;
    const w = Math.ceil((ink.left + ink.width) * CAST + out) + margin - x, h = Math.ceil(ink.bottom * CAST + out) + margin - y;
    const shape = new OffscreenCanvas(w, h), image = new OffscreenCanvas(w, h), s = shape.getContext("2d"), g = image.getContext("2d");
    this.edge(s, words, -x, -y, CAST, edge);
    this.fill(s, words, -x, -y, CAST, "#000");
    // The shadow alone: what casts it is off to the side.
    g.shadowBlur = CAST_SPREAD * 2;
    g.shadowOffsetX = w + CAST_OFFSET;
    g.shadowOffsetY = CAST_OFFSET;
    // Twice in the upper half: a blur leaves a thin stroke's shadow faint
    // however dark it is drawn.
    for (const dark of [Math.min(1, 2 * strength), 2 * strength - 1]) {
      if (dark <= 0) continue;
      g.shadowColor = rgba(BLACK, dark);
      g.drawImage(shape, -w, 0);
    }
    return { image, x, y };
  }
}
// juce::DropShadow's blur of 5, ten passes over three pixels each, is a
// Gaussian's of CAST_SPREAD.
const CAST = 32, CAST_BLUR = 5, CAST_OFFSET = 2, CAST_SPREAD = 2.58;

// ---------------------------------------------------------------- the scene

// From visuals.js's sceneJob.
export class Scene {
  constructor(job) {
    Object.assign(this, job);
    [this.width, this.height] = sizeOf(this.portrait);
    this.layer = new OffscreenCanvas(this.width, this.height);
    this.piece = null; // for what is faded as one
    this.kept = new Map(); // what is worked out once of each hit; not on it, for a job is sent to a Worker
    this.fonts = new Map();
  }

  // Whether the sound showed in what was drawn last: it is to be drawn again
  // until it has died away.
  get isLoud() { return Boolean(this.levels?.some((l) => l > 0)); }

  get isEmpty() { return !this.layers.some((l) => l.drawn && l.hits.length); }

  // The first note just struck: what a still shows of it.
  still() {
    const roll = this.layers.find((l) => l.content === "roll" && l.hits.length)?.hits[0];
    const first = Math.min(...(roll ? this.#shown(roll).parts : []).map(({ part }) => part.notes[0]?.[0] ?? Infinity));
    return Number.isFinite(first) ? first + 0.5 : 0;
  }

  // Whose mouth a character has.
  #singerOf(hit) { return this.parts.find((p) => p.id === hit.look.source) ?? this.parts.find((p) => p.heard && p.mouths?.length); }

  // The beat of the first note a clip that shows notes, or who sings them, has
  // to show; null for any other, and with none.
  firstNote(id) {
    const layer = this.layers.find((l) => ["roll", "portrait"].includes(l.content) && l.hits.some((h) => h.id === id)), hit = layer?.hits.find((h) => h.id === id);
    if (!hit) return null;
    const parts = layer.content === "roll" ? this.#shown(hit).parts.map(({ part }) => part) : [this.#singerOf(hit)].filter(Boolean);
    let first = Infinity;
    for (const part of parts) for (const [start, end] of part.notes) if (end > hit.start && start < hit.end) first = Math.min(first, Math.max(start, hit.start));
    return Number.isFinite(first) ? first : null;
  }

  // Where in the frame the words or the character of a clip are, { x, y, width,
  // height }; null for any other, and for one that is not drawn.
  boundsOf(id) {
    for (const { content, hits } of this.layers) {
      const hit = hits.find((h) => h.id === id);
      if (!hit) continue;
      if (content === "portrait") return this.portraits.has(hit) ? placeOf(hit.look, this.portraits.get(hit), [this.width, this.height]) : null;
      if (content !== "text") return null;
      const words = this.#words(hit.look.font, hit.look.weight), edges = this.#lines(hit.look).map(([line, x, y, size]) => {
        const ink = words.ink(line);
        return [x + ink.left * size, y + ink.top * size, x + (ink.left + ink.width) * size, y + ink.bottom * size];
      });
      if (!edges.length) return null;
      const [left, top] = [0, 1].map((i) => Math.min(...edges.map((e) => e[i]))), [right, bottom] = [2, 3].map((i) => Math.max(...edges.map((e) => e[i])));
      return { x: left, y: top, width: right - left, height: bottom - top };
    }
    return null;
  }

  // `heard()`: the sound around the moment, for a spectrum: { mono, rate }, or
  // { levels } as they are, or null. `seconds`: where the beat is, for one who knows it better.
  draw(g, beat, heard = null, seconds = secondsAt(this.tempo, beat)) {
    this.levels = null;
    this.heard = heard;
    g.globalAlpha = 1;
    g.fillStyle = "#000";
    g.fillRect(0, 0, this.width, this.height);
    for (const layer of this.layers) if (layer.drawn) for (const hit of shownAt(layer.hits, beat)) this.#hit(g, layer.content, hit, beat, seconds);
    g.globalAlpha = 1;
  }

  #of(hit) {
    if (!this.kept.has(hit)) this.kept.set(hit, {});
    return this.kept.get(hit);
  }

  #words(font = "", weight = 700) {
    const key = `${weight} ${font}`;
    if (!this.fonts.has(key)) this.fonts.set(key, new Words(new OffscreenCanvas(1, 1).getContext("2d"), font, weight));
    return this.fonts.get(key);
  }

  #hit(g, content, hit, beat, seconds) {
    const { look } = hit, { width, height } = this;
    const motion = motionAt(look, roundAt(this.signatures, beat, look.interval), seedOf(Math.floor(seconds * FPS), hit.start));
    const picture = content === "pictures" ? this.pictures.get(hit.key) : null, figure = content === "portrait" ? this.portraits.get(hit) : null;
    if (motion.hidden || look.opacity <= 0 || !(picture || figure || ["roll", "spectrum", "text", "colour"].includes(content))) return;

    // Moved about its own middle. What lies over itself is faded as one piece.
    const standing = figure && placeOf(look, figure, [width, height]);
    const [x, y] = figure ? [standing.x + standing.width / 2, Math.min(standing.y + standing.height, height)] // from its feet, which are on the ground
      : content === "text" ? [width * look.across, height * look.position] : content === "roll" || content === "spectrum" ? [width / 2, height * look.position] : [width / 2, height / 2];
    const inPieces = look.opacity < 1 && ["roll", "spectrum", "text"].includes(content);
    let to = g;
    if (inPieces) {
      this.piece ??= new OffscreenCanvas(width, height);
      to = this.piece.getContext("2d");
      to.clearRect(0, 0, width, height);
    }
    to.save();
    if (!inPieces) to.globalAlpha = look.opacity;
    to.translate(x + motion.x, y + motion.y);
    to.rotate(motion.radians);
    to.scale(motion.scale, motion.scale);
    to.translate(-x, -y);
    if (picture) this.#picture(to, picture, hit, beat, seconds);
    else if (figure) this.#character(to, hit, figure, standing, beat, seconds);
    else if (content === "spectrum") this.#spectrum(to, look);
    else if (content === "roll") this.#roll(to, hit, beat);
    else if (content === "text") this.#text(to, hit);
    else {
      // Far over the frame, so that no effect shows an edge.
      to.fillStyle = css(look.colour);
      to.fillRect(-4000, -4000, width + 8000, height + 8000);
    }
    to.restore();
    if (inPieces) {
      g.globalAlpha = look.opacity;
      g.drawImage(this.piece, 0, 0);
    }
    if (motion.flash > 0) {
      g.globalAlpha = 1;
      g.fillStyle = rgba(WHITE, clamp(motion.flash * look.opacity, 0, 1));
      g.fillRect(0, 0, width, height);
    }
  }

  // Whole and in the middle, never larger than it is; or filling the frame,
  // cut where it is another shape.
  #picture(g, picture, hit, beat, seconds) {
    const { width, height } = this, fits = [width / picture.width, height / picture.height];
    const scale = hit.look.fit === "fill" ? Math.max(...fits) : Math.min(picture.fills ? Infinity : 1, ...fits), [w, h] = [picture.width * scale, picture.height * scale];
    if (picture.frames) {
      const i = frameAt(picture, hit.look, Math.max(0, beat - hit.start), Math.max(0, seconds - secondsAt(this.tempo, hit.start)));
      // A flipbook pixel for pixel: its dithers are drawn to be seen, not
      // smoothed into grey.
      g.imageSmoothingEnabled = !picture.fills;
      g.imageSmoothingQuality = "high";
      return g.drawImage(this.#frame(picture, i), (width - w) / 2, (height - h) / 2, w, h);
    }
    let shown = picture;
    // A photo made small once, and well, not anew each frame.
    if (scale < 1) {
      const kept = this.#of(hit);
      shown = kept.fitted;
      if (!shown) {
        shown = kept.fitted = new OffscreenCanvas(Math.max(1, Math.round(w)), Math.max(1, Math.round(h)));
        const s = shown.getContext("2d");
        s.imageSmoothingQuality = "high";
        s.drawImage(picture, 0, 0, shown.width, shown.height);
      }
    }
    g.drawImage(shown, (width - w) / 2, (height - h) / 2, w, h);
  }

  // With its mouth where whoever sings has it.
  #character(g, hit, figure, { x, y, width, height }, beat, seconds) {
    const singer = this.#singerOf(hit);
    const face = (isBlinkingAt(seconds) ? figure.faces.length / 2 : 0) + mouthAt(singer?.mouths ?? [], beat);
    const kept = this.#of(hit), image = (pixels, w, h) => new ImageData(pixels, w, h);
    if (!kept.canvas) {
      kept.canvas = new OffscreenCanvas(figure.width, figure.height);
      kept.canvas.getContext("2d").putImageData(image(figure.body, figure.width, figure.height), 0, 0);
    }
    if (kept.face !== face && figure.faces.length) {
      // In place of what is there, not over it: hair's soft edges are in both.
      const [left, top, right, bottom] = figure.moving;
      kept.canvas.getContext("2d").putImageData(image(figure.faces[face], right - left, bottom - top), left, top);
      kept.face = face;
    }
    g.imageSmoothingEnabled = true;
    g.imageSmoothingQuality = "high";
    g.drawImage(kept.canvas, x, y, width, height);
  }

  // The one frame last shown of each animation is kept as a canvas.
  #frame(animation, i) {
    const kept = this.#of(animation);
    if (kept.at === i) return kept.canvas;
    kept.canvas ??= new OffscreenCanvas(animation.width, animation.height);
    kept.canvas.getContext("2d").putImageData(new ImageData(pixelsOf(animation, i), animation.width, animation.height), 0, 0);
    kept.at = i;
    return kept.canvas;
  }

  // The parts a roll shows, and the pitches anywhere in its clip, so that it
  // stands still while it goes by.
  #shown(hit) {
    const kept = this.#of(hit);
    if (kept.shown) return kept.shown;
    const { source: id, tint } = hit.look, source = this.parts.find((p) => p.id === id) ?? null;
    const parts = this.parts.map((part, i) => ({ part, colour: TINTS[tint] ?? PARTS[i % PARTS.length] })).filter(({ part }) => (source ? part === source : part.heard));
    let lowest = 128, highest = -1;
    for (const { part } of parts)
      for (const [start, end, pitch] of part.notes)
        if (end > hit.start && start < hit.end) [lowest, highest] = [Math.min(lowest, pitch), Math.max(highest, pitch)];
    return (kept.shown = { source, parts, lowest, highest });
  }

  #roll(g, hit, now) {
    const { width, height } = this, { look } = hit, { source, parts, lowest, highest } = this.#shown(hit);
    if (highest < lowest) return;
    const band = look.size * height, across = look.beats || (this.portrait ? 4 : 8) * (source ? 1 : 2);
    const nowX = width * NOW_ACROSS, perBeat = width / across;
    // One part alone is drawn large, but a tune of three notes not as slabs.
    const row = Math.min(band / (highest - lowest + 3), Math.max(width, height) * 0.04);
    const centreY = look.position * height, centrePitch = (lowest + highest) / 2;
    const view = {
      now, row, perBeat,
      x: (beat) => nowX + (beat - now) * perBeat,
      y: (pitch) => centreY - (pitch - centrePitch) * row,
      first: now - nowX / perBeat,
      last: now + (width - nowX) / perBeat,
    };

    const line = g.createLinearGradient(0, centreY - band / 2, 0, centreY + band / 2);
    for (const [at, alpha] of [[0, 0], [0.2, 0.6], [0.8, 0.6], [1, 0]]) line.addColorStop(at, rgba(WHITE, alpha));
    g.fillStyle = line;
    g.fillRect(nowX - 1, centreY - band / 2, 2, band);

    // On a layer of its own, faded at the frame's sides all at once.
    const l = this.layer.getContext("2d");
    l.globalCompositeOperation = "source-over";
    l.clearRect(0, 0, width, height);
    for (const { part, colour } of parts) {
      const sung = part === source && part.lines.length > 0;
      this.#notes(l, view, part, colour, sung ? 0.7 : 1);
      if (sung) this.#line(l, view, part);
    }
    const fade = l.createLinearGradient(0, 0, width, 0);
    for (const [at, alpha] of [[0, 0], [EDGE_FADE, 1], [1 - EDGE_FADE, 1], [1, 0]]) fade.addColorStop(at, rgba(BLACK, alpha));
    l.globalCompositeOperation = "destination-in";
    l.fillStyle = fade;
    l.fillRect(0, 0, width, height);
    g.drawImage(this.layer, 0, 0);

    if (source && look.lyrics) this.#lyrics(g, view, source);
  }

  #notes(g, view, part, colour, strength) {
    const { now, row } = view, height = Math.max(3, row * 0.84);
    const shape = (x, y, w, h, r) => {
      g.beginPath();
      g.roundRect(x, y, w, h, r);
    };
    for (const [start, end, pitch, level] of part.notes) {
      if (start > view.last) break;
      if (end < view.first) continue;
      // Lit from its start to its end, and out over a moment after.
      const lit = now < start ? 0 : now < end ? 1 : Math.max(0, 1 - (now - end) / 0.35);
      const struck = lit > 0 ? Math.exp(-(now - start) * 5) : 0;
      const alpha = (now < start ? 0.85 : 0.45) * (0.6 + 0.4 * level) * strength;
      const x0 = view.x(start), long = view.x(end) - x0, out = 2 * struck;
      const [x, y] = [x0 - out, view.y(pitch) - height / 2 - out];
      const [w, h] = [Math.max(3, long - Math.min(2, long * 0.2)) + 2 * out, height + 2 * out], corner = Math.min(h / 2, 9);
      // A glow, a few widening coats of itself.
      if (lit > 0) {
        g.fillStyle = rgba(colour, lit * (0.1 + 0.08 * struck));
        for (let coat = 4; coat > 0; coat--) {
          const reach = coat * (2 + height * 0.1);
          shape(x - reach, y - reach, w + 2 * reach, h + 2 * reach, corner + reach);
          g.fill();
        }
      }
      shape(x - 0.75, y - 0.75, w + 1.5, h + 1.5, corner);
      g.lineWidth = 1.5;
      g.strokeStyle = rgba(BLACK, 0.3 * Math.max(alpha, lit));
      g.stroke();
      shape(x, y, w, h, corner);
      g.fillStyle = rgba(colour.map((c) => Math.round(c + (255 - c) * lit * 0.55)), alpha + (1 - alpha) * lit * strength);
      g.fill();
    }
  }

  #line(g, view, part) {
    const { now } = view, thick = clamp(view.row * 0.12, 2.5, 5);
    let at = null;
    g.beginPath();
    for (const points of part.lines) {
      if (points[0] > view.last || points.at(-2) < view.first) continue;
      for (let i = 0; i < points.length; i += 2) {
        const [x, y] = [view.x(points[i]), view.y(points[i + 1])];
        if (i) g.lineTo(x, y);
        else g.moveTo(x, y);
        if (points[i] <= now && points[i + 2] > now) {
          const t = (now - points[i]) / (points[i + 2] - points[i]);
          at = [view.x(now), view.y(points[i + 1] + (points[i + 3] - points[i + 1]) * t)];
        }
      }
    }
    g.lineJoin = g.lineCap = "round";
    for (const [colour, width] of [[rgba(BLACK, 0.5), thick + 4], ["#fff", thick]]) {
      g.strokeStyle = colour;
      g.lineWidth = width;
      g.stroke();
    }
    if (at)
      for (const [size, colour] of [[5, rgba(WHITE, 0.25)], [3.4, rgba(BLACK, 0.5)], [2.5, "#fff"]]) {
        g.beginPath();
        g.arc(...at, (thick * size) / 2, 0, 2 * Math.PI);
        g.fillStyle = colour;
        g.fill();
      }
  }

  #lyrics(g, view, part) {
    const height = clamp(view.row * 0.95, 20, 44), { width } = this, words = this.#words();
    let before = 0;
    for (const [start, end, pitch, , lyric] of part.notes) {
      if (start > view.last) break;
      // On the side the sung line does not come in from: over a note risen
      // to, under one fallen to.
      const over = before <= pitch;
      before = pitch;
      const x = view.x(start);
      if (x < 0 || !lyric) continue;
      const alpha = clamp(Math.min(x, width - x) / (EDGE_FADE * width), 0, 1) * (view.now < end ? 1 : 0.6);
      const y = view.y(pitch) + (over ? view.row * -0.5 - height * 0.25 : view.row * 0.5 + height * 0.95);
      words.edge(g, lyric, x + 2, y, height, edgeOf(USUAL_OUTLINE, height), alpha);
      words.fill(g, lyric, x + 2, y, height, rgba(WHITE, alpha));
    }
  }

  #spectrum(g, { position, size, style, tint }) {
    if (!this.levels) {
      const sound = this.heard?.();
      this.levels = sound?.levels ?? (sound ? levelsOf(sound.mono, sound.rate) : new Float32Array(BANDS));
    }
    const width = this.width * 0.88, height = size * this.height, left = (this.width - width) / 2, top = position * this.height - height / 2, bottom = top + height;
    // Fewer, wider bars where the frame is narrow.
    const each = this.portrait ? 2 : 1, bars = BANDS / each;
    const levelOf = (bar) => Math.max(...this.levels.subarray(bar * each, (bar + 1) * each));
    const fill = (alpha) => {
      if (tint !== "auto") return rgba(TINTS[tint], alpha);
      const spread = g.createLinearGradient(left, 0, left + width, 0);
      [PINK, VIOLET, CYAN].forEach((colour, i) => spread.addColorStop(i / 2, rgba(colour, alpha)));
      return spread;
    };

    if (style === "line") {
      const point = (bar) => {
        const b = clamp(bar, 0, bars - 1);
        return [left + (width * b) / (bars - 1), bottom - height * levelOf(b)];
      };
      // Curved through the points between each two bands.
      const trace = () => {
        g.beginPath();
        g.moveTo(...point(0));
        for (let bar = 1; bar < bars; bar++) {
          const [x, y] = point(bar), [nextX, nextY] = point(bar + 1);
          g.quadraticCurveTo(x, y, (x + nextX) / 2, (y + nextY) / 2);
        }
      };
      trace();
      g.lineTo(left + width, bottom);
      g.lineTo(left, bottom);
      g.closePath();
      g.fillStyle = fill(0.35);
      g.fill();
      g.lineJoin = g.lineCap = "round";
      trace();
      for (const [wide, colour] of [[7, rgba(BLACK, 0.4)], [4, fill(1)]]) {
        g.lineWidth = wide;
        g.strokeStyle = colour;
        g.stroke();
      }
      return;
    }

    const pitch = width / bars, wide = pitch * 0.62, shapes = new Path2D(), edges = new Path2D();
    for (let bar = 0; bar < bars; bar++) {
      // Never less than a dot: silence is a row of them.
      const tall = Math.max(wide, height * levelOf(bar)), x = left + pitch * (bar + 0.5) - wide / 2;
      const y = style === "mirror" ? top + height / 2 - tall / 2 : bottom - tall;
      shapes.roundRect(x, y, wide, tall, wide / 2);
      edges.roundRect(x - 1.5, y - 1.5, wide + 3, tall + 3, wide / 2 + 1.5);
    }
    g.fillStyle = rgba(BLACK, 0.35);
    g.fill(edges);
    g.fillStyle = fill(1);
    g.fill(shapes);
  }

  // Where each line of a text goes: [line, x, y, height].
  #lines({ text, font, weight, size: tall, position, across, align }) {
    const { width, height } = this, words = this.#words(font, weight), margin = width * 0.05;
    const lines = text.split(/\r\n|\r|\n/);
    if (lines.at(-1) === "") lines.pop();
    const seen = (line) => line.trim() !== "";
    // All of it smaller, rather than a long line off the frame's sides.
    const size = Math.min(tall * height, ...lines.filter(seen).map((l) => (width - 2 * margin) / words.ink(l).width));
    const top = position * height - (size * 1.2 * (lines.length - 1)) / 2 + size * 0.35;
    return lines.map((line, i) => {
      const { left, width: ink } = words.ink(line), drawn = ink * size;
      const from = align === "left" ? margin : align === "right" ? width - margin - drawn : (width - drawn) / 2;
      return [line, from + (across - 0.5) * width - left * size, top + i * size * 1.2, size];
    }).filter(([line]) => seen(line));
  }

  // All of each before the next, or a line's edge and shadow lie over the
  // words of the one above it.
  #text(g, hit) {
    const { look } = hit, words = this.#words(look.font, look.weight), lines = this.#lines(look);
    if (look.shadow > 0) {
      const kept = this.#of(hit);
      kept.casts ??= lines.map(([line, , , size]) => words.cast(line, size, look.outline, look.shadow));
      lines.forEach(([, x, y, size], i) => {
        const { image, x: left, y: top } = kept.casts[i], scale = size / CAST;
        g.drawImage(image, x + left * scale, y + top * scale, image.width * scale, image.height * scale);
      });
    }
    for (const line of lines) words.edge(g, ...line, edgeOf(look.outline, line[3]));
    for (const line of lines) words.fill(g, ...line, rgba(TINTS[look.tint] ?? WHITE, 1));
  }
}
