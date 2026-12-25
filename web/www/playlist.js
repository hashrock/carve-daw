// The playlist: a row per generator, its placements in beats, the ruler and
// the playhead, drawn as the app draws them (src/app/PlaylistPaint.cpp).
// `scroller` scrolls; the canvas in it stays put and draws what is in view.

const RULER = 26, ROW = 46, METER = 3;
const MIN_ZOOM = 1.5, MAX_ZOOM = 160; // pixels a beat
// The names' column: narrow on a phone, whose width is for the song.
let LABEL = 132;
const C = {
  bg: "#232327", beat: "#2a2a2f", bar: "#3a3a40", row: "#2f2f36", label: "#2b2b30", ink: "#b8b8c0", dim: "#74747e",
  ruler: "#17171b", rulerInk: "#9a9aa4", playhead: "#ff5f45", loop: "#e08a3c", wash: "rgba(35, 35, 39, 0.6)", warn: "#e7a24a",
};
const FONT = '-apple-system, BlinkMacSystemFont, "Hiragino Sans", "Segoe UI", sans-serif';

// juce::Colour::fromHSV (0.08 + 0.13 row, 0.55, 0.75).
function rowColour(row, value = 0.75, alpha = 1) {
  const h = ((0.08 + 0.13 * row) % 1) * 6, s = 0.55;
  const part = (n) => {
    const k = (n + h) % 6;
    return Math.round(255 * (value - value * s * Math.max(0, Math.min(k, 4 - k, 1))));
  };
  return `rgba(${part(5)}, ${part(3)}, ${part(1)}, ${alpha})`;
}

export class Playlist {
  constructor(scroller, { onSeek }) {
    this.scroller = scroller;
    this.canvas = scroller.querySelector("canvas");
    this.space = scroller.querySelector(".space");
    this.g = this.canvas.getContext("2d");
    this.song = null;
    this.zoom = 16;
    this.at = 0;
    this.playing = false;
    this.peaks = [];
    this.waiting = false;

    scroller.addEventListener("scroll", () => this.draw());
    new ResizeObserver(() => this.layout()).observe(scroller);
    scroller.addEventListener("click", (e) => {
      const { x, y } = this.#point(e);
      if (this.song && y < RULER && x >= LABEL) onSeek(Math.max(0, this.beatAt(x)));
    });
    // A pinch on a trackpad is a wheel with ctrl held.
    scroller.addEventListener("wheel", (e) => {
      if (!e.ctrlKey && !e.metaKey) return;
      e.preventDefault();
      this.zoomBy(Math.exp(-e.deltaY * 0.01), this.#point(e).x);
    }, { passive: false });
    this.#listenForPinches();
  }

  #point(e) {
    const r = this.canvas.getBoundingClientRect();
    return { x: e.clientX - r.left, y: e.clientY - r.top };
  }

