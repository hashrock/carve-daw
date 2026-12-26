// How loud the sound around a moment is, low to high, as a video draws it:
// src/visual/Spectrum.cpp, whose numbers these are. From the samples alone, so
// a frame looks the same whichever was drawn before it.

export const BANDS = 64;
export const NEEDED = 15360; // samples: a window, and the frames before it that the bars fall back from
export const WINDOW = 4096;
const LOW = 40, HIGH = 16000, FRAMES = 30, FALL = 0.14;
// A finished mix, whose highs are far quieter than its lows, lifted by the
// tilt until it stands about level.
const FLOOR = -58, CEILING = -14, TILT = 3.5;

// Half as long as the window: its real samples taken by twos as complex ones.
const HALF = WINDOW / 2, BITS = Math.log2(HALF);
const hann = Float64Array.from({ length: WINDOW }, (_, i) => 0.5 - 0.5 * Math.cos((2 * Math.PI * i) / WINDOW));
const cos = Float64Array.from({ length: HALF }, (_, i) => Math.cos((2 * Math.PI * i) / WINDOW));
const sin = Float64Array.from({ length: HALF }, (_, i) => Math.sin((2 * Math.PI * i) / WINDOW));
const order = Uint16Array.from({ length: HALF }, (_, i) => {
  let out = 0;
  for (let b = 0; b < BITS; b++) out |= ((i >> b) & 1) << (BITS - 1 - b);
  return out;
});
const re = new Float64Array(HALF), im = new Float64Array(HALF), magnitudes = new Float64Array(HALF);

// The magnitude of each bin of `samples` from `start` on.
function transform(samples, start) {
  for (let i = 0; i < HALF; i++) {
    const to = order[i];
    re[to] = samples[start + 2 * i] * hann[2 * i];
    im[to] = samples[start + 2 * i + 1] * hann[2 * i + 1];
  }
  for (let size = 2; size <= HALF; size *= 2) {
    const half = size / 2, step = WINDOW / size;
    for (let from = 0; from < HALF; from += size)
      for (let k = 0; k < half; k++) {
        const c = cos[k * step], s = sin[k * step], a = from + k, b = a + half;
        const x = re[b] * c + im[b] * s, y = im[b] * c - re[b] * s;
        (re[b] = re[a] - x), (im[b] = im[a] - y), (re[a] += x), (im[a] += y);
      }
  }
  for (let k = 0; k < HALF; k++) {
    const m = (HALF - k) % HALF;
    const evenR = (re[k] + re[m]) / 2, evenI = (im[k] - im[m]) / 2, oddR = (im[k] + im[m]) / 2, oddI = (re[m] - re[k]) / 2;
    magnitudes[k] = Math.hypot(evenR + oddR * cos[k] + oddI * sin[k], evenI + oddI * cos[k] - oddR * sin[k]);
  }
  return magnitudes;
}

function bandsOf(samples, start, rate, out) {
  const bins = transform(samples, start), last = HALF - 1, octaves = Math.log2(HIGH / LOW);
  out.fill(0);
  for (let band = 0; band < BANDS; band++) {
    const lowHz = LOW * 2 ** ((octaves * band) / BANDS), highHz = LOW * 2 ** ((octaves * (band + 1)) / BANDS);
    const low = (lowHz * WINDOW) / rate, high = (highHz * WINDOW) / rate;
    if (low >= last) break;
    // The loudest thing in the band; between two bins, down low where a band
    // is narrower than one.
    const middle = (low + high) / 2, b = Math.min(last - 1, Math.floor(middle)), t = Math.min(1, middle - b);
    let loudest = bins[b] * (1 - t) + bins[b + 1] * t;
    for (let i = Math.ceil(low); i < high && i <= last; i++) loudest = Math.max(loudest, bins[i]);
    // A full-scale sine reads 0 dB: the window halves it.
    const db = Math.max(-120, 20 * Math.log10((loudest * 4) / WINDOW)) + TILT * Math.log2(Math.sqrt(lowHz * highHz) / 1000);
    out[band] = Math.min(1, Math.max(0, (db - FLOOR) / (CEILING - FLOOR)));
  }
  return out;
}

// Each 0 to 1, at the end of `mono`.
export function levelsOf(mono, rate) {
  const levels = new Float32Array(BANDS), then = new Float32Array(BANDS), hop = Math.round(rate / FRAMES);
  // Up at once, down a little a frame: each is the highest it has been of
  // late, less how far it has fallen since.
  for (let back = 0; back * FALL < 1; back++) {
    const start = mono.length - WINDOW - back * hop;
    if (start < 0) break;
    bandsOf(mono, start, rate, then);
    for (let i = 0; i < BANDS; i++) levels[i] = Math.max(levels[i], then[i] - back * FALL);
  }
  return levels;
}
