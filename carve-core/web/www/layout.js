// A generator's editor drawn from its layout table, as the app draws it
// (app/LayoutPage.cpp, app/Knobs.h): the same boxes, knobs, pads and sizes,
// from the same table (kernels/plugin/EditorLayout.h, dumped into
// generators.json by carve-render --dump-web-generators). A change to a
// layout is made once, in the table, and shows in both.
//
// The sizes below are the app's constants; keep them in step with
// LayoutPage.h, KnobSection and Knob.

import { toProportion, fromProportion, format } from "./values.js";

// LayoutPage
const COLUMN = 62, GAP = 6, MARGIN = 6, PAD_HEIGHT = 48, GRAPH_HEIGHT = 132;
// LayoutPage::Graph: its points, and the frequency axis's 20Hz-20kHz
const GRAPH_POINTS = 192, MIN_HZ = 20, MAX_HZ = 20000;
// KnobSection
const HEADER = 26, HEADER_CONTROL = 22, HEADER_GAP = 6, PADDING = 6, ROW_GAP = 4, KNOB_GAP = 2;
// Knob
const DIAMETERS = { small: 26, medium: 36, large: 48, xlarge: 64 };
const LABEL_HEIGHT = 15;

const COLOURS = {
  page: "#232327", box: "#2a2a31", accent: "#e0a24f",
  name: "#b8b8c0", value: "#f0f0f4",
  grid: "#3a3a42", gridZero: "#4a4a54", gridLine: "#34343c", gridText: "#7a7a84",
  pad: "#3a3a42", padHover: "#4a4a54", padText: "#e8e8ec", padLitText: "#232327",
};

export const FONT_FAMILY = '-apple-system, "Helvetica Neue", Helvetica, Arial, sans-serif';
const LABEL_FONT = `13px ${FONT_FAMILY}`;
const TITLE_FONT = `bold 14px ${FONT_FAMILY}`;
const ROW_FONT = `14px ${FONT_FAMILY}`;

const measure = (() => {
  const c = document.createElement("canvas").getContext("2d");
  return (text, font) => { c.font = font; return Math.round(c.measureText(text).width); };
})();

// ---------------------------------------------------------------------------
// The table as boxes, and their sizes, as LayoutPage::LayoutPage reads it.

// `drawable(item)`: whether a graph item can be drawn (the page leaves its
// box out otherwise, as the app does in a build without carve-core).
function parse(items, drawable) {
  const bands = [[]];
  let box = null;
  for (const item of items) {
    switch (item.kind) {
      case "pageRow": bands.push([]); box = null; break;
      case "graph":
        box = null;
        if (drawable(item)) bands.at(-1).push({ graph: item, columns: item.columns ?? 0 });
        break;
      case "section":
        box = { title: item.text ?? "", columns: item.columns ?? 0, centred: !!item.centred, pads: [], header: [], rows: [[]] };
        bands.at(-1).push(box);
        break;
      case "row": box?.rows.push([]); break;
      case "knob": box?.rows.at(-1).push(item); break;
      case "choice": case "toggle": box?.header.push(item); break;
      case "pad": box?.pads.push(item); break;
    }
  }
  return bands.filter((b) => b.length);
}

const knobWidth = (k) => Math.max(DIAMETERS[k.size] + 14, measure(k.text ?? "", LABEL_FONT) + 6);
const knobHeight = (k) => DIAMETERS[k.size] + LABEL_HEIGHT + 2;

function headerControlWidth(item) {
  if (item.kind === "toggle") return measure(item.text ?? "", ROW_FONT) + 30;
  return Math.max(60, ...item.options.split("|").map((o) => measure(o, ROW_FONT) + 46));
}

const hasHeader = (box) => box.title !== "" || box.header.length > 0;
const titleWidth = (box) => measure(box.title, TITLE_FONT) + 4;

function sectionWidth(box) {
  let width = 0;
  if (hasHeader(box)) {
    let header = box.title ? titleWidth(box) + HEADER_GAP : 0;
    for (const c of box.header) header += headerControlWidth(c) + HEADER_GAP;
    width = header - HEADER_GAP;
  }
  for (const row of box.rows) width = Math.max(width, row.reduce((w, k) => w + knobWidth(k) + KNOB_GAP, 0) - KNOB_GAP);
  return width + PADDING * 2;
}

