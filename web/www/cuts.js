// A break slicer's loop, and where it is cut: cuts dragged, put in, taken out
// and found, as in the app (app/BreakEditor.cpp, plugins/BreakAnalysis.cpp).
// What becomes of the notes is web/src/breaks.rs.

import { C, FONT, Surface, newId, onPinch, onPress, rowColour } from "./draw.js";

const FIRST_KEY = 36, MOST_CUTS = 64, NUMBERS = 16;
const TWICE_MS = 350;

export const evenly = (count, seconds) => Array.from({ length: count }, (_, i) => (seconds * i) / count);

const mono = (channels) => (i) => Math.fround(channels.reduce((sum, c) => Math.fround(sum + c[i]), 0));

// The nearest crossing within 4 ms: a slice begun there does not click.
export function snapped({ channels, rate }, seconds) {
  const frames = channels[0].length, at = mono(channels);
  const centre = Math.max(0, Math.min(frames - 1, Math.round(seconds * rate))), window = Math.max(1, Math.round(0.004 * rate));
  for (let far = 0; far <= window; far++)
    for (const frame of [centre - far, centre + far]) {
      if (frame < 1 || frame >= frames) continue;
      if (at(frame) === 0 || at(frame - 1) < 0 !== at(frame) < 0) return frame / rate;
    }
  return seconds;
}

// Cuts at the hits, wherever it gets suddenly louder (detectTransients).
// `sensitivity`: 0 for the big ones alone, 1 for every ghost note.
export function hits(sound, sensitivity) {
  const { channels, rate } = sound, frames = channels[0].length, at = mono(channels);
  const hop = Math.max(16, Math.round(rate * 0.0025)), levels = [];
  for (let h = 0; h < Math.floor(frames / hop); h++) {
    let energy = 0;
    for (let i = h * hop; i < (h + 1) * hop; i++) {
      const by = i > 0 ? Math.fround(at(i) - at(i - 1)) : 0;
      energy += by * by;
    }
    levels.push(10 * Math.log10(energy / hop + 1e-12));
  }
  const loudest = levels.reduce((a, b) => Math.max(a, b), -Infinity);
  const least = 10 - 7 * sensitivity, floor = loudest - (30 + 24 * sensitivity), apart = Math.max(1, Math.round((0.045 * rate) / hop));
  let found = [];
  for (let h = 4; h < levels.length; h++) {
    const rise = levels[h] - (levels[h - 1] + levels[h - 2] + levels[h - 3] + levels[h - 4]) / 4;
    if (rise < least || levels[h] < floor) continue;
    const last = found.at(-1);
    // The steepest of a rise is the hit; the ones around it are the same one.
    if (!last || h - last.h >= apart) found.push({ h, rise });
    else if (rise > last.rise) Object.assign(last, { h, rise });
  }
  if (found.length > MOST_CUTS - 1) found = found.sort((a, b) => b.rise - a.rise).slice(0, MOST_CUTS - 1).sort((a, b) => a.h - b.h);
  const cuts = [0];
  for (const { h } of found) {
    // From before the steepest, or the front of the attack is shaved off.
    const cut = snapped(sound, Math.max(0, ((h - 1) * hop) / rate));
    if (cut >= 0.01 && cut - cuts.at(-1) >= 0.01) cuts.push(cut);
  }
  return cuts;
}

