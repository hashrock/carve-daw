// What a row plays from files, in the Generator panel: a sampler's sound, a
// drum kit's pads, an SF2's preset, a break slicer's loop and its cuts.

import { C, newId, rowColour } from "./draw.js";
import { button, menu, slider } from "./gesture.js";
import { isFont, isSound } from "./media.js";
import { words } from "./words.js";

const PLAYS = new Set(["sampler", "drum-sampler", "soundfont", "break"]);
export const playsFiles = (type) => PLAYS.has(type);

const FIRST_PAD = 36, LAST_PAD = 99;
const EVEN_CUTS = 16;

const make = (tag, props, ...children) => {
  const el = Object.assign(document.createElement(tag), props);
  el.append(...children);
  return el;
};

// How a song names a file: by its path, or by its place beside the song.
export const fileProps = (key) => (/^([/\\]|[a-z]:)/i.test(key) ? { file: key, relPath: null } : { relPath: key, file: null });

const stem = (name) => name.replace(/\.[^.]*$/, "");

// Generator::guessBreakBars: a tempo in the name, or what is nearest 140.
export function guessBars(seconds, beats, name) {
  const named = (name.match(/\d+/g) ?? []).filter((d) => d.length <= 3).map(Number).filter((n) => n >= 60 && n <= 250).at(-1);
  const bars = named && Math.round((seconds * named) / 60 / beats);
  if (bars >= 1 && bars <= 64) return bars;
  const far = (n) => Math.abs(Math.log2((n * beats * 60) / seconds / 140));
  return [1, 2, 4, 8, 16].reduce((best, n) => (far(n) < far(best) ? n : best));
}
const evenly = (count, seconds) => Array.from({ length: count }, (_, i) => (seconds * i) / count);

// The operations that make a row play `key`, already held as `media`. `index`:
// in place of which of its sounds; none is one more pad of a kit.
export function useFile(row, key, name, media, song, index) {
  const about = { ...fileProps(key), name: stem(name) };
  const of = { op: "sounds", generator: row.id };
  if (row.type === "drum-sampler") {
    if (index !== undefined) return [{ ...of, change: [[index, about]] }];
    const taken = new Set(row.sounds.map((s) => s.root));
    let pad = FIRST_PAD;
    while (taken.has(pad) && pad < LAST_PAD) pad++;
    return [{ ...of, add: [{ id: newId(), ...about, rootNote: pad, minNote: pad, maxNote: pad }] }];
  }
  const ops = [{ ...of, remove: row.sounds.map((_, i) => i), add: [{ id: newId(), ...about }] }];
  if (row.type === "break")
    ops.push(
      { op: "generator", id: row.id, set: { breakBars: guessBars(media.seconds, song.bars[0]?.[1] ?? 4, stem(name)) } },
      { op: "slices", generator: row.id, starts: evenly(EVEN_CUTS, media.seconds) },
    );
  return ops;
}

// What decides whether the editor is built again.
export const soundsShown = (row, media) =>
  row && playsFiles(row.type) && [row.sounds.map((s) => [s.key, media.has(s.key), s.bank, s.program]), row.slices, row.breakBars, row.breakRepitch];

