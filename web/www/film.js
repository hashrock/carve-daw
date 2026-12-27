// The song's visual rows written to a video: its shape and its ending, chosen
// beside a preview that plays with the song, and writing it (video.js, in
// export.js's Worker).

import { setFace } from "./icons.js";
import { Scene, sizeOf } from "./scene.js";
import { cannotMakeVideo } from "./video.js";

const LOGO_KEY = "carve.video.logo";
const el = (tag, props = {}, ...children) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
};

export class Film {
  // `host`: song(), title(), job() (visuals.js's sceneJob), credits(), ready(), edit(ops), media, words, heard(), rate(),
  // toggle(), seek(beat), render(video), stop(); choices: more of them, { fields: elements, refresh() } (ustvideo.js), or null.
  constructor(dialog, host) {
    Object.assign(this, { dialog, host, scene: null, drawing: 0, at: { beat: 0, playing: false }, made: null, writing: false, url: null });
    this.#build();
    dialog.addEventListener("close", () => (this.scene = null));
  }

  #build() {
    const { words } = this.host, w = words.film;
    const button = (text, act, props = {}) => el("button", { type: "button", textContent: text, onclick: act, ...props });
    const iconButton = (name, title, act, props = {}) => {
      const b = button("", act, { title, ariaLabel: title, ...props });
      setFace(b, name);
      return b;
    };
    const field = (label, ...what) => el("div", { className: "field" }, el("span", { textContent: label }), ...what);
    this.canvas = el("canvas", { onclick: () => this.host.toggle() });
    this.play = iconButton("play", words.play, () => this.host.toggle(), { className: "play" });
    this.where = el("input", { type: "range", min: 0, step: 0.01, ariaLabel: w.where, oninput: () => this.host.seek(Number(this.where.value)) });
    this.shapes = [true, false].map((portrait) => button(portrait ? w.portrait : w.landscape, () => this.host.song().portrait !== portrait && this.host.edit([{ op: "song", set: { videoShape: portrait ? "portrait" : "landscape" } }])));
    this.logo = el("input", { type: "checkbox", checked: localStorage.getItem(LOGO_KEY) === "1", onchange: () => localStorage.setItem(LOGO_KEY, this.logo.checked ? "1" : "0") });
    this.note = el("p", { className: "hint" });
    this.write = button(w.write, () => (this.writing ? this.host.stop() : this.#write()), { className: "primary", id: "film-write" });
    this.bar = el("progress", { max: 1, hidden: true });
    this.status = el("output");
    this.save = el("a", { className: "button primary", textContent: w.save, id: "film-save" });
    this.share = button(w.share, () => navigator.share({ files: [this.made] }).catch((e) => e.name !== "AbortError" && (this.status.textContent = e.message)));
    // Whom the characters in it ask to be named, for beside the video.
    this.credit = button(words.faces.copyCredit, () => navigator.clipboard?.writeText(this.host.credits().join("\n")).then(() => (this.status.textContent = words.portraits.copied), () => {}));
    this.done = el("div", { className: "field", hidden: true }, this.save, this.share, this.credit);
    this.dialog.replaceChildren(
      el("div", { className: "stage" }, this.canvas, el("div", { className: "transport" }, this.play, this.where)),
      el("div", { className: "settings" },
        el("h2", {}, w.title, iconButton("close", w.close, () => this.dialog.close(), { className: "close" })),
        ...(this.host.choices?.fields ?? []),
        field(w.shape, ...this.shapes),
        field(w.ending, el("label", {}, this.logo, w.logo)),
        this.note, this.write, this.bar, this.status, this.done),
    );
  }

  get isOpen() { return this.dialog.open; }
  say(text) { if (!this.writing) this.status.textContent = text ?? ""; }

  open() {
    if (!this.isOpen) this.dialog.showModal();
    this.write.focus();
    this.#look();
    cannotMakeVideo(this.host.rate()).then((why) => {
      this.cannot = why;
      this.#note();
    });
  }

  // The song is another, or has changed: what was written shows it no longer.
  refresh() {
    this.made = null;
    this.done.hidden = true;
    if (!this.writing) this.status.textContent = "";
    this.#look();
  }

  #look() {
    if (!this.dialog.open) return;
    const { portrait, length } = this.host.song(), [width, height] = sizeOf(portrait);
    this.shapes.forEach((b, i) => b.setAttribute("aria-pressed", portrait === !i));
    this.where.max = length;
    if (this.canvas.width !== width || this.canvas.height !== height) Object.assign(this.canvas, { width, height });
    this.canvas.classList.toggle("portrait", portrait);
    this.scene = new Scene(this.host.job());
    this.host.choices?.refresh();
    this.#note();
    this.setPosition(this.at.beat, this.at.playing);
  }

