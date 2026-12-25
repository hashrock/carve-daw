// The page: the song being edited (one instance of the wasm, here), what
// shows it (playlist.js, pianoroll.js) and what plays it (player.js in a
// Worker, worklet.js).

import { newId } from "./draw.js";
import { Engine } from "./engine.js";
import { GeneratorPanel } from "./generator.js";
import { Mixer, levelIds } from "./mixer.js";
import { PianoRoll } from "./pianoroll.js";
import { Playlist } from "./playlist.js";
import { keep, kept } from "./store.js";
import { words } from "./words.js";

const $ = (id) => document.getElementById(id);
const decode = (bytes) => new TextDecoder().decode(bytes);
const encode = (text) => new TextEncoder().encode(text);

const wasm = WebAssembly.compileStreaming(fetch("carve_web_app.wasm"));
let engine = null; // holds the document

let song = null; // what to draw (web/src/view.rs)
let fileName = "";
let state = { beat: 0, playing: false };
let looping = false; // the app's, too, is off when a song opens
let audio = null; // { context, player, node }, once something has played
let row = null; // the chosen row's id
const patterns = new Map(); // the pattern each row last worked on
let focus = "playlist"; // whose keys the keyboard's are

const host = {
  edit, end, cancel,
  seek,
  looping: () => looping,
  choose: (id, pattern) => choose(id, pattern),
  patternOf: (r) => (r.patterns[patterns.get(r.id)] ? patterns.get(r.id) : r.patternOrder[0]),
  openPattern: (r) => {
    choose(r.id);
    showPanel("edit");
  },
  sound, lyric: askLyric,
  song: () => song,
  rate: () => audio?.context.sampleRate ?? 48000,
  // A strip's knobs; a bus has no row to choose.
  openStrip: (of, atEnd) => {
    if (of.generator) choose(of.generator);
    strip = of;
    showPanel("generator");
    if (atEnd) $("generator-panel").scrollTop = $("generator-panel").scrollHeight;
  },
};
let strip = null; // whose knobs the Generator panel shows
const panels = { edit: $("editor"), generator: $("generator-panel"), mixer: $("mixer-panel") };
const playlist = new Playlist($("playlist"), host);
const roll = new PianoRoll($("roll"), host);
const generator = new GeneratorPanel($("generator-panel"), host, wasm);
const mixer = new Mixer($("mixer-panel"), host);

function say(message) {
  $("message").textContent = message ?? "";
  $("message").hidden = !message;
}

// ---------------------------------------------------------------- the song

async function open(name, bytes, unsaved = false) {
  try {
    engine ??= new Engine(await wasm);
    if (!engine.openDocument(bytes)) throw new Error(decode(engine.error()));
  } catch (e) {
    say(words.cannotOpen(name, e.message));
    return false;
  }
  if (!unsaved) engine.markSaved();
  fileName = name;
  neverSaved = unsaved;
  patterns.clear();
  looping = false;
  $("welcome").hidden = true;
  say(null);
  refresh(true);
  choose(song.rows.find((r) => r.patternOrder.length)?.id ?? null);
  show({ beat: 0, playing: false, peaks: [] });
  for (const id of ["play", "start", "loop", "save", "export", ...Object.keys(panels)]) $(id).disabled = false;
  if (audio) sendSong("open");
  return true;
}

// Reads the document again, after anything changed it.
function refresh(isNew = false) {
  song = JSON.parse(decode(engine.view()));
  playlist.setSong(song, isNew);
  showProblems();
  showRow();
  // A bus undone out of the song leaves its row's.
  if (strip && strip !== "master" && !strip.generator && !song[strip.group ? "groups" : "returns"].some((b) => b.id === (strip.group ?? strip.return))) strip = null;
  generator.show(strip ?? (row && { generator: row }));
  mixer.refresh();
  showStatus();
}

