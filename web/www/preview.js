// The picture the song's visual rows make, where the song is: the app's Video
// window (src/app/VideoWindow.h), here a pane over the page that is moved by
// its bar and made larger by its corner. It shows the frame the export writes.

import { placeProps, thingOf } from "./cliplook.js";
import { button, Gesture, iconButton } from "./gesture.js";
import { keepLayout, layout } from "./panes.js";
import { PlaceHandle } from "./place.js";
import { css, FPS, Scene, secondsAt, sizeOf } from "./scene.js";
import { contentOf, lookOf } from "./visuals.js";
import { words } from "./words.js";

const NARROWEST = 200, EDGE = 8;

export const hasVisuals = (song) => song.rows.some(contentOf);

// What a clip on a visual row is called: a picture's file, or what a clip drawn
// from the song shows (src/app/VisualClipNames.h).
export function visualName(song, row, clip) {
  const w = words.visual, content = contentOf(row), look = lookOf(content, clip.look, song.portrait);
  if (content === "roll") return song.rows.find((r) => r.id === look.source)?.name ?? w.parts;
  if (content === "spectrum") return w.styles[look.style];
  if (content === "text") return look.text.split(/\r\n|\r|\n/).join(" ").trim();
  if (content === "colour") return css(look.colour);
  if (content === "portrait") return clip.look.portraitName || w.portrait;
  return clip.name.replace(/\.[^.]*$/, "");
}

