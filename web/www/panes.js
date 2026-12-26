// What of the page's layout is the user's: how tall the lower pane is, how tall
// the piano roll's rows are, whether it follows the song and goes round. Kept in the browser, not in the song.

const KEY = "carve-layout";
let kept = {};
try {
  kept = JSON.parse(localStorage.getItem(KEY)) ?? {};
} catch {} // storage may be shut; it is then as it first was each time
export const layout = kept;
export function keepLayout(set) {
  Object.assign(layout, set);
  try {
    localStorage.setItem(KEY, JSON.stringify(layout));
  } catch {}
}

const LEAST = 90, UPPER = 100; // of either pane, in pixels

// The divider between the playlist and the pane under it. `pane`: isOpen(),
// open(), close(). `knobs` is under that pane and has its room from it. Dragged to the bottom it puts the pane away, and back up
// from there it brings it back; a double click is the height it first had.
export function divider(el, knobs, pane) {
  const root = document.documentElement.style;
  const set = (height) => (height ? root.setProperty("--lower", `${height}px`) : root.removeProperty("--lower"));
  const upper = document.getElementById("upper");
  const most = () => upper.offsetHeight + lower() - UPPER;
  const lower = () => innerHeight - el.getBoundingClientRect().bottom;
  set(layout.lower);
  const to = (height) => {
    const least = LEAST + knobs.offsetHeight;
    if (height < least - LEAST / 2) return pane.isOpen() && pane.close();
    if (!pane.isOpen()) pane.open();
    layout.lower = Math.round(Math.max(least, Math.min(most(), height)));
    set(layout.lower);
  };
  el.addEventListener("pointerdown", (e) => {
    if (e.button !== 0) return;
    el.setPointerCapture(e.pointerId);
    const from = lower() + e.clientY;
    el.onpointermove = (m) => to(from - m.clientY);
    el.onpointerup = el.onpointercancel = () => {
      el.onpointermove = el.onpointerup = el.onpointercancel = null;
      keepLayout({});
    };
  });
  el.addEventListener("dblclick", () => {
    keepLayout({ lower: undefined });
    set();
    if (!pane.isOpen()) pane.open();
  });
  el.addEventListener("keydown", (e) => {
    const by = { ArrowUp: 24, ArrowDown: -24 }[e.key];
    if (!by) return;
    to(lower() + by);
    keepLayout({});
    e.preventDefault();
    e.stopPropagation();
  });
}