let neverSaved = false; // brought back from the browser, not from a file
function showStatus() {
  const status = engine.status();
  const unsaved = status.unsaved || neverSaved;
  $("undo").disabled = !status.canUndo;
  $("redo").disabled = !status.canRedo;
  const title = song.name || fileName.replace(/\.carve$/, "");
  $("name").textContent = `${title}${unsaved ? " *" : ""}`;
  document.title = `${title}${unsaved ? " *" : ""} – Carve`;
  $("loop").disabled = !song.loop;
  $("loop").setAttribute("aria-pressed", looping);
}

function edit(ops, step = "") {
  if (!engine.edit(encode(JSON.stringify(ops)), encode(step))) return say(decode(engine.error()));
  if (!step) engine.end();
  changed();
}
function end() {
  engine.end();
  changed();
}
function cancel() {
  engine.cancel();
  changed();
}
function undo() {
  engine.undo();
  changed();
}
function redo() {
  engine.redo();
  changed();
}

// The player and the browser's copy follow, not more often than is useful.
let sending = 0, keeping = 0;
function changed() {
  refresh();
  if (audio && !sending)
    sending = setTimeout(() => {
      sending = 0;
      sendSong("update");
    }, 60);
  clearTimeout(keeping);
  keeping = setTimeout(keepSong, 500);
}

async function keepSong() {
  keeping = 0;
  try {
    await keep({ name: fileName, file: engine.file(), unsaved: engine.status().unsaved || neverSaved });
  } catch (e) {
    say(words.notKept(e.message));
  }
}

function download(bytes, type, name) {
  const link = Object.assign(document.createElement("a"), { href: URL.createObjectURL(new Blob([bytes], { type })), download: name });
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 10000);
}

function save() {
  download(engine.file(), "application/octet-stream", fileName);
  engine.markSaved();
  neverSaved = false;
  showStatus();
  keepSong();
}

// The song as it is now, as the app exports it. Pressed again, it is given up.
let exporting = null;
async function exportWav() {
  const done = (message) => {
    exporting?.terminate();
    exporting = null;
    $("export").textContent = "WAV";
    $("export").removeAttribute("aria-busy");
    if (message !== undefined) say(message);
  };
  if (exporting) return done();
  exporting = new Worker("export.js", { type: "module" });
  $("export").textContent = words.exporting;
  $("export").setAttribute("aria-busy", "true");
  const name = fileName.replace(/\.carve$/, "") + ".wav";
  exporting.onmessage = ({ data }) => {
    if (data.file) download(data.file, "audio/wav", name);
    done(data.error && words.cannotExport(data.error));
  };
  exporting.onerror = (e) => done(words.cannotExport(e.message));
  exporting.postMessage({ module: await wasm, song: engine.file(), rate: audio?.context.sampleRate ?? 44100 });
}

function showProblems() {
  const silent = [...new Set(song.rows.flatMap((r) => r.problems.map((p) => `${r.name}: ${words.problems[p]}`)))];
  const others = [...new Set(song.otherProblems)].map((p) => words.problems[p]);
  $("problems").hidden = silent.length + others.length === 0;
  $("problems-title").textContent = silent.length ? words.silent : words.effects;
  $("problems-list").replaceChildren(...[...silent, ...others].map((text) => Object.assign(document.createElement("li"), { textContent: text })));
}

// ---------------------------------------------------------------- the piano roll

function choose(id, pattern) {
  row = id;
  if (pattern) patterns.set(id, pattern);
  playlist.setRow(id);
  mixer.setRow(id);
  if (strip?.generator !== id) strip = id && { generator: id };
  generator.show(strip);
  showRow();
}

function chosen() {
  const index = song?.rows.findIndex((r) => r.id === row) ?? -1;
  if (index < 0) return null;
  const r = song.rows[index];
  return { row: r, index, id: host.patternOf(r) };
}

const barLength = () => song.bars[0]?.[1] ?? 4;

