// What the playlist and the piano roll draw with: the app's colours, and a
// canvas that stays put in a scroller and paints what is in view.

export const C = {
  bg: "#232327", beat: "#2a2a2f", bar: "#3a3a40", row: "#2f2f36", label: "#2b2b30", chosen: "#3a3a44", ink: "#b8b8c0", dim: "#74747e",
  ruler: "#17171b", rulerInk: "#9a9aa4", playhead: "#ff5f45", loop: "#e08a3c", wash: "rgba(35, 35, 39, 0.6)", warn: "#e7a24a",
  outside: "rgba(0, 0, 0, 0.28)", mute: "#d9a53a", solo: "#62b866", white: "#ffffff",
};
export const FONT = '-apple-system, BlinkMacSystemFont, "Hiragino Sans", "Segoe UI", sans-serif';

// juce::Colour::fromHSV (0.08 + 0.13 row, 0.55, 0.75), PlaylistPaint.cpp's.
export function rowColour(row, value = 0.75, alpha = 1) {
  const h = ((0.08 + 0.13 * row) % 1) * 6, s = 0.55;
  const part = (n) => {
    const k = (n + h) % 6;
    return Math.round(255 * (value - value * s * Math.max(0, Math.min(k, 4 - k, 1))));
  };
  return `rgba(${part(5)}, ${part(3)}, ${part(1)}, ${alpha})`;
}

export function line(g, x, y0, y1, colour, width = 1) {
  g.fillStyle = colour;
  g.fillRect(Math.round(x) - (width > 1 ? width / 2 : 0), y0, width, y1 - y0);
}

export class Surface {
  // `size()` is what there is to scroll, `paint(g, width, height)` draws.
  constructor(scroller, size, paint) {
    this.scroller = scroller;
    this.canvas = scroller.querySelector("canvas");
    this.space = scroller.querySelector(".space");
    this.g = this.canvas.getContext("2d");
    this.size = size;
    this.paint = paint;
    this.waiting = false;
    scroller.addEventListener("scroll", () => this.draw());
    // The browser shows the page right after this: drawn a frame later, it
    // would flicker all through a drag of the divider or the window's edge.
    new ResizeObserver(() => {
      this.layout();
      this.render();
    }).observe(scroller);
  }

  layout() {
    // As it was, the canvas may be what a scrollbar is there for.
    this.canvas.style.width = this.canvas.style.height = 0;
    const { width, height } = this.size();
    this.space.style.width = `${width}px`;
    this.space.style.height = `${height}px`;
    const { clientWidth: w, clientHeight: h } = this.scroller;
    this.canvas.style.width = `${w}px`;
    this.canvas.style.height = `${h}px`;
    this.draw();
  }

  draw() {
    if (this.waiting) return;
    this.waiting = true;
    requestAnimationFrame(() => {
      if (this.waiting) this.render();
    });
  }

  render() {
    this.waiting = false;
    const dpr = window.devicePixelRatio || 1;
    const w = this.scroller.clientWidth, h = this.scroller.clientHeight;
    // Another size clears it, so only where it is drawn again at once.
    const width = Math.round(w * dpr), height = Math.round(h * dpr);
    if (this.canvas.width !== width) this.canvas.width = width;
    if (this.canvas.height !== height) this.canvas.height = height;
    this.g.setTransform(dpr, 0, 0, dpr, 0, 0);
    this.g.fillStyle = C.bg;
    this.g.fillRect(0, 0, w, h);
    this.paint(this.g, w, h);
  }

  // Where the mouse is over it, or null.
  followPointer() {
    this.pointer = null;
    this.canvas.addEventListener("pointermove", (e) => (this.pointer = e.pointerType === "touch" ? null : this.point(e)));
    this.canvas.addEventListener("pointerleave", () => (this.pointer = null));
  }

  point(e) {
    const r = this.canvas.getBoundingClientRect();
    return { x: e.clientX - r.left, y: e.clientY - r.top };
  }
}

// Pinches: a trackpad's (a wheel with ctrl held), ctrl or cmd and the wheel,
// two fingers, which carry what is under them along as well: where one finger
// draws, that is how to get about. `rows(factor, y)`, where there is one, is
// told of alt and the wheel, and of fingers one above the other.
export function onPinch(surface, zoom, rows = null) {
  const { scroller } = surface;
  scroller.addEventListener("wheel", (e) => {
    if (rows && e.altKey) {
      e.preventDefault();
      return rows(Math.exp(-e.deltaY * 0.01), surface.point(e).y);
    }
    if (!e.ctrlKey && !e.metaKey) return;
    e.preventDefault();
    zoom(Math.exp(-e.deltaY * 0.01), surface.point(e).x);
  }, { passive: false });
  let last = 0, middle = null;
  const between = (t) => ({ x: (t[0].clientX + t[1].clientX) / 2, y: (t[0].clientY + t[1].clientY) / 2 });
  const spread = (t) => Math.hypot(t[0].clientX - t[1].clientX, t[0].clientY - t[1].clientY);
  scroller.addEventListener("touchstart", (e) => {
    last = e.touches.length === 2 ? spread(e.touches) : 0;
    middle = last ? between(e.touches) : null;
  }, { passive: true });
  scroller.addEventListener("touchmove", (e) => {
    if (e.touches.length !== 2 || !last) return;
    e.preventDefault();
    const now = spread(e.touches), to = between(e.touches);
    scroller.scrollBy(middle.x - to.x, middle.y - to.y);
    const [a, b] = e.touches, isUpright = Math.abs(a.clientY - b.clientY) > Math.abs(a.clientX - b.clientX) * 1.5;
    if (rows && isUpright) rows(now / last, surface.point({ clientX: 0, clientY: to.y }).y);
    else zoom(now / last, surface.point({ clientX: to.x, clientY: 0 }).x);
    [last, middle] = [now, to];
  }, { passive: false });
}

