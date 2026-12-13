// The playground page: controls built from generators.json (the app's own
// parameter tables and factory presets, dumped by carve-render), a patch in
// the app's format kept in localStorage, and the audio in worklet.js.
//
// The patch is the PLUGIN element's properties, the same map a .carvepreset
// holds, so a sound made here goes back into the app as a preset file.

import { toProportion, fromProportion, format } from "./values.js";
import { renderLayout } from "./layout.js";
import { compileWasm, createAudio } from "./audio.js";
import { loadEffectWasm, effectGraph, isPorted, valuesOf } from "./effects.js";

const STORE = "carve-web-playground";
const STRUCTURAL = new Set(["type", "id", "enabled", "process", "windowX", "windowY", "windowLocked", "quickParamName", "carveEffectId"]);

const el = (id) => document.getElementById(id);
const status = el("status");

let generators = [];
let effects = []; // the ported effects (generators.json "effects", that the wasm has)
let state = loadState();
let audio = null; // { ctx, node, analyser }
let buildId = null;

// ---------------------------------------------------------------------------
// State

function loadState() {
  try {
    const s = JSON.parse(localStorage.getItem(STORE));
    if (s && s.patches) return s;
  } catch {}
  return { type: "carveWavetable", patches: {}, presetNames: {}, bpm: 120, loop: false, patterns: {}, bases: {}, velocity: 100 };
}

// The effect after the generator: its type ("" for none), whether it is
// bypassed, and two settings of each type to switch between (A and B).
const effectState = () => (state.effect ??= { type: "", bypass: false, slot: "A", patches: {} });
const fx = () => effects.find((e) => e.type === effectState().type) ?? null;
const effectPatch = () => {
  const s = effectState();
  const slots = (s.patches[s.type] ??= { A: structuredClone(fx()?.presets[0]?.settings ?? {}), B: structuredClone(fx()?.presets[0]?.settings ?? {}) });
  return slots[s.slot];
};

function save() {
  localStorage.setItem(STORE, JSON.stringify(state));
}

const gen = () => generators.find((g) => g.type === state.type) ?? generators[0];
const patch = () => (state.patches[state.type] ??= structuredClone(gen().presets[0].settings));

function setStatus(text, error = false) {
  status.textContent = text;
  status.classList.toggle("error", error);
}

// ---------------------------------------------------------------------------
// Controls

function groupOf(g, name) {
  if (g.type === "carveGabberKick") return "Kick";
  const m = name.match(/^(A|B|Sub|Noise|Amp|Env \d|LFO \d|Mod \d+)\b/);
  if (m) return m[1];
  if (/^(Cutoff|Resonance|Filter|Key Track)/.test(name)) return "Filter";
  if (/^(Closed|Open) Hat/.test(name)) return "Hats";
  if (g.type === "carveWavetable") return "Voice";
  return name.split(" ")[0];
}

function shortName(group, name) {
  return name.startsWith(group + " ") ? name.slice(group.length + 1) : name;
}

const controls = new Map(); // property -> { update(value) }

let layoutEditor = null;

// ---------------------------------------------------------------------------
// A sampler's sample: the page has no song to take files from, so the player
// starts on a built-in pluck on middle C (lib.rs Sample::built_in), and a
// file dropped here or chosen replaces it, decoded by the browser. Kept in
// memory only (too big for localStorage); its root note is in the state.

const SAMPLE_TYPES = new Set(["carveSampler"]);
const MAX_SAMPLE_SECONDS = 60;
let sample = null; // { name, left, right, rate }, or null for the built-in one

function sendSample() {
  post({ type: "sample", sample: sample && { left: sample.left, right: sample.right, rate: sample.rate, root: state.sampleRoot ?? 60 } });
}

async function loadSampleFile(file) {
  try {
    const bytes = await file.arrayBuffer();
    const ctx = audio?.ctx ?? new OfflineAudioContext(1, 1, 48000);
    const buffer = await ctx.decodeAudioData(bytes);
    const n = Math.min(buffer.length, Math.round(MAX_SAMPLE_SECONDS * buffer.sampleRate));
    sample = {
      name: file.name,
      left: buffer.getChannelData(0).slice(0, n),
      right: buffer.numberOfChannels > 1 ? buffer.getChannelData(1).slice(0, n) : null,
      rate: buffer.sampleRate,
    };
    sendSample();
    buildControls();
    setStatus(`${file.name}: ${(n / buffer.sampleRate).toFixed(2)} s at ${buffer.sampleRate} Hz` + (n < buffer.length ? ` (the first ${MAX_SAMPLE_SECONDS} s)` : ""));
  } catch (err) {
    setStatus(`${file.name}: could not decode it (${err})`, true);
  }
}

function samplePanel() {
  const div = document.createElement("div");
  div.className = "group sample-panel";
  div.innerHTML = `<h3>Sample</h3><div class="row"><span class="sample-name"></span>
    <button class="load">Load audio file…</button><button class="builtin">Built-in</button>
    <label class="root">Root <input type="number" min="0" max="127" step="1"> <span class="small"></span></label></div>
    <div class="small">Or drop an audio file here. Every key plays it, pitched from its root note.</div>`;
  const name = div.querySelector(".sample-name");
  name.textContent = sample ? sample.name : "Built-in pluck (C3)";
  const picker = document.createElement("input");
  picker.type = "file";
  picker.accept = "audio/*";
  picker.onchange = () => picker.files[0] && loadSampleFile(picker.files[0]);
  div.querySelector(".load").onclick = () => picker.click();
  const builtin = div.querySelector(".builtin");
  builtin.disabled = !sample;
  builtin.onclick = () => { sample = null; sendSample(); buildControls(); };
  const root = div.querySelector(".root");
  root.hidden = !sample;
  const rootInput = root.querySelector("input"), rootName = root.querySelector("span");
  rootInput.value = state.sampleRoot ?? 60;
  rootName.textContent = noteName(Number(rootInput.value));
  rootInput.onchange = () => {
    state.sampleRoot = Math.min(127, Math.max(0, Math.round(Number(rootInput.value) || 60)));
    rootInput.value = state.sampleRoot;
    rootName.textContent = noteName(state.sampleRoot);
    save();
    sendSample();
  };
  return div;
}

