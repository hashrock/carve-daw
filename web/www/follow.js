// Where a timeline scrolls to keep the playhead on screen while the song
// plays: the app's rules (src/app/PlayheadFollower.h). It turns pages rather
// than sliding along. Scrolling away by hand wins, until the playhead is back
// on screen or playback starts again.

import { layout } from "./panes.js";

const LEAD = 10; // one part in this many of the view is left before the playhead

// Nothing moves under a pointer that is down. A menu of the browser's own (a
// select's) keeps the release to itself: a mouse seen with no button down has
// been let go.
let held = false;
export const isHeld = () => held;
if (globalThis.document) {
  addEventListener("pointerdown", () => (held = true), true);
  for (const kind of ["pointerup", "pointercancel"]) addEventListener(kind, () => (held = false), true);
  addEventListener("pointermove", (e) => e.pointerType === "mouse" && !e.buttons && (held = false), true);
}

export const isFollowing = () => layout.follow !== false;

export class Follower {
  constructor(scroller) {
    this.scroller = scroller;
    this.wasActive = this.following = false;
    this.last = 0; // where it was scrolled to when last looked at
  }

  // Scrolled by the page itself, to show something else: not by hand.
  restart() {
    this.wasActive = false;
  }

  // Once a tick. `x`: the playhead in what scrolls, or null when it is nowhere
  // there; `pinned`: how much at the left does not scroll.
  update(playing, x, pinned) {
    if (!playing || !isFollowing()) return void (this.wasActive = false);
    const { scrollLeft, clientWidth, scrollWidth } = this.scroller, room = clientWidth - pinned;
    const starting = !this.wasActive, byHand = !starting && Math.abs(scrollLeft - this.last) > 1;
    this.wasActive = true;
    this.last = scrollLeft;
    const visible = x !== null && x >= scrollLeft + pinned && x < scrollLeft + clientWidth;
    if (starting || visible) this.following = true;
    else if (byHand) this.following = false;
    if (!this.following || visible || x === null || held || room <= 0) return;
    this.scroller.scrollLeft = Math.max(0, Math.min(scrollWidth - clientWidth, x - pinned - room / LEAD));
    this.last = this.scroller.scrollLeft;
  }
}
