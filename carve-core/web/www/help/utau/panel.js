// The UTAU help page's panel: a voicebank from the visitor's own disk, sung
// as the app sings it. voicebank.js finds the bank's files, utau.rs (in
// carve_web.wasm) lays the phrase out on it, the workers sing its notes with
// the same, and the phrase is played whole. Nothing the visitor chooses leaves the page.
//
// As in the app, the notes are sung ahead of time, whenever something about
// them changes, and one that did not change keeps its sound.

import { renderControls } from "../../controls.js";
import { compileWasm } from "../../audio.js";
import { Voicebank, readWav, cut } from "./voicebank.js";
import { Singer } from "./singer.js";

const el = (id) => document.getElementById(id);
const STORE = "carve-help-carveUtau";
const css = getComputedStyle(document.documentElement);
const colour = (name) => css.getPropertyValue(name).trim();

// The app's knobs (VoiceStyle), and their defaults.
const knob = (group, name, property, min, max, value, more = {}) =>
  ({ name: `${group} ${name}`, property, min, max, default: value, interval: 1, skew: 1, unit: "plain", ...more });
const knobs = [
  knob("Voice", "Gender", "gender", -100, 100, 0),
  knob("Voice", "Breath", "breath", 0, 100, 50),
  knob("Voice", "Brightness", "brightness", -100, 100, 0),
  knob("Voice", "Modulation", "modulation", 0, 100, 0),
  knob("Voice", "Normalize", "normalize", 0, 100, 86),
  knob("Voice", "Gain", "gain", -24, 24, 0, { interval: 0.5, unit: "db" }),
  knob("Expression", "Vibrato", "vibrato", 0, 100, 0),
  knob("Expression", "Rate", "vibratoRate", 3, 8, 5.5, { interval: 0.1, unit: "hz" }),
  knob("Expression", "Portamento", "portamento", 0, 200, 40),
  knob("Expression", "Snap", "snap", 0, 100, 0),
  knob("Expression", "Overshoot", "overshoot", 0, 100, 0),
  knob("Expression", "Scoop", "scoop", 0, 100, 0),
];

// [MIDI note, beats], a lyric to start from, and the note looked at first.
const melodies = {
  "あおいそらとうみ": { lyrics: "あ お い そ ら と う み", look: 3, notes: [[60, 1], [62, 1], [64, 2], [67, 1], [64, 1], [62, 1], [64, 1], [60, 3]] },
  "たのしいうた": { lyrics: "た の し い う た", notes: [[64, 1], [67, 1], [69, 1], [67, 1], [64, 1], [67, 3]] },
  "大きく跳ぶ": { lyrics: "あ い あ い あ", notes: [[60, 2], [67, 2], [60, 2], [72, 4], [67, 4]] },
};

const saved = (() => {
  try { return JSON.parse(localStorage.getItem(STORE)) ?? {}; } catch { return {}; }
})();
let patch = saved;
const style = () => Object.fromEntries(knobs.map((k) => [k.property, patch[k.property] ?? k.default]));

let bank = null;
let notes = []; // { lyric, midi, beats, startMs, lengthMs, parts }
let selected = 0;

//==============================================================================
// The wasm, and the workers that sing

const wasm = await compileWasm();
const singer = new Singer(wasm);
const workers = Array.from({ length: Math.min(4, Math.max(1, (navigator.hardwareConcurrency ?? 2) - 1)) }, () => {
  const worker = new Worker(new URL("worker.js", import.meta.url), { type: "module" });
  worker.postMessage({ module: wasm });
  return { worker, job: null };
});

let queue = [];
const ownerOf = new Map(); // a recording's key -> the worker that has it taken apart

// One job to a worker at a time, so what is no longer wanted can still be
// taken out of the queue. A recording's notes all go to the one worker.
function dispatch() {
  for (const slot of workers) {
    if (slot.job) continue;
    const at = queue.findIndex((job) => (ownerOf.get(job.key) ?? slot) === slot);
    if (at < 0) continue;
    const [job] = queue.splice(at, 1);
    slot.job = job;
    ownerOf.set(job.key, slot);
    const done = (result) => {
      slot.job = null;
      job.done(result);
      dispatch();
    };
    slot.worker.onmessage = ({ data }) => done(data);
    slot.worker.onerror = (e) => done({ error: e.message || "合成できませんでした" });
    slot.worker.postMessage({ key: job.key, samples: job.samples, rate: job.rate, request: job.request });
  }
}

//==============================================================================
// Preparing the phrase