// ---------------------------------------------------------------------------
// A break slicer's loop: likewise, the player starts on a bar of breakbeat
// made in Rust (break_slicer::built_in_loop, cut on its sixteenths, following
// the tempo), and an audio file dropped here or chosen replaces it, decoded by
// the browser and cut evenly into the slices chosen. Slice 1 is on C1 (note
// 36), the next on the next key. Like the app's Repitch, the loop can be made
// to last its bars at the page's tempo, played faster or slower, pitch and
// all.

const LOOP_TYPES = new Set(["carveBreak"]);
let loopFile = null; // { name, left, right, rate }, or null for the built-in one

function sendBreakLoop() {
  if (!loopFile) return post({ type: "loopFile", loop: null });
  const count = state.loopSlices ?? 16;
  const seconds = loopFile.left.length / loopFile.rate;
  const slices = Array.from({ length: count }, (_, i) => (seconds * i) / count);
  const beats = state.loopRepitch === false ? 0 : 4 * (state.loopBars ?? 1);
  post({ type: "loopFile", loop: { left: loopFile.left, right: loopFile.right, rate: loopFile.rate, slices, beats } });
}

async function loadLoopFile(file) {
  try {
    const bytes = await file.arrayBuffer();
    const ctx = audio?.ctx ?? new OfflineAudioContext(1, 1, 48000);
    const buffer = await ctx.decodeAudioData(bytes);
    const n = Math.min(buffer.length, Math.round(MAX_SAMPLE_SECONDS * buffer.sampleRate));
    loopFile = {
      name: file.name,
      left: buffer.getChannelData(0).slice(0, n),
      right: buffer.numberOfChannels > 1 ? buffer.getChannelData(1).slice(0, n) : null,
      rate: buffer.sampleRate,
    };
    sendBreakLoop();
    buildControls();
    setStatus(`${file.name}: ${(n / buffer.sampleRate).toFixed(2)} s at ${buffer.sampleRate} Hz` + (n < buffer.length ? ` (the first ${MAX_SAMPLE_SECONDS} s)` : ""));
  } catch (err) {
    setStatus(`${file.name}: could not decode it (${err})`, true);
  }
}

function loopPanel() {
  const div = document.createElement("div");
  div.className = "group sample-panel";
  div.innerHTML = `<h3>Loop</h3><div class="row"><span class="sample-name"></span>
    <button class="load">Load audio file…</button><button class="builtin">Built-in</button></div>
    <div class="row file-only">
      <label>Slices <select class="slices"><option>4</option><option>8</option><option>16</option><option>32</option></select></label>
      <label>Bars <select class="bars"><option>1</option><option>2</option><option>4</option><option>8</option></select></label>
      <label><input type="checkbox" class="repitch"> Repitch to the tempo</label></div>
    <div class="small">Or drop an audio file here. Slice 1 is on C1, the next slice on the next key.</div>`;
  div.querySelector(".sample-name").textContent = loopFile ? loopFile.name : "Built-in break (16 slices, 1 bar)";
  const picker = document.createElement("input");
  picker.type = "file";
  picker.accept = "audio/*";
  picker.onchange = () => picker.files[0] && loadLoopFile(picker.files[0]);
  div.querySelector(".load").onclick = () => picker.click();
  const builtin = div.querySelector(".builtin");
  builtin.disabled = !loopFile;
  builtin.onclick = () => { loopFile = null; sendBreakLoop(); buildControls(); };
  div.querySelector(".file-only").hidden = !loopFile;
  const slices = div.querySelector(".slices"), bars = div.querySelector(".bars"), repitch = div.querySelector(".repitch");
  slices.value = String(state.loopSlices ?? 16);
  bars.value = String(state.loopBars ?? 1);
  repitch.checked = state.loopRepitch !== false;
  bars.disabled = !repitch.checked;
  const changed = () => {
    state.loopSlices = Number(slices.value);
    state.loopBars = Number(bars.value);
    state.loopRepitch = repitch.checked;
    bars.disabled = !repitch.checked;
    save();
    sendBreakLoop();
  };
  slices.onchange = bars.onchange = repitch.onchange = changed;
  return div;
}

// Files dropped anywhere on the controls, while a sampler or a slicer is on
// show.
el("controls").addEventListener("dragover", (e) => {
  if (SAMPLE_TYPES.has(state.type) || LOOP_TYPES.has(state.type)) e.preventDefault();
});
el("controls").addEventListener("drop", (e) => {
  if (!SAMPLE_TYPES.has(state.type) && !LOOP_TYPES.has(state.type)) return;
  e.preventDefault();
  const file = e.dataTransfer.files[0];
  if (file) (LOOP_TYPES.has(state.type) ? loadLoopFile : loadSampleFile)(file);
});

// ---------------------------------------------------------------------------
// An SF2 player's font: likewise, the player starts on a tiny font made in
// Rust (soundfont::built_in: a sine, a pluck, an organ, a pad), and an .sf2
// dropped anywhere on the page or chosen replaces it, read by the player
// itself (carve-core's own SF2 reader). Its presets come back from the
// worklet once audio is on; the one chosen goes to the player.

const FONT_TYPES = new Set(["carveSoundFont"]);
let font = null; // { name, bytes }, or null for the built-in one
let fontPresets = null; // { presets: [{ name, bank, program }], bank, program }, from the worklet

function sendFont() {
  post({ type: "font", bytes: font ? font.bytes : null });
}

async function loadFontFile(file) {
  if (!/\.sf2$/i.test(file.name)) {
    setStatus(`${file.name}: not an .sf2 file`, true);
    return;
  }
  font = { name: file.name, bytes: await file.arrayBuffer() };
  fontPresets = null;
  sendFont();
  buildControls();
  setStatus(`${file.name}: ${(font.bytes.byteLength / 1e6).toFixed(1)} MB` + (audio ? "" : " (start the audio to hear it)"));
}

