// An animated GIF, every frame as it is seen: what an earlier one left, what
// is clear and what a part of it draws put together (src/visual/GifDecoder.cpp).
// A browser shows a GIF but hands out only its first frame, and the one that
// can do more (ImageDecoder) is not in all of them.
// A flipbook the app drew is one too, with the drawing in it beside its
// frames, which are the same pictures (src/visual/Flipbook.cpp).

import { unzip } from "./zip.js";

const MOST_SIDE = 8192;
// What its frames may take together: past this it is kept as far as it got.
const MOST_BYTES = 512 << 20;
const text = (bytes, at, n) => String.fromCharCode(...bytes.subarray(at, at + n));

class Reader {
  constructor(bytes) { Object.assign(this, { bytes, at: 0 }); }
  byte() { return this.at < this.bytes.length ? this.bytes[this.at++] : -1; }
  word() {
    const low = this.byte(), high = this.byte();
    return low < 0 || high < 0 ? -1 : low | (high << 8);
  }
  // A run of blocks, each after its length, up to one of none.
  blocks() {
    const from = this.at;
    let size = 0, n;
    while ((n = this.byte()) > 0 && this.at + n <= this.bytes.length) (size += n), (this.at += n);
    const out = new Uint8Array(size), end = this.at;
    for (let at = from, to = 0; to < size; at += n + 1, to += n) out.set(this.bytes.subarray(at + 1, at + 1 + (n = this.bytes[at])), to);
    this.at = end;
    return out;
  }
  // Colours as a canvas has them in memory: red first, opaque.
  colours(count) {
    return Uint32Array.from({ length: 256 }, (_, i) => {
      if (i >= count) return 0xff000000;
      const [r, g, b] = [this.byte(), this.byte(), this.byte()].map((v) => Math.max(0, v));
      return (0xff000000 | (b << 16) | (g << 8) | r) >>> 0;
    });
  }
}

// `count` indices; 0 past where the stream ends or breaks.
function unpack(stream, least, count) {
  const out = new Uint8Array(count);
  if (least < 2 || least > 8) return out;
  const clear = 1 << least, end = clear + 1;
  const before = new Int16Array(4096), last = new Uint8Array(4096), stack = new Uint8Array(4097);
  for (let i = 0; i < clear; i++) last[i] = i;
  let size = least + 1, next = end + 1, previous = -1, first = 0, bits = 0, held = 0, from = 0, at = 0;
  while (at < count) {
    while (held < size && from < stream.length) (bits |= stream[from++] << held), (held += 8);
    if (held < size) break;
    const code = bits & ((1 << size) - 1);
    bits >>>= size;
    held -= size;
    if (code === clear) {
      [size, next, previous] = [least + 1, end + 1, -1];
      continue;
    }
    if (code === end) break;
    if (previous < 0) {
      if (code >= clear) break;
      out[at++] = first = previous = code;
      continue;
    }
    let now = code, depth = 0;
    if (code >= next) {
      // The one being made right now.
      if (code > next) break;
      stack[depth++] = first;
      now = previous;
    }
    while (now >= clear && depth < 4096) (stack[depth++] = last[now]), (now = before[now]);
    stack[depth++] = first = now;
    while (depth > 0 && at < count) out[at++] = stack[--depth];
    if (next < 4096) {
      before[next] = previous;
      last[next++] = first;
      if (next === 1 << size && size < 12) size++;
    }
    previous = code;
  }
  return out;
}

// A byte a pixel where the frame has few enough colours, which all but always
// is so: { pixels, colours }, or { pixels } of whole ones.
function packed(canvas) {
  const pixels = new Uint8Array(canvas.length), colours = new Uint32Array(256), known = new Map();
  let was = canvas[0] ^ 1, index = 0;
  for (let i = 0; i < canvas.length; i++) {
    const colour = canvas[i];
    if (colour !== was) {
      was = colour;
      index = known.get(colour);
      if (index === undefined) {
        if (known.size === 256) return { pixels: canvas.slice() };
        known.set(colour, (index = known.size));
        colours[index] = colour;
      }
    }
    pixels[i] = index;
  }
  return { pixels, colours };
}

