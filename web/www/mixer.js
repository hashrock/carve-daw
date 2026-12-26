// The mixer: a strip per row, per group, per return, and the master's. The
// same levels the app's has (src/app/ChannelStrip.h), on its fader's taper.

import { newId, rowColour } from "./draw.js";
import { Gesture, button, iconButton, menu, slider } from "./gesture.js";
import { words } from "./words.js";

// app/FaderTaper.h
export const positionOf = (db) => (db > -100 ? Math.min(1, Math.exp((db - 6) / 20)) : 0);
export const dbOf = (position) => (position > 0 ? Math.max(-100, 20 * Math.log(position) + 6) : -100);
export const dbText = (db) => (db > -100 ? db.toFixed(1) : "-inf");
const round = (v, by) => Math.round(v * by) / by;
// A send's: straight in dB, and off at the bottom.
const SEND_OFF = -60, SEND_TOP = 6;
const panText = (pan) => (Math.abs(pan) < 0.005 ? "C" : `${pan < 0 ? "L" : "R"}${Math.round(Math.abs(pan) * 100)}`);

// Whose levels the player reports, in the order `setLevels` takes them.
export const levelIds = (song) => [...song.rows.map((r) => r.id), ...song.groups.map((g) => `group:${g.id}`), ...song.returns.map((r) => `return:${r.id}`), "master"];

export class Mixer {
  // `host`: edit, end, song(), choose(row), openStrip(of).
  constructor(root, host) {
    this.root = root;
    this.host = host;
    this.gesture = new Gesture(host);
    this.shown = "";
    this.parts = []; // what follows the song's values
    this.meters = [];
    this.levels = [];
    this.row = null;
  }

  setRow(id) {
    this.row = id;
    for (const el of this.root.children) el.classList.toggle("chosen", el.dataset.row === id);
  }

