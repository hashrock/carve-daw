// The piano roll: one pattern's notes, drawn and handled as the app does.
// Like the playlist, it changes nothing itself.

import { Follower } from "./follow.js";
import { C, FONT, Surface, line, newId, onPinch, onPress, paintBand, pullBand, rowColour } from "./draw.js";

const KEYS = 46, RULER = 32, VELOCITY = 56, EDGE = 6;
// A key's row: as it first is, and how far it goes (setRowZoom).
const TALL = 14, MIN_TALL = 9, MAX_TALL = 42;
const MIN_ZOOM = 12, MAX_ZOOM = 400;
const black = (key) => [1, 3, 6, 8, 10].includes(key % 12);
const NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
const round6 = (v) => Math.round(v * 1e6) / 1e6;

// What the lane under the notes shows: their velocities, or a controller's
// curve over the pattern (app/NoteLanes.h). `snaps`: how near rest is rest.
const CURVES = {
  bend: { name: "Bend", low: -1, high: 1, snaps: 0.04, text: (v) => `${v > 0 ? "+" : ""}${(v * 2).toFixed(2)}` },
  mod: { name: "Mod", low: 0, high: 1, snaps: 0, text: (v) => String(Math.round(v * 127)) },
  dyn: { name: "Dyn", low: -24, high: 12, snaps: 0.75, text: (v) => `${v > 0 ? "+" : ""}${v.toFixed(1)}` },
};