function sectionHeight(box) {
  let height = (hasHeader(box) ? HEADER : 0) + PADDING;
  for (const row of box.rows) height += Math.max(0, ...row.map(knobHeight)) + ROW_GAP;
  return height - ROW_GAP + PADDING;
}

const fixedWidth = (columns) => columns * COLUMN + (columns - 1) * GAP;
const boxWidth = (box) => (box.columns > 0 ? fixedWidth(box.columns) : box.graph ? fixedWidth(4) : sectionWidth(box));
const boxHeight = (box) => (box.graph ? GRAPH_HEIGHT : (box.pads.length ? PAD_HEIGHT : 0) + sectionHeight(box));

// ---------------------------------------------------------------------------
// A graph box: LayoutPage::Graph::paint. The curve is the port's, from
// host.graph; only the drawing is here. The points across and the grid follow
// the item's axes (GraphAxes in EditorLayout.h):
//   frequency  log-spaced Hz over 20Hz-20kHz, dB up
//   amplitude  a waveshaper's level in from low to high, level out up
//   level      dB in from low to high, dB out up on the same scale
//   time       seconds from 0 to item.span, a gain (1 = untouched) up

const FREQUENCY_XS = Float32Array.from({ length: GRAPH_POINTS }, (_, i) => MIN_HZ * Math.pow(MAX_HZ / MIN_HZ, i / (GRAPH_POINTS - 1)));
const evenly = (from, to) => Float32Array.from({ length: GRAPH_POINTS }, (_, i) => from + ((to - from) * i) / (GRAPH_POINTS - 1));

function graphXs(item) {
  if (item.axes === "amplitude" || item.axes === "level") return evenly(item.low, item.high);
  if (item.axes === "time") return evenly(0, item.span);
  return FREQUENCY_XS;
}

// An amplitude graph: LayoutPage::Graph::paintTransfer. Square and centred,
// axes through zero, and the straight line a clean signal follows.
function drawTransfer(g, w, h, item, xs, ys) {
  const bounds = { x: 8, y: 6, w: w - 16, h: h - 12 };
  const side = Math.min(bounds.w, bounds.h);
  const area = { x: bounds.x + (bounds.w - side) / 2, y: bounds.y + (bounds.h - side) / 2, w: side, h: side };
  const clamp = (v) => Math.min(item.high, Math.max(item.low, v));
  const xFor = (v) => area.x + (area.w * (clamp(v) - item.low)) / (item.high - item.low);
  const yFor = (v) => area.y + area.h - (area.h * (clamp(v) - item.low)) / (item.high - item.low);
  g.lineWidth = 1;
  g.strokeStyle = COLOURS.gridLine;
  g.strokeRect(area.x + 0.5, area.y + 0.5, area.w - 1, area.h - 1);
  g.strokeStyle = COLOURS.gridZero;
  g.beginPath();
  g.moveTo(Math.round(xFor(0)) + 0.5, area.y); g.lineTo(Math.round(xFor(0)) + 0.5, area.y + area.h);
  g.moveTo(area.x, Math.round(yFor(0)) + 0.5); g.lineTo(area.x + area.w, Math.round(yFor(0)) + 0.5);
  g.stroke();
  g.strokeStyle = COLOURS.grid;
  g.beginPath(); g.moveTo(xFor(item.low), yFor(item.low)); g.lineTo(xFor(item.high), yFor(item.high)); g.stroke();
  if (!ys) return;
  g.beginPath();
  ys.forEach((v, i) => (i ? g.lineTo(xFor(xs[i]), yFor(v)) : g.moveTo(xFor(xs[i]), yFor(v))));
  g.strokeStyle = COLOURS.accent;
  g.lineWidth = 1.6;
  g.stroke();
}

