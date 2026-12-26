// An SFZ instrument: a text that says when each of many recordings plays.
// Found with them among the files somebody chose, and shown in the Generator
// panel (the app's SfzEditor). What the text says is the wasm's to read
// (web/src/sfz.rs).

import { button, iconButton, menu, slider } from "./gesture.js";
import { noteName } from "./sounds.js";
import { plain } from "./voicebank.js";
import { words } from "./words.js";

const encode = (text) => new TextEncoder().encode(text);
const nameOf = (path) => path.split(/[/\\]/).at(-1);
export const isSfz = (name) => /\.sfz$/i.test(name);
const stem = (path) => nameOf(path).replace(/\.sfz$/i, "");

// What its recordings may take, unpacked: the page, the player and an export
// each hold them, and a browser gives a page only so much.
const MOST_BYTES = 512 << 20;

// The .sfz among `files` ([{ path, blob }]), by name.
export const sfzsIn = (files) => files.filter((f) => isSfz(f.path)).map((f) => f.path).sort((a, b) => a.localeCompare(b, undefined, { numeric: true }));

// As juce::String::createStringFromData reads a text.
function textOf(bytes) {
  const wide = { 0xfffe: "utf-16le", 0xfeff: "utf-16be" }[(bytes[0] << 8) | bytes[1]];
  if (wide) return new TextDecoder(wide).decode(bytes);
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(bytes);
  } catch {
    return new TextDecoder("windows-1252").decode(bytes);
  }
}

// `folder`'s `path`, its ".." taken.
function within(folder, path) {
  const parts = [];
  for (const part of `${folder}/${path}`.split("/"))
    if (part === "..") parts.pop();
    else if (part && part !== ".") parts.push(part);
  return plain(parts.join("/"));
}

// The .sfz at `path` with what it names: { name, path, text (for giveFile),
// about, samples: [[path, { channels, rate }]], missing, and to read it again
// texts and given: [[place, blob]] }. `decode(bytes)`: a sound's channels. `progress(done, all)`.
export async function readSfz(engine, files, path, decode, progress = () => {}) {
  const at = new Map(), named = new Map();
  for (const { path: p, blob } of files) {
    const key = within("", p.replaceAll("\\", "/"));
    at.set(key, blob);
    // Chosen one by one, files come without their folders.
    named.set(nameOf(key), named.has(nameOf(key)) ? null : blob);
  }
  const folder = path.replaceAll("\\", "/").split("/").slice(0, -1).join("/");
  const find = (name) => at.get(within(folder, name)) ?? named.get(nameOf(plain(name)));
  const place = (name) => (folder ? `${folder}/${name}` : name);
  const read = async (blob) => textOf(new Uint8Array(await blob.arrayBuffer()));

  const main = at.get(within("", path.replaceAll("\\", "/")));
  const texts = { main: await read(main), includes: {} }, chosen = [[path, main]];
  let text, about;
  // An #include may name others.
  for (let found = true; found; ) {
    found = false;
    text = encode(JSON.stringify(texts));
    about = engine.readSfz(text);
    for (const name of about.includes) {
      const blob = find(name);
      if (!blob) continue;
      texts.includes[name] = await read(blob);
      chosen.push([place(name), blob]);
      found = true;
    }
  }
  if (!about.regions) throw new Error(words.emptySfz);
  const samples = [], given = [], missing = [];
  let bytes = 0;
  for (const name of about.samples) {
    const blob = find(name);
    let sound = null;
    if (blob)
      try {
        sound = await decode(new Uint8Array(await blob.arrayBuffer()));
      } catch (e) {
        console.warn(name, e);
      }
    if (!sound?.channels[0]?.length) missing.push(name);
    else {
      bytes += sound.channels.length * sound.channels[0].length * 4;
      if (bytes > MOST_BYTES) throw new Error(words.tooLarge);
      samples.push([name, sound]);
      given.push([place(name), blob]);
    }
    progress(samples.length + missing.length, about.samples.length);
  }
  return { serial: ++count, name: stem(path), path, text, about, samples, texts: chosen, given, missing, bytes };
}

let count = 0; // how many have been, to tell one from another

// None of the recordings it asks for: only its text was chosen.
export const isBare = (sfz) => sfz.missing.length > 0 && sfz.missing.length === sfz.about.samples.length;

// ---------------------------------------------------------------- its knobs