const recordings = new Map(); // path -> promise of its samples
function recordingOf(entry) {
  if (!recordings.has(entry.path)) {
    if (recordings.size > 64) recordings.clear();
    const file = bank.fileOf(entry);
    recordings.set(entry.path, file ? file.arrayBuffer().then(readWav) : Promise.reject(new Error("ファイルがありません")));
  }
  return recordings.get(entry.path);
}

let sounds = new Map(); // what was asked for -> { audio, rate } or { error }, or the promise of it
let pass = 0;

function soundOf(key, job) {
  if (!sounds.has(key)) {
    sounds.set(key, new Promise((done) => queue.push({ ...job, sound: key, done })).then((result) => {
      sounds.set(key, result);
      return result;
    }));
  }
  return sounds.get(key);
}

// Every note's sound: [{ note, part, sound }], or null if something changed
// before they were ready.
async function prepare() {
  const mine = ++pass, voice = style(), singing = bank;
  const wanted = [];
  for (const [i, note] of notes.entries()) {
    for (const part of note.parts) {
      let wav;
      try {
        wav = await recordingOf(part.entry);
      } catch (e) {
        wanted.push({ note, part, sound: { error: e.message } });
        continue;
      }
      if (mine !== pass) return null;
      const { from, to, request } = singer.requestFor(part, notes, i, voice, wav.ms);
      const region = `${singing.serial}|${part.entry.path}|${from}|${to}`;
      wanted.push({ note, part, key: `${region}|${JSON.stringify(request)}`, job: { key: region, samples: cut(wav, from, to), rate: wav.rate, request } });
    }
  }
  if (mine !== pass) return null;

  // Out with what the phrase no longer sings, sung or still to be.
  const keys = new Set(wanted.map((w) => w.key));
  queue = queue.filter((job) => keys.has(job.sound));
  for (const key of sounds.keys()) if (!keys.has(key)) sounds.delete(key);
  for (const w of wanted) if (w.key) w.sound = soundOf(w.key, w.job);
  dispatch();

  let left = wanted.length;
  const report = () => mine === pass && status(left ? `合成中… 残り ${left}` : problems(wanted));
  report();
  await Promise.all(wanted.map(async (w) => {
    w.sound = await w.sound;
    left--;
    report();
  }));
  return mine === pass ? wanted : null;
}

function problems(wanted) {
  const silent = notes.filter((n) => !n.parts.length).map((n) => n.lyric);
  if (silent.length) return `このボイスバンクに録音がない歌詞: ${silent.join("、")}`;
  const broken = wanted.find((w) => w.sound.error);
  if (broken) return `「${broken.part.entry.alias}」を歌えません: ${broken.sound.error}`;
  return "";
}

let ready = Promise.resolve(null), waiting = 0;
function changed() {
  layOut();
  draw();
  pass++;
  clearTimeout(waiting);
  if (bank) waiting = setTimeout(prepareNow, 250);
}
function prepareNow() {
  clearTimeout(waiting);
  ready = prepare();
  return ready;
}

//==============================================================================
// The phrase

const syllables = (text) =>
  /\s/.test(text.trim()) || /^[\x20-\x7e]*$/.test(text) ? text.trim().split(/\s+/).filter(Boolean)
    : text.trim().match(/.[ゃゅょぁぃぅぇぉャュョァィゥェォ]*/gu) ?? [];

function layOut() {
  const lyrics = syllables(el("lyrics").value);
  const beatMs = 60000 / (Math.min(300, Math.max(40, Number(el("bpm").value))) || 120);
  let startMs = 0;
  notes.forEach((note, i) => {
    note.lyric = lyrics[i] ?? "あ";
    note.startMs = startMs;
    note.lengthMs = note.beats * beatMs;
    startMs += note.lengthMs;
  });
  const parts = bank?.layOut(notes);
  notes.forEach((note, i) => { note.parts = parts?.[i] ?? []; });
}

function chooseMelody(name) {
  const melody = melodies[name];
  notes = melody.notes.map(([midi, beats]) => ({ midi, beats }));
  selected = melody.look ?? 0;
  el("lyrics").value = melody.lyrics;
  el("melody").value = name;
}

//==============================================================================
// Playing

let context = null, playing = null;

function stop() {
  playing?.source.stop();
  playing = null;
  el("sing").textContent = "▶ 歌う";
}

