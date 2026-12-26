// The Generator panel: the knobs of a row's instrument and of the effects
// after it, or of a bus's or the master's effects, left to right as the sound
// goes through them. Each plugin is drawn from
// the app's own layout by what the help pages draw it with (/play/, which is
// carve-core/web/www).

import { newId } from "./draw.js";
import { Gesture, button, iconButton, menu } from "./gesture.js";
import { renderControls } from "./play/controls.js";
import { effectGraph, loadEffectWasm, valuesOf } from "./play/effects.js";
import { renderLayout } from "./play/layout.js";
import { sfzEditor, sfzParams, sfzShown } from "./sfz.js";
import { singerEditor, singerShown } from "./singer.js";
import { playsFiles, soundEditor, soundsShown } from "./sounds.js";
import { words } from "./words.js";

let plugins = null; // by type: params, choices, presets, layout
let loading = null;
async function loadPlugins(module) {
  const [response] = await Promise.all([fetch("play/generators.json"), loadEffectWasm(await module)]);
  if (!response.ok) throw new Error(response.statusText);
  const { generators, effects } = await response.json();
  plugins = new Map([...generators, ...effects].map((p) => [p.type, p]));
}

// What of a row can be automated, the fader and the pan first: { target, param,
// name, min, max, value: where it stands, reversed }.
const offered = new Map(); // by type
export async function paramsOf(row, engine, module, media) {
  await (loading ??= loadPlugins(module).finally(() => plugins || (loading = null)));
  const of = ({ plugin, values }, target, suffix) => {
    if (plugin === "carveSfz") return sfzParams(values, media.get(row.sounds[0]?.key)?.sfz);
    if (!plugins.has(plugin)) return [];
    if (!offered.has(plugin)) offered.set(plugin, engine.params(plugin));
    const knobs = new Map(plugins.get(plugin).params.map((p) => [p.property, p]));
    return offered.get(plugin).filter(([, property]) => knobs.has(property)).map(([param, property, min, max, standard]) => {
      const set = valueOf(values[property]);
      return { target, param, name: knobs.get(property).name + suffix, min, max, value: typeof set === "number" ? set : standard, reversed: knobs.get(property).reversed };
    });
  };
  return [...FADERS, ...(row.instrument ? of(row.instrument, "instrument", "") : []), ...row.effects.flatMap((e) => (e.plugin ? of(e, e.id, ` (${e.name})`) : []))];
}
export const FADERS = [
  { target: "volume", param: "", name: "Volume", min: 0, max: 1, value: 0.65 },
  { target: "pan", param: "", name: "Pan", min: -1, max: 1, value: 0 },
];

// As a number where it is one: the song has its knobs as text.
const valueOf = (text) => (text === undefined || text === "" || !Number.isFinite(Number(text)) ? text : Number(text));

export class GeneratorPanel {
  // `host`: edit, end, song(), rate(), sound(row, key, velocity).
  constructor(root, host, module) {
    this.root = root;
    this.host = host;
    this.module = module;
    this.gesture = new Gesture(host);
    this.of = null; // whose: { generator: id }, { group: id }, { return: id }, "master"
    this.shown = ""; // what the panel was built for
    this.editors = [];
    root.addEventListener("pointerdown", () => this.gesture.hold(), true);
  }

  show(of) {
    this.of = of;
    this.refresh();
  }