function drawGraph(canvas, w, h, item, ys) {
  const scale = window.devicePixelRatio || 1;
  if (canvas.width !== w * scale || canvas.height !== h * scale) {
    canvas.width = w * scale;
    canvas.height = h * scale;
  }
  const g = canvas.getContext("2d");
  g.setTransform(scale, 0, 0, scale, 0, 0);
  g.clearRect(0, 0, w, h);

  if (item.axes === "amplitude") return drawTransfer(g, w, h, item, graphXs(item), ys);

  const area = { x: 8, y: 6, w: w - 16, h: h - 12 };
  const bottom = area.y + area.h;
  const low = item.low, high = item.high;
  const yFor = (v) => bottom - (area.h * (Math.min(high, Math.max(low, v)) - low)) / (high - low);
  const proportion = (hz) => Math.log(hz / MIN_HZ) / Math.log(MAX_HZ / MIN_HZ);
  g.font = `11px ${FONT_FAMILY}`;
  g.textBaseline = "middle";
  g.lineWidth = 1;

  const vertical = (x, text) => {
    x = Math.round(x) + 0.5;
    g.strokeStyle = COLOURS.grid;
    g.beginPath(); g.moveTo(x, area.y); g.lineTo(x, bottom); g.stroke();
    g.fillStyle = COLOURS.gridText;
    g.fillText(text, x + 2, bottom - 6);
  };
  // Every `step` up from low, labelled under the line but the bottom one.
  const horizontal = (step, zero, text) => {
    for (let v = Math.ceil(low / step) * step; v <= high + step * 0.001; v += step) {
      const y = Math.round(yFor(v)) + 0.5;
      g.strokeStyle = Math.abs(v - zero) < step * 0.001 ? COLOURS.gridZero : COLOURS.gridLine;
      g.beginPath(); g.moveTo(area.x, y); g.lineTo(area.x + area.w, y); g.stroke();
      if (y + 12 > bottom) continue; // the vertical lines' labels
      g.fillStyle = COLOURS.gridText;
      g.fillText(text(v), area.x + 2, y + 7);
    }
  };
  const db = (v) => `${Math.round(v)} dB`;

  if (item.axes === "level") {
    // Not at the left edge, where the output's levels are written.
    for (let v = Math.ceil(low / 12) * 12; v < high; v += 12) vertical(area.x + (area.w * (v - low)) / (high - low), v > low ? String(v) : "");
    horizontal(12, 0, db);
    // The diagonal: what goes in comes out.
    g.strokeStyle = COLOURS.gridZero;
    g.beginPath(); g.moveTo(area.x, bottom); g.lineTo(area.x + area.w, yFor(high)); g.stroke();
  } else if (item.axes === "time") {
    const span = item.span, step = span <= 0.6 ? 0.1 : span <= 1.5 ? 0.25 : 0.5;
    for (let t = step; t < span - step * 0.001; t += step) vertical(area.x + (area.w * t) / span, `${Math.round(t * 1000)} ms`);
    horizontal(0.25, 1, (v) => `${Math.round(v * 100)}%`);
  } else {
    for (const hz of [100, 1000, 10000]) vertical(area.x + area.w * proportion(hz), hz >= 1000 ? `${Math.round(hz / 1000)}k` : String(hz));
    horizontal(12, 0, db);
  }

  if (!ys) return;
  const curve = new Path2D();
  ys.forEach((v, i) => {
    const x = area.x + (area.w * i) / (ys.length - 1), y = yFor(v);
    i ? curve.lineTo(x, y) : curve.moveTo(x, y);
  });
  const fill = new Path2D(curve);
  fill.lineTo(area.x + area.w, bottom);
  fill.lineTo(area.x, bottom);
  fill.closePath();
  g.fillStyle = "rgba(224,162,79,0.13)";
  g.fill(fill);
  g.strokeStyle = COLOURS.accent;
  g.lineWidth = 1.6;
  g.stroke(curve);
}

// ---------------------------------------------------------------------------
// The knob's dial: RotaryDial::paint, line for line. JUCE's angles run
// clockwise from twelve o'clock.

const START = Math.PI * 1.25, END = Math.PI * 2.75;
const onCircle = (cx, cy, r, a) => [cx + r * Math.sin(a), cy - r * Math.cos(a)];