function fontPanel() {
  const div = document.createElement("div");
  div.className = "group font-panel";
  div.innerHTML = `<h3>SF2 font</h3><div class="row"><span class="font-name"></span>
    <button class="load">Load SF2…</button><button class="builtin">Built-in</button></div>
    <select class="presets" size="12"></select>
    <div class="small">Or drop an .sf2 file anywhere here. Every key plays the chosen preset.</div>`;
  div.querySelector(".font-name").textContent = font ? font.name : "Built-in font";
  const picker = document.createElement("input");
  picker.type = "file";
  picker.accept = ".sf2";
  picker.onchange = () => picker.files[0] && loadFontFile(picker.files[0]);
  div.querySelector(".load").onclick = () => picker.click();
  const builtin = div.querySelector(".builtin");
  builtin.disabled = !font;
  builtin.onclick = () => { font = null; fontPresets = null; sendFont(); buildControls(); };
  const select = div.querySelector(".presets");
  if (!fontPresets) {
    select.append(new Option(audio ? "Reading the font…" : "Start the audio to list the presets"));
    select.disabled = true;
  } else {
    for (const p of fontPresets.presets) {
      const option = new Option(`${String(p.bank).padStart(3, "0")}:${String(p.program).padStart(3, "0")}  ${p.name}`, `${p.bank}:${p.program}`);
      option.selected = p.bank === fontPresets.bank && p.program === fontPresets.program;
      select.append(option);
    }
  }
  select.onchange = () => {
    const [bank, program] = select.value.split(":").map(Number);
    fontPresets.bank = bank;
    fontPresets.program = program;
    post({ type: "preset", bank, program });
  };
  return div;
}

// The Modelled Voice's phrases: lyrics in kana the app's planner turned into
// what the voice is told, note by note (generators.json's `phrases`, written
// by carve-render --dump-web-generators). The page has no planner, so a key
// sings nothing; a button sings its phrase through the voice and its room.

const PHRASE_TYPES = new Set(["carveVocalModel"]);

function phrasePanel(g) {
  const div = document.createElement("div");
  div.className = "group phrase-panel";
  div.innerHTML = `<h3>Phrases</h3><div class="row phrases"></div>
    <div class="small">Each sings its lyric through the voice and its room. The knobs change the voice;
    Folds (its pitch centre), Expression and Speed shape the plan, which was made at their defaults.</div>`;
  const row = div.querySelector(".phrases");
  (g.phrases ?? []).forEach((phrase, index) => {
    const button = document.createElement("button");
    button.textContent = phrase.name;
    button.onclick = () => {
      if (!audio) setStatus("Start the audio to hear it", true);
      post({ type: "sing", index });
    };
    row.append(button);
  });
  return div;
}

function buildControls() {
  const g = gen();
  const root = el("controls");
  root.replaceChildren();
  controls.clear();
  layoutEditor = null;
  root.classList.toggle("has-layout", !!g.layout);

  // A type with a layout table is drawn as the app draws it (layout.js);
  // the rest get a slider per parameter.
  if (g.layout) {
    layoutEditor = renderLayout(g.layout, g.params, {
      value: (property) => patch()[property],
      set: setProp,
      padDown: (note) => noteOn(note),
      padUp: (note) => noteOff(note),
    });
    if (SAMPLE_TYPES.has(g.type)) root.append(samplePanel());
    if (FONT_TYPES.has(g.type)) root.append(fontPanel());
    if (LOOP_TYPES.has(g.type)) root.append(loopPanel());
    if (PHRASE_TYPES.has(g.type)) root.append(phrasePanel(g));
    root.append(layoutEditor.element);
    refreshControls();
    return;
  }

  const groups = new Map();
  const groupEl = (name) => {
    if (!groups.has(name)) {
      const div = document.createElement("div");
      div.className = "group";
      div.innerHTML = `<h3></h3>`;
      div.firstChild.textContent = name;
      groups.set(name, div);
      root.append(div);
    }
    return groups.get(name);
  };

  // Choices first within their group (an osc's table before its knobs).
  for (const c of g.choices) groupEl(groupOf(g, c.name)).append(choiceControl(c, shortName(groupOf(g, c.name), c.name)));
  for (const p of g.params) groupEl(groupOf(g, p.name)).append(paramControl(p, shortName(groupOf(g, p.name), p.name)));

  if (g.type === "carveGabberKick") root.append(stagesEditor());
  refreshControls();
}

function paramControl(p, label) {
  const row = document.createElement("div");
  row.className = "param";
  row.innerHTML = `<label></label><input type="range" min="0" max="1000" step="1"><span class="value"></span>`;
  const [lab, slider, value] = row.children;
  lab.textContent = label;
  lab.title = `${p.name} (${p.property}) — double-click to reset`;
  slider.oninput = () => setProp(p.property, fromProportion(p, slider.value / 1000));
  row.ondblclick = () => setProp(p.property, undefined);
  controls.set(p.property, {
    update(v) {
      const current = v ?? p.default;
      slider.value = Math.round(toProportion(p, current) * 1000);
      value.textContent = format(p, current);
      row.classList.toggle("changed", v !== undefined && Math.abs(v - p.default) > 1e-9);
    },
  });
  return row;
}

function choiceControl(c, label) {
  const row = document.createElement("div");
  row.className = "param";
  row.innerHTML = `<label></label>`;
  row.firstChild.textContent = label;
  row.firstChild.title = `${c.name} (${c.property})`;
  let input;
  if (c.toggle) {
    input = document.createElement("input");
    input.type = "checkbox";
    input.onchange = () => setProp(c.property, input.checked ? 1 : 0);
  } else {
    input = document.createElement("select");
    c.options.forEach((name, i) => input.add(new Option(name, String(c.first + i))));
    input.onchange = () => setProp(c.property, Number(input.value));
  }
  row.append(input);
  controls.set(c.property, {
    update(v) {
      const current = Number(v ?? c.default);
      if (c.toggle) input.checked = current !== 0;
      else input.value = String(Math.trunc(current));
      row.classList.toggle("changed", v !== undefined && Number(v) !== c.default);
    },
  });
  return row;
}

