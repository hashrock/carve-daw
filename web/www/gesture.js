// Edits that go on for a while: a fader dragged, a knob turned by the wheel.
// All of one is one step to undo, and each edit says all of what the gesture
// has done since it began (see web/src/document.rs).

import { newId } from "./draw.js";
import { setFace } from "./icons.js";

// A wheel or a key has no end of its own.
const QUIET_MS = 600;

export class Gesture {
  // `host`: edit(ops, step), end().
  constructor(host) {
    this.host = host;
    this.step = null;
    this.held = false;
    this.timer = 0;
    this.ops = new Map();
  }

  // A pointer went down on something: what follows is one step until it is up.
  hold() {
    this.finish();
    this.held = true;
    const up = () => {
      removeEventListener("pointerup", up, true);
      removeEventListener("pointercancel", up, true);
      this.held = false;
      // After the control's own handler has had its last word.
      setTimeout(() => !this.held && this.finish());
    };
    addEventListener("pointerup", up, true);
    addEventListener("pointercancel", up, true);
  }

  // `op` takes the place of the one said before under the same key.
  say(key, op) {
    // Another thing turned by wheel or key is another step.
    if (!this.held && !this.ops.has(key)) this.finish();
    this.step ??= newId();
    this.ops.set(key, op);
    this.host.edit([...this.ops.values()], this.step);
    clearTimeout(this.timer);
    if (!this.held) this.timer = setTimeout(() => this.finish(), QUIET_MS);
  }

  finish() {
    clearTimeout(this.timer);
    if (!this.step) return;
    this.step = null;
    this.ops.clear();
    this.host.end();
  }
}

// A level to drag, across or up: a pan, a send, a fader. It moves from where
// it was taken hold of rather than jumping to the pointer; a double click
// puts it back. `of`: read() to a position 0 to 1, write(position), text(),
// reset(), and `label`, `vertical`.
export function slider(gesture, of) {
  const el = Object.assign(document.createElement("div"), { className: `slider${of.vertical ? " vertical" : ""}`, tabIndex: 0, title: of.label });
  el.setAttribute("role", "slider");
  el.setAttribute("aria-label", of.label);
  const fill = document.createElement("i"), text = document.createElement("span");
  el.append(fill, text);
  const write = (position) => of.write(Math.min(1, Math.max(0, position)));
  el.addEventListener("pointerdown", (e) => {
    if (e.button !== 0) return;
    el.setPointerCapture(e.pointerId);
    gesture.hold();
    let at = of.read(), last = of.vertical ? -e.clientY : e.clientX;
    const long = of.vertical ? el.clientHeight : el.clientWidth;
    el.onpointermove = (m) => {
      const now = of.vertical ? -m.clientY : m.clientX;
      if (now === last) return;
      at += ((now - last) / long) * (m.shiftKey ? 0.2 : 1);
      last = now;
      write(at);
    };
    el.onpointerup = el.onpointercancel = () => (el.onpointermove = null);
  });
  el.addEventListener("dblclick", () => of.reset());
  el.addEventListener("keydown", (e) => {
    const by = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1 }[e.key];
    if (!by || e.metaKey || e.ctrlKey) return;
    e.preventDefault();
    e.stopPropagation();
    write(of.read() + by * (e.shiftKey ? 0.002 : 0.01));
  });
  const refresh = () => {
    const at = of.read(), from = of.centred ? 0.5 : 0;
    const [a, b] = [Math.min(at, from), Math.max(at, from)].map((v) => `${v * 100}%`);
    if (of.vertical) Object.assign(fill.style, { bottom: a, top: `calc(100% - ${b})` });
    else Object.assign(fill.style, { left: a, right: `calc(100% - ${b})` });
    text.textContent = of.text();
    el.setAttribute("aria-valuetext", of.text());
  };
  refresh();
  return { element: el, refresh };
}

export const button = (text, title, act, className = "") => {
  const el = Object.assign(document.createElement("button"), { textContent: text, title, className });
  el.setAttribute("aria-label", title);
  el.addEventListener("click", act);
  return el;
};
// With an icon, and `text` beside it if there is any.
export const iconButton = (name, title, act, { className, text } = {}) => {
  const el = button("", title, act, className);
  setFace(el, name, text);
  return el;
};
// [value, text] each.
export const menu = (title, options, value, act) => {
  const el = Object.assign(document.createElement("select"), { title });
  el.setAttribute("aria-label", title);
  el.append(...options.map(([v, text]) => new Option(text, v, false, v === value)));
  el.addEventListener("change", () => act(el.value));
  return el;
};