// `loop` is what media.js holds of it, `read()` the row as it is now.
export function cutsView(loop, read, host) {
  const root = Object.assign(document.createElement("div"), { className: "surface wave" });
  root.append(document.createElement("canvas"), Object.assign(document.createElement("div"), { className: "space" }));
  let zoom = 1, held = null, slice = -1, tapped = null; // the cut held, the slice sounding, the last tap
  const width = () => root.clientWidth * zoom;
  const xOf = (seconds) => (seconds / loop.seconds) * width() - root.scrollLeft;
  const secondsAt = (x) => Math.max(0, Math.min(loop.seconds, ((x + root.scrollLeft) / width()) * loop.seconds));
  const cuts = () => read()?.slices ?? [];
  const edit = (cut, step) => host.edit([{ op: "break", generator: read().id, seconds: loop.seconds, cut }], step);
  const snap = (x, e) => (e.alt ? secondsAt(x) : snapped(loop.sound, secondsAt(x)));
  const cutAt = (x, reach) =>
    cuts().reduce((best, cut, i) => {
      const far = Math.abs(xOf(cut) - x);
      return far <= reach && far <= (best < 0 ? reach : Math.abs(xOf(cuts()[best]) - x)) ? i : best;
    }, -1);

  const surface = new Surface(root, () => ({ width: width(), height: 1 }), (g, w, h) => {
    const at = cuts(), top = NUMBERS;
    g.font = `10px ${FONT}`;
    g.textBaseline = "middle";
    at.forEach((cut, i) => {
      const x = xOf(cut), end = xOf(at[i + 1] ?? loop.seconds);
      if (end < 0 || x > w) return;
      g.fillStyle = i === slice ? "#3a3020" : i % 2 ? "#1c1c20" : "#26262d";
      g.fillRect(x, top, end - x, h);
      // In sight while its cut is scrolled off.
      const label = Math.max(0, x) + 8;
      g.fillStyle = C.rulerInk;
      if (end - label > (i < 9 ? 7 : 13)) g.fillText(String(i + 1), label, top / 2);
    });
    // Before the first, nothing plays.
    if (at[0] > 0) {
      g.fillStyle = "#101012";
      g.fillRect(xOf(0), top, xOf(at[0]) - xOf(0), h);
    }
    drawSound(g, loop.sound, secondsAt, w, top, h - top, rowColour(host.song().rows.findIndex((r) => r.id === read()?.id), 0.9));
    at.forEach((cut, i) => {
      const x = Math.round(xOf(cut));
      g.fillStyle = i === held ? C.white : C.loop;
      g.fillRect(x - (i === held ? 1 : 0), 0, i === held ? 2 : 1, h);
      g.beginPath();
      g.moveTo(x - 5, top - 8);
      g.lineTo(x + 5, top - 8);
      g.lineTo(x, top);
      g.fill();
    });
  });
  onPinch(surface, (by, x) => {
    const under = secondsAt(x);
    // As far in as 20 ms across.
    zoom = Math.max(1, Math.min(Math.max(1, loop.seconds / 0.02), zoom * by));
    surface.layout();
    root.scrollLeft = (under / loop.seconds) * width() - x;
  });

  const quiet = () => {
    slice = -1;
    host.sound(null);
    surface.draw();
  };
  onPress(surface, (p, e) => {
    const cut = cutAt(p.x, e.touch ? 14 : 5);
    if (e.asking) return { scrolls: cut < 0 };
    if (e.right) {
      if (cut >= 0) edit({ remove: cut });
      return null;
    }
    if (cut >= 0) {
      const step = newId(), done = (how) => () => {
        held = null;
        host[how]();
        surface.draw();
      };
      held = cut;
      surface.draw();
      return {
        move: (at, now) => edit({ move: [cut, snap(at.x, now)] }, step),
        up: done("end"),
        cancel: done("cancel"),
        ...(e.touch && {
          hold: () => {
            held = null;
            edit({ remove: cut });
          },
        }),
      };
    }
    // The second of two in one place cuts there; one alone is heard.
    if (tapped && performance.now() - tapped.when < TWICE_MS && Math.abs(tapped.x - p.x) < 12) {
      tapped = null;
      edit({ add: snap(p.x, e) });
      return null;
    }
    slice = cuts().filter((c) => c <= secondsAt(p.x)).length - 1;
    if (slice >= 0) host.sound(read(), FIRST_KEY + slice, 0.8);
    surface.draw();
    return { scrolls: e.touch, tap: () => (tapped = { when: performance.now(), x: p.x }), up: quiet, cancel: quiet };
  });
  root.addEventListener("mousemove", (e) => (root.style.cursor = cutAt(surface.point(e).x, 5) >= 0 ? "ew-resize" : ""));
  return { element: root, refresh: () => surface.draw() };
}

// Its outline over the canvas, from the samples: a cut is placed by eye far
// closer than media.js's peaks go.
function drawSound(g, { channels, rate }, secondsAt, w, y, height, colour) {
  g.fillStyle = colour;
  const middle = y + height / 2, tall = height * 0.48, frames = channels[0].length;
  for (let x = 0; x < w; x++) {
    const from = Math.min(frames - 1, Math.floor(secondsAt(x) * rate)), to = Math.max(from + 1, Math.min(frames, Math.floor(secondsAt(x + 1) * rate)));
    let low = 0, high = 0;
    for (const channel of channels)
      for (let i = from; i < to; i++) {
        if (channel[i] < low) low = channel[i];
        else if (channel[i] > high) high = channel[i];
      }
    g.fillRect(x, middle - Math.min(1, high) * tall, 1, (Math.min(1, high) - Math.max(-1, low)) * tall + 1);
  }
}