export class PianoRoll {
  // `host`: edit, end, cancel, sound(row, key, velocity) to hear a key,
  // lyric(note's place on screen, text, done) to type one, sungLine(row,
  // pattern, from, step, count) for the pitch a UTAU singer sings, tool()
  // when the pen is taken or put away, seek(beat of the pattern), rows(height)
  // when the keys' rows are made another. `tall`: that height, if known.
  constructor(scroller, host, tall = TALL) {
    this.tall = Math.min(MAX_TALL, Math.max(MIN_TALL, tall));
    this.host = host;
    this.scroller = scroller;
    this.row = null; // the song's row, and its place
    this.index = 0;
    this.id = null; // the pattern's
    this.pattern = null;
    this.grid = 0.25;
    this.zoom = 60;
    this.length = 0.5; // the next note's: the last one's
    this.velocity = 100;
    this.band = null; // the range being pulled out
    this.shows = "vel"; // or one of CURVES
    this.drawn = null; // the value under the pen
    this.lanes = scroller.parentElement.querySelector("#lane");
    this.lanes.addEventListener("change", () => {
      this.shows = this.lanes.value;
      this.lanes.blur();
      this.surface.draw();
    });
    this.selected = new Set(); // notes' places in the pattern
    this.pen = null; // "draw" or "reset": the pitch is drawn, not the notes
    this.sung = null; // the line as last asked for, and what it was asked by
    this.at = null; // the playhead, in the pattern's beats
    this.surface = new Surface(scroller, () => this.#size(), (g, w, h) => this.#paint(g, w, h));
    this.surface.followPointer();
    this.follower = new Follower(scroller);
    this.presses = onPress(this.surface, (p, e) => this.#press(p, e));
    onPinch(this.surface, (factor, x) => {
      const beat = this.beatAt(Math.max(KEYS, x));
      this.zoom = Math.min(MAX_ZOOM, Math.max(MIN_ZOOM, this.zoom * factor));
      this.surface.layout();
      scroller.scrollLeft = beat * this.zoom - (Math.max(KEYS, x) - KEYS);
    }, (factor, y) => this.setRows(this.tall * factor, y));
    scroller.addEventListener("dblclick", (e) => {
      const { note } = this.#hit(this.surface.point(e));
      if (note !== undefined && this.row.sings && !this.pen) this.editLyric(note);
    });
    scroller.addEventListener("pointermove", (e) => {
      if (e.pointerType === "touch" || e.buttons) return;
      const { zone } = this.#hit(this.surface.point(e));
      scroller.style.cursor = this.pen && ["empty", "note", "edge"].includes(zone) ? "crosshair" : zone === "edge" ? "ew-resize" : zone === "note" ? "grab" : "default";
    });
  }

  #size() {
    return this.pattern ? { width: KEYS + (this.pattern.length + 4) * this.zoom, height: RULER + 128 * this.tall + VELOCITY } : { width: 0, height: 0 };
  }

  show(row, index, id, bars) {
    const other = id !== this.id || row?.id !== this.row?.id;
    Object.assign(this, { row, index, id, bars, pattern: row?.patterns[id] ?? null });
    this.unplaced ||= other;
    if (other) {
      this.selected.clear();
      this.at = null;
    }
    if (this.pen && !this.hasLine()) this.setPen(null);
    const reads = this.pattern ? this.row.controllers : [];
    if (!reads.includes(this.shows)) this.shows = "vel";
    this.lanes.hidden = !reads.length;
    this.lanes.replaceChildren(...["vel", ...reads].map((k) => new Option(CURVES[k]?.name ?? "Vel", k, false, k === this.shows)));
    const count = this.pattern?.notes.length ?? 0;
    for (const n of this.selected) if (n >= count) this.selected.delete(n);
    this.surface.layout();
    // Out of sight it has no size to go by yet.
    if (this.unplaced && this.pattern && this.scroller.clientHeight) {
      this.unplaced = false;
      // The notes in the middle, and the pattern as wide as there is room.
      const keys = this.pattern.notes.map((n) => n[2]);
      const middle = keys.length ? (Math.max(...keys) + Math.min(...keys)) / 2 : 60;
      this.zoom = Math.min(160, Math.max(24, (this.scroller.clientWidth - KEYS - 12) / Math.min(16, this.pattern.length)));
      this.surface.layout();
      this.scroller.scrollTo(0, (127 - middle) * this.tall - (this.scroller.clientHeight - RULER - VELOCITY) / 2);
      this.follower.restart();
    }
  }

  // The keys' rows as tall as that, what is at `y` staying where it is.
  setRows(tall, y = (RULER + this.#lane()) / 2) {
    tall = Math.min(MAX_TALL, Math.max(MIN_TALL, tall));
    if (tall === this.tall) return;
    const keys = (y - RULER + this.scroller.scrollTop) / this.tall;
    this.tall = tall;
    this.surface.layout();
    this.scroller.scrollTop = keys * tall - (y - RULER);
    this.host.rows(tall);
  }

  setPosition(at, playing) {
    this.follower.update(playing, at === null ? null : KEYS + at * this.zoom, KEYS);
    if (at === this.at) return;
    this.at = at;
    this.surface.draw();
  }

  beatAt(x) { return (x - KEYS + this.scroller.scrollLeft) / this.zoom; }
  xOf(beat) { return KEYS + beat * this.zoom - this.scroller.scrollLeft; }
  yOf(key) { return RULER + (127 - key) * this.tall - this.scroller.scrollTop; }
  keyAt(y) { return Math.max(0, Math.min(127, 127 - Math.floor((y - RULER + this.scroller.scrollTop) / this.tall))); }
  #snap(beat, alt) { return alt ? round6(beat) : round6(Math.round(beat / this.grid) * this.grid); }
  #lane() { return this.scroller.clientHeight - VELOCITY; }

  // Only a UTAU singer's pitch can be drawn, as in the app.
  hasLine() { return this.row?.type === "utau" && this.pattern !== null; }

  setPen(pen) {
    this.pen = this.hasLine() ? pen : null;
    this.host.tool();
    this.surface.draw();
  }

  // ---------------------------------------------------------------- hands

  #hit({ x, y }) {
    if (!this.pattern) return { zone: "none" };
    if (y >= this.#lane()) {
      if (x < KEYS) return { zone: "none" };
      return { zone: "velocity" };
    }
    if (y < RULER) return { zone: x < KEYS ? "none" : "ruler" };
    const key = this.keyAt(y);
    if (x < KEYS) return { zone: "keys", key };
    const beat = this.beatAt(x);
    const note = this.pattern.notes.findLastIndex(([start, length, k]) => k === key && beat >= start && beat < Math.max(start + length, start + 4 / this.zoom));
    if (note < 0) return { zone: "empty", key, beat };
    const [start, length] = this.pattern.notes[note];
    const edge = this.xOf(start + length) - x < EDGE && length * this.zoom > EDGE * 2.5;
    return { zone: edge ? "edge" : "note", note, key, beat };
  }

  #edit(what, step) { this.host.edit([{ op: "notes", generator: this.row.id, pattern: this.id, ...what }], step); }
  #hear(key, velocity = this.velocity) { this.host.sound(this.row, key, velocity / 127); }

  #press(p, e) {
    const hit = this.#hit(p);
    if (hit.zone === "none") return null;
    if (hit.zone === "ruler") {
      // The transport goes there, and along with a drag.
      const seek = ({ x }) => this.host.seek(Math.max(0, Math.min(this.pattern.length, this.beatAt(Math.max(KEYS, x)))));
      if (!e.asking && !e.right) seek(p);
      return e.right ? null : { move: seek };
    }
    if (this.pen && hit.key !== undefined && hit.zone !== "keys") return e.asking ? {} : this.#drawPitch(p, e);
    if (e.asking) {
      const scrolls = hit.zone === "empty" || (hit.note !== undefined && !this.selected.has(hit.note));
      return { scrolls };
    }
    if (hit.zone === "keys") {
      this.#hear(hit.key);
      return { move: (at) => this.#hear(this.keyAt(at.y)), up: () => this.host.sound(null), cancel: () => this.host.sound(null) };
    }
    if (hit.zone === "velocity") return this.shows === "vel" ? this.#velocities(p) : this.#curve(p, e);
    if (e.right) return this.#erase(p);
    if (hit.note === undefined) {
      if (e.shift) return this.#lasso(p);
      if (e.touch) return { scrolls: true, tap: () => this.#add(hit).up(), hold: (at) => this.#lasso(at) };
      return this.#add(hit);
    }
    const remove = () => this.remove([hit.note]);
    if (e.touch && !this.selected.has(hit.note)) return { scrolls: true, tap: () => this.#choose(hit.note), hold: remove };
    if (e.shift) {
      return { tap: () => {
        if (!this.selected.delete(hit.note)) this.selected.add(hit.note);
        this.surface.draw();
      } };
    }
    if (!this.selected.has(hit.note)) this.#choose(hit.note);
    else this.#hear(hit.key, this.pattern.notes[hit.note][3]);
    // A finger has no double click: tapping what is chosen types its lyric.
    const finger = e.touch && { hold: remove, tap: () => this.row.sings && this.editLyric(hit.note) };
    return { ...finger, ...this.#drag(hit) };
  }

  #choose(note) {
    this.selected = new Set([note]);
    const [, length, key, velocity] = this.pattern.notes[note];
    Object.assign(this, { length, velocity });
    this.#hear(key, velocity);
    this.surface.draw();
  }

  // A new note where the grid's cell starts; dragged on, it gets longer.
  #add({ beat, key }) {
    const step = newId(), start = round6(Math.max(0, Math.floor(beat / this.grid + 1e-6) * this.grid));
    const note = { start, length: this.length, pitch: key, velocity: this.velocity };
    this.selected = new Set([this.pattern.notes.length]);
    this.#edit({ add: [note] }, step);
    this.#hear(key);
    return {
      move: (at, { alt }) => {
        const least = alt ? 1 / 64 : this.grid;
        const end = alt ? this.beatAt(at.x) : Math.ceil(this.beatAt(at.x) / this.grid - 1e-6) * this.grid;
        note.length = this.length = round6(Math.max(least, end - start));
        this.#edit({ add: [note] }, step);
      },
      up: () => {
        this.host.sound(null);
        this.host.end();
      },
      cancel: () => {
        this.host.sound(null);
        this.selected.clear();
        this.host.cancel();
      },
    };
  }

  // The line the singer sings goes where the pen does; a right drag puts it
  // back to the singer's own.
  #drawPitch(p, e) {
    const step = newId(), path = [], reset = e.right || this.pen === "reset";
    const at = ({ x, y }) => {
      const beat = Math.max(0, Math.min(this.pattern.length, this.beatAt(x)));
      path.push([round6(beat), Math.round((127.5 - (y - RULER + this.scroller.scrollTop) / this.tall) * 1000) / 1000]);
      this.host.edit([{ op: "pitch", generator: this.row.id, pattern: this.id, path, reset }], step);
    };
    at(p);
    return { move: at, up: () => this.host.end(), cancel: () => this.host.cancel() };
  }

  #erase(p) {
    // Places in the pattern as it was when the gesture began.
    const step = newId(), was = this.pattern.notes, left = was.map((_, i) => i), gone = [];
    const at = (point) => {
      const { note } = this.#hit(point);
      if (note === undefined) return;
      const chosen = this.selected.has(note) ? [...this.selected] : [note];
      this.selected.clear();
      gone.push(...chosen.sort((a, b) => b - a).map((n) => left.splice(n, 1)[0]));
      this.#edit({ remove: gone }, step);
    };
    at(p);
    return { move: at, up: () => this.host.end(), cancel: () => this.host.cancel() };
  }