// The Kick Designer's drive stages: JSON text in the tree (stagesToJson).
function stagesEditor() {
  const div = document.createElement("div");
  div.className = "group";
  div.style.gridColumn = "1 / -1";
  div.innerHTML = `<h3>Stages (JSON)</h3><textarea spellcheck="false"></textarea>`;
  const area = div.querySelector("textarea");
  area.oninput = () => {
    try {
      const stages = JSON.parse(area.value);
      if (!Array.isArray(stages)) throw new Error("not an array");
      area.classList.remove("invalid");
      setProp("stages", JSON.stringify(stages));
    } catch {
      area.classList.add("invalid");
    }
  };
  controls.set("stages", {
    update(v) {
      if (document.activeElement === area) return;
      // Absent, the kick is the first factory preset's (readPatchFromState).
      const text = v ?? gen().presets.find((p) => p.settings.stages)?.settings.stages ?? "[]";
      try { area.value = JSON.stringify(JSON.parse(text), null, 1); } catch { area.value = text; }
    },
  });
  return div;
}

function refreshControls() {
  const p = patch();
  for (const [prop, c] of controls) c.update(p[prop]);
  layoutEditor?.refresh();
  const area = el("patch-json");
  if (document.activeElement !== area) area.value = JSON.stringify(p, null, 2);
  area.classList.remove("invalid");
}

function setProp(property, value) {
  const p = patch();
  if (value === undefined) delete p[property];
  else p[property] = value;
  patchChanged();
}

function patchChanged() {
  save();
  refreshControls();
  post({ type: "patch", patch: patch() });
}

// ---------------------------------------------------------------------------
// The effect

let effectEditor = null;

function sendEffects() {
  const e = fx();
  post({ type: "effects", chain: e ? [{ type: e.type, values: valuesOf(e, effectPatch()), bypass: effectState().bypass }] : [] });
}

function effectChanged() {
  save();
  effectEditor?.refresh();
  sendEffects();
}

function buildEffect() {
  const s = effectState();
  const e = fx();
  const root = el("effect-editor");
  root.replaceChildren();
  effectEditor = null;
  root.classList.toggle("bypassed", s.bypass);
  el("effect-bypass").checked = s.bypass;
  el("effect-a").classList.toggle("on", s.slot === "A");
  el("effect-b").classList.toggle("on", s.slot === "B");
  el("effect-copy").textContent = s.slot === "A" ? "A→B" : "B→A";
  const help = e?.layout?.helpPage;
  el("effect-help").hidden = !help;
  if (help) el("effect-help").href = `help/${help}/`;
  for (const id of ["effect-bypass", "effect-a", "effect-b", "effect-copy"]) el(id).disabled = !e;
  if (!e) return;

  effectEditor = renderLayout(e.layout, e.params, {
    value: (property) => effectPatch()[property],
    set: (property, value) => {
      const p = effectPatch();
      if (value === undefined) delete p[property];
      else p[property] = value;
      effectChanged();
    },
    graph: (name, xs) => effectGraph(e.type, name, valuesOf(e, effectPatch()), audio?.ctx.sampleRate ?? 48000, xs),
  });
  root.append(effectEditor.element);
}

function fillEffects() {
  const sel = el("effect");
  sel.replaceChildren(new Option("None", ""), ...effects.map((e) => new Option(e.name, e.type)));
  if (!fx()) effectState().type = "";
  sel.value = effectState().type;
  sel.onchange = () => {
    effectState().type = sel.value;
    save();
    buildEffect();
    sendEffects();
  };
}

el("effect-bypass").onchange = (e) => {
  effectState().bypass = e.target.checked;
  el("effect-editor").classList.toggle("bypassed", e.target.checked);
  save();
  sendEffects();
};

function selectSlot(slot) {
  effectState().slot = slot;
  save();
  buildEffect();
  sendEffects();
}
el("effect-a").onclick = () => selectSlot("A");
el("effect-b").onclick = () => selectSlot("B");
el("effect-copy").onclick = () => {
  const s = effectState();
  const slots = s.patches[s.type];
  slots[s.slot === "A" ? "B" : "A"] = structuredClone(slots[s.slot]);
  save();
  setStatus(`Copied ${s.slot} to ${s.slot === "A" ? "B" : "A"}.`);
};

// ---------------------------------------------------------------------------
// Generators and presets

function fillGenerators() {
  const sel = el("generator");
  sel.replaceChildren(...generators.map((g) => new Option(g.name, g.type)));
  sel.value = gen().type;
  sel.onchange = () => selectGenerator(sel.value);
}

function fillPresets() {
  const sel = el("preset");
  sel.replaceChildren(...gen().presets.map((p, i) => new Option(p.name, String(i))));
  const name = state.presetNames[state.type];
  const i = gen().presets.findIndex((p) => p.name === name);
  sel.value = String(Math.max(0, i));
  sel.onchange = () => loadPreset(Number(sel.value));
}

function loadPreset(i) {
  const p = gen().presets[i];
  state.patches[state.type] = structuredClone(p.settings);
  state.presetNames[state.type] = p.name;
  patchChanged();
}

function selectGenerator(type) {
  state.type = type;
  save();
  el("generator").value = type;
  fillPresets();
  buildControls();
  fillPatterns();
  updatePiano();
  post({ type: "generator", appType: type, patch: patch() });
  sendLoop(true);
}

// ---------------------------------------------------------------------------
// Patch text, .carvepreset in and out

el("patch-json").oninput = (e) => {
  try {
    const v = JSON.parse(e.target.value);
    if (typeof v !== "object" || Array.isArray(v) || v === null) throw new Error();
    e.target.classList.remove("invalid");
    state.patches[state.type] = v;
    save();
    for (const [prop, c] of controls) c.update(v[prop]);
    layoutEditor?.refresh();
    post({ type: "patch", patch: v });
  } catch {
    e.target.classList.add("invalid");
  }
};