function drawDial(canvas, diameter, proportion, bipolar) {
  const scale = window.devicePixelRatio || 1;
  if (canvas.width !== diameter * scale) {
    canvas.width = canvas.height = diameter * scale;
    canvas.style.width = canvas.style.height = diameter + "px";
  }
  const g = canvas.getContext("2d");
  g.setTransform(scale, 0, 0, scale, 0, 0);
  g.clearRect(0, 0, diameter, diameter);

  const radius = diameter / 2, cx = radius, cy = radius;
  const angle = START + proportion * (END - START);
  const zero = bipolar ? (START + END) / 2 : START;
  const litFrom = Math.min(zero, angle), litTo = Math.max(zero, angle);

  const ticks = radius < 16 ? 9 : radius < 26 ? 11 : 15;
  const outer = radius - 0.5, inner = radius * 0.8;
  const halfStep = (0.5 * (END - START)) / (ticks - 1);
  g.lineWidth = Math.max(1.2, radius * 0.07);
  g.lineCap = "butt";
  for (let i = 0; i < ticks; i++) {
    const a = START + (i / (ticks - 1)) * (END - START);
    const lit = Math.abs(angle - zero) > 0.001 && a >= litFrom - halfStep && a <= litTo + halfStep;
    const isZero = Math.abs(a - zero) < 0.001;
    g.strokeStyle = lit ? COLOURS.accent : isZero && bipolar ? "#6a6a72" : "#45454c";
    g.beginPath();
    g.moveTo(...onCircle(cx, cy, inner, a));
    g.lineTo(...onCircle(cx, cy, outer, a));
    g.stroke();
  }

  const cap = radius * 0.66;
  g.fillStyle = "rgba(0,0,0,0.45)";
  g.beginPath();
  g.arc(cx, cy + radius * 0.08, cap + radius * 0.04, 0, Math.PI * 2);
  g.fill();

  let gradient = g.createLinearGradient(0, cy - cap, 0, cy + cap);
  gradient.addColorStop(0, "#6a6a73");
  gradient.addColorStop(1, "#1e1e22");
  g.fillStyle = gradient;
  g.beginPath();
  g.arc(cx, cy, cap, 0, Math.PI * 2);
  g.fill();

  const face = cap - Math.max(1.5, cap * 0.14);
  gradient = g.createLinearGradient(0, cy - face, 0, cy + face);
  gradient.addColorStop(0, "#2a2a30");
  gradient.addColorStop(1, "#3e3e46");
  g.fillStyle = gradient;
  g.beginPath();
  g.arc(cx, cy, face, 0, Math.PI * 2);
  g.fill();

  g.strokeStyle = "rgba(0,0,0,0.6)";
  g.lineWidth = 1;
  g.beginPath();
  g.arc(cx, cy, cap, 0, Math.PI * 2);
  g.stroke();

  const width = Math.max(1.6, radius * 0.09);
  const from = onCircle(cx, cy, cap * 0.28, angle), to = onCircle(cx, cy, cap * 0.92, angle);
  for (const [style, w] of [["rgba(0,0,0,0.5)", width + 1.5], ["#f0f0f4", width]]) {
    g.strokeStyle = style;
    g.lineWidth = w;
    g.beginPath();
    g.moveTo(...from);
    g.lineTo(...to);
    g.stroke();
  }
}

// ---------------------------------------------------------------------------

const place = (el, x, y, w, h) => Object.assign(el.style, { position: "absolute", left: x + "px", top: y + "px", width: w + "px", height: h + "px" });