// `read()`: the row as it is now. `host`: edit, sound(row, key, velocity),
// pick(accept, multiple, done), use(row, files, index), media, song().
export function soundEditor(read, host, gesture) {
  const row = read(), { media } = host;
  const body = make("div", { className: "sounds" });
  const parts = [];
  const change = (i, set) => ({ op: "sounds", generator: row.id, change: [[i, set]] });
  const font = row.type === "soundfont";
  const choose = (index) => host.pick(font ? ".sf2" : "audio/*,.wav,.aif,.aiff,.flac,.mp3,.ogg,.m4a", row.type === "drum-sampler" && index === undefined, (files) => host.use(row, files.filter((f) => (font ? isFont : isSound)(f.name)), index));
  const held = (sound) => media.get(sound.key);

  row.sounds.forEach((sound, i) => {
    if (i > 0 && row.type !== "drum-sampler" && row.type !== "sampler") return;
    const line = make("div", { className: "sound" });
    const name = button(sound.file, held(sound) ? words.replaceFile : words.giveFile(sound.file), () => choose(i), "file");
    if (!held(sound)) name.classList.add("missing");
    line.append(name);
    if (row.type === "sampler" || row.type === "drum-sampler") {
      const note = (label, value, props) => {
        const input = make("input", { type: "number", min: 0, max: 127, title: label, ariaLabel: label });
        const text = make("span");
        const show = () => {
          input.value = value(read().sounds[i]);
          text.textContent = noteName(value(read().sounds[i]));
        };
        input.addEventListener("change", () => {
          const to = Math.min(127, Math.max(0, Math.round(Number(input.value) || 0)));
          host.edit([change(i, props(to, read().sounds[i]))]);
        });
        parts.push({ refresh: () => read().sounds[i] && show() });
        show();
        return make("label", { title: label }, `${label} `, input, " ", text);
      };
      if (row.type === "drum-sampler") line.append(note(words.pad, (s) => s.root, (n) => ({ rootNote: n, minNote: n, maxNote: n })));
      else
        line.append(
          note(words.root, (s) => s.root, (n) => ({ rootNote: n })),
          note(words.lowest, (s) => s.min, (n, s) => ({ minNote: n, maxNote: Math.max(n, s.max) })),
          note(words.highest, (s) => s.max, (n, s) => ({ maxNote: n, minNote: Math.min(n, s.min) })),
        );
      const gain = slider(gesture, {
        label: words.volume,
        read: () => ((read().sounds[i]?.gainDb ?? 0) + 24) / 48,
        write: (at) => gesture.say(`gain ${i}`, change(i, { gainDb: Math.round((at * 48 - 24) * 10) / 10 })),
        reset: () => host.edit([change(i, { gainDb: null })]),
        text: () => `${(read().sounds[i]?.gainDb ?? 0).toFixed(1)} dB`,
        centred: true,
      });
      parts.push(gain);
      line.append(gain.element, key("▶", () => read().sounds[i].root));
      if (row.type === "drum-sampler") line.append(button("✕", words.remove(sound.file), () => host.edit([{ op: "sounds", generator: row.id, remove: [i] }])));
    }
    if (font && held(sound)) {
      const { presets } = held(sound);
      // The font's first plays for one it has not got.
      const now = presets.find(([b, p]) => b === sound.bank && p === sound.program) ?? presets[0];
      const pick = menu(words.preset, presets.map(([b, p, n]) => [`${b}:${p}`, `${b ? `${b}:` : ""}${p + 1} ${n}`]), `${now[0]}:${now[1]}`, (v) => {
        const [bank, program] = v.split(":").map(Number);
        host.edit([change(0, { bank, program })]);
      });
      line.append(pick, key("▶", () => 60));
    }
    body.append(line);
  });

  function key(text, note) {
    const el = button(text, words.audition, () => {});
    el.addEventListener("pointerdown", (e) => {
      el.setPointerCapture(e.pointerId);
      host.sound(read(), note(), 0.8);
    });
    for (const end of ["pointerup", "pointercancel"]) el.addEventListener(end, () => host.sound(null));
    return el;
  }

  if (!row.sounds.length || row.type === "drum-sampler") body.append(button(`+ ${font ? "SF2" : words.soundFile}`, words.chooseFile, () => choose(undefined), "choose"));
  if (row.type === "break" && row.sounds.length) {
    const loop = held(row.sounds[0]);
    const bars = [...new Set([1, 2, 3, 4, 6, 8, 12, 16, row.breakBars])].sort((a, b) => a - b);
    const fit = make("input", { type: "checkbox", checked: row.breakRepitch });
    fit.addEventListener("change", () => host.edit([{ op: "generator", id: row.id, set: { breakRepitch: fit.checked ? 1 : null } }]));
    const controls = make("div", { className: "sound" }, menu(words.loopLength, bars.map((n) => [String(n), words.bars(n)]), String(row.breakBars), (n) => host.edit([{ op: "generator", id: row.id, set: { breakBars: Number(n) } }])));
    if (loop)
      controls.append(menu(words.cuts, [["", words.cutsNow(row.slices.length)], ...[4, 8, 16, 32].map((n) => [String(n), words.cutEvenly(n)])], "", (n) => n && host.edit([{ op: "slices", generator: row.id, starts: evenly(Number(n), loop.seconds) }])));
    controls.append(make("label", {}, fit, ` ${words.repitch}`));
    body.append(controls);
    if (loop) body.append(wave(loop, read, host));
  }
  return { element: body, refresh: () => parts.forEach((p) => p.refresh()) };
}

export const noteName = (n) => `${["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"][n % 12]}${Math.floor(n / 12) - 2}`;

// The loop and its cuts; a slice sounds while it is held.
function wave(loop, read, host) {
  const canvas = make("canvas", { className: "wave" });
  const at = (e) => (e.offsetX / canvas.clientWidth) * loop.seconds;
  const paint = () => {
    const dpr = devicePixelRatio || 1, w = canvas.clientWidth, h = canvas.clientHeight, g = canvas.getContext("2d");
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
    g.scale(dpr, dpr);
    g.fillStyle = C.ruler;
    g.fillRect(0, 0, w, h);
    drawPeaks(g, loop, (x) => (x / w) * loop.seconds, 0, w, 0, h, rowColour(host.song().rows.findIndex((r) => r.id === read()?.id), 0.9));
    g.fillStyle = C.loop;
    for (const cut of read()?.slices ?? []) g.fillRect(Math.round((cut / loop.seconds) * w), 0, 1, h);
  };
  new ResizeObserver(paint).observe(canvas);
  canvas.addEventListener("pointerdown", (e) => {
    const slice = read().slices.filter((s) => s <= at(e)).length - 1;
    if (slice < 0) return;
    canvas.setPointerCapture(e.pointerId);
    host.sound(read(), FIRST_PAD + slice, 0.8);
  });
  for (const end of ["pointerup", "pointercancel"]) canvas.addEventListener(end, () => host.sound(null));
  return canvas;
}

// A sound's outline from x0 to x1; `secondsAt(x)` is where in it a pixel is.
export function drawPeaks(g, { peaks, seconds }, secondsAt, x0, x1, y, height, colour) {
  g.fillStyle = colour;
  const per = peaks.length / seconds;
  for (let x = Math.floor(x0); x < x1; x++) {
    let level = 0;
    const from = Math.max(0, Math.floor(secondsAt(x) * per)), to = Math.min(peaks.length, Math.max(from + 1, Math.ceil(secondsAt(x + 1) * per)));
    for (let i = from; i < to; i++) level = Math.max(level, peaks[i]);
    const tall = Math.max(from < to ? 1 : 0, Math.min(1, level) * height);
    g.fillRect(x, y + (height - tall) / 2, 1, tall);
  }
}