el("reset-patch").onclick = () => loadPreset(Number(el("preset").value));

const xmlEscape = (s) => String(s).replace(/&/g, "&amp;").replace(/"/g, "&quot;").replace(/</g, "&lt;").replace(/>/g, "&gt;");

function presetName() {
  const base = state.presetNames[state.type] ?? "Init";
  return base.replace(/^.*?: /, "") + " (web)";
}

function carvePreset(name) {
  const attrs = Object.entries(patch())
    .map(([k, v]) => ` ${k}="${xmlEscape(typeof v === "boolean" ? (v ? 1 : 0) : v)}"`)
    .join("");
  return `<?xml version="1.0" encoding="UTF-8"?>\n\n<CARVEPRESET name="${xmlEscape(name)}" pluginType="${state.type}" version="1">\n  <PLUGIN type="${state.type}"${attrs}/>\n</CARVEPRESET>\n`;
}

el("copy-preset").onclick = async () => {
  await navigator.clipboard.writeText(carvePreset(presetName()));
  setStatus(`Copied. Save it as <app settings>/Presets/${state.type}/<name>.carvepreset`);
};

el("download-preset").onclick = () => {
  const name = prompt("Preset name", presetName());
  if (!name) return;
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([carvePreset(name)], { type: "application/xml" }));
  a.download = name + ".carvepreset";
  a.click();
  setStatus(`Put it in ~/Library/Carve DAW/Presets/${state.type}/ and pick it from the preset menu.`);
};

// A .carvepreset, a song's <PLUGIN> element, or a JSON object of properties.
function importText(text) {
  text = text.trim();
  let type = null;
  let props = {};
  if (text.startsWith("{")) {
    props = JSON.parse(text);
    type = props.type ?? null;
  } else {
    const doc = new DOMParser().parseFromString(text, "application/xml");
    if (doc.querySelector("parsererror")) throw new Error("not XML or JSON");
    const root = doc.documentElement;
    const plugin = root.tagName === "PLUGIN" ? root : root.querySelector("PLUGIN");
    if (!plugin) throw new Error("no <PLUGIN> element");
    type = root.getAttribute("pluginType") ?? plugin.getAttribute("type");
    for (const a of plugin.attributes) {
      const n = Number(a.value);
      props[a.name] = a.value.trim() !== "" && Number.isFinite(n) ? n : a.value;
    }
    if (plugin.querySelector("WAVETABLE_A, WAVETABLE_B")) setStatus("Imported tables are not played here: the factory table numbers are.", true);
  }
  for (const k of STRUCTURAL) delete props[k];
  if (type && !generators.some((g) => g.type === type)) throw new Error(`'${type}' is not a generator carve-core plays`);
  if (type && type !== state.type) selectGenerator(type);
  state.patches[state.type] = props;
  state.presetNames[state.type] = "Imported";
  patchChanged();
}

el("import-button").onclick = () => {
  try {
    importText(el("import").value);
    setStatus("Imported.");
  } catch (err) {
    setStatus(String(err.message ?? err), true);
  }
};

document.addEventListener("dragover", (e) => { e.preventDefault(); document.body.classList.add("dragging"); });
document.addEventListener("dragleave", () => document.body.classList.remove("dragging"));
document.addEventListener("drop", async (e) => {
  e.preventDefault();
  document.body.classList.remove("dragging");
  const file = e.dataTransfer.files[0];
  if (!file) return;
  // An .sf2 is the SF2 player's font, not a patch.
  if (FONT_TYPES.has(state.type) && /\.sf2$/i.test(file.name)) return loadFontFile(file);
  try {
    importText(await file.text());
    setStatus(`Imported ${file.name}.`);
  } catch (err) {
    setStatus(String(err.message ?? err), true);
  }
});

// ---------------------------------------------------------------------------
// Audio

function post(message) {
  audio?.node.port.postMessage(message);
}

async function startAudio() {
  if (audio) {
    await audio.ctx.resume();
    return;
  }
  audio = await createAudio({
    outDb: state.outLevel,
    onMessage: (m) => {
      if (m.type === "error") setStatus(m.message, true);
      else if (m.type === "ok" && status.classList.contains("error")) setStatus("");
      else if (m.type === "presets") {
        fontPresets = JSON.parse(m.message);
        if (FONT_TYPES.has(state.type)) buildControls();
      }
    },
  });
  post({ type: "bpm", bpm: state.bpm });
  post({ type: "generator", appType: state.type, patch: patch() });
  if (sample) sendSample();
  if (font) sendFont();
  if (loopFile) sendBreakLoop();
  sendEffects();
  sendLoop(true);
  effectEditor?.refresh(); // the graphs at the context's own rate
  el("start").textContent = "Audio on";
  el("start").classList.remove("primary");
  setStatus(`${audio.ctx.sampleRate} Hz`);
  draw();
}

el("start").onclick = () => startAudio().catch((err) => setStatus(String(err), true));

// A rebuild: the wasm swaps in under the same patch; anything else reloads
// the page (the patch is in localStorage).
async function pollBuild() {
  try {
    const r = await fetch("build-id.txt", { cache: "no-store" });
    // Only the local server writes one; the published site has none.
    if (r.status === 404) return;
    if (r.ok) {
      const text = (await r.text()).trim();
      const [wasm, assets] = text.split(" ");
      if (buildId && assets !== buildId.assets) return location.reload();
      if (buildId && wasm !== buildId.wasm) {
        const module = await compileWasm();
        await loadEffectWasm(module);
        effectEditor?.refresh();
        if (audio) post({ type: "module", module });
        setStatus("Reloaded the wasm.");
      }
      buildId = { wasm, assets };
    }
  } catch {}
  setTimeout(pollBuild, 700);
}

// ---------------------------------------------------------------------------
// Playing: computer keys, the on-screen piano, Web MIDI, the loop

