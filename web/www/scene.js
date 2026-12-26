// What a video shows of the song at a moment: a picture or a colour, the notes
// going by with the pitch they are sung at, their lyrics, and a title.
// src/visual/VisualRenderer.cpp and SongOverlays.cpp, whose numbers these are,
// on a 2D canvas; for the page's preview and the Worker that writes the file.

export const FPS = 30;
export const sizeOf = (portrait) => (portrait ? [720, 1280] : [1280, 720]);
export const COLOUR = "ff20202a";
export const css = (argb) => `#${(argb || COLOUR).slice(-6)}`;

const PINK = [255, 126, 182], ORANGE = [255, 160, 102], YELLOW = [255, 216, 102], GREEN = [142, 232, 154], CYAN = [111, 220, 242], VIOLET = [183, 155, 255];
const PARTS = [PINK, CYAN, YELLOW, VIOLET, GREEN, ORANGE];
const TINTS = { white: [255, 255, 255], pink: PINK, orange: ORANGE, yellow: YELLOW, green: GREEN, cyan: CYAN, violet: VIOLET };
// Where each goes in the frame: its middle and its height, of the frame's.
const ROLL = { true: [0.47, 0.4], false: [0.5, 0.5] }, TITLE = { true: [0.2, 0.06], false: [0.14, 0.1] };

const EDGE_FADE = 0.08;
// Left of the middle: more is seen of what is coming than of what has been.
const NOW_ACROSS = 0.34;

const rgba = ([r, g, b], a) => `rgba(${r}, ${g}, ${b}, ${a})`;
const clamp = (v, low, high) => Math.min(high, Math.max(low, v));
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
// of one is Hiragino's W6, 600 as CSS counts.
const FAMILY = `"Helvetica Neue", Helvetica, Arial, "Hiragino Sans", "Hiragino Kaku Gothic ProN", "Yu Gothic UI", "Noto Sans CJK JP", "Noto Sans JP", sans-serif`;
const isLatin = (words) => /^[\x00-\xff]*$/.test(words);

class Words {
  constructor(g) {
    this.g = g;
    this.measured = new Map();
    g.font = `700 100px ${FAMILY}`;
    const m = g.measureText("x");
    this.em = 100 / (m.fontBoundingBoxAscent + m.fontBoundingBoxDescent || 117);
  }
  font(words, height) { return isLatin(words) ? `700 ${height * this.em}px ${FAMILY}` : `600 ${height}px ${FAMILY}`; }
  // Its ink, from where it is put, 1 tall.
  ink(words) {
    let ink = this.measured.get(words);
    if (!ink) {
      this.g.font = this.font(words, 100);
      const m = this.g.measureText(words);
      this.measured.set(words, (ink = { left: -m.actualBoundingBoxLeft / 100, width: (m.actualBoundingBoxLeft + m.actualBoundingBoxRight) / 100 }));
    }
    return ink;
  }
  edge(g, words, x, y, height, alpha = 1) {
    g.font = this.font(words, height);
    g.lineJoin = g.lineCap = "round";
    g.lineWidth = 11;
    g.strokeStyle = rgba(BLACK, 0.55 * alpha);
    g.strokeText(words, x, y);
  }
  fill(g, words, x, y, height, colour) {
    g.font = this.font(words, height);
    g.fillStyle = colour;
    g.fillText(words, x, y);
  }
}

// ---------------------------------------------------------------- the scene

// `parts`: web/src/video.rs's. `video`: the song's, as the view has it.
export class Scene {
  constructor({ video, parts, tempo, picture }) {
    Object.assign(this, { video, parts, tempo, picture });
    [this.width, this.height] = sizeOf(video.portrait);
    this.behind = null; // the picture, at the frame's size
    this.layer = new OffscreenCanvas(this.width, this.height);
    this.source = parts.find((p) => p.id === video.source) ?? null;
    this.shown = parts.map((part, i) => ({ part, colour: TINTS[video.roll?.tint] ?? PARTS[i % PARTS.length] })).filter(({ part }) => (this.source ? part === this.source : part.heard));
    const pitches = this.shown.flatMap(({ part }) => part.notes.map((n) => n[2]));
    this.lowest = pitches.reduce((a, b) => Math.min(a, b), 128);
    this.highest = pitches.reduce((a, b) => Math.max(a, b), -1);
    this.words = null;
  }

  // The first note just struck: what a still shows of it.
  still() {
    const first = Math.min(...this.shown.map(({ part }) => part.notes[0]?.[0] ?? Infinity));
    return Number.isFinite(first) ? first + 0.5 : 0;
  }

  draw(g, beat) {
    this.words ??= new Words(new OffscreenCanvas(1, 1).getContext("2d"));
    g.globalAlpha = 1;
    this.#background(g);
    if (this.highest >= this.lowest) this.#roll(g, beat);
    this.#title(g);
  }

  #background(g) {
    const { width, height, picture } = this;
    if (!picture) {
      g.fillStyle = css(this.video.colour);
      return g.fillRect(0, 0, width, height);
    }
    if (!this.behind) {
      this.behind = new OffscreenCanvas(width, height);
      const b = this.behind.getContext("2d"), scale = Math.max(width / picture.width, height / picture.height);
      b.fillStyle = "#000"; // under one with holes
      b.fillRect(0, 0, width, height);
      b.imageSmoothingQuality = "high";
      b.drawImage(picture, (width - picture.width * scale) / 2, (height - picture.height * scale) / 2, picture.width * scale, picture.height * scale);
    }
    g.drawImage(this.behind, 0, 0);
  }

  #place(look, usual) {
    const [position, size] = usual[this.video.portrait];
    return [look?.position ?? position, look?.size ?? size];
  }

  #roll(g, now) {
    const { width, height, source } = this, look = this.video.roll;
    const [position, size] = this.#place(look, ROLL), band = size * height;
    const across = look?.beats > 0 ? look.beats : (this.video.portrait ? 4 : 8) * (source ? 1 : 2);
    const nowX = width * NOW_ACROSS, perBeat = width / across;
    // One part alone is drawn large, but a tune of three notes not as slabs.
    const row = Math.min(band / (this.highest - this.lowest + 3), Math.max(width, height) * 0.04);
    const centreY = position * height, centrePitch = (this.lowest + this.highest) / 2;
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
    for (const { part, colour } of this.shown) {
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

    if (source && this.video.lyrics) this.#lyrics(g, view, source);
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
    const height = clamp(view.row * 0.95, 20, 44), { width } = this;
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
      this.words.edge(g, lyric, x + 2, y, height, alpha);
      this.words.fill(g, lyric, x + 2, y, height, rgba(WHITE, alpha));
    }
  }

  #title(g) {
    const lines = (this.video.text ?? "").replace(/\s+$/, "").split("\n");
    const { width, height, words } = this, [position, tall] = this.#place(this.video.title, TITLE);
    // All of it smaller, rather than a long line off the frame's sides.
    const size = Math.min(tall * height, ...lines.filter((l) => l.trim()).map((l) => (width * 0.9) / words.ink(l).width));
    let y = position * height - (size * 1.2 * (lines.length - 1)) / 2 + size * 0.35;
    const placed = lines.map((line) => {
      const { left, width: ink } = words.ink(line), at = [line, (width - ink * size) / 2 - left * size, y, size];
      y += size * 1.2;
      return at;
    }).filter(([line]) => line.trim());
    for (const line of placed) words.edge(g, ...line);
    for (const line of placed) words.fill(g, ...line, rgba(TINTS[this.video.title?.tint] ?? WHITE, 1));
  }
}