const HOLD_MS = 450, SLOP = 6;
const IS_MAC = /Mac/.test(navigator.platform); // where ctrl and a click asks for a menu

// Presses and drags on a surface. `press(point, event)` says what one takes
// hold of: null leaves it to the browser (a finger scrolls); else an object of
//   move(point, event)   the pointer moved (past a little slop)
//   up(moved)            let go
//   cancel()             given up: Esc, or a second finger
//   tap(point)           let go without having moved
//   hold(point)          a finger that stays put; may give another such object,
//                        for what it does from there on
//   scrolls              a finger's drag scrolls; only tap and hold are taken
export function onPress(surface, press) {
  const { canvas } = surface;
  let now = null; // { id, from, moved, on, timer, kept: the browser may not scroll with it }
  const finish = (how) => {
    if (!now) return;
    const { on, timer } = now;
    clearTimeout(timer);
    now = null;
    on[how]?.();
  };
  // Whether the browser may scroll is asked before there is a pointer event.
  canvas.addEventListener("touchstart", (e) => {
    if (e.touches.length > 1) return finish("cancel");
    const on = press(surface.point(e.touches[0]), { touch: true, asking: true });
    if (on && !on.scrolls) e.preventDefault();
  }, { passive: false });
  canvas.addEventListener("touchmove", (e) => now?.kept && e.cancelable && e.preventDefault(), { passive: false });
  canvas.addEventListener("pointerdown", (e) => {
    if (now) return;
    const touch = e.pointerType === "touch";
    const from = surface.point(e);
    const on = press(from, { touch, right: e.button === 2, menu: e.button === 2 || (IS_MAC && e.ctrlKey), shift: e.shiftKey, alt: e.altKey, command: e.metaKey || e.ctrlKey, asking: false });
    if (!on) return;
    now = { id: e.pointerId, from, moved: false, on };
    if (touch && on.hold)
      now.timer = setTimeout(() => {
        const { on: held } = now;
        now = null;
        const on = held.hold(from);
        if (!on) return;
        now = { id: e.pointerId, from, moved: true, on, kept: true };
        canvas.setPointerCapture(e.pointerId);
      }, HOLD_MS);
    if (!on.scrolls) canvas.setPointerCapture(e.pointerId);
  });
  canvas.addEventListener("pointermove", (e) => {
    if (!now || e.pointerId !== now.id) return;
    const at = surface.point(e);
    if (!now.moved && Math.hypot(at.x - now.from.x, at.y - now.from.y) < (e.pointerType === "touch" ? SLOP : 3)) return;
    now.moved = true;
    clearTimeout(now.timer);
    if (now.on.scrolls) return;
    now.on.move?.(at, { alt: e.altKey, command: e.metaKey || e.ctrlKey, shift: e.shiftKey });
  });
  canvas.addEventListener("pointerup", (e) => {
    if (!now || e.pointerId !== now.id) return;
    const { on, moved, from, timer } = now;
    clearTimeout(timer);
    now = null;
    if (!moved) on.tap?.(from);
    on.up?.(moved);
  });
  canvas.addEventListener("pointercancel", () => finish("cancel"));
  canvas.addEventListener("contextmenu", (e) => e.preventDefault());
  return { cancel: () => { const was = now !== null; finish("cancel"); return was; } };
}

// A range pulled out from `p`: `pick(beats, heights)` is told both of its spans,
// each low to high, the heights down what is scrolled. `view` has `surface`,
// `scroller`, `beatAt`, and `band` to paint from (paintBand).
export function pullBand(view, p, pick) {
  const from = [view.beatAt(p.x), p.y + view.scroller.scrollTop];
  const at = ({ x, y }) => {
    const to = [view.beatAt(x), y + view.scroller.scrollTop];
    view.band = [0, 1].map((i) => [Math.min(from[i], to[i]), Math.max(from[i], to[i])]);
    pick(...view.band);
    view.surface.draw();
  };
  const done = () => {
    view.band = null;
    view.surface.draw();
  };
  at(p);
  return { move: at, up: done, cancel: done };
}
export function paintBand(g, view) {
  if (!view.band) return;
  const [[a, b], [top, bottom]] = view.band, s = view.scroller.scrollTop;
  // Seen under a finger, too, before it is pulled out.
  const grown = b - a < 1e-9 && bottom - top < 1 ? 22 : 0;
  const box = [view.xOf(a) - grown, top - s - grown, view.xOf(b) - view.xOf(a) + grown * 2, bottom - top + grown * 2];
  g.fillStyle = "rgba(255, 255, 255, 0.1)";
  g.fillRect(...box);
  g.strokeStyle = "rgba(255, 255, 255, 0.45)";
  g.lineWidth = 1;
  g.strokeRect(...box);
}

export const newId = () => crypto.randomUUID().replaceAll("-", "");