  refresh() {
    const song = this.host.song();
    if (this.root.hidden || !song) return;
    const chain = (s) => s.effects.map((e) => [e.id, e.name, e.enabled]);
    const what = JSON.stringify([
      song.rows.map((r) => [r.id, r.name, r.family, r.group, chain(r)]),
      [...song.groups, ...song.returns].map((b) => [b.id, b.name, chain(b)]), chain(song.master), song.master.mastering.map((e) => [e.name, e.enabled]), this.host.mastering(),
    ]);
    if (what !== this.shown) {
      const { scrollLeft } = this.root;
      this.shown = what;
      this.parts = [];
      this.meters = [];
      this.root.replaceChildren(...this.#build(song));
      this.root.scrollLeft = scrollLeft;
      this.setRow(this.row);
    }
    this.parts.forEach((refresh) => refresh());
  }

  setLevels(peaks) {
    if (this.root.hidden) return;
    this.meters.forEach((meter, i) => {
      const level = (this.levels[i] = Math.max(peaks[i] ?? 0, (this.levels[i] ?? 0) * 0.85));
      if (!meter) return;
      // -60 dB to 0, and what it is over.
      const at = Math.min(1, Math.max(0, 1 + Math.log10(Math.max(1e-6, level)) / 3));
      meter.style.transform = `scaleY(${at.toFixed(3)})`;
      meter.className = level > 1 ? "over" : level > 0.501 ? "hot" : "";
    });
  }

  #build(song) {
    const now = (list, id) => () => this.host.song()[list].find((s) => s.id === id);
    const strips = song.rows.map((r, i) => {
      // Pictures make no sound: no strip, but their place among the levels.
      if (r.family === "visual") return this.meters.push(null), null;
      return this.#strip({ generator: r.id }, now("rows", r.id), { colour: rowColour(i), song, home: -6, solo: true, pan: true });
    });
    for (const g of song.groups) strips.push(this.#strip({ group: g.id }, now("groups", g.id), { colour: "#8a8a94", song, home: 0, solo: true, pan: true }));
    for (const r of song.returns) strips.push(this.#strip({ return: r.id }, now("returns", r.id), { colour: "#5a7a9a", song, home: 0 }));
    const add = iconButton("plus", words.addReturn, () => this.host.edit([{ op: "addBus", of: { return: newId() }, name: `Return ${song.returns.length + 1}` }]), { className: "add", text: "Return" });
    const master = this.#strip("master", () => ({ name: "Master", ...this.host.song().master }), { colour: "#e08a3c", song, home: 0 });
    return [...strips.filter(Boolean), add, master];
  }

  #strip(of, now, { colour, song, home, solo, pan }) {
    const el = Object.assign(document.createElement("div"), { className: "strip" });
    el.style.borderTopColor = colour;
    const first = now(), isRow = of.generator !== undefined;
    if (isRow) el.dataset.row = of.generator;
    const set = (key, props) => this.gesture.say(`${JSON.stringify(of)}${key}`, { op: "strip", of, set: props });
    const at = (part) => {
      this.parts.push(part.refresh);
      return part.element;
    };

    const name = button(first.name, words.openStrip, () => this.host.openStrip(of), "name");
    const effects = Object.assign(document.createElement("div"), { className: "effects" });
    const list = (chain) => chain.map((e) => button(e.name.replace(/ \(.*/, ""), words.openStrip, () => this.host.openStrip(of), e.enabled ? "" : "off"));
    effects.append(...list(first.effects), iconButton("plus", words.addEffect, () => this.host.openStrip(of, !first.mastering)));
    if (first.mastering) {
      const on = this.host.mastering(), mode = button("MASTERING", words.mastering, () => this.host.master(), "mode");
      mode.setAttribute("aria-pressed", on);
      const heard = Object.assign(document.createElement("div"), { className: on ? "effects" : "effects unheard" });
      heard.append(...list(first.mastering), iconButton("plus", words.addMastering, () => this.host.openStrip(of, true)));
      effects.append(mode, heard);
    }
    el.append(name, effects);

    if (isRow)
      for (const bus of song.returns) {
        const db = () => now()?.sends[bus.id] ?? SEND_OFF;
        const send = (v) => this.gesture.say(`send ${of.generator} ${bus.id}`, { op: "send", generator: of.generator, to: bus.id, db: v });
        el.append(at(slider(this.gesture, {
          label: words.sendTo(bus.name),
          read: () => (db() - SEND_OFF) / (SEND_TOP - SEND_OFF),
          write: (p) => {
            const v = round(SEND_OFF + p * (SEND_TOP - SEND_OFF), 10);
            send(v <= SEND_OFF + 0.5 ? null : v);
          },
          text: () => `${bus.name.replace(/^Return /, "R")} ${db() > SEND_OFF ? db().toFixed(1) : "–"}`,
          reset: () => send(null),
        })));
      }
    if (pan)
      el.append(at(slider(this.gesture, {
        label: "Pan", centred: true,
        read: () => ((now()?.pan ?? 0) + 1) / 2,
        write: (p) => set("pan", { pan: Math.abs(p - 0.5) < 0.01 ? 0 : round(p * 2 - 1, 100) }),
        text: () => panText(now()?.pan ?? 0),
        reset: () => set("pan", { pan: 0 }),
      })));

    const level = Object.assign(document.createElement("div"), { className: "level" });
    const meter = document.createElement("i");
    const well = Object.assign(document.createElement("div"), { className: "meter" });
    well.append(meter);
    this.meters.push(meter);
    const volume = () => now()?.volumeDb ?? home;
    level.append(at(slider(this.gesture, {
      label: words.volume, vertical: true,
      read: () => positionOf(volume()),
      write: (p) => set("volume", { volumeDb: round(dbOf(p), 100) }),
      text: () => "",
      reset: () => set("volume", { volumeDb: home }),
    })), well);

    const typed = Object.assign(document.createElement("input"), { className: "db", title: words.volume, inputMode: "text" });
    typed.setAttribute("aria-label", `${first.name} ${words.volume} (dB)`);
    typed.addEventListener("focus", () => typed.select());
    typed.addEventListener("keydown", (e) => e.key === "Enter" && typed.blur());
    typed.addEventListener("change", () => {
      const db = /^-?inf/i.test(typed.value.trim()) ? -100 : parseFloat(typed.value);
      if (Number.isFinite(db)) this.host.edit([{ op: "strip", of, set: { volumeDb: Math.min(6, Math.max(-100, db)) } }]);
      typed.value = dbText(volume());
    });
    this.parts.push(() => document.activeElement !== typed && (typed.value = dbText(volume())));
    el.append(level, typed);

    const keys = Object.assign(document.createElement("div"), { className: "keys" });
    const key = (text, property, title) => {
      const b = button(text, title, () => this.host.edit([{ op: "strip", of, set: { [property]: now()[property] ? 0 : 1 } }]), property);
      this.parts.push(() => b.setAttribute("aria-pressed", !!now()?.[property]));
      keys.append(b);
    };
    if (of !== "master") key("M", "mute", "Mute");
    if (solo) key("S", "solo", "Solo");
    if (of !== "master" && !isRow) keys.append(iconButton("trash", words.remove(first.name), () => this.host.edit([{ op: "removeBus", of }])));
    el.append(keys);
    if (isRow)
      el.append(menu(words.output, [["", "Master"], ...song.groups.map((g) => [g.id, g.name]), ["new", words.newGroup]], first.group, (to) => {
        const id = to === "new" ? newId() : to;
        const made = to === "new" ? [{ op: "addBus", of: { group: id }, name: `Group ${song.groups.length + 1}` }] : [];
        this.host.edit([...made, { op: "strip", of, set: { groupId: id || null } }]);
      }));
    return el;
  }
}
