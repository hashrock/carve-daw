// A help page: an article on one generator or effect, with that type's own
// editor beside it, playing through carve-core's wasm. The page says which
// type it is about (<body data-type="carveDrumSynth">); the editor is drawn
// from the type's layout table (layout.js), or as the playground's sliders
// for a type without one (controls.js); the sound is the app's (audio.js).
//
// An effect's page also names what plays into it: a generator and one of its
// factory presets (<body data-type="carveFilter" data-source="carveWavetable"
// data-source-preset="Pad: Warm">), heard through the effect, or around it
// with the page's "bypass" box.
//
// It can name a second source too, with its own part of each loop pattern
// (<script id="patterns2">, by the same names): data-source2 and
// data-source2-preset as above, and data-source2-mix "into" (through the
// effect with the first: a whole loop under the EQ) or "beside" (added after
// it, dry: the kick a ducked pad makes room for).
//
// The patch lives in the page only (and localStorage), and "Copy
// .carvepreset" hands it to the app, as the playground does.

import { renderLayout } from "../layout.js";
import { renderControls } from "../controls.js";
import { createAudio } from "../audio.js";
import { loadEffectWasm, effectGraph, valuesOf } from "../effects.js";

const type = document.body.dataset.type;
const STORE = `carve-help-${type}`;
const el = (id) => document.getElementById(id);

const response = await fetch(new URL("../generators.json", import.meta.url), { cache: "no-store" });
const json = await response.json();
const effect = (json.effects ?? []).find((e) => e.type === type) ?? null;
// The type on show: an effect's, or the generator's.
const generator = effect ?? json.generators.find((g) => g.type === type);

// What sounds: the page's own generator, or the source under the effect.
const source = effect ? json.generators.find((g) => g.type === document.body.dataset.source) : generator;
const sourcePatch = effect
  ? structuredClone((source.presets.find((p) => p.name === document.body.dataset.sourcePreset) ?? source.presets[0]).settings)
  : null;
const second = (() => {
  const g = json.generators.find((g) => g.type === document.body.dataset.source2);
  if (!effect || !g) return null;
  const preset = g.presets.find((p) => p.name === document.body.dataset.source2Preset) ?? g.presets[0];
  return { appType: g.type, patch: structuredClone(preset.settings), beside: document.body.dataset.source2Mix === "beside" };
})();
if (effect) await loadEffectWasm();

let patch = (() => {
  try { return JSON.parse(localStorage.getItem(STORE)) ?? null; } catch { return null; }
})() ?? structuredClone(generator.presets[0].settings);

let audio = null;
const post = (m) => audio?.node.port.postMessage(m);

const bypassed = () => !!el("bypass")?.checked;
const sendEffects = () => post({ type: "effects", chain: [{ type, values: valuesOf(effect, patch), bypass: bypassed() }] });

function patchChanged() {
  localStorage.setItem(STORE, JSON.stringify(patch));
  editor.refresh();
  if (effect) sendEffects();
  else post({ type: "patch", patch });
}

function setProp(property, value) {
  if (value === undefined) delete patch[property];
  else patch[property] = value;
  patchChanged();
}

function loadPreset(i) {
  patch = structuredClone(generator.presets[i].settings);
  patchChanged();
}

// An SF2 player's presets are its font's (the built-in one here), which the
// player reports once audio is on: the menu then lists those, and a button
// can pick one with data-font-preset="bank:program".
const fontPlayer = !effect && type === "carveSoundFont";

function showFontPresets(report) {
  const menu = el("preset");
  menu.replaceChildren(...report.presets.map((p) => new Option(p.name, `${p.bank}:${p.program}`)));
  menu.value = `${report.bank}:${report.program}`;
  menu.onchange = () => choosePreset(menu.value);
}

function choosePreset(value) {
  const [bank, program] = value.split(":").map(Number);
  post({ type: "preset", bank, program });
}

async function ensureAudio() {
  if (audio) return audio.ctx.resume();
  // Two sources together peak near +6 dBFS before the listening level:
  // 6 dB further down keeps them from clipping the output.
  audio = await createAudio({
    outDb: second ? -12 : -6,
    onMessage: (m) => { if (fontPlayer && m.type === "presets") showFontPresets(JSON.parse(m.message)); },
  });
  post({ type: "bpm", bpm: Number(el("bpm").value) || 120 });
  post({ type: "generator", appType: source.type, patch: effect ? sourcePatch : patch });
  if (second) post({ type: "second", second });
  if (effect) sendEffects();
  el("start").textContent = "音が出ます";
  el("start").classList.remove("primary");
}

const noteOn = (n, v = 110) => ensureAudio().then(() => { post({ type: "midi", data: [0x90, n, v] }); editor.lightPad(n, true); });
const noteOff = (n) => { post({ type: "midi", data: [0x80, n, 0] }); editor.lightPad(n, false); };

