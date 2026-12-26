// Words or a character moved by hand on the picture they are in: the frame
// around them and its drag (src/app/VisualPlaceHandle.h). Where they are put is
// what the clip's X and Y say too.

const FINGER = (e) => e.pointerType === "touch";
const between = (v, low, high) => Math.min(high, Math.max(low, v));

export class PlaceHandle {
  // `over`: an element as large as the picture. `host`: thing(), what there is
  // to move: { bounds, frame: [width, height], across, down }, or null;
  // take(), as it is taken hold of; move({ across, down }), all of it since.
  constructor(over, host) {
    Object.assign(this, { over, host, drag: null });
    this.box = Object.assign(document.createElement("div"), { className: "place", hidden: true });
    this.middle = Object.assign(document.createElement("div"), { className: "middle", hidden: true });
    over.append(this.middle, this.box);
    this.box.addEventListener("pointerdown", (e) => this.#take(e));
  }

  refresh() {
    const thing = this.host.thing();
    this.box.hidden = !thing;
    this.middle.hidden = true;
    if (!thing) return;
    const { bounds: { x, y, width, height }, frame: [w, h] } = thing, of = (v, all) => `${(v / all) * 100}%`;
    Object.assign(this.box.style, { left: of(x, w), top: of(y, h), width: of(width, w), height: of(height, h) });
    this.middle.hidden = !(this.drag?.moves && Math.abs(x + width / 2 - w / 2) < 0.5);
  }

  #take(e) {
    if (e.button !== 0 || this.drag) return;
    const thing = this.host.thing();
    if (!thing) return;
    e.preventDefault();
    e.stopPropagation();
    this.box.setPointerCapture(e.pointerId);
    const { bounds, frame: [w, h], across, down } = thing, scale = this.over.clientWidth / w;
    // Some of it stays in the frame, to be taken hold of again.
    const keepIn = (by, from, to, length) => between(by, Math.min(0, length * 0.1 - to), Math.max(0, length * 0.9 - from));
    this.drag = { moves: false };
    this.host.take();
    this.box.onpointermove = (m) => {
      if (m.pointerId !== e.pointerId) return;
      let [x, y] = [m.clientX - e.clientX, m.clientY - e.clientY];
      // A press that wavers is not a move.
      if (!this.drag.moves && Math.hypot(x, y) < (FINGER(e) ? 6 : 2)) return;
      this.drag.moves = true;
      [x, y] = [x / scale, y / scale];
      // The middle of the frame draws it in.
      const toMiddle = w / 2 - (bounds.x + bounds.width / 2);
      if (Math.abs(x - toMiddle) * scale < (FINGER(e) ? 7 : 4)) x = toMiddle;
      x = keepIn(x, bounds.x, bounds.x + bounds.width, w);
      y = keepIn(y, bounds.y, bounds.y + bounds.height, h);
      this.host.move({ across: between(across + x / w, 0, 1), down: between(down + y / h, 0, 1) });
      this.refresh();
    };
    this.box.onpointerup = this.box.onpointercancel = (u) => {
      if (u.pointerId !== e.pointerId) return;
      this.box.onpointermove = this.box.onpointerup = this.box.onpointercancel = null;
      this.drag = null;
      this.refresh();
    };
  }
}