function showRow() {
  const now = chosen();
  const pattern = now?.row.patterns[now.id];
  $("row-name").textContent = now?.row.name ?? "";
  $("pattern").replaceChildren(...(now?.row.patternOrder ?? []).map((id) => new Option(now.row.patterns[id].name || "–", id, false, id === now.id)));
  // Audio and pictures have none.
  const has = now !== null && now.row.family === "instrument";
  for (const id of ["new-pattern", "clone", "shorter", "longer", "pattern"]) $(id).disabled = !has || (id !== "new-pattern" && !pattern);
  $("bars").textContent = pattern ? words.bars(Math.round((pattern.length / barLength()) * 100) / 100) : "";
  roll.show(now?.row ?? null, now?.index ?? 0, now?.id, barLength());
}

// One at a time under the playlist, or none.
function showPanel(name) {
  for (const [id, panel] of Object.entries(panels)) {
    panel.hidden = id !== name;
    $(id).setAttribute("aria-pressed", id === name);
  }
  focus = name === "edit" ? "roll" : "playlist";
  if (name === "edit") {
    roll.id = null; // finds its notes again at its new size
    showRow();
  } else if (name === "generator") generator.show(strip);
  else mixer.refresh();
}

// Bass 1, Bass 2...: after the last pattern's name, or the row's first letters.
function nextName(r) {
  const last = r.patterns[r.patternOrder.at(-1)]?.name ?? "";
  const stem = last.trim().replace(/\d+$/, "") || r.name.slice(0, 2) || "Pt";
  const taken = new Set(Object.values(r.patterns).map((p) => p.name));
  let n = 1;
  while (taken.has(`${stem}${n}`)) n++;
  return `${stem}${n}`;
}

// The chosen clip, when it plays the pattern being copied, goes to the copy.
function addPattern(from) {
  const now = chosen(), id = newId();
  const set = { name: nextName(now.row), ...(!from && { lengthBeats: now.row.patterns[now.id]?.length ?? barLength() }) };
  const clips = from ? now.row.clips.filter((c) => playlist.selected.has(c.id) && c.pattern === from) : [];
  patterns.set(row, id);
  edit([{ op: "addPattern", generator: row, id, ...(from && { from }), set }, { op: "clips", change: clips.map((c) => [c.id, { patternId: id }]) }]);
}

function resizePattern(bars) {
  const { row: r, id } = chosen(), { length } = r.patterns[id], to = length + bars * barLength();
  if (to < barLength() - 1e-6) return;
  const same = r.clips.filter((c) => c.pattern === id && c.own && !c.offset && Math.abs(c.length - length) < 1e-6);
  edit([{ op: "pattern", generator: r.id, id, set: { lengthBeats: to } }, { op: "clips", change: same.map((c) => [c.id, { length: to }]) }]);
}

function askLyric({ x, y, height }, text, done) {
  const input = $("lyric");
  Object.assign(input.style, { left: `${x}px`, top: `${y - 3}px`, height: `${height + 6}px` });
  input.value = text;
  input.hidden = false;
  input.focus();
  input.select();
  const finish = (typed, go) => {
    if (input.hidden) return;
    input.onkeydown = input.onblur = null;
    input.hidden = true;
    done(typed, go);
  };
  input.onblur = () => finish(input.value.trim(), 0);
  input.onkeydown = (e) => {
    if (e.isComposing) return; // the Enter that picks a kana
    if (e.key === "Enter") finish(input.value.trim(), 0);
    else if (e.key === "Escape") finish(null, 0);
    else if (e.key === "Tab") finish(input.value.trim(), e.shiftKey ? -1 : 1);
    else return;
    e.preventDefault();
  };
}

// ---------------------------------------------------------------- playing