function start(audio, rate, startMs = null) {
  stop();
  const buffer = context.createBuffer(1, Math.max(1, audio.length), rate);
  buffer.copyToChannel(audio, 0);
  const source = context.createBufferSource();
  source.buffer = buffer;
  source.connect(context.destination);
  source.start();
  playing = { source, startMs, at: context.currentTime };
  const mine = playing;
  source.onended = () => { if (playing === mine) { stop(); draw(); } };
  if (startMs !== null) requestAnimationFrame(function step() {
    if (playing !== mine) return;
    draw();
    requestAnimationFrame(step);
  });
}

const needBank = () => {
  if (bank) return false;
  status("先に、ボイスバンクのフォルダーを選んでください。", true);
  el("choose").focus();
  return true;
};

const resume = () => (context ??= new AudioContext()).resume();

// The phrase, or one note of it as it sounds there.
async function sing(only = null) {
  if (needBank()) return null;
  await resume();
  stop();
  const wanted = await prepareNow();
  if (!wanted) return null;
  const heard = wanted.filter((w) => w.sound.audio && (only === null || w.note === notes[only]))
    .map((w) => ({ ...w.sound, startMs: w.note.startMs + w.part.anchor - w.part.preutter }));
  if (!heard.length) return null;
  // The first consonant sounds before the first beat.
  const from = Math.min(...heard.map((s) => s.startMs)) - 20;
  const until = Math.max(...heard.map((s) => s.startMs + (1000 * s.audio.length) / s.rate)) + 100;
  // -3 dB for the page: a phrase peaks near full scale.
  const gain = Math.pow(10, (style().gain - 3) / 20);
  const audio = singer.play(heard.map((s) => ({ ...s, startSec: (s.startMs - from) / 1000 })), context.sampleRate, (until - from) / 1000, gain);
  start(audio, context.sampleRate, from);
  el("sing").textContent = "■ 止める";
  return audio;
}

// The selected note's recording as it was made.
async function hearRecording() {
  if (needBank()) return;
  const entry = notes[selected].parts[0]?.entry;
  if (!entry) return;
  await resume();
  const wav = await recordingOf(entry).catch(() => null);
  if (wav) start(Float32Array.from(wav.samples), wav.rate);
}

//==============================================================================
// The pictures

function canvasContext(canvas) {
  const scale = window.devicePixelRatio || 1, { width, height } = canvas.getBoundingClientRect();
  if (canvas.width !== Math.round(width * scale) || canvas.height !== Math.round(height * scale)) {
    canvas.width = Math.round(width * scale);
    canvas.height = Math.round(height * scale);
  }
  const g = canvas.getContext("2d");
  g.setTransform(scale, 0, 0, scale, 0, 0);
  g.clearRect(0, 0, width, height);
  g.font = "11px system-ui, sans-serif";
  return { g, width, height };
}

const PARTS_HEIGHT = 44, BEFORE_MS = 250;
let roll = null; // how the last roll was drawn, for the pointer

