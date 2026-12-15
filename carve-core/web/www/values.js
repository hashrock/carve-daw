// Parameter values as the app has them: NormalisableRange's taper
// (start, end, interval, skew; from end to start when reversed) and the
// app's value text. Shared by the
// playground (app.js) and the help pages (help/help.js).
//
// The unit is read from what the app shows at the default (the dump's
// "text"), since the table itself has only the formatting function.

export function toProportion(p, v) {
  let x = (v - p.min) / (p.max - p.min);
  x = Math.min(1, Math.max(0, x));
  if (p.skew !== 1 && x > 0) x = Math.exp(Math.log(x) * p.skew);
  return p.reversed ? 1 - x : x;
}

export function fromProportion(p, x) {
  if (p.reversed) x = 1 - x;
  if (p.skew !== 1 && x > 0) x = Math.exp(Math.log(x) / p.skew);
  let v = p.min + (p.max - p.min) * x;
  if (p.interval > 0) v = p.min + Math.round((v - p.min) / p.interval) * p.interval;
  return Math.min(p.max, Math.max(p.min, Number(v.toPrecision(7))));
}

export function unitOf(p) {
  const t = p.text ?? "";
  const n = parseFloat(t.replace(/[^0-9.+-]/g, ""));
  // The Compressor's ratio, stored as its inverse.
  if (p.reversed && / : 1$/.test(t)) return "inverseRatio";
  if (/%$/.test(t)) return p.min < 0 ? "bipolar" : "percent";
  if (/kHz|Hz/.test(t)) return "hz";
  if (/ms$| s$/.test(t)) return "seconds";
  if (t === "Original pitch") return "shift";
  if (/st$/.test(t)) return "semitones";
  if (/ct$/.test(t)) return "cents";
  if (/^(C|L\d+|R\d+)$/.test(t)) return "pan";
  if (/dB/.test(t)) return p.default > 0 && Math.abs(n - 20 * Math.log10(p.default)) < 0.11 ? "gain" : "db";
  return "plain";
}

const signed = (x, d = 0) => (x > 0 ? "+" : "") + x.toFixed(d);

export function format(p, v) {
  switch ((p.unit ??= unitOf(p))) {
    case "percent": return Math.round(v * 100) + "%";
    case "bipolar": return signed(Math.round(v * 100)) + "%";
    case "hz": return v < 1000 ? v.toFixed(v < 10 ? 2 : 0) + " Hz" : (v / 1000).toFixed(2) + " kHz";
    case "seconds": return v < 1 ? (v * 1000).toFixed(v < 0.01 ? 1 : 0) + " ms" : v.toFixed(2) + " s";
    case "semitones": return signed(Math.round(v)) + " st";
    // The Pitch Shifter's: hundredths of a semitone, and a name for none.
    case "shift": return Math.abs(v) < 0.01 ? "Original pitch" : signed(v, 2) + " st";
    case "cents": return signed(Math.round(v)) + " ct";
    case "pan": { const x = Math.round(v * 100); return x === 0 ? "C" : (x < 0 ? "L" : "R") + Math.abs(x); }
    case "gain": return v <= 0 ? "-inf dB" : (20 * Math.log10(v)).toFixed(1) + " dB";
    case "inverseRatio": return (v > 0.001 ? (1 / v).toFixed(2) : "INF") + " : 1";
    case "db": return v.toFixed(1) + " dB";
    default: return String(Number(v.toPrecision(4)));
  }
}