const KEYS = "awsedftgyhujkolp;";
const NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
const noteName = (n) => NAMES[n % 12] + (Math.floor(n / 12) - 2);
// Where the computer keys start, per type: the synths an octave or so up,
// the drums at the kick.
const KEY_BASES = { carveWavetable: 60, carveSlate: 48, carvePiano: 60, carveSampler: 60, carveSoundFont: 60 };
const base = () => (state.bases[state.type] ??= KEY_BASES[state.type] ?? 36);
const down = new Set();

function noteOn(n, velocity = state.velocity) {
  post({ type: "midi", data: [0x90, n, velocity] });
  document.querySelector(`.key[data-note="${n}"]`)?.classList.add("down");
  layoutEditor?.lightPad(n, true);
}

function noteOff(n) {
  post({ type: "midi", data: [0x80, n, 0] });
  document.querySelector(`.key[data-note="${n}"]`)?.classList.remove("down");
  layoutEditor?.lightPad(n, false);
}

document.addEventListener("keydown", (e) => {
  if (e.target.matches("input, textarea, select") || e.metaKey || e.ctrlKey || e.repeat) return;
  const k = e.key.toLowerCase();
  const i = KEYS.indexOf(k);
  if (i >= 0) {
    const n = base() + i;
    if (!down.has(k)) { down.add(k); noteOn(n); }
  } else if (k === "z" || k === "x") {
    state.bases[state.type] = Math.min(108, Math.max(12, base() + (k === "z" ? -12 : 12)));
    save();
    updatePiano();
  } else if (k === "c" || k === "v") {
    state.velocity = Math.min(127, Math.max(1, state.velocity + (k === "c" ? -16 : 16)));
    save();
    updatePiano();
  } else if (k === "escape") {
    post({ type: "panic" });
    document.querySelectorAll(".key.down").forEach((x) => x.classList.remove("down"));
  } else return;
  e.preventDefault();
});

document.addEventListener("keyup", (e) => {
  const k = e.key.toLowerCase();
  if (down.delete(k)) noteOff(base() + KEYS.indexOf(k));
});

function updatePiano() {
  el("octave").textContent = noteName(base());
  el("velocity").textContent = state.velocity;
  const piano = el("piano");
  piano.replaceChildren();
  const width = 100 / 15; // two octaves and a C: fifteen white keys
  let white = 0;
  for (let n = base(); n <= base() + 24; n++) {
    const black = [1, 3, 6, 8, 10].includes(n % 12);
    const key = document.createElement("div");
    key.className = "key " + (black ? "black" : "white");
    key.dataset.note = n;
    key.style.left = (black ? white * width - width * 0.3 : white * width) + "%";
    key.style.width = (black ? width * 0.6 : width) + "%";
    const label = document.createElement("span");
    const k = KEYS[n - base()];
    label.textContent = (n % 12 === 0 ? noteName(n) : "") + (k ? ` ${k.toUpperCase()}` : "");
    key.append(label);
    key.onpointerdown = (e) => { key.setPointerCapture(e.pointerId); noteOn(n); };
    key.onpointerup = key.onpointercancel = () => noteOff(n);
    piano.append(key);
    if (!black) white++;
  }
}

async function startMidi() {
  if (!navigator.requestMIDIAccess) return;
  try {
    const access = await navigator.requestMIDIAccess();
    const listen = () => {
      const names = [];
      for (const input of access.inputs.values()) {
        input.onmidimessage = (m) => post({ type: "midi", data: Array.from(m.data) });
        names.push(input.name);
      }
      el("midi-status").textContent = names.length ? `MIDI: ${names.join(", ")}` : "";
    };
    access.onstatechange = listen;
    listen();
  } catch {}
}