  // The strip in the song, and its chains.
  #strip() {
    const song = this.host.song();
    if (!song || !this.of) return null;
    if (this.of === "master") return { name: "Master", chains: [["master", song.master.effects], ["mastering", song.master.mastering]] };
    const [kind, id] = Object.entries(this.of)[0];
    const strip = { generator: song.rows, group: song.groups, return: song.returns }[kind].find((s) => s.id === id);
    return strip && { ...strip, chains: [[this.of, strip.effects]], row: kind === "generator" ? strip : null };
  }

  async refresh() {
    if (this.root.hidden) return;
    if (!plugins) {
      try {
        await (loading ??= loadPlugins(this.module));
      } catch (e) {
        loading = null;
        this.root.textContent = words.noEditors(e.message);
        return;
      }
    }
    const strip = this.#strip();
    // Built again only when there is something else to show, so a knob being
    // turned stays under the pointer.
    const rows = this.host.song()?.rows.map((r) => [r.id, r.name, r.type]);
    const what = JSON.stringify([this.of, strip?.name, strip?.instrument?.plugin, this.of === "master" && this.host.mastering(), rows, soundsShown(strip?.row, this.host.media), singerShown(strip?.row, this.host.media), sfzShown(strip?.row, this.host.media), strip?.chains.map(([, c]) => c.map((e) => [e.id, e.plugin, e.enabled, e.source]))]);
    if (what === this.shown) return this.editors.forEach((e) => e.refresh());
    const { scrollLeft } = this.root, same = this.name === strip?.name;
    this.shown = what;
    this.name = strip?.name;
    this.editors = [];
    this.root.replaceChildren(...(strip ? this.#build(strip) : []));
    this.root.scrollLeft = same ? scrollLeft : 0;
  }

  #build(strip) {
    const out = [];
    if (strip.row) {
      const { instrument } = strip.row;
      const values = () => this.#strip()?.row?.instrument?.values ?? {};
      if (instrument && plugins.has(instrument.plugin)) out.push(this.#plugin(strip.name, instrument.plugin, this.of, null, values, []));
      else if (playsFiles(strip.row.type) || strip.row.voice || strip.row.type === "sfz") {
        const editor = (strip.row.voice ? singerEditor : strip.row.type === "sfz" ? sfzEditor : soundEditor)(() => this.#strip()?.row ?? strip.row, this.host, this.gesture);
        this.editors.push(editor);
        out.push(this.#box(strip.name, [], editor.element));
      } else out.push(this.#box(strip.name, [], Object.assign(document.createElement("p"), { textContent: strip.row.family === "audio" ? words.audioRow : strip.row.family === "visual" ? words.visualRow : words.noKnobs })));
      out[0].querySelector(".head").append(iconButton("trash", words.removeTrack(strip.name), () => this.host.edit([{ op: "removeGenerator", id: strip.row.id }])));
    } else out.push(Object.assign(document.createElement("h2"), { textContent: strip.name }));
    for (const [of, chain] of strip.chains) {
      const on = this.host.mastering();
      if (of === "mastering") {
        const mode = button("MASTERING", words.mastering, () => this.host.master(), "mode");
        mode.setAttribute("aria-pressed", on);
        out.push(this.#box(mode, [], Object.assign(document.createElement("p"), { textContent: on ? words.masteringOn : words.masteringOff })));
      }
      chain.forEach((effect, i) => {
        const box = this.#effect(of, chain, effect, i, strip);
        if (of === "mastering" && !on) box.classList.add("unheard");
        out.push(box);
      });
      const add = menu(words.addEffect, [["", `+ ${words.effect}`], ...this.host.song().effectTypes], "", (kind) => this.host.edit([{ op: "addEffect", of, id: newId(), kind }]));
      add.className = "add";
      out.push(add);
    }
    return out;
  }

  #box(title, controls, body) {
    const box = Object.assign(document.createElement("div"), { className: "plugin" });
    const head = Object.assign(document.createElement("div"), { className: "head" });
    head.append(...(typeof title === "string" ? [Object.assign(document.createElement("strong"), { textContent: title })] : [title]), ...controls);
    box.append(head, body);
    return box;
  }

  #effect(of, chain, effect, i, strip) {
    const set = (props) => this.host.edit([{ op: "effect", of, id: effect.id, set: props }]);
    const move = (to) => this.host.edit([{ op: "moveEffect", of, id: effect.id, to }]);
    const controls = [
      iconButton("earlier", words.earlier, () => move(i - 1)),
      iconButton("later", words.later, () => move(i + 1)),
      iconButton("close", words.remove(effect.name), () => this.host.edit([{ op: "removeEffect", of, id: effect.id }])),
    ];
    controls[0].disabled = i === 0;
    controls[1].disabled = i === chain.length - 1;
    const on = document.createElement("label");
    const box = Object.assign(document.createElement("input"), { type: "checkbox", checked: effect.enabled });
    box.addEventListener("change", () => set({ enabled: box.checked ? null : 0 }));
    on.append(box, Object.assign(document.createElement("strong"), { textContent: effect.name }));
    if (effect.hears === "kick" ? strip.chains.length === 1 : effect.hears && strip.row) {
      const others = this.host.song().rows.filter((r) => r.id !== strip.id && (effect.hears === "kick" ? r.type === "gabber-kick" : r.family !== "visual"));
      const pick = (id) => set({ sidechainSource: null, duckSource: null, ...(id && { [effect.sourceKey]: id }) });
      controls.unshift(menu(words.hears, [["", words.hearsNone], ...others.map((r) => [r.id, r.name])], effect.source, pick));
    }
    if (!plugins.has(effect.plugin)) return this.#box(on, controls, Object.assign(document.createElement("p"), { textContent: words.noKnobs }));
    const now = () => this.#strip()?.chains.flatMap((c) => c[1]).find((e) => e.id === effect.id)?.values ?? {};
    const made = this.#plugin(on, effect.plugin, of, effect.id, now, controls);
    made.classList.add("effect");
    made.classList.toggle("off", !effect.enabled);
    return made;
  }

  #plugin(title, type, of, effect, values, controls) {
    const plugin = plugins.get(type);
    const knobs = (set) => ({ op: "knobs", of, ...(effect && { effect }), set });
    let turned = {}, step = null; // what this gesture has turned so far
    const host = {
      value: (property) => valueOf(values()[property]),
      set: (property, value) => {
        if (step !== this.gesture.step || !step) turned = {};
        turned[property] = value ?? null;
        this.gesture.say(`${effect ?? "instrument"}`, knobs({ ...turned }));
        step = this.gesture.step;
      },
      padDown: (note) => this.host.sound(this.#strip().row, note, 0.8),
      padUp: () => this.host.sound(null),
      graph: (name, xs) => effectGraph(type, name, valuesOf(plugin, values()), this.host.rate(), xs),
    };
    const editor = plugin.layout ? renderLayout(plugin.layout, plugin.params, host) : renderControls(plugin, host);
    this.editors.push(editor);
    if (plugin.presets.length > 1) {
      // Everything a preset could say, back to its default but what it does.
      const all = [...plugin.params, ...plugin.choices].map((p) => p.property).concat(plugin.presets.flatMap((p) => Object.keys(p.settings)));
      const clean = Object.fromEntries(all.map((p) => [p, null]));
      const pick = menu(words.preset, [["", `${words.preset}…`], ...plugin.presets.map((p, i) => [String(i), p.name])], "", (i) => {
        this.host.edit([knobs({ ...clean, ...plugin.presets[i].settings })]);
        pick.value = "";
        pick.blur();
      });
      controls = [pick, ...controls];
    }
    const body = Object.assign(document.createElement("div"), { className: "body" });
    body.append(editor.element);
    return this.#box(title, controls, body);
  }
}
