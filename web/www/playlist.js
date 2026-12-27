// The playlist: a row per generator, its placements in beats, the ruler and
// the playhead, drawn and handled as the app does (src/app/PlaylistPaint.cpp,
// docs/GUIDE.md). It changes nothing itself: `edit` does, and hands the new
// song back.

import { drawPeaks, fileProps } from "./sounds.js";
import { FADERS } from "./generator.js";
import { drawIcon } from "./icons.js";
import { visualName } from "./preview.js";
import { css } from "./scene.js";
import { contentOf } from "./visuals.js";
import { dbOf, dbText, positionOf } from "./mixer.js";
import { Follower } from "./follow.js";
import { C, FONT, Surface, line, newId, onPinch, onPress, paintBand, pullBand, rowColour } from "./draw.js";

// The lane of tempos and time signatures, and the ruler under it.
const LANE = 18, RULER = LANE + 36, ROW = 46, METER = 3, EDGE = 7;
// The lane under an unfolded row, and how far its curve stays from its edges.
const AUTO = 48, PAD = 6;
// The band under the last row, for the button that adds one.
const ADD = 38;
// The arrow at a pattern clip's corner (patternMenuBounds).
const FINGER = matchMedia("(pointer: coarse)");
const arrowOf = (x, y, width) => {
  if (width < 30) return null;
  const w = FINGER.matches ? Math.min(40, Math.max(15, width / 2)) : 15;
  return { x: x + width - 3 - w, y: y + 1, width: w, height: FINGER.matches ? 36 : 20 };
};
const MIN_ZOOM = 1.5, MAX_ZOOM = 160; // pixels a beat
// The fader's travel in dB (app/FaderTaper.h); a pan left or right.
const valueText = ({ target }, v) =>
  target === "volume" ? (v > 0 ? `${(20 * Math.log(v) + 6).toFixed(1)} dB` : "-inf")
  : target === "pan" ? (Math.abs(v) < 0.005 ? "C" : `${v < 0 ? "L" : "R"}${Math.round(Math.abs(v) * 100)}`)
  : String(Number(v.toPrecision(3)));
// The names' column: narrow on a phone, whose width is for the song.
let LABEL = 148;
const HOME_DB = -6; // a new row's fader

// The volume knob's middle, by the switches (volumeKnobBounds).
const KNOB = 7.5;
const knobAt = (top) => ({ x: LABEL - 58, y: top + 32.5 });