// Loops for hearing a patch while turning its knobs. Steps are sixteenths;
// [step, note, velocity, length in steps].
const PATTERNS = {
  carveWavetable: {
    "Arp": [[0, 48, 100, 1], [1, 55, 80, 1], [2, 60, 90, 1], [3, 63, 80, 1], [4, 67, 100, 1], [5, 63, 80, 1], [6, 60, 90, 1], [7, 55, 80, 1],
      [8, 44, 100, 1], [9, 51, 80, 1], [10, 56, 90, 1], [11, 60, 80, 1], [12, 63, 100, 1], [13, 60, 80, 1], [14, 56, 90, 1], [15, 51, 80, 1]],
    "Chords": [[0, 48, 90, 7], [0, 55, 90, 7], [0, 58, 90, 7], [0, 63, 90, 7], [8, 44, 90, 7], [8, 51, 90, 7], [8, 55, 90, 7], [8, 60, 90, 7]],
    "Bass": [[0, 36, 110, 2], [3, 36, 80, 1], [6, 48, 100, 1], [8, 36, 110, 2], [10, 39, 90, 1], [12, 43, 100, 2], [14, 46, 90, 1]],
    "Held note": [[0, 48, 100, 16]],
  },
  carveDrumSynth: {
    "Beat": [[0, 36, 120, 1], [4, 38, 110, 1], [8, 36, 120, 1], [10, 36, 90, 1], [12, 38, 110, 1],
      [0, 42, 80, 1], [2, 42, 60, 1], [4, 42, 80, 1], [6, 42, 60, 1], [8, 42, 80, 1], [10, 42, 60, 1], [12, 42, 80, 1], [14, 46, 80, 1]],
    "Clap and toms": [[0, 36, 120, 1], [4, 39, 110, 1], [8, 36, 120, 1], [12, 39, 110, 1], [11, 50, 90, 1], [13, 45, 90, 1], [15, 41, 90, 1], [6, 56, 70, 1], [3, 37, 80, 1]],
    "Kick": [[0, 36, 120, 1], [4, 36, 120, 1], [8, 36, 120, 1], [12, 36, 120, 1]],
  },
  carveSlate: {
    "Bass": [[0, 36, 110, 2], [3, 36, 80, 1], [6, 48, 100, 1], [8, 36, 110, 2], [10, 39, 90, 1], [12, 43, 100, 2], [14, 46, 90, 1]],
    "Chords": [[0, 48, 90, 7], [0, 55, 90, 7], [0, 58, 90, 7], [0, 63, 90, 7], [8, 44, 90, 7], [8, 51, 90, 7], [8, 55, 90, 7], [8, 60, 90, 7]],
    "Arp": [[0, 60, 100, 1], [1, 67, 80, 1], [2, 72, 90, 1], [3, 75, 80, 1], [4, 79, 100, 1], [5, 75, 80, 1], [6, 72, 90, 1], [7, 67, 80, 1],
      [8, 56, 100, 1], [9, 63, 80, 1], [10, 68, 90, 1], [11, 72, 80, 1], [12, 75, 100, 1], [13, 72, 80, 1], [14, 68, 90, 1], [15, 63, 80, 1]],
    "Held note": [[0, 48, 100, 16]],
  },
  // Overlapping notes are played legato: hammer-ons and pull-offs, or slides
  // with the patch's technique "slide".
  carveElectricBass: {
    "Groove": [[0, 28, 110, 2], [3, 28, 80, 1], [4, 40, 100, 1], [6, 28, 90, 2], [8, 31, 110, 2], [10, 33, 100, 2], [12, 35, 100, 1], [14, 36, 90, 2]],
    "Legato": [[0, 33, 110, 3], [2, 35, 100, 2], [4, 36, 100, 4], [8, 28, 110, 3], [10, 31, 100, 2], [12, 33, 100, 4]],
    "Held note": [[0, 28, 100, 16]],
  },
  // Struck and let go, as a pianist plays: the pedal is the patch's switch.
  carvePiano: {
    "Chords": [[0, 48, 80, 7], [0, 55, 70, 7], [0, 60, 75, 7], [0, 64, 80, 7], [8, 45, 80, 7], [8, 52, 70, 7], [8, 57, 75, 7], [8, 60, 80, 7]],
    "Melody": [[0, 72, 90, 2], [2, 76, 80, 2], [4, 79, 95, 3], [7, 77, 70, 1], [8, 76, 85, 2], [10, 74, 75, 2], [12, 72, 90, 4], [0, 48, 70, 8], [8, 43, 70, 8]],
    "Low and high": [[0, 28, 110, 4], [4, 40, 90, 4], [8, 84, 100, 2], [10, 96, 90, 2], [12, 103, 80, 4]],
    "Held note": [[0, 60, 100, 16]],
  },
  // A note started over a held one is joined to it as the patch's Legato
  // says (a hammer-on, a slide); notes apart are plucked.
  carveBassModel: {
    "Groove": [[0, 28, 110, 2], [3, 28, 80, 1], [4, 40, 100, 1], [6, 28, 90, 2], [8, 31, 110, 2], [10, 33, 100, 2], [12, 35, 100, 1], [14, 36, 90, 2]],
    "Legato": [[0, 33, 110, 3], [2, 35, 100, 2], [4, 36, 100, 4], [8, 28, 110, 3], [10, 31, 100, 2], [12, 33, 100, 4]],
    "Octaves": [[0, 28, 110, 1], [2, 40, 100, 1], [4, 28, 110, 1], [6, 40, 100, 1], [8, 31, 110, 1], [10, 43, 100, 1], [12, 33, 110, 1], [14, 45, 100, 1]],
    "Held note": [[0, 28, 100, 16]],
  },
  // On the General MIDI kit's notes; the closed hat chokes the open one.
  carveAcousticDrums: {
    "Rock": [[0, 36, 120, 1], [4, 38, 110, 1], [8, 36, 120, 1], [10, 36, 90, 1], [12, 38, 110, 1],
      [0, 42, 90, 1], [2, 42, 60, 1], [4, 42, 85, 1], [6, 42, 60, 1], [8, 42, 90, 1], [10, 42, 60, 1], [12, 42, 85, 1], [14, 46, 80, 1], [0, 49, 100, 1]],
    "Ride and toms": [[0, 36, 115, 1], [8, 36, 105, 1], [4, 37, 90, 1], [12, 37, 90, 1],
      [0, 51, 90, 1], [2, 51, 70, 1], [4, 51, 85, 1], [6, 51, 70, 1], [8, 53, 95, 1], [10, 51, 70, 1], [11, 50, 100, 1], [13, 45, 105, 1], [15, 43, 110, 1]],
    "Percussion": [[0, 63, 100, 1], [3, 62, 80, 1], [6, 64, 95, 1], [8, 60, 90, 1], [10, 61, 85, 1], [12, 56, 90, 1], [14, 75, 90, 1],
      [0, 70, 70, 1], [2, 70, 60, 1], [4, 70, 70, 1], [6, 70, 60, 1], [8, 70, 70, 1], [10, 70, 60, 1], [12, 70, 70, 1], [14, 70, 60, 1]],
  },
  // The sample, repitched: the built-in pluck, or whatever was dropped in.
  // Slice 1 is on note 36: the built-in break's sixteenths in order, then
  // cut up.
  carveBreak: {
    "As recorded": Array.from({ length: 16 }, (_, s) => [s, 36 + s, 110, 1]),
    "Chopped": [0, 1, 4, 3, 8, 9, 12, 4, 0, 2, 4, 6, 12, 12, 14, 15].map((slice, s) => [s, 36 + slice, s % 4 ? 95 : 120, 1]),
    "Stutter": [[0, 36, 120, 1], [1, 36, 90, 1], [2, 36, 100, 1], [3, 40, 110, 1], [4, 40, 110, 2], [6, 42, 90, 1], [7, 43, 90, 1],
      [8, 36, 120, 2], [10, 46, 100, 1], [11, 48, 100, 1], [12, 48, 80, 1], [13, 48, 90, 1], [14, 48, 100, 1], [15, 48, 120, 1]],
  },
  carveSampler: {
    "Melody": [[0, 60, 110, 2], [2, 63, 90, 2], [4, 67, 100, 2], [6, 70, 90, 2], [8, 72, 110, 3], [11, 70, 80, 1], [12, 67, 100, 4]],
    "Chords": [[0, 48, 100, 7], [0, 55, 90, 7], [0, 60, 90, 7], [0, 63, 90, 7], [8, 44, 100, 7], [8, 51, 90, 7], [8, 56, 90, 7], [8, 60, 90, 7]],
    "Root, again and again": [0, 2, 4, 6, 8, 10, 12, 14].map((s) => [s, 60, s % 4 ? 90 : 120, 1]),
  },
  // The preset chosen: the built-in font's, or a dropped font's.
  carveSoundFont: {
    "Melody": [[0, 60, 110, 2], [2, 64, 90, 2], [4, 67, 100, 2], [6, 72, 90, 2], [8, 71, 110, 3], [11, 67, 80, 1], [12, 64, 100, 4]],
    "Chords": [[0, 48, 100, 7], [0, 55, 90, 7], [0, 60, 90, 7], [0, 64, 90, 7], [8, 45, 100, 7], [8, 52, 90, 7], [8, 57, 90, 7], [8, 60, 90, 7]],
    "Bass line": [[0, 36, 120, 2], [3, 36, 90, 1], [4, 43, 100, 2], [8, 34, 120, 2], [11, 34, 90, 1], [12, 41, 100, 2], [14, 43, 90, 2]],
  },
  carveGabberKick: {
    "Four on the floor": [[0, 36, 120, 1], [4, 36, 120, 1], [8, 36, 120, 1], [12, 36, 120, 1]],
    "Eighths": [0, 2, 4, 6, 8, 10, 12, 14].map((s) => [s, 36, s % 4 ? 100 : 127, 1]),
    "Melodic": [[0, 36, 120, 1], [4, 36, 120, 1], [8, 39, 120, 1], [12, 34, 120, 1]],
  },
};

