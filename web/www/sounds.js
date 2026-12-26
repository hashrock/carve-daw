// What a row plays from files, in the Generator panel: a sampler's sound, a
// drum kit's pads, an SF2's preset, a break slicer's loop and its cuts.

import { cutsView, evenly, hits } from "./cuts.js";
import { newId } from "./draw.js";
import { button, iconButton, menu, slider } from "./gesture.js";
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

// The operations that make a row play `key`, already held as `media`. `index`:
// in place of which of its sounds; none is one more pad of a kit. `plays`: for
// a break, `was`, the loop's length before, and `pattern`, `id` and `name`
// (breaks.rs, Cut::Load).
export function useFile(row, key, name, media, song, index, plays) {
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
    ops.push({ op: "break", generator: row.id, seconds: media.seconds, cut: { load: { ...plays, bars: guessBars(media.seconds, song.bars[0]?.[1] ?? 4, stem(name)), starts: evenly(EVEN_CUTS, media.seconds) } } });
  return ops;
}

// What decides whether the editor is built again.
export const soundsShown = (row, media) =>
  row && playsFiles(row.type) && [row.sounds.map((s) => [s.key, media.has(s.key), s.bank, s.program]), row.breakBars, row.breakRepitch];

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
      line.append(gain.element, key(() => read().sounds[i].root));
      if (row.type === "drum-sampler") line.append(iconButton("close", words.remove(sound.file), () => host.edit([{ op: "sounds", generator: row.id, remove: [i] }])));
    }
    if (font && held(sound)) {
      const { presets } = held(sound);
      // The font's first plays for one it has not got.
      const now = presets.find(([b, p]) => b === sound.bank && p === sound.program) ?? presets[0];
      const pick = menu(words.preset, presets.map(([b, p, n]) => [`${b}:${p}`, `${b ? `${b}:` : ""}${p + 1} ${n}`]), `${now[0]}:${now[1]}`, (v) => {
        const [bank, program] = v.split(":").map(Number);
        host.edit([change(0, { bank, program })]);
      });
      line.append(pick, key(() => 60));
    }
    body.append(line);
  });

  function key(note) {
    const el = iconButton("play", words.audition, () => {});
    el.addEventListener("pointerdown", (e) => {
      el.setPointerCapture(e.pointerId);
      host.sound(read(), note(), 0.8);
    });
    for (const end of ["pointerup", "pointercancel"]) el.addEventListener(end, () => host.sound(null));
    return el;
  }

  if (!row.sounds.length || row.type === "drum-sampler") body.append(iconButton("plus", words.chooseFile, () => choose(undefined), { className: "choose", text: font ? "SF2" : words.soundFile }));
  if (row.type === "break" && row.sounds.length) {
    const loop = held(row.sounds[0]);
    const bars = [...new Set([1, 2, 3, 4, 6, 8, 12, 16, row.breakBars])].sort((a, b) => a - b);
    const fit = make("input", { type: "checkbox", checked: row.breakRepitch });
    fit.addEventListener("change", () => host.edit([{ op: "generator", id: row.id, set: { breakRepitch: fit.checked ? 1 : null } }]));
    const cut = (what, bars) => host.edit([what ? { op: "break", generator: row.id, seconds: loop.seconds, cut: what } : { op: "generator", id: row.id, set: { breakBars: bars } }]);
    const controls = make("div", { className: "sound" }, menu(words.loopLength, bars.map((n) => [String(n), words.bars(n)]), String(row.breakBars), (n) => cut(loop ? { bars: Number(n) } : null, Number(n))));
    if (loop) {
      const ways = { big: 0.15, hits: 0.5, all: 0.85 };
      const pick = menu(words.cuts, [["", ""], ...Object.keys(ways).map((k) => [k, words.cutAt[k]]), ...[4, 8, 16, 32].map((n) => [String(n), words.cutEvenly(n)])], "", (way) => {
        pick.value = "";
        if (way) cut({ set: way in ways ? hits(loop.sound, ways[way]) : evenly(Number(way), loop.seconds) });
      });
      const refresh = () => (pick.options[0].textContent = words.cutsNow(read()?.slices.length ?? 0));
      refresh();
      parts.push({ refresh });
      controls.append(pick);
    }
    controls.append(make("label", {}, fit, ` ${words.repitch}`));
    body.append(controls);
    if (loop) {
      const view = cutsView(loop, read, host);
      parts.push(view);
      body.append(view.element, make("p", { className: "hint", textContent: words.cutsHint(matchMedia("(pointer: coarse)").matches) }));
    }
  }
  return { element: body, refresh: () => parts.forEach((p) => p.refresh()) };
}

export const noteName = (n) => `${["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"][n % 12]}${Math.floor(n / 12) - 2}`;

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