function drawRoll() {
  const { g, width, height } = canvasContext(el("roll"));
  const last = notes.at(-1), total = last.startMs + last.lengthMs;
  const x = (ms) => ((ms + BEFORE_MS) * width) / (total + BEFORE_MS + 50);
  const low = Math.min(...notes.map((n) => n.midi)) - 2, high = Math.max(...notes.map((n) => n.midi)) + 3;
  const row = (height - PARTS_HEIGHT) / (high - low + 1);
  const y = (midi) => (high - midi + 0.5) * row; // a note's middle
  roll = roll?.held ? roll : { x, y, row };

  for (let m = low; m <= high; m++) {
    if ([1, 3, 6, 8, 10].includes(((m % 12) + 12) % 12)) continue;
    g.fillStyle = "rgba(255,255,255,0.03)";
    g.fillRect(0, y(m) - row / 2, width, row);
  }

  notes.forEach((note, i) => {
    const left = x(note.startMs), w = x(note.startMs + note.lengthMs) - left - 1, missing = bank && !note.parts.length;
    g.fillStyle = i === selected ? "rgba(231,162,74,0.55)" : "rgba(231,162,74,0.25)";
    g.fillRect(left, y(note.midi) - row / 2, w, row);
    g.fillStyle = missing ? colour("--dim") : colour("--text");
    g.textAlign = "left";
    g.fillText(note.lyric, left + 3, y(note.midi) + row / 2 + 12);
    if (missing) g.fillRect(left + 2, y(note.midi) + row / 2 + 8, g.measureText(note.lyric).width + 2, 1);
  });

  // The line each note is sung on, the next one's from where it takes over.
  const voice = style();
  g.strokeStyle = colour("--text");
  g.lineWidth = 1.5;
  g.beginPath();
  notes.forEach((note, i) => {
    const step = 5, count = Math.ceil(note.lengthMs / step) + 1;
    singer.line(notes, i, voice, 0, step, count).forEach((midi, k) => {
      const px = x(note.startMs + Math.min(k * step, note.lengthMs));
      if (i === 0 && k === 0) g.moveTo(px, y(midi));
      else g.lineTo(px, y(midi));
    });
  });
  g.stroke();

  // The recordings, each with its fades, and so where they overlap.
  g.fillStyle = "rgba(255,255,255,0.04)";
  g.fillRect(0, height - PARTS_HEIGHT, width, PARTS_HEIGHT);
  let n = 0;
  notes.forEach((note, i) => note.parts.forEach((part) => {
    const top = height - PARTS_HEIGHT + 3 + (n++ % 2) * 20, bottom = top + 18;
    const from = note.startMs + part.anchor - part.preutter, to = note.startMs + part.end;
    g.beginPath();
    g.moveTo(x(from), bottom);
    g.lineTo(x(Math.min(to, from + part.fadeIn)), top);
    g.lineTo(x(Math.max(from, to - part.fadeOut)), top);
    g.lineTo(x(to), bottom);
    g.closePath();
    g.fillStyle = i === selected ? "rgba(110,170,220,0.6)" : "rgba(110,170,220,0.3)";
    g.fill();
    g.fillStyle = colour("--text");
    g.textAlign = "center";
    g.fillText(part.entry.alias, x((from + to) / 2), bottom - 5);
  }));
  if (!bank) {
    g.fillStyle = colour("--dim");
    g.textAlign = "center";
    g.fillText("ボイスバンクを選ぶと、どの録音がどこで鳴るかが出ます", width / 2, height - PARTS_HEIGHT / 2 + 4);
  }

  // The beats, over the recordings: a consonant comes ahead of its own.
  g.fillStyle = "rgba(255,255,255,0.25)";
  for (const note of notes) g.fillRect(x(note.startMs), 0, 1, height);

  if (playing && playing.startMs !== null) {
    g.fillStyle = "#fff";
    g.fillRect(x(playing.startMs + (context.currentTime - playing.at) * 1000), 0, 1.5, height);
  }
}

// The selected note's recording, and the five numbers of its oto.ini line.
let drawnRecording = "";
async function drawRecording() {
  const entry = notes[selected].parts[0]?.entry;
  el("recording-name").textContent = entry ? `「${notes[selected].lyric}」の録音: ${entry.alias} (${entry.path.split("/").at(-1)})` : "";
  el("recording").hidden = !entry;
  if (!entry) { drawnRecording = ""; return; }
  const wav = await recordingOf(entry).catch(() => null);
  const { g, width, height } = canvasContext(el("wave"));
  if (!wav || entry !== notes[selected].parts[0]?.entry) return;

  const end = entry.cutoff < 0 ? entry.offset - entry.cutoff : wav.ms - entry.cutoff;
  const from = Math.max(0, entry.offset - 150), to = Math.min(wav.ms, end + 150);
  const x = (ms) => ((ms - from) * width) / (to - from);
  const band = (a, b, fill) => { g.fillStyle = fill; g.fillRect(x(a), 0, x(b) - x(a), height); };
  band(from, entry.offset, "rgba(90,120,220,0.35)");
  band(entry.offset, entry.offset + entry.consonant, "rgba(230,120,150,0.3)");
  band(end, to, "rgba(90,120,220,0.35)");

  const first = Math.floor((from * wav.rate) / 1000), count = Math.floor(((to - from) * wav.rate) / 1000);
  const peaks = Array.from({ length: Math.ceil(width) }, (_, i) => {
    let peak = 0;
    for (let k = Math.floor((i * count) / width); k < ((i + 1) * count) / width; k++) peak = Math.max(peak, Math.abs(wav.samples[first + k] ?? 0));
    return peak;
  });
  const loudest = Math.max(1e-6, ...peaks);
  g.fillStyle = colour("--text");
  peaks.forEach((p, i) => g.fillRect(i, height / 2 - (p / loudest) * height * 0.45, 1, Math.max(1, (p / loudest) * height * 0.9)));

  const mark = (ms, fill) => { g.fillStyle = fill; g.fillRect(x(ms) - 1, 0, 2, height); };
  mark(entry.offset + entry.overlap, "#6fce7d");
  mark(entry.offset + entry.preutter, "#ff6b5e");
  const text = (ms) => `${Math.round(ms)} ms`;
  el("n-offset").textContent = text(entry.offset);
  el("n-consonant").textContent = text(entry.consonant);
  el("n-cutoff").textContent = text(entry.cutoff);
  el("n-preutter").textContent = text(entry.preutter);
  el("n-overlap").textContent = text(entry.overlap);
}