  #listenForPinches() {
    let last = 0;
    const spread = (t) => Math.hypot(t[0].clientX - t[1].clientX, t[0].clientY - t[1].clientY);
    this.scroller.addEventListener("touchstart", (e) => {
      if (e.touches.length === 2) last = spread(e.touches);
    }, { passive: true });
    this.scroller.addEventListener("touchmove", (e) => {
      if (e.touches.length !== 2 || !last) return;
      e.preventDefault();
      const now = spread(e.touches);
      const r = this.canvas.getBoundingClientRect();
      this.zoomBy(now / last, (e.touches[0].clientX + e.touches[1].clientX) / 2 - r.left);
      last = now;
    }, { passive: false });
  }

  setSong(song) {
    this.song = song;
    this.at = 0;
    this.peaks = [];
    // The whole song in view, as far as that is still readable.
    this.layout();
    const width = this.scroller.clientWidth - LABEL;
    this.zoom = Math.min(MAX_ZOOM, Math.max(4, width / Math.max(16, song.length + 4)));
    this.layout();
    this.scroller.scrollTo(0, 0);
  }

  // Where the song is; follows the playhead out of view while it plays.
  setPosition(beat, playing, peaks) {
    const moved = beat !== this.at || playing !== this.playing || playing;
    this.at = beat;
    this.playing = playing;
    // Falls away rather than flickers.
    this.peaks = peaks.map((p, i) => Math.max(p, (this.peaks[i] ?? 0) * 0.85));
    if (playing) {
      const x = this.xOf(beat), width = this.scroller.clientWidth;
      if (x > width - 8 || x < LABEL) this.scroller.scrollLeft = beat * this.zoom - 24;
    }
    if (moved || this.peaks.some((p) => p > 0.001)) this.draw();
  }

  zoomBy(factor, x) {
    if (!this.song) return;
    const beat = this.beatAt(Math.max(LABEL, x));
    this.zoom = Math.min(MAX_ZOOM, Math.max(MIN_ZOOM, this.zoom * factor));
    this.layout();
    this.scroller.scrollLeft = beat * this.zoom - (Math.max(LABEL, x) - LABEL);
    this.draw();
  }

  beatAt(x) { return (x - LABEL + this.scroller.scrollLeft) / this.zoom; }
  xOf(beat) { return LABEL + beat * this.zoom - this.scroller.scrollLeft; }

  layout() {
    const { clientWidth: w, clientHeight: h } = this.scroller;
    LABEL = w < 560 ? 92 : 132;
    const dpr = window.devicePixelRatio || 1;
    this.canvas.width = Math.round(w * dpr);
    this.canvas.height = Math.round(h * dpr);
    this.canvas.style.width = `${w}px`;
    this.canvas.style.height = `${h}px`;
    if (this.song) {
      this.space.style.width = `${LABEL + (this.song.length + 16) * this.zoom}px`;
      this.space.style.height = `${RULER + this.song.rows.length * ROW}px`;
    }
    this.draw();
  }

  draw() {
    if (this.waiting) return;
    this.waiting = true;
    requestAnimationFrame(() => {
      this.waiting = false;
      this.paint();
    });
  }

  paint() {
    const g = this.g, dpr = window.devicePixelRatio || 1;
    const w = this.scroller.clientWidth, h = this.scroller.clientHeight;
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.fillStyle = C.bg;
    g.fillRect(0, 0, w, h);
    const song = this.song;
    if (!song) return;

    const top = this.scroller.scrollTop;
    const from = this.beatAt(LABEL), to = this.beatAt(w);
    const bars = song.bars.filter(([beat, length]) => beat + length >= from && beat <= to);
    // Every bar's line, or every 2nd, 4th... where they would run together.
    const barWidth = (bars[0]?.[1] ?? 4) * this.zoom;
    let step = 1;
    while (barWidth * step < 34) step *= 2;
    const first = song.bars.findIndex((b) => b === bars[0]);

    g.save();
    g.beginPath();
    g.rect(LABEL, 0, w, h);
    g.clip();
    if (barWidth > 40)
      for (const [beat, length] of bars)
        for (let b = 1; b < length; b++) this.#line(g, this.xOf(beat + b), RULER, h, C.beat);
    bars.forEach(([beat], i) => {
      if ((first + i) % step === 0) this.#line(g, this.xOf(beat), RULER, h, C.bar);
    });
    g.restore();

    const anySolo = song.rows.some((r) => r.solo);
    song.rows.forEach((row, i) => {
      const y = RULER + i * ROW - top;
      if (y > h || y + ROW < RULER) return;
      g.fillStyle = C.row;
      g.fillRect(0, y + ROW - 1, w, 1);
      const silent = row.mute || (anySolo && !row.solo) || row.problems.some((p) => p !== "importedTable");
      for (const clip of row.clips)
        if (clip.start + clip.length >= from && clip.start <= to) this.#clip(g, row, clip, i, y, silent, w);
    });

    // Over what scrolls under them: the names, then the ruler.
    song.rows.forEach((row, i) => {
      const y = RULER + i * ROW - top;
      if (y <= h && y + ROW >= RULER) this.#label(g, row, i, y, anySolo);
    });
    g.fillStyle = C.ruler;
    g.fillRect(0, 0, w, RULER);
    g.save();
    g.beginPath();
    g.rect(LABEL, 0, w, h);
    g.clip();
    if (song.loop) {
      g.fillStyle = C.loop;
      g.fillRect(this.xOf(song.loop[0]), RULER - 4, (song.loop[1] - song.loop[0]) * this.zoom, 4);
    }
    g.fillStyle = C.rulerInk;
    g.font = `11px ${FONT}`;
    g.textBaseline = "middle";
    bars.forEach(([beat], i) => {
      if ((first + i) % step === 0) g.fillText(String(first + i + 1), this.xOf(beat) + 4, RULER / 2);
    });
    this.#line(g, this.xOf(this.at), 0, h, C.playhead, 1.5);
    g.restore();
  }

  #line(g, x, y0, y1, colour, width = 1) {
    g.fillStyle = colour;
    g.fillRect(Math.round(x) - (width > 1 ? width / 2 : 0), y0, width, y1 - y0);
  }

  #clip(g, row, clip, i, y, silent, w) {
    const x = this.xOf(clip.start), width = Math.max(2, clip.length * this.zoom - 1), height = ROW - 5;
    y += 2;
    g.save();
    g.beginPath();
    g.roundRect(x, y, width, height, 3);
    g.fillStyle = rowColour(i, 0.75, 0.3);
    g.fill();
    g.strokeStyle = rowColour(i);
    g.lineWidth = 1;
    g.stroke();
    g.clip();

    const name = width > 26 && clip.name;
    const pattern = row.patterns[clip.pattern];
    if (pattern) this.#notes(g, clip, pattern, i, x, y + (name ? 14 : 3), height - (name ? 17 : 6), w);
    if (name) {
      g.fillStyle = C.ink;
      g.font = `10px ${FONT}`;
      g.textBaseline = "top";
      g.fillText(clip.name, Math.max(x, LABEL) + 5, y + 3);
    }
    if (silent) {
      g.fillStyle = C.wash;
      g.fillRect(x, y, width, height);
    }
    g.restore();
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
      if (repeat > 0) this.#line(g, left, y, y + height, rowColour(i, 0.75, 0.5));
      if (left + clip.played * this.zoom < LABEL) continue;
      g.fillStyle = rowColour(i, 0.95);
      for (const [start, length, key] of pattern.notes) {
        const from = Math.max(0, start - clip.offset), to = Math.min(start + length - clip.offset, clip.length - repeat);
        if (to <= from || start >= pattern.length) continue;
        g.fillRect(left + from * this.zoom, y + ((high - key) / range) * (height - tall), Math.max(1, (to - from) * this.zoom - 0.5), tall);
      }
    }
  }

  #label(g, row, i, y, anySolo) {
    g.fillStyle = C.label;
    g.fillRect(0, y, LABEL, ROW - 1);
    g.fillStyle = rowColour(i);
    g.fillRect(0, y, 4, ROW - 1);
    const silent = row.mute || (anySolo && !row.solo);
    g.font = `12px ${FONT}`;
    g.textBaseline = "middle";
    g.fillStyle = silent ? C.dim : C.ink;
    const warn = row.problems.length > 0;
    let name = row.name;
    while (name.length > 1 && g.measureText(name).width > LABEL - (warn ? 38 : 20)) name = name.slice(0, -1);
    g.fillText(name === row.name ? name : `${name.slice(0, -1)}…`, 12, y + ROW / 2 - 3);
    if (warn) {
      g.fillStyle = C.warn;
      g.fillText("⚠", LABEL - 20, y + ROW / 2 - 3);
    }
    // -60 dB to 0.
    const level = Math.min(1, Math.max(0, 1 + Math.log10(Math.max(1e-6, this.peaks[i] ?? 0)) / 3));
    g.fillStyle = C.ruler;
    g.fillRect(12, y + ROW - 11, LABEL - 24, METER);
    g.fillStyle = rowColour(i, 0.9);
    g.fillRect(12, y + ROW - 11, (LABEL - 24) * level, METER);
  }
}
