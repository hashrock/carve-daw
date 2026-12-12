// A help page: an article on one generator, with that generator's own editor
// beside it, playing through carve-core's wasm. The page says which type it is
// about (<body data-type="carveDrumSynth">); the editor is drawn from the
// type's layout table (layout.js), the sound is the app's (audio.js).
//
// The patch lives in the page only (and localStorage), and "Copy
// .carvepreset" hands it to the app, as the playground does.

import { renderLayout } from "../layout.js";
import { createAudio } from "../audio.js";

const type = document.body.dataset.type;
const STORE = `carve-help-${type}`;
const el = (id) => document.getElementById(id);

const response = await fetch(new URL("../generators.json", import.meta.url), { cache: "no-store" });
const generator = (await response.json()).generators.find((g) => g.type === type);

let patch = (() => {
  try { return JSON.parse(localStorage.getItem(STORE)) ?? null; } catch { return null; }
})() ?? structuredClone(generator.presets[0].settings);

let audio = null;
const post = (m) => audio?.node.port.postMessage(m);

function patchChanged() {
  localStorage.setItem(STORE, JSON.stringify(patch));
  editor.refresh();
  post({ type: "patch", patch });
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

async function ensureAudio() {
  if (audio) return audio.ctx.resume();
  audio = await createAudio({ outDb: -6 });
  post({ type: "bpm", bpm: Number(el("bpm").value) || 120 });
  post({ type: "generator", appType: type, patch });
  el("start").textContent = "音が出ます";
  el("start").classList.remove("primary");
}

const noteOn = (n, v = 110) => ensureAudio().then(() => { post({ type: "midi", data: [0x90, n, v] }); editor.lightPad(n, true); });
const noteOff = (n) => { post({ type: "midi", data: [0x80, n, 0] }); editor.lightPad(n, false); };

const editor = renderLayout(generator.layout, generator.params, {
  value: (property) => patch[property],
  set: setProp,
  padDown: (note) => noteOn(note),
  padUp: (note) => noteOff(note),
});
el("editor").append(editor.element);

// Presets: the app's factory ones.
const presets = el("preset");
generator.presets.forEach((p, i) => presets.add(new Option(p.name, String(i))));
presets.onchange = () => loadPreset(Number(presets.value));

el("start").onclick = () => ensureAudio();

// The loop: the article's examples are easier to hear under a beat than
// one hit at a time. Steps are sixteenths: [step, note, velocity].
const beats = JSON.parse(el("patterns").textContent);
const patternSelect = el("pattern");
Object.keys(beats).forEach((name) => patternSelect.add(new Option(name, name)));

function sendLoop() {
  const on = el("loop").checked;
  const events = (beats[patternSelect.value] ?? []).map(([step, note, velocity]) => ({ step, note, velocity, length: 1 }));
  post({ type: "loop", loop: { on, steps: 16, events }, restart: true });
}
el("loop").onchange = () => ensureAudio().then(sendLoop);
patternSelect.onchange = sendLoop;
el("bpm").onchange = () => post({ type: "bpm", bpm: Number(el("bpm").value) || 120 });

// Buttons in the article that set knobs: <button data-set='{"kickDecay":1.2}'>.
// A setting the article describes is one click from being heard.
for (const button of document.querySelectorAll("[data-set]")) {
  button.onclick = () => {
    const settings = JSON.parse(button.dataset.set);
    for (const [k, v] of Object.entries(settings)) setProp(k, v);
    const note = button.dataset.play;
    if (note) noteOn(Number(note)).then(() => setTimeout(() => noteOff(Number(note)), 150));
  };
}

el("reset").onclick = () => { presets.value = "0"; loadPreset(0); };

const xmlEscape = (s) => String(s).replace(/&/g, "&amp;").replace(/"/g, "&quot;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
el("copy").onclick = async () => {
  const attrs = Object.entries(patch).map(([k, v]) => ` ${k}="${xmlEscape(v)}"`).join("");
  await navigator.clipboard.writeText(`<?xml version="1.0" encoding="UTF-8"?>\n\n<CARVEPRESET name="Help" pluginType="${type}" version="1">\n  <PLUGIN type="${type}"${attrs}/>\n</CARVEPRESET>\n`);
  el("copy").textContent = "コピーしました";
};

// For checks driving the page.
window.helpPage = { patch: () => patch, audio: () => audio, noteOn, noteOff };