const seconds = (s) => (s < 1 ? `${Math.round(s * 1000)} ms` : `${s.toFixed(2)} s`);
// SfzKernel.cpp's parameters: [property, name, min, max, default, text, skew].
const KNOBS = [
  ["attack", "Attack", 0, 5, 0, (v) => `+${seconds(v)}`, 0.3],
  ["release", "Release", -100, 100, 0, (v) => (v < 0 ? `${Math.round(v)} %` : `+${seconds(5 * (v / 100) ** 2)}`)],
  ["velocity", "Velocity", 0, 200, 100, (v) => `${Math.round(v)} %`],
  ["tune", "Tune", -1200, 1200, 0, (v) => `${v > 0 ? "+" : ""}${Math.round(v)} ct`],
  ["level", "Level", -60, 12, 0, (v) => `${v.toFixed(1)} dB`],
];
// The controls its author gave it, each from where they start it.
const controlsOf = (sfz) => (sfz?.about.controls ?? []).map(([cc, label, start]) => [`cc${cc}`, label, 0, 127, start, (v) => String(Math.round(v))]);
const numberOf = (values, property, unset) => (values[property] === undefined || Number(values[property]) < 0 && property.startsWith("cc") ? unset : Number(values[property]));

// As generator.js's paramsOf has a plugin's.
export const sfzParams = (values, sfz) =>
  [...KNOBS, ...controlsOf(sfz)].map(([param, name, min, max, unset]) => ({ target: "instrument", param, name, min, max, value: numberOf(values, param, unset) }));

export const sfzShown = (row, media) => row?.type === "sfz" && row.sounds.map((s) => [s.key, media.get(s.key)?.sfz?.serial]);

// `host`: edit, media, sound(row, key, velocity), pickSfz(row, asZip),
// useSfz(row, files, path).
export function sfzEditor(read, host, gesture) {
  const row = read(), sound = row.sounds[0], held = sound && host.media.get(sound.key), sfz = held?.sfz;
  const make = (tag, props, ...children) => {
    const el = Object.assign(document.createElement(tag), props);
    el.append(...children);
    return el;
  };
  const body = make("div", { className: "sounds" }), line = make("div", { className: "sound" }), parts = [];
  const name = button(sound ? stem(sound.file) : words.chooseSfz, words.chooseSfz, () => host.pickSfz(row, false), "file");
  if (sound && !sfz) name.classList.add("missing");
  line.append(name, button("zip", words.chooseSfzZip, () => host.pickSfz(row, true)));
  body.append(line);
  if (!sfz) return { element: body, refresh() {} };

  // A key held: `first`, the switch to its articulation, a moment ahead.
  const plays = (el, first) => {
    let later = 0;
    const play = () => host.sound(read(), sfz.about.previewKey, 0.8);
    el.addEventListener("pointerdown", (e) => {
      el.setPointerCapture(e.pointerId);
      if (first === undefined) return play();
      host.sound(read(), first, 0.8);
      later = setTimeout(play, 60);
    });
    for (const end of ["pointerup", "pointercancel"])
      el.addEventListener(end, () => {
        clearTimeout(later);
        host.sound(null);
      });
    return el;
  };
  line.append(plays(iconButton("play", words.audition, () => {})));
  // The others of its folder, a press away.
  const others = sfzsIn(sfz.files ?? []);
  if (others.length > 1) line.append(menu(words.otherSfz, others.map((p) => [p, stem(p)]), sfz.path, (path) => host.useSfz(read(), sfz.files, path)));
  line.append(make("span", { className: "hint", textContent: words.sfzSize(sfz.about.regions, sfz.about.samples.length) }));
  if (sfz.missing.length) body.append(make("p", { className: "hint", textContent: words.samplesMissing(sfz.missing.length, sfz.missing[0]) }));

  const knobs = (of) => {
    const box = make("div", { className: "voice" });
    for (const [property, label, min, max, unset, text, skew = 1] of of) {
      const now = () => numberOf(read().instrument?.values ?? {}, property, unset);
      const set = (value) => ({ op: "knobs", of: { generator: row.id }, set: { [property]: value } });
      const part = slider(gesture, {
        label,
        read: () => ((now() - min) / (max - min)) ** skew,
        write: (to) => gesture.say(property, set(Number((min + (max - min) * to ** (1 / skew)).toFixed(max - min < 10 ? 3 : 1)))),
        reset: () => host.edit([set(null)]),
        text: () => text(now()),
        centred: min === -max,
      });
      parts.push(part);
      box.append(make("label", {}, make("span", { textContent: label }), part.element));
    }
    body.append(box);
  };
  knobs(KNOBS);
  const own = controlsOf(sfz);
  if (own.length) {
    body.append(make("strong", { textContent: words.sfzControls }));
    knobs(own);
  }
  const { articulations, unsupported } = sfz.about;
  if (articulations.length)
    body.append(make("strong", { textContent: words.articulations }), make("div", { className: "sound" }, ...articulations.map(([key, label]) => plays(button(`${noteName(key)} ${label}`.trim(), words.audition, () => {}), key))));
  if (unsupported.length) body.append(make("p", { className: "hint", textContent: words.sfzIgnored(unsupported.join(", ")) }));
  return { element: body, refresh: () => parts.forEach((p) => p.refresh()) };
}