// Builds the editor. `params` is the generator's parameter list (by property),
// `host` how it reaches the patch:
//   value(property)          the value, or undefined for the default
//   set(property, value)     undefined resets it
//   padDown(note), padUp(note)
//   graph(name, xs)          a graph item's curve over xs (Float32Array), or
//                            null where it cannot be drawn (no wasm yet)
// Returns { element, refresh(), lightPad(note, on) }.
export function renderLayout(layout, params, host) {
  const byProperty = new Map(params.map((p) => [p.property, p]));
  const bands = parse(layout.items, (item) => !!host.graph?.(item.text, graphXs(item).subarray(0, 1)));
  const controls = [];
  const pads = new Map();

  const root = document.createElement("div");
  root.className = "layout-page";
  Object.assign(root.style, { position: "relative", background: COLOURS.page, font: LABEL_FONT, userSelect: "none" });

  let width = 0, height = MARGIN;
  for (const band of bands) {
    width = Math.max(width, band.reduce((w, b) => w + boxWidth(b) + GAP, 0) - GAP);
    height += Math.max(...band.map(boxHeight)) + GAP;
  }
  width += MARGIN * 2;
  height += MARGIN - GAP;
  root.style.width = width + "px";
  root.style.height = height + "px";

  let y = MARGIN;
  for (const band of bands) {
    const bandHeight = Math.max(...band.map(boxHeight));
    const preferred = band.reduce((w, b) => w + boxWidth(b) + GAP, 0);
    const growing = band.filter((b) => b.columns === 0).length;
    const extra = growing ? Math.floor(Math.max(0, width - MARGIN * 2 - (preferred - GAP)) / growing) : 0;
    let x = MARGIN;

    for (const box of band) {
      const w = boxWidth(box) + (box.columns === 0 ? extra : 0);
      const el = document.createElement("div");
      el.className = "layout-box";
      place(el, x, y, w, bandHeight);
      Object.assign(el.style, { background: COLOURS.box, borderRadius: "3px" });
      root.append(el);

      if (box.graph) {
        const canvas = document.createElement("canvas");
        place(canvas, 0, 0, w, bandHeight);
        el.append(canvas);
        const item = box.graph, xs = graphXs(item);
        controls.push(() => drawGraph(canvas, w, bandHeight, item, host.graph(item.text, xs)));
        x += w + GAP;
        continue;
      }

      let top = 0;
      if (box.pads.length) {
        const rowWidth = w - 8, padWidth = Math.floor(rowWidth / box.pads.length);
        box.pads.forEach((item, i) => el.append(padElement(item, 4 + i * padWidth + 1, 4, padWidth - 2, PAD_HEIGHT - 8)));
        top = PAD_HEIGHT;
      }
      buildSection(el, box, top, w);
      x += w + GAP;
    }
    y += bandHeight + GAP;
  }

  function padElement(item, x, y, w, h) {
    const pad = document.createElement("button");
    pad.className = "layout-pad";
    place(pad, x, y, w, h);
    pad.title = `MIDI note ${item.note}`;
    const names = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
    pad.innerHTML = `<b></b><span></span>`;
    pad.firstChild.textContent = item.text;
    pad.lastChild.textContent = names[item.note % 12] + (Math.floor(item.note / 12) - 2);
    pad.onpointerdown = (e) => { pad.setPointerCapture(e.pointerId); host.padDown?.(item.note); };
    pad.onpointerup = pad.onpointercancel = () => host.padUp?.(item.note);
    pads.set(item.note, pad);
    return pad;
  }

  function buildSection(boxEl, box, top, w) {
    const inner = { x: PADDING, y: top + PADDING, w: w - PADDING * 2 };

    if (hasHeader(box)) {
      if (box.title) {
        const t = document.createElement("div");
        t.className = "layout-title";
        t.textContent = box.title;
        place(t, PADDING + 2, top, w - (PADDING + 2) * 2, HEADER);
        boxEl.append(t);
      }
      let hx = inner.x + (box.title ? titleWidth(box) + HEADER_GAP : 0);
      for (const item of box.header) {
        const cw = headerControlWidth(item);
        boxEl.append(headerControl(item, hx, inner.y + (HEADER - HEADER_CONTROL) / 2, cw));
        hx += cw + HEADER_GAP;
      }
      inner.y += HEADER;
    }

    for (const row of box.rows) {
      const rowHeight = Math.max(0, ...row.map(knobHeight));
      const rowWidth = row.reduce((s, k) => s + knobWidth(k) + KNOB_GAP, 0) - KNOB_GAP;
      let kx = box.centred ? inner.x + Math.floor((inner.w - rowWidth) / 2) : inner.x;
      for (const k of row) {
        const kw = knobWidth(k), kh = knobHeight(k);
        boxEl.append(knobElement(k, kx, inner.y + rowHeight - kh, kw, kh));
        kx += kw + KNOB_GAP;
      }
      inner.y += rowHeight + ROW_GAP;
    }
  }

  function knobElement(item, x, y, w, h) {
    const p = byProperty.get(item.property);
    const d = DIAMETERS[item.size];
    const el = document.createElement("div");
    el.className = "layout-knob";
    place(el, x, y, w, h);
    const canvas = document.createElement("canvas");
    place(canvas, Math.round((w - d) / 2), Math.round((h - LABEL_HEIGHT - d) / 2), d, d);
    const label = document.createElement("div");
    label.className = "layout-label";
    place(label, -8, h - LABEL_HEIGHT, w + 16, LABEL_HEIGHT);
    el.append(canvas, label);
    el.title = p ? `${p.name} — double-click to reset` : item.property;

    const bipolar = p && p.min < 0 && p.max > 0;
    let hovering = false, dragging = false;
    const value = () => host.value(item.property) ?? p?.default ?? 0;
    const show = () => {
      const showValue = hovering || dragging;
      label.textContent = showValue && p ? format(p, value()) : item.text;
      label.style.color = showValue ? COLOURS.value : COLOURS.name;
    };
    const refresh = () => {
      if (p) drawDial(canvas, d, toProportion(p, value()), bipolar);
      show();
    };

    // Up or right turns it up, 250 px for the whole range (JUCE's drag).
    el.onpointerenter = () => { hovering = true; show(); };
    el.onpointerleave = () => { hovering = false; show(); };
    el.onpointerdown = (e) => {
      if (!p) return;
      el.setPointerCapture(e.pointerId);
      dragging = true;
      let last = { x: e.clientX, y: e.clientY }, proportion = toProportion(p, value());
      el.onpointermove = (m) => {
        const fine = m.shiftKey ? 0.2 : 1;
        proportion = Math.min(1, Math.max(0, proportion + ((m.clientX - last.x) - (m.clientY - last.y)) / 250 * fine));
        last = { x: m.clientX, y: m.clientY };
        host.set(item.property, fromProportion(p, proportion));
      };
      el.onpointerup = el.onpointercancel = () => { dragging = false; el.onpointermove = null; show(); };
    };
    el.ondblclick = () => host.set(item.property, undefined);
    el.onwheel = (e) => {
      if (!p) return;
      e.preventDefault();
      host.set(item.property, fromProportion(p, Math.min(1, Math.max(0, toProportion(p, value()) - Math.sign(e.deltaY) * 0.02))));
    };
    controls.push(refresh);
    return el;
  }

  function headerControl(item, x, y, w) {
    if (item.kind === "toggle") {
      const label = document.createElement("label");
      label.className = "layout-toggle";
      place(label, x, y, w, HEADER_CONTROL);
      label.innerHTML = `<input type="checkbox"><span></span>`;
      const box = label.firstChild;
      label.lastChild.textContent = item.text;
      box.onchange = () => host.set(item.property, box.checked ? 1 : 0);
      controls.push(() => { box.checked = Number(host.value(item.property) ?? byProperty.get(item.property)?.default ?? 0) >= 0.5; });
      return label;
    }
    const select = document.createElement("select");
    select.className = "layout-choice";
    place(select, x, y, w, HEADER_CONTROL);
    const names = item.options.split("|");
    const values = item.values ? item.values.split("|").map(Number) : names.map((_, i) => i);
    names.forEach((n, i) => select.add(new Option(n, String(i))));
    if (item.text) select.title = item.text;
    select.onchange = () => host.set(item.property, values[Number(select.value)]);
    controls.push(() => {
      const v = Number(host.value(item.property) ?? byProperty.get(item.property)?.default ?? 0);
      let nearest = 0;
      values.forEach((x, i) => { if (Math.abs(x - v) < Math.abs(values[nearest] - v)) nearest = i; });
      select.value = String(nearest);
    });
    return select;
  }

  const api = {
    element: root,
    refresh() { for (const r of controls) r(); },
    lightPad(note, on) { pads.get(note)?.classList.toggle("lit", on); },
  };
  api.refresh();
  return api;
}