// Made when first asked to sound: a browser gives none before the user acts.
async function startAudio() {
  const context = new AudioContext({ latencyHint: "interactive" });
  await context.audioWorklet.addModule("worklet.js");
  const node = new AudioWorkletNode(context, "carve", { numberOfInputs: 0, outputChannelCount: [2] });
  const player = new Worker("player.js", { type: "module" });
  const between = new MessageChannel();
  node.port.postMessage({ port: between.port1 }, [between.port1]);
  player.postMessage({ module: await wasm, rate: context.sampleRate, port: between.port2 }, [between.port2]);
  node.connect(context.destination);
  node.port.onmessage = ({ data }) => heard(data);
  player.onmessage = ({ data }) => say(words.noAudio(decode(data.message)));
  player.onerror = (e) => say(words.noAudio(e.message));
  node.onprocessorerror = () => say(words.noAudio("AudioWorklet"));
  audio = { context, player, node };
  sendSong("open");
  if (state.beat > 0) send({ type: "seek", beat: state.beat });
}

let starting = null;
async function wake() {
  starting ??= audio ? Promise.resolve() : startAudio();
  try {
    await starting;
  } finally {
    starting = null;
  }
  await audio.context.resume();
}

const send = (message) => audio.player.postMessage(message);

function sendSong(type) {
  send({ type, song: engine.file(), rows: levelIds(song).map(encode), loop: looping ? song.loop : null, end: song.length });
}

// Until blocks rendered before the last seek have gone by, their position is
// not where the song is.
let settling = 0;
function heard(m) {
  if (performance.now() < settling) show({ ...m, beat: state.beat });
  else show(m);
}

async function togglePlay() {
  if (!song) return;
  try {
    await wake();
    send({ type: state.playing ? "stop" : "play" });
  } catch (e) {
    say(words.noAudio(e.message));
  }
}

function seek(beat) {
  if (!song) return;
  if (audio) {
    send({ type: "seek", beat });
    settling = performance.now() + 150;
  }
  show({ ...state, beat, peaks: [] });
}

// A key held on a row, to hear what is under the pointer; null lets it go.
let held = null;
async function sound(r, key, velocity) {
  if (held) {
    send({ type: "key", ...held, velocity: -1 });
    held = null;
  }
  if (!r) return (quiet = true);
  quiet = false;
  try {
    await wake();
  } catch (e) {
    return say(words.noAudio(e.message));
  }
  // Let go while the sound was being started.
  if (quiet || held) return;
  held = { row: encode(r.id), note: key };
  send({ type: "key", ...held, velocity });
}
let quiet = true;

function show({ beat, playing, peaks }) {
  if (playing !== state.playing || !$("play").textContent) {
    $("play").textContent = playing ? "■" : "▶";
    $("play").title = $("play").ariaLabel = playing ? words.stop : words.play;
  }
  state = { beat, playing };
  playlist.setPosition(beat, playing, peaks);
  mixer.setLevels(peaks);
  $("position").textContent = positionText(beat);
  if (!$("editor").hidden) roll.setPosition(playing ? inPattern(beat) : null);
}

// Where in the pattern being edited the song is, if it is playing it.
function inPattern(beat) {
  const now = chosen();
  const clip = now?.row.clips.findLast((c) => c.pattern === now.id && beat >= c.start && beat < c.start + c.length);
  return clip ? ((beat - clip.start) % clip.played) + clip.offset : null;
}

// Bar.beat, as the app's transport has it, and the tempo there.
function positionText(beat) {
  if (!song) return "";
  const bar = Math.max(0, song.bars.findLastIndex((b) => b[0] <= beat + 1e-6));
  const [at] = song.bars[bar] ?? [0];
  const bpm = song.tempoChanges.findLast((t) => t[0] <= beat)?.[1] ?? song.bpm;
  return `${bar + 1}.${Math.floor(beat - at + 1e-6) + 1}  ${Math.round(bpm * 100) / 100} BPM`;
}

// ---------------------------------------------------------------- controls