// A type with no layout table (Wavetable, Kick Designer) gets the
// playground's sliders instead.
const editor = generator.layout
  ? renderLayout(generator.layout, generator.params, {
      value: (property) => patch[property],
      set: setProp,
      padDown: (note) => noteOn(note),
      padUp: (note) => noteOff(note),
      graph: effect ? (name, xs) => effectGraph(type, name, valuesOf(effect, patch), audio?.ctx.sampleRate ?? 48000, xs) : undefined,
    })
  : renderControls(generator, { value: (property) => patch[property], set: setProp });
el("editor").append(editor.element);

if (el("bypass")) {
  el("bypass").onchange = () => {
    el("editor").classList.toggle("bypassed", bypassed());
    ensureAudio().then(sendEffects);
  };
}

// Presets: the app's factory ones.
const presets = el("preset");
generator.presets.forEach((p, i) => presets.add(new Option(p.name, String(i))));
presets.onchange = () => loadPreset(Number(presets.value));

el("start").onclick = () => ensureAudio();

// The loop: the article's examples are easier to hear under a beat than
// one hit at a time. Steps are sixteenths: [step, note, velocity].
const beats = JSON.parse(el("patterns").textContent);
const beats2 = el("patterns2") ? JSON.parse(el("patterns2").textContent) : {};
const patternSelect = el("pattern");
Object.keys(beats).forEach((name) => patternSelect.add(new Option(name, name)));

function sendLoop() {
  const on = el("loop").checked;
  const toEvents = (list) => (list ?? []).map(([step, note, velocity, length = 1]) => ({ step, note, velocity, length }));
  const events = toEvents(beats[patternSelect.value]), events2 = toEvents(beats2[patternSelect.value]);
  post({ type: "loop", loop: { on, steps: 16, events, events2 }, restart: true });
}
el("loop").onchange = () => ensureAudio().then(sendLoop);
patternSelect.onchange = sendLoop;
el("bpm").onchange = () => post({ type: "bpm", bpm: Number(el("bpm").value) || 120 });

// Buttons in the article that set knobs: <button data-set='{"kickDecay":1.2}'>.
// A setting the article describes is one click from being heard: data-play
// is a note to hit, or "loop" to have the loop running (and the effect on);
// data-length how long the note is held, in milliseconds (a synth's note
// needs longer than a drum's hit to be heard), and data-velocity how hard it
// is struck (110 unless it says), and data-font-preset which of an SF2
// player's presets plays it. data-sing is, for the Modelled Voice, which of
// its phrases (generators.json's `phrases`) to sing instead of a note.
for (const button of document.querySelectorAll("[data-set]")) {
  button.onclick = () => {
    const settings = JSON.parse(button.dataset.set);
    for (const [k, v] of Object.entries(settings)) setProp(k, v);
    const note = button.dataset.play;
    if (button.dataset.sing !== undefined) {
      ensureAudio().then(() => post({ type: "sing", index: Number(button.dataset.sing) }));
    } else if (note === "loop") {
      if (el("bypass")) {
        el("bypass").checked = false;
        el("editor").classList.remove("bypassed");
      }
      ensureAudio().then(() => {
        if (effect) sendEffects();
        if (!el("loop").checked) {
          el("loop").checked = true;
          sendLoop();
        }
      });
    } else if (note) {
      const length = Number(button.dataset.length ?? 150);
      // An SF2 player's preset first, once there is a player to take it.
      const before = button.dataset.fontPreset
        ? ensureAudio().then(() => { choosePreset(button.dataset.fontPreset); el("preset").value = button.dataset.fontPreset; })
        : Promise.resolve();
      before.then(() => noteOn(Number(note), Number(button.dataset.velocity ?? 110)))
        .then(() => setTimeout(() => noteOff(Number(note)), length));
    }
  };
}

el("reset").onclick = () => {
  if (fontPlayer && presets.options[0]?.value.includes(":")) {
    presets.value = presets.options[0].value;
    choosePreset(presets.value);
    return;
  }
  presets.value = "0";
  loadPreset(0);
};

const xmlEscape = (s) => String(s).replace(/&/g, "&amp;").replace(/"/g, "&quot;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
el("copy").onclick = async () => {
  const attrs = Object.entries(patch).map(([k, v]) => ` ${k}="${xmlEscape(v)}"`).join("");
  await navigator.clipboard.writeText(`<?xml version="1.0" encoding="UTF-8"?>\n\n<CARVEPRESET name="Help" pluginType="${type}" version="1">\n  <PLUGIN type="${type}"${attrs}/>\n</CARVEPRESET>\n`);
  el("copy").textContent = "コピーしました";
};

// For checks driving the page.
window.helpPage = { patch: () => patch, audio: () => audio, noteOn, noteOff, type, source: () => source?.type, second: () => second?.appType };