  #note() {
    const { host } = this, w = host.words.film, song = host.song();
    const lacks = song.rows.some((r) => r.type === "utau" && !r.mute && !host.media.has(r.sounds[0]?.key) && r.clips.length);
    this.note.textContent = this.cannot ? w.cannot[this.cannot] : lacks ? w.standIn : "";
    this.write.disabled = Boolean(this.cannot);
  }

  setPosition(beat, playing) {
    this.at = { beat, playing };
    if (!this.dialog.open || !this.scene) return;
    if (playing !== this.shownPlaying) {
      this.shownPlaying = playing;
      setFace(this.play, playing ? "pause" : "play");
      this.play.title = this.play.ariaLabel = playing ? this.host.words.stop : this.host.words.play;
    }
    if (document.activeElement !== this.where || playing) this.where.value = beat;
    this.drawing ||= requestAnimationFrame(() => {
      this.drawing = 0;
      const { beat, playing } = this.at;
      // Before it starts there is little to see: a note being sung, instead.
      this.scene?.draw(this.canvas.getContext("2d"), playing || beat > 0 ? beat : this.scene.still(), this.host.heard);
      // Stopped, the sound of it is still dying away.
      if (this.scene?.isLoud && !playing) this.setPosition(beat, playing);
    });
  }

  async #write() {
    const { host } = this, w = host.words.film;
    await host.ready();
    this.writing = true;
    this.write.textContent = w.stop;
    this.write.classList.remove("primary");
    this.bar.hidden = false;
    this.bar.removeAttribute("value");
    this.status.textContent = w.sound;
    let began = 0;
    const progress = (part) => {
      began ||= performance.now();
      this.bar.value = part;
      const left = ((performance.now() - began) / 1000) * (1 / Math.max(part, 0.001) - 1);
      this.status.textContent = w.writing(Math.floor(part * 100), part > 0.12 ? Math.ceil(left) : null);
    };
    let blob = null, failed = null;
    try {
      blob = await host.render({ ...host.job(), logo: this.logo.checked }, progress);
    } catch (e) {
      failed = e;
    }
    this.writing = false;
    this.write.textContent = w.write;
    this.write.classList.add("primary");
    this.bar.hidden = true;
    this.status.textContent = failed ? w.failed(failed.message) : "";
    if (!blob) return;
    this.made = new File([blob], `${host.title().replace(/[/\\:*?"<>|]/g, "_") || "Song"}.mp4`, { type: "video/mp4" });
    URL.revokeObjectURL(this.url);
    Object.assign(this.save, { href: (this.url = URL.createObjectURL(this.made)), download: this.made.name });
    this.share.hidden = !navigator.canShare?.({ files: [this.made] });
    this.credit.hidden = !this.host.credits().length;
    this.done.hidden = false;
    this.write.classList.remove("primary");
    this.status.textContent = w.done(`${(blob.size / 1e6).toFixed(1)} MB`);
    this.save.focus();
    this.save.scrollIntoView({ block: "nearest" });
  }
}