for (const [id, text] of Object.entries(words.buttons)) $(id).title = $(id).ariaLabel = text;
$("open-label").textContent = words.open;
$("save").textContent = words.save;
$("samples").options[0].textContent = words.samples;
$("welcome").textContent = words.welcome;
for (const option of $("grid").options) if (option.value === "bar") option.textContent = words.bar;
show({ beat: 0, playing: false, peaks: [] });

async function openFile(file) {
  if (!file) return;
  // Asked only when there is something to lose.
  if (song && (engine.status().unsaved || neverSaved) && !confirm(words.loses)) return;
  if (await open(file.name, new Uint8Array(await file.arrayBuffer()))) keepSong();
}
$("file").addEventListener("change", (e) => {
  const file = e.target.files[0];
  e.target.value = ""; // the same file can be opened again
  openFile(file);
});
$("samples").addEventListener("change", async (e) => {
  const name = e.target.value;
  e.target.selectedIndex = 0;
  e.target.blur(); // the space bar plays again
  const response = await fetch(`songs/${name}`);
  if (!response.ok) return say(words.cannotOpen(name, response.statusText));
  openFile(new File([await response.blob()], name));
});
document.addEventListener("dragover", (e) => e.preventDefault());
document.addEventListener("drop", (e) => {
  e.preventDefault();
  openFile(e.dataTransfer.files[0]);
});

const actions = {
  play: togglePlay, start: () => seek(looping && song.loop ? song.loop[0] : 0), save, undo, redo,
  loop: () => {
    looping = !looping;
    showStatus();
    playlist.surface.draw();
    if (audio) sendSong("update");
  },
  export: exportWav,
  ...Object.fromEntries(Object.entries(panels).map(([id, panel]) => [id, () => showPanel(panel.hidden ? id : null)])),
  "new-pattern": () => addPattern(null),
  clone: () => addPattern(chosen().id),
  shorter: () => resizePattern(-1),
  longer: () => resizePattern(1),
  delete: () => (focus === "roll" ? roll.remove() : playlist.remove()),
};
for (const [id, act] of Object.entries(actions)) $(id).addEventListener("click", act);
$("pattern").addEventListener("change", (e) => {
  choose(row, e.target.value);
  e.target.blur();
});
$("grid").addEventListener("change", (e) => {
  roll.grid = e.target.value === "bar" ? barLength() : Number(e.target.value);
  roll.surface.draw();
  e.target.blur();
});
$("playlist").addEventListener("pointerdown", () => (focus = "playlist"), true);
$("editor").addEventListener("pointerdown", () => (focus = "roll"), true);
// Nothing there is moved or deleted from the keyboard.
for (const id of ["generator-panel", "mixer-panel"]) $(id).addEventListener("pointerdown", () => (focus = null), true);

document.addEventListener("keydown", (e) => {
  if (!song || e.target.closest("input, select, textarea")) return;
  const command = e.metaKey || e.ctrlKey, key = e.key.toLowerCase();
  if (command && key === "z") (e.shiftKey ? redo : undo)();
  else if (command && key === "y") redo();
  else if (command && key === "s") save();
  else if (e.code === "Space" && !command && !e.altKey) togglePlay();
  else if ((e.key === "Home" || (e.key === "Enter" && !e.target.closest("button"))) && !command) actions.start();
  else if (!focus || !(focus === "roll" ? roll : playlist).key(e)) return;
  e.preventDefault();
});
// The space bar is the transport's even with a button focused.
document.addEventListener("keyup", (e) => {
  if (e.code === "Space" && e.target.closest("button")) e.preventDefault();
});
// What the last half second changed is kept as the page goes.
document.addEventListener("visibilitychange", () => {
  if (document.hidden && keeping) {
    clearTimeout(keeping);
    keepSong();
  }
});

// The song there was when the page was last open.
try {
  const last = await kept();
  if (last && !song) await open(last.name, last.file, last.unsaved);
} catch (e) {
  console.warn("nothing kept", e);
}