function draw() {
  drawRoll();
  const wanted = `${bank?.serial}|${selected}|${notes[selected].parts[0]?.entry.path}|${notes[selected].parts[0]?.entry.alias}|${el("roll").clientWidth}`;
  if (wanted !== drawnRecording) {
    drawnRecording = wanted;
    drawRecording();
  }
}

//==============================================================================
// The controls

function status(text, isError = false) {
  el("status").textContent = text;
  el("status").classList.toggle("error", isError);
}

const editor = renderControls({ type: "carveUtau", params: knobs, choices: [] }, {
  value: (property) => patch[property],
  set(property, value) {
    if (value === undefined) delete patch[property];
    else patch[property] = value;
    styleChanged();
  },
});
el("editor").append(editor.element);

function styleChanged() {
  localStorage.setItem(STORE, JSON.stringify(patch));
  editor.refresh();
  changed();
}

let serial = 0;
async function loadBank(files) {
  if (!files.length) return;
  status("読み込み中…");
  stop();
  pass++;
  clearTimeout(waiting);
  try {
    const loaded = await Voicebank.load(singer, files);
    if (loaded.problem) {
      loaded.free();
      status(loaded.problem, true);
      return;
    }
    // Its own sounds from here on, whatever its files are called.
    loaded.serial = ++serial;
    recordings.clear();
    bank?.free();
    bank = loaded;
    el("singer").textContent = `${bank.name} (${bank.entries.length} 音)`;
    status("");
    changed();
  } catch (e) {
    status(`読み込めませんでした: ${e.message}`, true);
  }
}

if (!("webkitdirectory" in el("folder"))) status("このブラウザーではフォルダーを選べません。パソコンのブラウザーで開いてください。", true);
el("choose").onclick = () => el("folder").click();
el("folder").onchange = async () => {
  await loadBank([...el("folder").files].map((file) => ({ path: file.webkitRelativePath, file })));
  // So that choosing the same folder again reads it again.
  el("folder").value = "";
};

for (const name of Object.keys(melodies)) el("melody").add(new Option(name, name));
el("melody").onchange = () => { stop(); chooseMelody(el("melody").value); changed(); };
el("lyrics").oninput = changed;
el("bpm").onchange = changed;
el("sing").onclick = () => { if (playing) { stop(); draw(); } else sing(); };
el("sing-note").onclick = () => sing(selected);
el("hear").onclick = hearRecording;
el("reset").onclick = () => { patch = {}; styleChanged(); };

// A note: pressed, it is the one looked at; dragged up or down, it moves.
const noteAt = (e) => {
  const at = e.clientX - el("roll").getBoundingClientRect().left;
  return notes.findIndex((n) => at >= roll.x(n.startMs) && at < roll.x(n.startMs + n.lengthMs));
};
el("roll").onpointerdown = (e) => {
  const i = noteAt(e);
  if (i < 0) return;
  selected = i;
  el("roll").setPointerCapture(e.pointerId);
  // The rows stay as they are until the note is let go of.
  roll = { ...roll, held: { y: e.clientY, midi: notes[i].midi } };
  draw();
};
el("roll").onpointermove = (e) => {
  if (!roll?.held) return;
  const midi = Math.min(84, Math.max(36, roll.held.midi + Math.round((roll.held.y - e.clientY) / roll.row)));
  if (midi === notes[selected].midi) return;
  notes[selected].midi = midi;
  changed();
};
el("roll").onpointerup = el("roll").onpointercancel = () => { if (roll) { delete roll.held; draw(); } };

// Buttons in the article: <button data-set='{"gender":60}'> sets those knobs
// (the rest to their defaults, so that one thing is heard at a time) and
// sings, a phrase of its own with data-melody.
for (const button of document.querySelectorAll("article [data-set]")) {
  button.onclick = () => {
    patch = JSON.parse(button.dataset.set);
    if (button.dataset.melody) chooseMelody(button.dataset.melody);
    styleChanged();
    sing();
  };
}

new ResizeObserver(() => draw()).observe(el("roll"));
chooseMelody(Object.keys(melodies)[0]);
changed();

// For checks driving the page.
window.helpPage = { loadBank, sing, notes: () => notes, bank: () => bank, patch: () => patch };