function fillPatterns() {
  const sel = el("pattern");
  const names = Object.keys(PATTERNS[state.type] ?? {});
  sel.replaceChildren(...names.map((n) => new Option(n, n)));
  sel.value = names.includes(state.patterns[state.type]) ? state.patterns[state.type] : names[0];
  sel.onchange = () => { state.patterns[state.type] = sel.value; save(); sendLoop(true); };
}

function sendLoop(restart = false) {
  const events = (PATTERNS[state.type]?.[el("pattern").value] ?? []).map(([step, note, velocity, length]) => ({ step, note, velocity, length }));
  post({ type: "loop", loop: { on: state.loop, steps: 16, events }, restart });
}

el("loop").onchange = (e) => { state.loop = e.target.checked; save(); sendLoop(true); };
el("out-level").onchange = (e) => {
  state.outLevel = Math.min(6, Math.max(-40, Number(e.target.value) || 0));
  e.target.value = state.outLevel;
  save();
  if (audio) audio.out.gain.value = Math.pow(10, state.outLevel / 20);
};

el("bpm").onchange = (e) => {
  state.bpm = Math.min(300, Math.max(40, Number(e.target.value) || 120));
  e.target.value = state.bpm;
  save();
  post({ type: "bpm", bpm: state.bpm });
};

// ---------------------------------------------------------------------------
// Scope and spectrum

function draw() {
  const { analyser, ctx } = audio;
  const scope = el("scope"), spectrum = el("spectrum");
  const time = new Float32Array(analyser.fftSize);
  const freq = new Float32Array(analyser.frequencyBinCount);
  const accent = getComputedStyle(document.documentElement).getPropertyValue("--accent");

  const frame = () => {
    analyser.getFloatTimeDomainData(time);
    analyser.getFloatFrequencyData(freq);

    let c = scope.getContext("2d");
    c.clearRect(0, 0, scope.width, scope.height);
    c.strokeStyle = accent;
    c.beginPath();
    // From a rising zero crossing, so a steady tone stands still.
    let start = 0;
    for (let i = 1; i < time.length / 2; i++) if (time[i - 1] < 0 && time[i] >= 0) { start = i; break; }
    const span = 1024;
    for (let x = 0; x < scope.width; x++) {
      const v = time[start + Math.floor((x / scope.width) * span)] ?? 0;
      const y = scope.height / 2 - v * scope.height * 0.45;
      x ? c.lineTo(x, y) : c.moveTo(x, y);
    }
    c.stroke();

    c = spectrum.getContext("2d");
    c.clearRect(0, 0, spectrum.width, spectrum.height);
    c.fillStyle = "#2f323a";
    for (const f of [100, 1000, 10000]) {
      const x = (Math.log(f / 20) / Math.log(20000 / 20)) * spectrum.width;
      c.fillRect(x, 0, 1, spectrum.height);
    }
    c.strokeStyle = accent;
    c.beginPath();
    const nyquist = ctx.sampleRate / 2;
    for (let x = 0; x < spectrum.width; x++) {
      const f = 20 * Math.pow(20000 / 20, x / spectrum.width);
      const db = freq[Math.min(freq.length - 1, Math.round((f / nyquist) * freq.length))];
      const y = spectrum.height * (1 - (Math.max(-100, db) + 100) / 100);
      x ? c.lineTo(x, y) : c.moveTo(x, y);
    }
    c.stroke();
    requestAnimationFrame(frame);
  };
  frame();
}

// ---------------------------------------------------------------------------

async function main() {
  const r = await fetch("generators.json", { cache: "no-store" });
  const json = await r.json();
  generators = json.generators;
  try {
    await loadEffectWasm();
    effects = (json.effects ?? []).filter((e) => isPorted(e.type));
  } catch (err) {
    setStatus(String(err), true);
  }
  if (!generators.some((g) => g.type === state.type)) state.type = generators[0].type;
  state.outLevel ??= -6;
  el("bpm").value = state.bpm;
  el("out-level").value = state.outLevel;
  el("loop").checked = state.loop;
  fillGenerators();
  fillPresets();
  buildControls();
  fillEffects();
  buildEffect();
  fillPatterns();
  updatePiano();
  startMidi();
  pollBuild();
  setStatus("Press Start audio, then play with A–; or turn on Loop.");
}

// For the console and for checks driving the page: the audio graph, the
// state, and a way to play without the keyboard.
window.playground = { audio: () => audio, state: () => state, noteOn, noteOff, importText, selectGenerator, effects: () => effects };

main().catch((err) => setStatus(String(err), true));
