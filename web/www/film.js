// The video made of the song in one go: what it shows, chosen beside a preview
// that plays with the song, and writing it (video.js, in export.js's Worker).
// The app's Quick Video (src/app/QuickVideoComponent.cpp), with a title.

import { setFace } from "./icons.js";
import { nameOf } from "./media.js";
import { css, Scene, sizeOf } from "./scene.js";
import { fileProps } from "./sounds.js";
import { cannotMakeVideo } from "./video.js";
import { COLOUR, sceneJob, withVideo } from "./visuals.js";

const COLOUR_KEY = "carve.video.colour", LOGO_KEY = "carve.video.logo";
const el = (tag, props = {}, ...children) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
};

// The parts a video can show the notes of.
const partsOf = (song) => song.rows.filter((r) => r.family === "instrument");
const sung = (song, r) => r.sings && r.clips.some((c) => r.patterns[c.pattern]?.notes.some((n) => n[4]));

export class Film {
  // `host`: song(), title(), parts(sources, mouths), character(which), credits(), ready(), edit(ops, step), end(), media, words,
  // pickPicture(done), toggle(), seek(beat), render(video), stop(), file(name).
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
    this.shapes = [true, false].map((portrait) => button(portrait ? w.portrait : w.landscape, () => this.set({ portrait })));
    this.text = el("textarea", { rows: 2, placeholder: w.noText, oninput: () => this.set({ text: this.text.value }, "film-text"), onblur: () => this.host.end() });
    this.source = el("select", { onchange: () => this.set({ source: this.source.value }) });
    this.lyrics = el("input", { type: "checkbox", onchange: () => this.set({ lyrics: this.lyrics.checked }) });
    this.picture = button("", () => this.host.pickPicture((picture) => this.set({ picture })), { className: "file" });
    this.unpicture = iconButton("close", w.noPicture, () => this.set({ picture: "" }));
    this.colour = el("input", {
      type: "color", ariaLabel: w.colour,
      oninput: () => this.set({ colour: `ff${this.colour.value.slice(1)}`, picture: "" }, "film-colour"),
      onchange: () => {
        localStorage.setItem(COLOUR_KEY, `ff${this.colour.value.slice(1)}`);
        this.host.end();
      },
    });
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
        field(w.shape, ...this.shapes),
        field(w.text, this.text),
        field(w.background, this.picture, this.unpicture, this.colour),
        field(w.part, this.source, el("label", {}, this.lyrics, w.lyrics)),
        field(w.ending, el("label", {}, this.logo, w.logo)),
        this.note, this.write, this.bar, this.status, this.done),
    );
  }

  // The song's, or what it would be.
  now() {
    const song = this.host.song();
    if (song.video) return song.video;
    const singers = partsOf(song).filter((r) => sung(song, r));
    const r = singers.find((s) => !s.mute) ?? singers[0];
    const singer = r && this.host.media.get(r.sounds[0]?.key)?.bank?.name;
    return {
      portrait: true, source: r?.id ?? "", lyrics: true, picture: "", colour: localStorage.getItem(COLOUR_KEY) ?? COLOUR,
      text: [this.host.title(), singer && this.host.words.film.singer(singer)].filter(Boolean).join("\n"),
    };
  }

  set(change, step = "") {
    const { portrait, source, lyrics, picture, colour, text } = { ...this.now(), ...change };
    this.host.edit([{ op: "quickVideo", set: { portrait, source, lyrics, picture: picture ? fileProps(picture) : null, colour: colour || COLOUR, text } }], step);
  }

  open() {
    this.dialog.showModal();
    this.write.focus();
    this.refresh();
    cannotMakeVideo(this.host.rate()).then((why) => {
      this.cannot = why;
      this.#note();
    });
  }

  // The song is another, or has changed.
  refresh() {
    this.#forget();
    if (!this.dialog.open) return;
    const { host } = this, song = host.song(), video = this.now(), w = host.words.film;
    const picture = video.picture && host.media.get(video.picture)?.picture;
    this.shapes.forEach((b, i) => b.setAttribute("aria-pressed", video.portrait === !i));
    if (document.activeElement !== this.text) this.text.value = video.text;
    this.source.replaceChildren(new Option(w.all, ""), ...partsOf(song).map((r) => new Option(r.name, r.id)));
    this.source.value = video.source;
    this.lyrics.checked = video.lyrics;
    this.lyrics.disabled = !video.source;
    if (video.picture && !picture) setFace(this.picture, "warning", nameOf(video.picture));
    else this.picture.textContent = video.picture ? nameOf(video.picture) : w.pickPicture;
    this.unpicture.hidden = !video.picture;
    this.colour.value = css(video.colour);
    this.where.max = song.length;
    const [width, height] = sizeOf(video.portrait);
    if (this.canvas.width !== width || this.canvas.height !== height) Object.assign(this.canvas, { width, height });
    this.canvas.classList.toggle("portrait", video.portrait);
    // With what else there is to see of the song, as the app has it.
    this.job = sceneJob(song.video ? song : withVideo(song, video), host.parts, (key) => host.media.get(key)?.picture, host.character);
    this.scene = new Scene(this.job);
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

  // What was written shows the song no longer.
  #forget() {
    this.made = null;
    this.done.hidden = true;
    if (!this.writing) this.status.textContent = "";
  }

  async #write() {
    const { host } = this, w = host.words.film;
    await host.ready();
    // In the song too, as long as it now is: the app then has the same video.
    this.set({});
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
      blob = await host.render({ ...this.job, logo: this.logo.checked }, progress);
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