export class Preview {
  // `host`: job() (visuals.js's sceneJob), edit(ops), write(), isCovered(), heard()
  // (what is sounding: scene.js's draw),
  // over: what it lies over until it is moved, beside: what it then leaves free, chosen(): the chosen clips,
  // [{ row, clip }], end(), keepPlace(clip) (cliplook.js).
  constructor(root, host) {
    Object.assign(this, { root, host, scene: null, drawing: 0, drawn: null, at: 0, song: null });
    const w = words.preview;
    this.shapes = [true, false].map((portrait) =>
      button(portrait ? "9:16" : "16:9", portrait ? words.film.portrait : words.film.landscape, () => this.song.portrait !== portrait && host.edit([{ op: "song", set: { videoShape: portrait ? "portrait" : "landscape" } }])));
    this.writer = iconButton("exportFile", w.write, () => host.write(), { text: "MP4" });
    this.status = document.createElement("output");
    this.canvas = document.createElement("canvas");
    const bar = Object.assign(document.createElement("div"), { className: "bar" });
    const corner = Object.assign(document.createElement("div"), { className: "corner", title: w.size });
    bar.append(...this.shapes, this.writer, iconButton("close", w.close, () => this.show(false), { className: "close" }));
    // The one chosen clip's words or character are moved where they are seen.
    const frame = Object.assign(document.createElement("div"), { className: "frame" });
    frame.append(this.canvas);
    const gesture = new Gesture({ edit: host.edit, end: () => {
      host.end();
      const [only] = host.chosen();
      if (only && contentOf(only.row) === "portrait") host.keepPlace(only.clip);
    } });
    this.handle = new PlaceHandle(frame, {
      thing: () => this.#chosen(),
      take: () => gesture.hold(),
      move: (place) => {
        const [{ row, clip }] = host.chosen();
        gesture.say("place", { op: "clips", change: [[clip.id, placeProps(row, place)]] });
      },
    });
    root.append(bar, frame, this.status, corner);
    root.setAttribute("aria-label", w.title);
    this.#drag(bar, ([left, top], x, y) => (layout.video = { ...layout.video, left: left + x, top: top + y }));
    // Its other corner stays where it is.
    this.#drag(corner, ([left, top, width], x) => (layout.video = { ...layout.video, left, top, width: Math.max(NARROWEST, width + x) }));
    addEventListener("resize", () => this.#place());
    // What stands over the playlist, such as the files a song lacks, comes and goes.
    new ResizeObserver(() => this.#place()).observe(host.over);
    // Nor does it lie over the settings of what is chosen.
    new ResizeObserver(() => this.#place()).observe(host.beside);
  }

  get isOpen() { return !this.root.hidden; }

  // What of the chosen is seen now and can be moved.
  #chosen() {
    const all = this.isOpen && this.song ? this.host.chosen() : [], [only] = all;
    if (all.length !== 1 || only.clip.kind !== "visual" || this.at < only.clip.start || this.at >= only.clip.start + only.clip.length) return null;
    return thingOf(this.scene, this.song, only.row, only.clip);
  }
  // Other clips are chosen.
  chose() { this.handle.refresh(); }

  // Closed by hand it stays so for the songs opened after it, too.
  show(on, byHand = true) {
    if (byHand) keepLayout({ videoShut: on ? undefined : true });
    this.root.hidden = !on;
    if (on) this.refresh(this.song);
  }
  opened(song) {
    this.song = song;
    this.show(hasVisuals(song) && !layout.videoShut, false);
  }

  // The song is another, or has changed.
  refresh(song) {
    // The first picture put into a song, or brought back, shows it.
    const isFirst = this.song && !hasVisuals(this.song) && hasVisuals(song);
    this.song = song;
    if (!this.isOpen && isFirst && !layout.videoShut) return this.show(true, false);
    if (!this.isOpen) return;
    if (!hasVisuals(song)) return this.show(false, false);
    this.scene = new Scene(this.host.job());
    this.drawn = null;
    this.shapes.forEach((b, i) => b.setAttribute("aria-pressed", song.portrait === !i));
    const [width, height] = sizeOf(song.portrait);
    if (this.canvas.width !== width || this.canvas.height !== height) Object.assign(this.canvas, { width, height });
    this.#place();
    this.handle.refresh();
    this.#draw();
  }

  setPosition(beat) {
    this.at = beat;
    if (this.isOpen && !this.handle.drag) this.handle.refresh();
    this.#draw();
  }

  // What is being written of it: a line, and what the button then does.
  say(text, writing = false) {
    this.status.textContent = text;
    this.writer.setAttribute("aria-pressed", writing);
    this.writer.title = this.writer.ariaLabel = writing ? words.film.stop : words.preview.write;
  }

  // No more often than the video has frames.
  #draw() {
    if (!this.isOpen || !this.scene) return;
    this.drawing ||= requestAnimationFrame(() => {
      this.drawing = 0;
      if (!this.isOpen || this.host.isCovered()) return;
      const seconds = secondsAt(this.scene.tempo, this.at);
      // Stopped, a spectrum goes on until the sound has died away.
      const frame = `${Math.floor(seconds * FPS + 1e-6)} ${this.scene.isLoud ? Math.floor((performance.now() * FPS) / 1000) : ""}`;
      if (this.scene.isLoud) queueMicrotask(() => this.#draw());
      if (frame === this.drawn) return;
      this.drawn = frame;
      this.scene.draw(this.canvas.getContext("2d"), this.at, this.host.heard, seconds);
    });
  }

  // As it was left, as far as it is still on the page.
  #place() {
    if (!this.isOpen || !this.song) return;
    const { left, top, width: wide } = layout.video ?? {}, { style } = this.root, isSmall = innerWidth <= 700;
    const [w, h] = sizeOf(this.song.portrait), bar = this.root.querySelector(".bar").offsetHeight;
    // As large upright as across.
    const usual = isSmall ? 200 : 380, most = Math.min(innerWidth - 2 * EDGE, ((innerHeight - 2 * EDGE - bar) * w) / h);
    const width = Math.min(most, Math.max(NARROWEST, (wide ?? usual) * (w < h ? 0.62 : 1))), height = (width * h) / w + bar;
    const free = this.host.beside.getBoundingClientRect(), isBeside = free.width > 0;
    const right = isBeside && !isSmall ? free.left : innerWidth, bottom = isBeside && isSmall ? free.top : innerHeight;
    style.width = `${width}px`;
    style.left = `${Math.max(EDGE, Math.min(innerWidth - width - EDGE, left ?? right - width - EDGE))}px`;
    style.top = `${Math.max(EDGE, Math.min(innerHeight - height - EDGE, top ?? (isSmall ? bottom - height - EDGE : this.host.over.getBoundingClientRect().top + EDGE)))}px`;
  }

  #drag(handle, move) {
    handle.addEventListener("pointerdown", (e) => {
      if (e.button !== 0 || e.target.closest("button")) return;
      handle.setPointerCapture(e.pointerId);
      const box = this.root.getBoundingClientRect(), from = [box.left, box.top, layout.video?.width ?? box.width / (this.song.portrait ? 0.62 : 1)];
      handle.onpointermove = (m) => {
        move(from, m.clientX - e.clientX, m.clientY - e.clientY);
        this.#place();
      };
      handle.onpointerup = handle.onpointercancel = () => {
        handle.onpointermove = handle.onpointerup = handle.onpointercancel = null;
        keepLayout({});
      };
      e.preventDefault();
    });
  }
}