  #drag({ note, zone, key, beat }) {
    const step = newId(), was = this.pattern.notes, chosen = [...this.selected];
    const [start, length] = was[note], count = was.length;
    const first = Math.min(...chosen.map((n) => was[n][0]));
    const low = Math.min(...chosen.map((n) => was[n][2])), high = Math.max(...chosen.map((n) => was[n][2]));
    let heard = key;
    return {
      move: (at, { alt, command }) => {
        const moved = this.beatAt(at.x) - beat;
        if (zone === "edge") {
          const by = this.#snap(start + length + moved, alt) - (start + length);
          this.length = round6(Math.max(alt ? 1 / 64 : this.grid, length + by));
          this.#edit({ change: chosen.map((n) => [n, { length: round6(Math.max(1 / 64, Math.max(was[n][1] + by, Math.min(this.grid, was[n][1])))) }]) }, step);
          return;
        }
        const by = Math.max(-first, this.#snap(start + moved, alt) - start);
        const up = Math.max(-low, Math.min(127 - high, this.keyAt(at.y) - key));
        const to = (n) => ({ start: round6(was[n][0] + by), pitch: was[n][2] + up });
        if (command) {
          this.selected = new Set(chosen.map((_, i) => count + i));
          this.#edit({ add: chosen.map((n) => ({ length: was[n][1], velocity: was[n][3], ...(was[n][4] && { lyric: was[n][4] }), ...to(n) })) }, step);
        } else {
          this.selected = new Set(chosen);
          this.#edit({ change: chosen.map((n) => [n, to(n)]) }, step);
        }
        if (key + up !== heard) this.#hear((heard = key + up), was[note][3]);
      },
      up: () => {
        this.host.sound(null);
        this.host.end();
      },
      cancel: () => {
        this.host.sound(null);
        this.selected = new Set(chosen);
        this.host.cancel();
      },
    };
  }