// One frame at a time, each { pixels, colours, delay } (seconds); returns
// { width, height, drawing }, a flipbook's own, zipped, or null. Nothing for
// what is no GIF; one cut short has the frames before.
export function* framesOf(bytes) {
  const r = new Reader(bytes);
  if (bytes.length < 13 || text(bytes, 0, 4) !== "GIF8") return null;
  r.at = 6;
  const width = r.word(), height = r.word(), flags = r.byte();
  r.at += 2;
  if (!(width > 0 && height > 0 && width <= MOST_SIDE && height <= MOST_SIDE)) return null;
  const shared = flags & 0x80 ? r.colours(2 << (flags & 7)) : null;
  let canvas = new Uint32Array(width * height), saved = null, delay = 0, none = -1, disposal = 0, drawing = null, isFirst = true;
  yield { width, height };
  for (;;) {
    const block = r.byte();
    if (block === 0x21) {
      const label = r.byte();
      if (label === 0xf9) {
        const length = r.byte(), about = r.byte();
        delay = r.word();
        const index = r.byte();
        r.at += Math.max(0, length - 4);
        r.blocks();
        disposal = (about >> 2) & 7;
        none = about & 1 ? index : -1;
      } else {
        const isDrawing = isFirst && label === 0xff && /^CARVEFLP[12]\.0$/.test(text(bytes, r.at + 1, 11));
        if (isDrawing) r.at += 12;
        const found = r.blocks();
        if (isDrawing) drawing = found;
      }
      continue;
    }
    if (block !== 0x2c) break;
    isFirst = false;
    const left = r.word(), top = r.word(), w = r.word(), h = r.word(), about = r.byte();
    if (h < 0 || about < 0) break;
    const colours = about & 0x80 ? r.colours(2 << (about & 7)) : shared;
    if (!colours) break;
    const least = r.byte(), stream = r.blocks();
    if (!w || !h) continue;
    if (w > MOST_SIDE || h > MOST_SIDE) break;
    // Interlaced: every eighth row, those between, every fourth, the rest.
    const rows = about & 0x40 ? [[0, 8], [4, 8], [2, 4], [1, 2]].flatMap(([from, step]) => Array.from({ length: Math.max(0, Math.ceil((h - from) / step)) }, (_, i) => from + i * step)) : Array.from({ length: h }, (_, i) => i);
    // As far as its last row on the canvas.
    const count = rows.findLastIndex((y) => top + y < height) + 1, drawn = unpack(stream, least, w * count);
    if (disposal === 3) saved = canvas.slice();
    const right = Math.min(w, width - left);
    for (let i = 0; i < count; i++) {
      const y = top + rows[i];
      if (y >= height) continue;
      for (let x = 0, from = i * w, to = y * width + left; x < right; x++, from++, to++) if (drawn[from] !== none) canvas[to] = colours[drawn[from]];
    }
    // As browsers do: under two hundredths is a tenth of a second.
    yield { ...packed(canvas), delay: delay < 2 ? 0.1 : delay / 100 };
    if (disposal === 2) for (let y = top; y < Math.min(height, top + h); y++) canvas.fill(0, y * width + Math.min(left, width), y * width + Math.min(width, left + w));
    else if (disposal === 3 && saved) [canvas, saved] = [saved, null];
    [delay, none, disposal] = [0, -1, 0];
  }
  return drawing;
}

// → { width, height, frames, delays, fills }, or null. `delays` is empty where
// it says nothing of its speed. `fills`: a flipbook, which is drawn small to
// fill the video. The page goes on meanwhile.
export async function readGif(bytes) {
  const all = framesOf(bytes), size = all.next();
  if (size.done) return null;
  const frames = [], delays = [];
  let drawing = null, taken = 0, since = performance.now();
  for (;;) {
    const { value, done } = all.next();
    if (done) {
      drawing = value;
      break;
    }
    const { delay, ...frame } = value;
    taken += frame.pixels.byteLength;
    if (taken > MOST_BYTES) break;
    frames.push(frame);
    delays.push(delay);
    if (performance.now() - since > 30) {
      await new Promise((resolve) => setTimeout(resolve));
      since = performance.now();
    }
  }
  if (!frames.length) return null;
  const out = { ...size.value, frames, delays: frames.length > 1 ? delays : [], fills: Boolean(drawing) };
  if (drawing) {
    // The hundredths its frames are held are rounded, and say something even
    // where nobody chose a speed: the drawing has it.
    const rate = await rateOf(drawing).catch(() => 0);
    out.delays = rate && frames.length > 1 ? frames.map(() => 1 / rate) : [];
  }
  return out;
}
async function rateOf(drawing) {
  const file = (await unzip(new Blob([drawing]))).find((f) => f.path === "flipbook.xml");
  const rate = Number(/<FLIPBOOK\b[^>]*\bfps="(\d+)"/.exec(new TextDecoder().decode(await file.bytes()))?.[1]);
  return rate >= 1 && rate <= 60 ? rate : 0;
}

// One of its frames as a canvas's pixels.
export function pixelsOf({ frames }, i) {
  const { pixels, colours } = frames[i];
  return new Uint8ClampedArray((colours ? Uint32Array.from(pixels, (p) => colours[p]) : pixels.slice()).buffer);
}