export class Playlist {
  // The chosen clips' ids: another set, never this one changed, so that it is
  // known when they are others.
  #selected = new Set();
  get selected() { return this.#selected; }
  set selected(ids) {
    this.#selected = ids;
    this.host.selected();
  }

  // `host`: edit(ops, step), end(), cancel(), seek(beat), choose(row, pattern),
  // openPattern(row), change(beat, x, y) to edit the tempo there, media, pickAudio(row, beat),
  // pickPictures(row, beat), newLook(row) for what a clip drawn from the song says at first, isHere(row, clip) whether what it shows is, loop() once a range is made,
  // selected() when other clips are chosen, patterns(row, clip, rectangle) for
  // the menu of a clip's arrow.
  constructor(scroller, host) {
    this.host = host;
    this.song = null;
    this.zoom = 16;
    this.at = 0;
    this.playing = false;
    this.peaks = [];
    this.row = null; // the chosen row's id
    this.lanes = new Map(); // row's id → { target, param, all: what it can show, select }, for those unfolded
    this.band = null; // the range being pulled out
    this.gap = null; // where a row being carried would go: before this one
    this.surface = new Surface(scroller, () => this.#size(), (g, w, h) => this.#paint(g, w, h));
    this.scroller = scroller;
    this.surface.followPointer();
    this.follower = new Follower(scroller);
    this.presses = onPress(this.surface, (p, e) => this.#press(p, e));
    onPinch(this.surface, (factor, x) => this.zoomBy(factor, x));
    scroller.addEventListener("dblclick", (e) => {
      const hit = this.#hit(this.surface.point(e));
      if (hit.zone === "volume") return this.host.edit([{ op: "generator", id: hit.row.id, set: { volumeDb: HOME_DB } }]);
      if ((hit.clip && hit.zone !== "arrow") || hit.zone === "label") this.host.openPattern(hit.row);
    });
    scroller.addEventListener("pointerleave", () => this.#hover(null));
    scroller.addEventListener("pointermove", (e) => {
      if (e.pointerType === "touch" || e.buttons) return;
      const { zone, marker, clip } = this.#hit(this.surface.point(e));
      this.#hover(clip?.id ?? null);
      scroller.style.cursor = zone === "volume" ? "ns-resize" : zone === "edge" || zone === "head" ? "ew-resize" : zone === "clip" || marker?.start !== undefined ? "grab" : "default";
    });
  }

  // Its arrow shows on the clip under the mouse and on the chosen: on every
  // one it would eat into short clips' names.
  #hover(id) {
    if (id === this.over) return;
    this.over = id;
    this.surface.draw();
  }
  #hasArrow(clip) { return clip.kind === "pattern" && (this.selected.has(clip.id) || (!FINGER.matches && this.over === clip.id)); }

  #size() {
    LABEL = this.scroller.clientWidth < 560 ? 92 : 148;
    return this.song
      ? { width: LABEL + (this.song.length + 64) * this.zoom, height: this.#top(this.song.rows.length) + this.scroller.scrollTop + ADD }
      : { width: 0, height: 0 };
  }

  // Where a row begins: those unfolded have a lane under them.
  #top(i) {
    const lanes = this.lanes.size && this.song.rows.slice(0, i).filter((r) => this.lanes.has(r.id)).length;
    return RULER + i * ROW + lanes * AUTO - this.scroller.scrollTop;
  }

  setSong(song, isNew) {
    this.song = song;
    if (isNew) for (const id of [...this.lanes.keys()]) this.#close(id);
    for (const [id, lane] of this.lanes) {
      const row = song.rows.find((r) => r.id === id);
      if (row) this.#fill(row, lane);
      else this.#close(id);
    }
    const clips = new Set(song.rows.flatMap((r) => r.clips.map((c) => c.id)));
    if (isNew || [...this.selected].some((id) => !clips.has(id))) this.selected = new Set(isNew ? [] : [...this.selected].filter((id) => clips.has(id)));
    if (isNew) {
      this.at = 0;
      this.peaks = [];
      this.surface.layout();
      // The whole song in view, as far as that is still readable.
      const width = this.scroller.clientWidth - LABEL;
      this.zoom = Math.min(MAX_ZOOM, Math.max(4, width / Math.max(16, song.length + 4)));
      this.scroller.scrollTo(0, 0);
    }
    this.surface.layout();
  }

  setRow(id) {
    this.row = id;
    this.surface.draw();
  }

  // Where the song is; follows the playhead while it plays.
  setPosition(beat, playing, peaks) {
    const moved = beat !== this.at || playing !== this.playing || playing;
    this.at = beat;
    this.playing = playing;
    // Falls away rather than flickers.
    this.peaks = peaks.map((p, i) => Math.max(p, (this.peaks[i] ?? 0) * 0.85));
    this.follower.update(playing, LABEL + beat * this.zoom, LABEL);
    if (moved || this.peaks.some((p) => p > 0.001)) this.surface.draw();
  }

  zoomBy(factor, x) {
    if (!this.song) return;
    const beat = this.beatAt(Math.max(LABEL, x));
    this.zoom = Math.min(MAX_ZOOM, Math.max(MIN_ZOOM, this.zoom * factor));
    this.surface.layout();
    this.scroller.scrollLeft = beat * this.zoom - (Math.max(LABEL, x) - LABEL);
  }

  // Seconds into the song, for what is as long as its file: a tempo holds
  // until the next.
  seconds(beat) {
    let at = 0, bpm = this.song.bpm, out = 0;
    for (const [start, next] of this.song.tempoChanges) {
      if (start >= beat) break;
      out += ((start - at) * 60) / bpm;
      [at, bpm] = [start, next];
    }
    return out + ((beat - at) * 60) / bpm;
  }

  beatOf(seconds) {
    let at = 0, bpm = this.song.bpm, left = seconds;
    for (const [start, next] of this.song.tempoChanges) {
      const long = ((start - at) * 60) / bpm;
      if (long >= left) break;
      left -= long;
      [at, bpm] = [start, next];
    }
    return at + (left * bpm) / 60;
  }

  // The first bar at a beat or after it.
  barAfter(beat) {
    const [start, length] = this.#barAt(beat);
    return beat - start > 1e-6 ? start + length : start;
  }

  // Where a file is dropped: { row, beat, fine }, the start of the bar, and
  // where a picture goes.
  dropAt(e) {
    const p = this.surface.point(e), hit = this.#hit(p), beat = Math.max(0, this.beatAt(Math.max(LABEL, p.x)));
    return { row: hit.row ?? null, beat: this.#barAt(beat)[0], fine: e.altKey ? beat : this.#nearestFine(beat) };
  }

  // Pictures are cut far finer than patterns are arranged: about a dozen
  // pixels between lines at the finest.
  get fineStep() { return [0.25, 0.5].find((step) => step * this.zoom >= 12) ?? 1; }
  #nearestFine(beat) { return Math.max(0, Math.round(beat / this.fineStep) * this.fineStep); }
  barLengthAt(beat) { return this.#barAt(beat)[1]; }
  barStartAt(beat) { return this.#barAt(beat)[0]; }

  beatAt(x) { return (x - LABEL + this.scroller.scrollLeft) / this.zoom; }
  xOf(beat) { return LABEL + beat * this.zoom - this.scroller.scrollLeft; }

  // The bar a beat is in: [its start, its length].
  #barAt(beat) { return this.song.bars.findLast(([b]) => b <= beat + 1e-6) ?? [0, 4]; }
  #nearestBar(beat) {
    const [start, length] = this.#barAt(Math.max(0, beat));
    return beat - start > length / 2 ? start + length : start;
  }

  // ---------------------------------------------------------------- hands

  #hit({ x, y }) {
    if (!this.song) return { zone: "none" };
    if (y < LANE && x >= LABEL) return { zone: "lane", marker: this.#markers().findLast((m) => x >= m.x - 2 && x < m.x + m.width + 2) };
    if (y < RULER) return { zone: x >= LABEL ? "ruler" : "none" };
    const i = this.song.rows.findIndex((r, k) => y < this.#top(k + 1)), row = this.song.rows[i];
    if (!row) return { zone: "none" };
    if (y >= this.#top(i) + ROW) return x < LABEL ? { zone: "none" } : { zone: "lane-below", row, y: this.#top(i) + ROW };
    if (x < LABEL) {
      const top = this.#top(i);
      if (y > top + ROW / 2 - 2 && x >= LABEL - 46) return { zone: x < LABEL - 23 ? "mute" : "solo", row };
      const knob = knobAt(top);
      if (row.family !== "visual" && y > top + ROW / 2 - 2 && Math.abs(x - knob.x) < 12) return { zone: "volume", row };
      if (y > top + ROW / 2 && x < 26 && row.family !== "visual") return { zone: "fold", row };
      return { zone: "label", row };
    }
    const beat = this.beatAt(x);
    // The one placed last is on top.
    const clip = row.clips.findLast((c) => beat >= c.start && beat < c.start + c.length);
    if (!clip) return { zone: "empty", row, beat };
    const right = this.xOf(clip.start + clip.length);
    const left = this.xOf(clip.start), isWide = right - left > EDGE * 3;
    const arrow = clip.kind === "pattern" && (!FINGER.matches || this.selected.has(clip.id)) && arrowOf(left, this.#top(i) + 2, right - left - 1);
    if (arrow && x >= arrow.x && x < arrow.x + arrow.width && y >= arrow.y && y < arrow.y + arrow.height) return { zone: "arrow", row, clip, beat, arrow };
    const edge = right - x < EDGE && isWide;
    return { zone: edge ? "edge" : clip.kind === "audio" && x - left < EDGE && isWide ? "head" : "clip", row, clip, beat };
  }

  #press(p, e) {
    const hit = this.#hit(p), { row, clip } = hit;
    const band = (at) => this.#lasso(at);
    if (hit.zone === "none") return !this.song || p.y < RULER || p.x < LABEL ? null : e.shift ? band(p) : e.touch ? { scrolls: true, hold: band } : null;
    if (hit.zone === "lane") return this.#change(p, e, hit.marker);
    if (hit.zone === "ruler") return this.#rule(p, e);
    // All over a row's name and its switches, as in the app.
    if (e.menu && row && p.x < LABEL) return { tap: (at) => this.#rowMenu(row, at) };
    if (hit.zone === "mute" || hit.zone === "solo")
      return { tap: () => this.host.edit([{ op: "generator", id: row.id, set: { [hit.zone]: row[hit.zone] ? 0 : 1 } }]) };
    if (hit.zone === "volume") return e.right ? null : this.#turn(row, p);
    if (hit.zone === "fold") return { tap: () => this.#fold(row) };
    if (hit.zone === "lane-below") return this.#point(p, e, hit);
    if (hit.zone === "label") return this.#carry(row, e);
    if (e.right) return this.#erase(p);
    if (!clip && e.shift) return band(p);
    if (!clip && row.family === "audio") return { scrolls: e.touch, tap: () => this.host.pickAudio(row, this.#barAt(hit.beat)[0]), ...(e.touch && { hold: band }) };
    if (!clip && row.family === "visual") return this.#show(row, hit.beat, e, band);
    if (!clip) {
      if (e.touch) return { scrolls: true, tap: () => this.#place(row, hit.beat), hold: band };
      return this.#draw(row, hit.beat);
    }
    // A finger moves what is chosen; anywhere else it scrolls.
    if (e.touch && !this.selected.has(clip.id))
      return { scrolls: true, tap: () => this.#select(row, clip), hold: () => this.remove([clip.id]) };
    if (e.asking) return {};
    if (hit.zone === "arrow" && !e.shift)
      return { tap: () => {
        const box = this.surface.canvas.getBoundingClientRect(), { arrow } = hit;
        this.host.patterns(row, clip, new DOMRect(box.left + arrow.x, box.top + arrow.y, arrow.width, arrow.height));
      } };
    if (e.shift) return { tap: () => this.#toggle(clip.id) };
    if (!this.selected.has(clip.id)) this.#select(row, clip);
    // A finger has no double click: tapping what is chosen opens it.
    const finger = e.touch && { hold: () => this.remove([clip.id]), tap: () => this.host.openPattern(row) };
    if (hit.zone === "head") return { ...finger, ...this.#trimHead(clip) };
    return { ...finger, ...(hit.zone === "edge" ? (clip.kind === "audio" ? this.#trim(clip) : clip.kind === "visual" ? this.#cut(clip) : this.#stretch(row, clip)) : this.#drag(p, e, clip)) };
  }

  // The fader's whole travel is 160 px, up or down, and with shift, cmd or alt
  // a tenth as fast (dragVolumeTo).
  #turn(row, from) {
    const step = newId();
    let last = from.y, at = positionOf(row.volumeDb);
    const done = (how) => {
      if (this.turning) this.host[how]();
      this.turning = null;
      this.surface.draw();
    };
    return {
      move: ({ y }, { shift, command, alt }) => {
        at = Math.min(1, Math.max(0, at + ((last - y) / 160) * (shift || command || alt ? 0.1 : 1)));
        last = y;
        this.turning = row.id;
        this.host.edit([{ op: "generator", id: row.id, set: { volumeDb: Math.round(dbOf(at) * 100) / 100 } }], step);
      },
      up: () => done("end"),
      cancel: () => done("cancel"),
    };
  }

  // What the lane shows, left to right: { x, width, text, signature: which of
  // the two it is, beat, start: undefined for what the song opens with, which
  // is no change and stays }.
  #markers() {
    const { bpm, tempoChanges, signatures } = this.song, g = this.surface.g;
    const all = [
      ...tempoChanges.map(([start, tempo]) => ({ start, beat: start, signature: false, text: String(Math.round(tempo * 100) / 100) })),
      ...signatures.map(([start, n, d]) => ({ start, beat: start, signature: true, text: `${n}/${d}` })),
    ];
    if (!all.some((m) => !m.signature && m.beat < 1e-6)) all.push({ beat: 0, signature: false, text: String(Math.round(bpm * 100) / 100) });
    if (!all.some((m) => m.signature && m.beat < 1e-6)) all.push({ beat: 0, signature: true, text: "4/4" });
    all.sort((a, b) => a.beat - b.beat || a.signature - b.signature);
    g.font = `10px ${FONT}`;
    all.forEach((m, i) => {
      const before = all[i - 1];
      m.width = Math.ceil(g.measureText(m.text).width) + 8;
      // The two on one beat stand side by side.
      m.x = before && Math.abs(before.beat - m.beat) < 1e-6 ? before.x + before.width + 2 : this.xOf(m.beat);
    });
    return all;
  }

  // The bar line nearest a beat as the signatures but the one at `without`
  // lay them: where that one can go.
  #barWithout(without, beat) {
    let start = 0, length = 4, end = Infinity;
    for (const [at, n, d] of this.song.signatures) {
      if (Math.abs(at - without) < 1e-6) continue;
      if (at > beat) {
        end = at;
        break;
      }
      [start, length] = [at, (n * 4) / d];
    }
    return Math.min(end, start + Math.max(0, Math.round((beat - start) / length)) * length);
  }

  // A click opens the tempo and signature there for editing; a change is
  // dragged along, a tempo by beats and a signature by bars, and a right click
  // or a held finger removes it.
  #change(p, e, marker) {
    const isChange = marker?.start !== undefined, step = newId();
    const gone = () => isChange && this.host.edit([marker.signature ? { op: "signatureAt", at: marker.start } : { op: "tempoAt", at: marker.start }]);
    if (e.right) return { tap: gone };
    const beat = marker?.beat ?? Math.max(0, Math.round(this.beatAt(p.x)));
    const open = () => this.host.change(beat, marker?.x ?? this.xOf(beat), LANE);
    if (!isChange) return { scrolls: e.touch, tap: open };
    const others = (marker.signature ? this.song.signatures : this.song.tempoChanges).map(([at]) => at).filter((at) => Math.abs(at - marker.start) > 1e-6);
    const grid = this.song, grip = this.beatAt(p.x) - marker.start;
    let last = marker.start;
    return {
      tap: open,
      hold: gone,
      move: (at) => {
        const wanted = Math.max(0, this.beatAt(at.x) - grip), now = this.song;
        this.song = grid; // the bars as they were taken hold of
        const to = marker.signature ? this.#barWithout(marker.start, wanted) : Math.round(wanted);
        this.song = now;
        if (Math.abs(to - last) < 1e-6 || others.some((b) => Math.abs(b - to) < 1e-6)) return;
        last = to;
        this.host.edit([{ op: "moveChange", signature: marker.signature, from: marker.start, to }], step);
      },
      up: () => this.host.end(),
      cancel: () => this.host.cancel(),
    };
  }

  // A click goes there; a drag makes the loop range, or moves the end of it
  // that it takes; a right click or a held finger clears it.
  #rule(p, e) {
    const beat = Math.max(0, this.beatAt(p.x)), { loop } = this.song, step = newId();
    const clear = () => loop && this.host.edit([{ op: "song", set: { loopStart: null, loopEnd: null } }]);
    if (e.right) return { tap: clear };
    const near = (at) => Math.abs(this.xOf(at) - p.x) < (e.touch ? 14 : 5);
    const anchor = loop && near(loop[1]) ? loop[0] : loop && near(loop[0]) ? loop[1] : this.#nearestBar(beat);
    let made = false;
    return {
      tap: () => this.host.seek(beat),
      hold: clear,
      move: (at) => {
        const to = this.#nearestBar(this.beatAt(at.x));
        if (Math.abs(to - anchor) < 1e-6) return;
        made = true;
        this.host.edit([{ op: "song", set: { loopStart: Math.min(anchor, to), loopEnd: Math.max(anchor, to) } }], step);
      },
      up: () => {
        if (!made) return;
        this.host.end();
        this.host.loop();
      },
      cancel: () => this.host.cancel(),
    };
  }

  // ---------------------------------------------------------- automation
  // A lane under an unfolded row shows one knob's curve over the song. Which
  // rows are unfolded, and what they show, is the page's and not the song's.

  #fold(row) {
    if (this.lanes.has(row.id)) this.#close(row.id);
    else {
      const has = row.automation.find((l) => l.points.length) ?? FADERS[0];
      const select = Object.assign(document.createElement("select"), { className: "lane", title: this.host.words.automated });
      const lane = { target: has.target, param: has.param, all: FADERS, select };
      select.addEventListener("change", () => {
        [lane.target, lane.param] = JSON.parse(select.value);
        select.blur();
        this.surface.draw();
      });
      this.scroller.append(select);
      this.lanes.set(row.id, lane);
      this.#fill(row, lane);
    }
    this.surface.layout();
  }
  #close(id) {
    this.lanes.get(id).select.remove();
    this.lanes.delete(id);
  }
  async #fill(row, lane) {
    this.#options(row, lane);
    lane.all = await this.host.paramsOf(row).catch(() => lane.all);
    this.#options(row, lane);
    this.surface.draw();
  }
  #options(row, lane) {
    const moved = (p) => row.automation.some((l) => l.target === p.target && l.param === p.param && l.points.length);
    const now = this.#shown(lane), key = (p) => JSON.stringify([p.target, p.param]);
    const what = lane.all.map((p) => [`${p.name}${moved(p) ? " *" : ""}`, key(p)]), said = JSON.stringify(what);
    if (said !== lane.said) lane.select.replaceChildren(...what.map(([name, k]) => new Option(name, k)));
    lane.said = said;
    lane.select.value = key(now);
  }
  // The knob it shows: the fader, once the effect it was on is gone.
  #shown(lane) { return lane.all.find((p) => p.target === lane.target && p.param === lane.param) ?? lane.all[0]; }
  #points(row, of) { return row.automation.find((l) => l.target === of.target && l.param === of.param)?.points ?? []; }
  #laneY(value, of, y) {
    const part = Math.min(1, Math.max(0, (value - of.min) / (of.max - of.min)));
    return y + AUTO - PAD - (of.reversed ? 1 - part : part) * (AUTO - 2 * PAD);
  }
  #laneValue(at, of, y) {
    const part = Math.min(1, Math.max(0, (y + AUTO - PAD - at) / (AUTO - 2 * PAD)));
    return of.min + (of.reversed ? 1 - part : part) * (of.max - of.min);
  }
  // The grid the zoom has room for, down to a sixteenth (fineStep).
  #fine(beat) {
    const step = [0.25, 0.5].find((s) => s * this.zoom >= 12) ?? 1;
    return Math.max(0, Math.round(beat / step) * step);
  }

  // A press takes the point under it, or puts one there and takes that; a
  // right click or a held finger removes it. A finger's drag elsewhere scrolls.
  #point(p, e, { row, y }) {
    const lane = this.lanes.get(row.id), of = this.#shown(lane), points = this.#points(row, of), step = newId();
    const reach = e.touch ? 18 : 7;
    const far = ([beat, value]) => Math.hypot(this.xOf(beat) - p.x, this.#laneY(value, of, y) - p.y);
    const near = points.map((q, i) => [far(q), i]).filter(([d]) => d <= reach).sort((a, b) => a[0] - b[0])[0]?.[1];
    const edit = (what, as = step) => this.host.edit([{ op: "automation", generator: row.id, target: of.target, param: of.param, ...what }], as);
    const gone = () => near !== undefined && edit({ remove: [near] }, "");
    if (e.right) return { tap: gone };
    const place = (at, free) => {
      const beat = Math.max(0, this.beatAt(at.x));
      return { beat: free ? beat : this.#fine(beat), value: Math.fround(this.#laneValue(at.y, of, y)) };
    };
    const set = (to) => {
      this.held = { row: row.id, ...to };
      edit(near === undefined ? { add: [to] } : { change: [[near, to]] });
    };
    if (e.asking) return near === undefined ? { scrolls: true } : {};
    const up = () => {
      this.held = null;
      this.host.end();
      this.surface.draw();
    };
    if (near === undefined && e.touch) return { scrolls: true, tap: () => (set(place(p)), up()) };
    if (near === undefined) set(place(p, e.alt));
    return {
      hold: gone,
      move: (at, { alt }) => set(place(at, alt)),
      up,
      cancel: () => {
        this.held = null;
        this.host.cancel();
      },
    };
  }

  #lane(g, row, i, y, w) {
    const lane = this.lanes.get(row.id), of = this.#shown(lane), points = this.#points(row, of).toSorted((a, b) => a[0] - b[0]);
    g.fillStyle = C.outside;
    g.fillRect(LABEL, y, w, AUTO - 1);
    g.fillStyle = C.row;
    g.fillRect(0, y + AUTO - 1, w, 1);
    const yOf = (value) => this.#laneY(value, of, y);
    const flat = points.length ? points : [[0, of.value]];
    g.strokeStyle = rowColour(i, 0.95, points.length ? 0.9 : 0.35);
    g.lineWidth = 1.6;
    g.beginPath();
    g.moveTo(LABEL, yOf(flat[0][1]));
    for (const [beat, value] of flat) g.lineTo(Math.max(LABEL - 1e4, this.xOf(beat)), yOf(value));
    g.lineTo(w, yOf(flat.at(-1)[1]));
    g.stroke();
    const { held } = this;
    for (const [beat, value] of points) {
      const x = this.xOf(beat);
      if (x < LABEL - 6 || x > w + 6) continue;
      const taken = held?.row === row.id && Math.abs(held.beat - beat) < 1e-6 && Math.abs(held.value - value) < 1e-6;
      g.fillStyle = taken ? C.white : rowColour(i, 0.95);
      g.beginPath();
      g.arc(x, yOf(value), 3.5, 0, 7);
      g.fill();
      if (!taken) continue;
      g.font = `10px ${FONT}`;
      g.textBaseline = "middle";
      g.fillText(valueText(of, value), x + 8, Math.min(y + AUTO - 8, Math.max(y + 8, yOf(value) - 8)));
    }
  }

  #select(row, clip) {
    this.selected = new Set([clip.id]);
    this.host.choose(row.id, clip.pattern);
    this.surface.draw();
  }
  #lasso(p) {
    return pullBand(this, p, ([a, b], heights) => {
      const [top, bottom] = heights.map((y) => y - this.scroller.scrollTop);
      this.selected = new Set(this.song.rows.flatMap((r, i) => (this.#top(i) < bottom && this.#top(i) + ROW > top ? r.clips.filter((c) => c.start < b && c.start + c.length > a).map((c) => c.id) : [])));
    });
  }
  #toggle(id) {
    const ids = new Set(this.selected);
    if (!ids.delete(id)) ids.add(id);
    this.selected = ids;
    this.surface.draw();
  }

  // The pattern a row places: the one it last worked on.
  #place(row, beat, step) {
    const pattern = row.patterns[this.host.patternOf(row)];
    if (!pattern) return null;
    const [start] = this.#barAt(beat);
    if (row.clips.some((c) => c.start < start + pattern.length - 1e-6 && c.start + c.length > start + 1e-6)) return null;
    const id = newId();
    this.selected = new Set([id]);
    const add = { id, generatorId: row.id, patternId: this.host.patternOf(row), start };
    this.host.edit([{ op: "clips", add: [add] }], step);
    this.host.choose(row.id);
    return add;
  }

  // A mouse draws clips along the row as far as it is dragged.
  #draw(row, beat) {
    const step = newId(), added = [];
    const put = (at) => {
      const now = this.song.rows.find((r) => r.id === row.id);
      const pattern = now.patterns[this.host.patternOf(now)];
      if (!pattern) return;
      const [start] = this.#barAt(Math.max(0, at));
      if (now.clips.some((c) => c.start < start + pattern.length - 1e-6 && c.start + c.length > start + 1e-6)) return;
      added.push({ id: newId(), generatorId: row.id, patternId: this.host.patternOf(now), start });
      this.selected = new Set([added.at(-1).id]);
      this.host.edit([{ op: "clips", add: added }], step);
    };
    this.host.choose(row.id);
    put(beat);
    return { move: (at) => put(this.beatAt(at.x)), up: () => this.host.end(), cancel: () => this.host.cancel() };
  }

  // On a visual row a press makes a bar's clip and a drag one as long as it is,
  // up to the clips either side (flipbookRange); one for pictures asks for them.
  #show(row, beat, e, band) {
    const pictures = contentOf(row) === "pictures", step = newId(), id = newId();
    const floor = (b) => Math.max(0, Math.floor(b / this.fineStep + 1e-9) * this.fineStep), anchor = floor(beat);
    // Between where its snapped start and the pointer are, no clip may be.
    if (row.clips.some((c) => c.start < anchor + this.fineStep - 1e-6 && c.start + c.length > anchor + 1e-6)) return e.touch ? { scrolls: true, hold: band } : null;
    const range = (to) => {
      let [low, high] = to === null ? [anchor, anchor + this.#barAt(anchor)[1]] : [Math.min(anchor, floor(to)), Math.max(anchor, floor(to)) + this.fineStep];
      for (const c of row.clips) {
        if (c.start >= anchor + 1e-6) high = Math.min(high, c.start);
        else if (c.start + c.length <= anchor + 1e-6) low = Math.max(low, c.start + c.length);
      }
      return [low, high];
    };
    if (pictures) return { scrolls: e.touch, tap: () => this.host.pickPictures(row, anchor), ...(e.touch && { hold: band }) };
    const look = this.host.newLook(row);
    const put = (to, by) => {
      const [start, end] = range(to);
      this.selected = new Set([id]);
      this.host.edit([{ op: "clips", add: [{ ...look, id, generatorId: row.id, start, length: end - start }] }], by);
    };
    const tap = () => put(null);
    if (e.touch) return { scrolls: true, hold: band, tap, up: (moved) => moved || this.host.choose(row.id) };
    return {
      tap,
      move: (at) => put(this.beatAt(at.x), step),
      up: () => {
        this.host.end();
        this.host.choose(row.id);
      },
      cancel: () => {
        this.selected = new Set();
        this.host.cancel();
      },
    };
  }

  #erase(p) {
    const step = newId(), gone = new Set();
    const at = (point) => {
      const { clip } = this.#hit(point);
      if (!clip || gone.has(clip.id)) return;
      // One of the chosen takes them all.
      for (const id of this.selected.has(clip.id) ? this.selected : [clip.id]) gone.add(id);
      this.host.edit([{ op: "clips", remove: [...gone] }], step);
    };
    at(p);
    return { move: at, up: () => this.host.end(), cancel: () => this.host.cancel() };
  }

  // Scrolls no further than a row needs to be seen.
  reveal(id) {
    const i = this.song?.rows.findIndex((r) => r.id === id) ?? -1;
    if (i < 0) return;
    const over = this.#top(i) + ROW - this.scroller.clientHeight, under = RULER - this.#top(i);
    if (over > 0) this.scroller.scrollTop += over;
    else if (under > 0) this.scroller.scrollTop -= under;
  }

  // Whether a clip of its row could be as long as that where it is.
  // Whether nothing on a row is there; `but`: ids that do not count.
  isRoom(row, start, length, but = []) { return !row.clips.some((c) => !but.includes(c.id) && c.start < start + length - 1e-6 && c.start + c.length > start + 1e-6); }
  isFree(row, clip, length) { return !row.clips.some((c) => c.id !== clip.id && c.start < clip.start + length - 1e-6 && c.start + c.length > clip.start + 1e-6); }

  chosenClips() {
    return this.song.rows.flatMap((row) => row.clips.filter((c) => this.selected.has(c.id)).map((clip) => ({ row, clip })));
  }

  // The same clip again, elsewhere.
  #copy(row, clip, id, start) {
    const at = { id, generatorId: row.id, start };
    if (clip.kind === "audio") return { ...at, ...fileProps(clip.key), length: clip.seconds, ...(clip.offset && { offset: clip.offset }) };
    if (clip.kind === "visual") return { ...clip.look, ...at, ...(clip.key && fileProps(clip.key)), length: clip.length };
    return { ...at, patternId: clip.pattern, ...(clip.own && { length: clip.length }), ...(clip.offset && { offset: clip.offset }), ...(clip.transpose && { transpose: clip.transpose }) };
  }

  // The chosen again right after themselves, so that doing it again makes a
  // chain: from the next bar, but pictures alone end to end
  // (duplicateSelection).
  duplicate() {
    const clips = this.chosenClips();
    if (!clips.length) return;
    const start = Math.min(...clips.map(({ clip }) => clip.start)), end = Math.max(...clips.map(({ clip }) => clip.start + clip.length)), [from, bar] = this.#barAt(start);
    const by = clips.every(({ clip }) => clip.kind === "visual") ? end - start : Math.max(from + bar, this.barAfter(end)) - from;
    const add = clips.filter(({ row, clip }) => this.isRoom(row, clip.start + by, clip.length)).map(({ row, clip }) => this.#copy(row, clip, newId(), clip.start + by));
    if (!add.length) return;
    this.selected = new Set(add.map((c) => c.id));
    this.host.edit([{ op: "clips", add }]);
  }

  #drag(from, e, held) {
    const step = newId(), clips = this.chosenClips(), beat = this.beatAt(from.x);
    const first = Math.min(...clips.map((c) => c.clip.start));
    const copies = new Map(clips.map(({ clip }) => [clip.id, newId()]));
    const isFine = clips.every(({ clip }) => clip.kind === "visual");
    return {
      move: (at, { alt, command }) => {
        const to = held.start + this.beatAt(at.x) - beat;
        const by = Math.max(-first, (alt ? to : isFine ? this.#nearestFine(to) : this.#nearestBar(to)) - held.start);
        if (command) {
          const add = clips.map(({ row, clip }) => this.#copy(row, clip, copies.get(clip.id), clip.start + by));
          this.selected = new Set(copies.values());
          this.host.edit([{ op: "clips", add }], step);
        } else {
          this.selected = new Set(copies.keys());
          this.host.edit([{ op: "clips", change: clips.map(({ clip }) => [clip.id, { start: clip.start + by }]) }], step);
        }
      },
      up: () => this.host.end(),
      cancel: () => {
        this.selected = new Set(copies.keys());
        this.host.cancel();
      },
    };
  }

  // The pattern itself gets longer, and with it every clip that is as long as
  // it is; with cmd or ctrl, this clip alone.
  #stretch(row, clip) {
    const step = newId(), pattern = row.patterns[clip.pattern];
    return {
      move: (at, { alt, command }) => {
        const beat = this.beatAt(at.x);
        const end = alt ? beat : this.#nearestBar(beat);
        const length = Math.max(alt ? 0.25 : this.#barAt(clip.start)[1], end - clip.start);
        if (command || clip.offset || Math.abs(clip.length - pattern.length) > 1e-6)
          return this.host.edit([{ op: "clips", change: [[clip.id, { length }]] }], step);
        const same = row.clips.filter((c) => c.pattern === clip.pattern && c.own && !c.offset && Math.abs(c.length - pattern.length) < 1e-6);
        this.host.edit([
          { op: "pattern", generator: row.id, id: clip.pattern, set: { lengthBeats: length } },
          { op: "clips", change: same.map((c) => [c.id, { length }]) },
        ], step);
      },
      up: () => this.host.end(),
      cancel: () => this.host.cancel(),
    };
  }

  // A visual clip's end. The others chosen take its length, each as far as it
  // has room (trimSelectionTo).
  #cut(clip) {
    const step = newId(), clips = this.chosenClips().filter((c) => c.clip.kind === "visual");
    return {
      move: (at, { alt }) => {
        const beat = this.beatAt(at.x), length = Math.max(alt ? beat : this.#nearestFine(beat), clip.start + (alt ? 1 / 16 : this.fineStep)) - clip.start;
        this.host.edit([{ op: "clips", change: clips.map(({ row, clip: c }) => {
          const next = Math.min(...row.clips.filter((o) => o.id !== c.id && o.start >= c.start + 1e-6).map((o) => o.start));
          return [c.id, { length: Math.max(1 / 16, Math.min(length, next - c.start)) }];
        }) }], step);
      },
      up: () => this.host.end(),
      cancel: () => this.host.cancel(),
    };
  }

  // An audio clip's end: as far as its file goes.
  #trim(clip) {
    const step = newId(), whole = this.host.media.get(clip.key)?.seconds ?? Infinity;
    return {
      move: (at, { alt }) => {
        const beat = this.beatAt(at.x), end = alt ? beat : this.#nearestBar(beat);
        const length = Math.min(whole - clip.offset, Math.max(0.1, this.seconds(end) - this.seconds(clip.start)));
        this.host.edit([{ op: "clips", change: [[clip.id, { length }]] }], step);
      },
      up: () => this.host.end(),
      cancel: () => this.host.cancel(),
    };
  }

  // Its start: the sound stays where it is in the song, and begins later or
  // earlier in its file.
  #trimHead(clip) {
    const step = newId(), end = this.seconds(clip.start) + clip.seconds;
    return {
      move: (at, { alt }) => {
        const beat = Math.max(0, this.beatAt(at.x));
        let start = alt ? beat : this.#nearestBar(beat), by = this.seconds(start) - this.seconds(clip.start);
        // No further back than the file, or the song, begins.
        if (by < -clip.offset) [start, by] = [this.beatOf(this.seconds(clip.start) - clip.offset), -clip.offset];
        if (end - this.seconds(start) < 0.1) return;
        this.host.edit([{ op: "clips", change: [[clip.id, { start, offset: clip.offset + by, length: clip.seconds - by }]] }], step);
      },
      up: () => this.host.end(),
      cancel: () => this.host.cancel(),
    };
  }

  #rowMenu(row, { x, y }) {
    const { left, top } = this.surface.canvas.getBoundingClientRect();
    this.host.rowMenu(row, new DOMRect(left + x, top + y, 0, 0));
  }

  // Where a row's name is on the page, to be typed over.
  nameBox(id) {
    const { left, top } = this.surface.canvas.getBoundingClientRect();
    return new DOMRect(left + 5, top + this.#top(this.song.rows.findIndex((r) => r.id === id)) + 2, LABEL - 9, 24);
  }

  // A row by its name to another place, where the line shows. A finger carries
  // the chosen one; on the others it scrolls. One that stays put asks for the
  // menu.
  #carry(row, e) {
    const tap = () => this.host.openStrip({ generator: row.id });
    const hold = (at) => this.#rowMenu(row, at);
    if (e.touch && this.row !== row.id) return { scrolls: true, tap, hold };
    const rows = this.song.rows, from = rows.findIndex((r) => r.id === row.id);
    const drop = () => {
      this.gap = null;
      this.surface.draw();
    };
    return {
      tap, hold,
      move: ({ y }) => {
        // Past the top or the bottom of what shows, the rows follow.
        const { scroller } = this, height = scroller.clientHeight;
        if (y < RULER + 16) scroller.scrollTop -= Math.ceil((RULER + 16 - y) / 2);
        else if (y > height - 16) scroller.scrollTop += Math.ceil((y - height + 16) / 2);
        this.gap = rows.filter((r, i) => (this.#top(i) + this.#top(i + 1)) / 2 < y).length;
        this.surface.draw();
      },
      up: () => {
        const { gap } = this;
        drop();
        if (gap !== null && gap !== from && gap !== from + 1) this.host.edit([{ op: "moveGenerator", id: row.id, at: gap > from ? gap - 1 : gap }]);
      },
      cancel: drop,
    };
  }

  remove(ids = [...this.selected]) {
    if (ids.length) this.host.edit([{ op: "clips", remove: ids }]);
  }

  copied() { return { clips: [...this.selected] }; }

  // Clips off the clipboard, from the bar the mouse is over or the playhead's.
  // False when none of them had a place to go.
  paste(text) {
    const hit = this.surface.pointer && this.#hit(this.surface.pointer), over = hit?.beat !== undefined;
    const id = newId();
    this.host.edit([{ op: "pasteClips", text, at: this.#barAt(over ? hit.beat : this.at)[0], row: over ? hit.row.id : null, id }]);
    const made = this.song.rows.flatMap((r) => r.clips.map((c) => c.id).filter((c) => c.startsWith(id)));
    if (!made.length) return false;
    this.selected = new Set(made);
    this.surface.draw();
    return true;
  }

  // From the keyboard. Whether it was one of the playlist's.
  key(e) {
    if (e.key === "Delete" || e.key === "Backspace") this.remove();
    else if (e.key === "Escape") {
      if (!this.presses.cancel()) this.selected = new Set();
      this.surface.draw();
    } else if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "a") {
      this.selected = new Set(this.song.rows.flatMap((r) => r.clips.map((c) => c.id)));
      this.surface.draw();
    } else if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "d") {
      this.duplicate();
    } else if ((e.key === "ArrowLeft" || e.key === "ArrowRight") && this.selected.size) {
      const clips = this.chosenClips().map((c) => c.clip), first = Math.min(...clips.map((c) => c.start));
      const [start, length] = this.#barAt(first);
      const fine = clips.every((c) => c.kind === "visual") && this.fineStep;
      const by = fine ? (e.key === "ArrowRight" ? fine : -Math.min(fine, first)) : e.key === "ArrowRight" ? length : -(first - start > 1e-6 ? first - start : this.#barAt(first - 1e-3)[1]);
      if (first + by >= 0) this.host.edit([{ op: "clips", change: clips.map((c) => [c.id, { start: c.start + by }]) }]);
    } else return false;
    return true;
  }

  // ---------------------------------------------------------------- paint

  #paint(g, w, h) {
    const song = this.song;
    if (!song) return;
    const top = this.scroller.scrollTop;
    const from = this.beatAt(LABEL), to = this.beatAt(w);
    const bars = song.bars.filter(([beat, length]) => beat + length >= from && beat <= to);
    // Every bar's line, or every 2nd, 4th... where they would run together.
    const barWidth = (bars[0]?.[1] ?? 4) * this.zoom;
    let step = 1;
    while (barWidth * step < 34) step *= 2;
    const first = song.bars.indexOf(bars[0]);

    g.save();
    g.beginPath();
    g.rect(LABEL, 0, w, h);
    g.clip();
    if (barWidth > 40)
      for (const [beat, length] of bars)
        for (let b = 1; b < length; b++) line(g, this.xOf(beat + b), RULER, h, C.beat);
    bars.forEach(([beat], i) => {
      if ((first + i) % step === 0) line(g, this.xOf(beat), RULER, h, C.bar);
    });
    g.restore();

    // Pictures only answer to each other's solo.
    const soloed = (visual) => song.rows.some((r) => r.solo && (r.family === "visual") === visual), solos = { true: soloed(true), false: soloed(false) };
    const anySolo = (row) => solos[row.family === "visual"];
    song.rows.forEach((row, i) => {
      const y = this.#top(i);
      if (y > h || this.#top(i + 1) < RULER) return;
      g.fillStyle = C.row;
      g.fillRect(0, y + ROW - 1, w, 1);
      const silent = row.mute || (anySolo(row) && !row.solo) || row.problems.some((p) => p !== "importedTable" && !(p === "files" && row.partly));
      for (const clip of row.clips)
        if (clip.start + clip.length >= from && clip.start <= to) this.#clip(g, row, clip, i, y, silent, w);
      if (this.lanes.has(row.id)) this.#lane(g, row, i, y + ROW, w);
    });

    paintBand(g, this);

    // Over what scrolls under them: the names, then the ruler.
    song.rows.forEach((row, i) => {
      const y = this.#top(i);
      if (y <= h && this.#top(i + 1) >= RULER) this.#label(g, row, i, y, anySolo(row));
      const lane = this.lanes.get(row.id);
      if (!lane) return;
      g.fillStyle = C.ruler;
      g.fillRect(0, y + ROW, LABEL, AUTO - 1);
      g.fillStyle = rowColour(i);
      g.fillRect(0, y + ROW, 4, AUTO - 1);
      // The browser's own list, held over the canvas where its row is.
      const at = y + ROW + (AUTO - 26) / 2;
      Object.assign(lane.select.style, { left: `${this.scroller.scrollLeft + 10}px`, top: `${at + top}px`, width: `${LABEL - 16}px`, visibility: at < RULER ? "hidden" : "" });
    });
    // "+ Generator", at the end of the list it adds to, as in the app.
    const end = this.#top(song.rows.length) + 6;
    g.fillStyle = C.ruler;
    g.fillRect(0, end - 6, LABEL, ADD);
    this.adder ??= this.scroller.querySelector("#add-track");
    Object.assign(this.adder.style, { left: `${this.scroller.scrollLeft + 6}px`, top: `${end + top}px`, width: `${Math.max(LABEL - 12, 108)}px`, visibility: end < RULER ? "hidden" : "" });
    if (this.gap !== null) {
      g.fillStyle = C.loop;
      g.fillRect(0, this.#top(this.gap) - 2, w, 3);
    }
    g.fillStyle = C.ruler;
    g.fillRect(0, 0, w, RULER);
    g.save();
    g.beginPath();
    g.rect(LABEL, 0, w, h);
    g.clip();
    if (song.loop) {
      g.fillStyle = this.host.looping() ? C.loop : C.bar;
      g.fillRect(this.xOf(song.loop[0]), RULER - 4, (song.loop[1] - song.loop[0]) * this.zoom, 4);
    }
    g.fillStyle = C.rulerInk;
    g.font = `11px ${FONT}`;
    g.textBaseline = "middle";
    bars.forEach(([beat], i) => {
      if ((first + i) % step === 0) g.fillText(String(first + i + 1), this.xOf(beat) + 4, (LANE + RULER) / 2);
    });
    line(g, this.xOf(this.at), LANE, h, C.playhead, 1.5);
    for (const m of this.#markers()) {
      if (m.x > w || m.x + m.width < LABEL) continue;
      g.fillStyle = m.start === undefined ? C.ruler : C.chosen;
      g.beginPath();
      g.roundRect(m.x, 2, m.width, LANE - 4, 2);
      g.fill();
      g.fillStyle = m.start === undefined ? C.rulerInk : C.white;
      g.fillText(m.text, m.x + 4, LANE / 2 + 0.5);
    }
    g.restore();
  }

  #clip(g, row, clip, i, y, silent, w) {
    const x = this.xOf(clip.start), width = Math.max(2, clip.length * this.zoom - 1), height = ROW - 5;
    const chosen = this.selected.has(clip.id);
    y += 2;
    g.save();
    g.beginPath();
    g.roundRect(x, y, width, height, 3);
    g.fillStyle = rowColour(i, 0.75, chosen ? 0.55 : 0.3);
    g.fill();
    g.save();
    g.clip();
    const isVisual = clip.kind === "visual", isHere = !isVisual || this.host.isHere(row, clip), seen = isVisual ? visualName(this.song, row, clip) : clip.name, called = isHere ? seen : this.host.words.look.missing(seen);
    const name = width > 26 && called;
    let words = Math.max(x, LABEL) + 5;
    const pattern = row.patterns[clip.pattern];
    if (pattern) this.#notes(g, clip, pattern, i, x, y + (name ? 14 : 3), height - (name ? 17 : 6), w);
    const sound = clip.kind === "audio" && this.host.media.get(clip.key);
    if (sound) {
      const began = this.seconds(clip.start) - clip.offset, from = Math.max(x, LABEL), to = Math.min(x + width, w);
      drawPeaks(g, sound, (px) => this.seconds(this.beatAt(px)) - began, from, to, y + (name ? 14 : 3), height - (name ? 17 : 6), rowColour(i, 0.95));
    }
    if (isVisual) words = Math.max(words, this.#look(g, row, clip, x + 2, y + 2, width - 4, height - 4) + 4);
    if (name) {
      g.fillStyle = !isHere ? C.warn : chosen ? C.white : C.ink;
      g.font = `10px ${FONT}`;
      g.textBaseline = "top";
      g.fillText(called, words, y + 3);
    }
    if (silent) {
      g.fillStyle = C.wash;
      g.fillRect(x, y, width, height);
    }
    const arrow = this.#hasArrow(clip) && arrowOf(x, y, width);
    if (arrow) {
      g.fillStyle = "#17171b";
      g.beginPath();
      g.roundRect(arrow.x, arrow.y, arrow.width, arrow.height, 2);
      g.fill();
      const cx = arrow.x + arrow.width / 2, cy = arrow.y + arrow.height / 2;
      g.beginPath();
      for (const [dx, dy] of [[-3.5, -1.5], [0, 2], [3.5, -1.5]]) g.lineTo(cx + dx, cy + dy);
      g.strokeStyle = C.white;
      g.lineWidth = 1.4;
      g.stroke();
    }
    g.restore();
    g.strokeStyle = chosen ? C.white : rowColour(i);
    g.lineWidth = chosen ? 1.6 : 1;
    g.stroke();
    g.restore();
  }

  // What a visual clip shows, at its start: its colour, or its picture as tall
  // as it is. Returns where that ends (PlaylistPaint.cpp's paintVisualClip).
  #look(g, row, clip, x, y, width, height) {
    const content = contentOf(row), thumb = content === "pictures" && this.host.media.get(clip.key)?.thumb;
    if (width < 8 || !(thumb || content === "colour")) return x;
    if (thumb) {
      const wide = (height * thumb.width) / thumb.height;
      g.drawImage(thumb, x, y, wide, height);
      return x + wide;
    }
    const wide = Math.min(height, width / 2);
    g.fillStyle = css(clip.look.visualColour);
    g.beginPath();
    g.roundRect(x, y, wide, height, 2);
    g.fill();
    return x + wide;
  }

  // The pattern's notes, once a repeat, in the pattern's own range of keys.
  #notes(g, clip, pattern, i, x, y, height, w) {
    if (!pattern.notes.length) return;
    const keys = pattern.notes.map((n) => n[2]);
    const high = Math.max(...keys), range = Math.max(8, high - Math.min(...keys) + 1);
    const tall = Math.max(1.5, height / range);
    for (let repeat = 0; repeat < clip.length; repeat += clip.played) {
      const left = x + repeat * this.zoom;
      if (left > w) break;
      if (repeat > 0) line(g, left, y, y + height, rowColour(i, 0.75, 0.5));
      if (left + clip.played * this.zoom < LABEL) continue;
      g.fillStyle = rowColour(i, 0.95);
      for (const [start, length, key] of pattern.notes) {
        const from = Math.max(0, start - clip.offset), to = Math.min(start + length - clip.offset, clip.length - repeat);
        if (to <= from || start >= pattern.length) continue;
        g.fillRect(left + from * this.zoom, y + ((high - key) / range) * (height - tall), Math.max(1, (to - from) * this.zoom - 0.5), tall);
      }
    }
  }

  // Three quarters of a turn over the fader's travel (paintVolumeKnob).
  #knob(g, row, { x, y }, held) {
    const start = Math.PI * 0.75, angle = start + positionOf(row.volumeDb) * Math.PI * 1.5;
    const arc = (to, colour) => {
      g.beginPath();
      g.arc(x, y, KNOB - 0.5, start, to);
      g.strokeStyle = colour;
      g.stroke();
    };
    g.lineWidth = 2;
    arc(start + Math.PI * 1.5, "#4c4c56");
    arc(angle, held ? C.loop : C.rulerInk);
    g.beginPath();
    g.moveTo(x + Math.cos(angle), y + Math.sin(angle));
    g.lineTo(x + Math.cos(angle) * (KNOB - 2), y + Math.sin(angle) * (KNOB - 2));
    g.strokeStyle = held ? C.white : "#c8c8d0";
    g.lineWidth = 1.6;
    g.stroke();
  }

  #label(g, row, i, y, anySolo) {
    g.fillStyle = row.id === this.row ? C.chosen : C.label;
    g.fillRect(0, y, LABEL, ROW - 1);
    g.fillStyle = rowColour(i);
    g.fillRect(0, y, 4, ROW - 1);
    g.font = `12px ${FONT}`;
    g.textBaseline = "middle";
    g.fillStyle = row.mute || (anySolo && !row.solo) ? C.dim : C.ink;
    const warn = row.problems.length > 0;
    // What it is turned to, while it is.
    const turning = this.turning === row.id, said = turning ? `${dbText(row.volumeDb)} dB` : row.name;
    if (turning) g.fillStyle = C.loop;
    let name = said;
    while (name.length > 1 && g.measureText(name).width > LABEL - (warn ? 32 : 18)) name = name.slice(0, -1);
    g.fillText(name === said ? name : `${name.slice(0, -1)}…`, 12, y + 14);
    if (warn) {
      g.strokeStyle = C.warn;
      drawIcon(g, "warning", LABEL - 19, y + 7, 13);
    }
    g.font = `bold 10px ${FONT}`;
    g.textAlign = "center";
    for (const [x, on, colour, text] of [[LABEL - 44, row.mute, C.mute, "M"], [LABEL - 22, row.solo, C.solo, "S"]]) {
      g.fillStyle = on ? colour : C.bar;
      g.beginPath();
      g.roundRect(x, y + 25, 18, 15, 3);
      g.fill();
      g.fillStyle = on ? C.ruler : C.rulerInk;
      g.fillText(text, x + 9, y + 33);
    }
    g.textAlign = "start";
    // -60 dB to 0.
    const level = Math.min(1, Math.max(0, 1 + Math.log10(Math.max(1e-6, this.peaks[i] ?? 0)) / 3));
    const sounds = row.family !== "visual", left = sounds ? 25 : 12, width = LABEL - (sounds ? 72 : 50) - left;
    if (sounds) this.#knob(g, row, knobAt(y), turning);
    // A phone's column has no room for both.
    if (width > 12) {
      g.fillStyle = C.ruler;
      g.fillRect(left, y + 31, width, METER);
      g.fillStyle = rowColour(i, 0.9);
      g.fillRect(left, y + 31, width * level, METER);
    }
    if (!sounds) return;
    // Opens the lane; lit where something moves.
    const open = this.lanes.has(row.id);
    g.fillStyle = row.automation.some((l) => l.points.length) ? C.loop : C.dim;
    g.beginPath();
    for (const [dx, dy] of open ? [[-4, -2], [4, -2], [0, 3]] : [[-2, -4], [3, 0], [-2, 4]]) g.lineTo(15 + dx, y + 32.5 + dy);
    g.fill();
  }
}