  #lasso(p) {
    const keyOf = (y) => 127 - Math.floor((y - RULER) / this.tall);
    return pullBand(this, p, ([a, b], [top, bottom]) => {
      this.selected = new Set(this.pattern.notes.flatMap(([s, l, k], i) => (s < b && s + l > a && k <= keyOf(top) && k >= keyOf(bottom) ? [i] : [])));
    });
  }

  // A stroke over the bars writes them; over the chosen ones, all together.
  #velocities(p) {
    const step = newId(), was = this.pattern.notes, written = new Map();
    const value = (y) => Math.max(1, Math.min(127, Math.round(((this.#lane() + VELOCITY - 4 - y) / (VELOCITY - 8)) * 127)));
    const near = (x) => {
      const beat = this.beatAt(x);
      const start = was.reduce((best, [s]) => (Math.abs(s - beat) < Math.abs(best - beat) ? s : best), Infinity);
      if (Math.abs(start - beat) * this.zoom > 14) return [];
      const here = was.flatMap(([s], i) => (Math.abs(s - start) < 1e-6 ? [i] : []));
      const chosen = here.filter((i) => this.selected.has(i));
      return chosen.length ? chosen : here;
    };
    const together = near(p.x).find((i) => this.selected.has(i));
    const at = (point) => {
      if (together !== undefined && this.selected.size > 1) {
        const by = value(point.y) - was[together][3];
        for (const i of this.selected) written.set(i, Math.max(1, Math.min(127, was[i][3] + by)));
      } else for (const i of near(point.x)) written.set(i, (this.velocity = value(point.y)));
      if (written.size) this.#edit({ change: [...written].map(([i, velocity]) => [i, { velocity }]) }, step);
    };
    at(p);
    return { move: at, up: () => this.host.end(), cancel: () => this.host.cancel() };
  }

  // A stroke draws the curve under it; a right button's rubs it out.
  #curve(p, e) {
    const step = newId(), kind = this.shows, { low, high, snaps } = CURVES[kind], path = [];
    const at = (point) => {
      const part = Math.max(0, Math.min(1, (this.#lane() + VELOCITY - 4 - point.y) / (VELOCITY - 8)));
      const value = low + part * (high - low), beat = this.beatAt(Math.max(KEYS, point.x));
      path.push([beat, Math.abs(value) < snaps ? 0 : value]);
      this.drawn = e.right ? null : path.at(-1)[1];
      // A click alone rubs out a little either side of it.
      const reach = 3 / this.zoom, rubbed = [[Math.min(...path.map((q) => q[0])) - reach, 0], [Math.max(...path.map((q) => q[0])) + reach, 0]];
      this.host.edit([{ op: "curve", generator: this.row.id, pattern: this.id, kind, path: e.right ? rubbed : path, erase: !!e.right }], step);
    };
    const done = (how) => () => {
      this.drawn = null;
      this.host[how]();
      this.surface.draw();
    };
    at(p);
    return { move: at, up: done("end"), cancel: done("cancel") };
  }

  #paintCurve(g, w, lane) {
    const { low, high } = CURVES[this.shows], points = this.pattern.curves[this.shows] ?? [];
    const yOf = (v) => lane + VELOCITY - 4 - ((v - low) / (high - low)) * (VELOCITY - 8), end = Math.min(w, this.xOf(this.pattern.length));
    g.fillStyle = C.bar;
    g.fillRect(KEYS, Math.round(yOf(0)), w, 1);
    if (!points.length || end <= KEYS) return;
    g.save();
    g.beginPath();
    g.rect(KEYS, lane, end - KEYS, VELOCITY);
    g.clip();
    // At rest before its first point, and held after its last.
    g.beginPath();
    for (const [beat, value] of points) g.lineTo(this.xOf(beat), yOf(value));
    g.lineTo(end, yOf(points.at(-1)[1]));
    g.strokeStyle = rowColour(this.index, 0.95);
    g.lineWidth = 1.5;
    g.stroke();
    g.lineTo(end, yOf(0));
    g.lineTo(this.xOf(points[0][0]), yOf(0));
    g.fillStyle = rowColour(this.index, 0.75, 0.25);
    g.fill();
    g.restore();
  }

  remove(notes = [...this.selected]) {
    if (!notes.length) return;
    this.selected.clear();
    this.#edit({ remove: notes });
  }

  copied() { return { generator: this.row.id, pattern: this.id, notes: [...this.selected] }; }

  // Notes off the clipboard: where the mouse is, or the playhead, or where
  // they were copied from. They are what is chosen then.
  paste(text) {
    if (!this.pattern) return;
    const over = this.surface.pointer, count = this.pattern.notes.length;
    const beat = over && over.x >= KEYS ? this.beatAt(over.x) : this.at;
    this.host.edit([{ op: "pasteNotes", generator: this.row.id, pattern: this.id, text, at: beat === null ? null : round6(Math.max(0, Math.floor(beat / this.grid + 1e-6) * this.grid)) }]);
    const now = this.pattern.notes;
    if (now.length === count) return;
    this.selected = new Set(now.slice(count).map((_, i) => count + i));
    // In view, up and down: another row's may be octaves away.
    const keys = now.slice(count).map((n) => n[2]), [low, high] = [Math.min(...keys), Math.max(...keys)];
    if (this.yOf(high) < RULER || this.yOf(low) + this.tall > this.#lane()) this.scroller.scrollTop = (127 - (low + high) / 2) * this.tall - (this.#lane() - RULER) / 2;
    this.surface.draw();
  }

  // Types a note's lyric in place; Tab and shift + Tab go along the notes.
  editLyric(note) {
    this.#choose(note);
    this.host.sound(null);
    const [start, , key, , text] = this.pattern.notes[note];
    if (this.xOf(start) < KEYS || this.xOf(start) > this.scroller.clientWidth - 60) this.scroller.scrollLeft = start * this.zoom - 40;
    this.host.lyric({ x: this.xOf(start), y: this.yOf(key), height: this.tall }, text, (typed, go) => {
      if (typed !== null && typed !== text) this.#edit({ change: [[note, { lyric: typed || null }]] });
      if (!go) return;
      const order = this.pattern.notes.map((_, i) => i).sort((a, b) => this.pattern.notes[a][0] - this.pattern.notes[b][0]);
      const next = order[order.indexOf(note) + go];
      if (next !== undefined) this.editLyric(next);
    });
  }

  key(e) {
    const chosen = [...this.selected], notes = this.pattern?.notes;
    const command = e.metaKey || e.ctrlKey;
    if (!notes) return false;
    if (e.key === "Delete" || e.key === "Backspace") this.remove();
    else if (e.key.toLowerCase() === "p" && !command && !e.altKey && this.hasLine()) this.setPen(this.pen ? null : "draw");
    else if (e.key === "Escape") {
      if (this.presses.cancel()) return true;
      if (this.pen) this.setPen(null);
      else this.selected.clear();
      this.surface.draw();
    } else if (command && e.key.toLowerCase() === "a") {
      this.selected = new Set(notes.keys());
      this.surface.draw();
    } else if (command && e.key.toLowerCase() === "d" && chosen.length) {
      // Right after them, on the grid.
      const first = Math.min(...chosen.map((n) => notes[n][0])), end = Math.max(...chosen.map((n) => notes[n][0] + notes[n][1]));
      const by = Math.ceil((end - first) / this.grid - 1e-6) * this.grid;
      this.selected = new Set(chosen.map((_, i) => notes.length + i));
      this.#edit({ add: chosen.map((n) => ({ start: round6(notes[n][0] + by), length: notes[n][1], pitch: notes[n][2], velocity: notes[n][3], ...(notes[n][4] && { lyric: notes[n][4] }) })) });
    } else if (e.key.startsWith("Arrow") && chosen.length && !command) {
      const by = { ArrowLeft: -this.grid, ArrowRight: this.grid }[e.key] ?? 0;
      const up = ({ ArrowUp: 1, ArrowDown: -1 }[e.key] ?? 0) * (e.shiftKey ? 12 : 1);
      if (chosen.every((n) => notes[n][0] + by >= -1e-9 && notes[n][2] + up >= 0 && notes[n][2] + up <= 127))
        this.#edit({ change: chosen.map((n) => [n, { start: Math.max(0, round6(notes[n][0] + by)), pitch: notes[n][2] + up }]) });
    } else return false;
    return true;
  }

  // ---------------------------------------------------------------- paint

  // The pitch as it is sung, over the notes; the singer's own under it while
  // the pen is out, and the chords the pen passes over.
  #paintLine(g, w, lane) {
    if (w <= KEYS) return;
    const every = 2, by = [this.pattern, this.scroller.scrollLeft, this.zoom, w];
    if (!this.sung?.by.every((v, i) => v === by[i]))
      this.sung = { by, line: this.host.sungLine(this.row.id, this.id, this.beatAt(KEYS), every / this.zoom, Math.ceil((w - KEYS) / every) + 1) };
    const { line: sung } = this.sung;
    if (!sung) return;
    g.save();
    g.beginPath();
    g.rect(KEYS, RULER, w, lane - RULER);
    g.clip();
    if (this.pen)
      for (const [from, to, bent] of sung.chords) {
        g.fillStyle = `rgba(255, 255, 255, ${bent ? 0.14 : 0.07})`;
        g.fillRect(this.xOf(from), RULER, (to - from) * this.zoom, lane);
      }
    const stroke = (points, colour, width) => {
      g.beginPath();
      let on = false;
      points.forEach((midi, i) => {
        if (midi !== null) g[on ? "lineTo" : "moveTo"](KEYS + i * every, this.yOf(midi) + this.tall / 2);
        on = midi !== null;
      });
      g.strokeStyle = colour;
      g.lineWidth = width;
      g.lineJoin = "round";
      g.stroke();
    };
    if (this.pen) stroke(sung.own, "rgba(255, 255, 255, 0.35)", 1);
    stroke(sung.sung, `rgba(143, 214, 255, ${this.pen ? 0.95 : 0.6})`, this.pen ? 2 : 1.4);
    g.restore();
  }

  #paint(g, w, h) {
    const pattern = this.pattern;
    if (!pattern) return;
    const lane = this.#lane(), end = this.xOf(pattern.length);
    const top = this.keyAt(RULER), bottom = this.keyAt(lane);
    for (let key = top; key >= bottom; key--) {
      const y = this.yOf(key);
      if (black(key)) {
        g.fillStyle = "#1c1c20";
        g.fillRect(KEYS, y, w, this.tall);
      }
      if (key % 12 === 11) line(g, 0, y, y + 1, C.bar, 0);
      g.fillStyle = key % 12 === 0 ? C.bar : C.beat;
      g.fillRect(KEYS, y + this.tall - 1, w, 1);
    }
    // The grid, as fine as there is room for.
    let step = this.grid;
    while (step * this.zoom < 7) step *= 2;
    for (let b = Math.floor(this.beatAt(KEYS) / step) * step; this.xOf(b) < w; b += step) {
      const x = this.xOf(b);
      if (x < KEYS || b < 0) continue;
      const bar = Math.abs(b / this.bars - Math.round(b / this.bars)) < 1e-6, beat = Math.abs(b - Math.round(b)) < 1e-6;
      line(g, x, RULER, h, bar ? "#55555e" : beat ? C.bar : C.beat);
    }
    g.fillStyle = C.outside;
    g.fillRect(Math.max(KEYS, end), RULER, w, h);

    g.font = `10px ${FONT}`;
    g.textBaseline = "middle";
    pattern.notes.forEach(([start, length, key, velocity, lyric], i) => {
      const x = this.xOf(start), y = this.yOf(key), width = Math.max(3, length * this.zoom - 1);
      if (x > w || x + width < KEYS || y > lane || y + this.tall < RULER) return;
      const chosen = this.selected.has(i);
      g.beginPath();
      g.roundRect(x, y + 0.5, width, this.tall - 2, 2);
      // Under the pen the notes step back, for the line to be read.
      g.globalAlpha = this.pen ? 0.5 : 1;
      g.fillStyle = chosen ? "#f7d6b4" : rowColour(this.index, 0.45 + (velocity / 127) * 0.45);
      g.fill();
      g.globalAlpha = 1;
      if (this.row.sings) {
        g.save();
        g.clip();
        g.fillStyle = C.ruler;
        g.fillText(lyric || "あ", x + 3, y + this.tall / 2);
        g.restore();
      }
    });

    if (this.hasLine()) this.#paintLine(g, w, lane);

    g.fillStyle = "#1f1f24";
    g.fillRect(0, lane, w, VELOCITY);
    line(g, 0, lane, lane + 1, C.bar);
    g.fillStyle = C.bar;
    g.fillRect(0, lane, w, 1);
    if (this.shows !== "vel") this.#paintCurve(g, w, lane);
    else pattern.notes.forEach(([start, , , velocity], i) => {
      const x = this.xOf(start), tall = (velocity / 127) * (VELOCITY - 8);
      if (x < KEYS || x > w) return;
      g.fillStyle = this.selected.has(i) ? "#f7d6b4" : rowColour(this.index);
      g.fillRect(x, h - 4 - tall, 4, tall);
    });

    paintBand(g, this);
    if (this.at !== null && this.xOf(this.at) >= KEYS) line(g, this.xOf(this.at), RULER, h, C.playhead, 1.5);

    // The keys and the ruler, over what scrolls under them.
    g.save();
    g.beginPath();
    g.rect(0, RULER, KEYS, lane - RULER);
    g.clip();
    for (let key = top; key >= bottom; key--) {
      g.fillStyle = black(key) ? "#2a2a2e" : "#d8d8dc";
      g.fillRect(0, this.yOf(key), KEYS, this.tall - 1);
      if (key % 12 === 0) {
        g.fillStyle = C.ruler;
        g.fillText(`${NAMES[key % 12]}${Math.floor(key / 12) - 2}`, KEYS - 22, this.yOf(key) + this.tall / 2);
      }
    }
    g.restore();
    g.fillStyle = C.rulerInk;
    // The browser's list has the name, where there is more than one.
    g.fillStyle = C.ruler;
    g.fillRect(0, lane + 1, KEYS, VELOCITY);
    g.fillStyle = C.rulerInk;
    if (this.lanes.hidden) g.fillText("Vel", 8, lane + VELOCITY / 2);
    this.lanes.style.top = `${lane + 4}px`;
    if (this.drawn !== null && this.shows !== "vel") g.fillText(CURVES[this.shows].text(this.drawn), 6, lane + VELOCITY - 12);
    g.fillStyle = C.ruler;
    g.fillRect(0, 0, w, RULER);
    // Where the song is, to be seen where it is set.
    if (this.at !== null && this.xOf(this.at) >= KEYS) {
      const x = this.xOf(this.at);
      g.fillStyle = C.playhead;
      g.beginPath();
      for (const [dx, y] of [[-5, RULER - 7], [5, RULER - 7], [0, RULER]]) g.lineTo(x + dx, y);
      g.fill();
    }
    g.fillStyle = C.rulerInk;
    for (let b = 0; b < pattern.length; b += this.bars) if (this.xOf(b) >= KEYS - 1) g.fillText(String(b / this.bars + 1), this.xOf(b) + 4, RULER / 2);
  }
}
