// The app's icons (iconoir.js), drawn as IconButton.h draws them.

import { ICONS } from "./iconoir.js";

// Iconoir leaves a margin round every icon, for setting them in text; the
// widest reach 1.25 to 22.75. The page leaves its own, as the app does.
const EDGE = 1.25, USED = 21.5;

// How large, and how thick its lines, is style.css's to say (.icon).
export function icon(name) {
  const make = (tag, props) => {
    const el = document.createElementNS("http://www.w3.org/2000/svg", tag);
    for (const [key, value] of Object.entries(props)) el.setAttribute(key, value);
    return el;
  };
  const svg = make("svg", { class: "icon", viewBox: `${EDGE} ${EDGE} ${USED} ${USED}`, "aria-hidden": "true" });
  const [stroke, fill] = ICONS[name];
  if (stroke) svg.append(make("path", { d: stroke }));
  if (fill) svg.append(make("path", { d: fill, fill: "currentColor" }));
  return svg;
}

// What a button shows: the icon, with a word beside it or alone.
export function setFace(button, name, text = "") {
  button.classList.add("iconed");
  button.replaceChildren(icon(name), ...(text ? [Object.assign(document.createElement("span"), { textContent: text })] : []));
}

// On a canvas, in the current colours of `g`: `size` pixels square from (x, y).
const parsed = new Map();
export function drawIcon(g, name, x, y, size) {
  if (!parsed.has(name)) parsed.set(name, ICONS[name].map((d) => new Path2D(d)));
  const [stroke, fill] = parsed.get(name), scale = size / USED;
  g.save();
  g.translate(x, y);
  g.scale(scale, scale);
  g.translate(-EDGE, -EDGE);
  g.lineWidth = Math.max(1.5, 1.2 / scale); // never so thin that a small one fades
  g.lineCap = g.lineJoin = "round";
  g.stroke(stroke);
  g.stroke(fill);
  g.fill(fill);
  g.restore();
}
