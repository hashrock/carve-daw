// The page: opens a .carve, shows it as a playlist and plays it. The song is
// read here by one instance of the wasm and played by another in the
// AudioWorklet (worklet.js).

import { Engine } from "./engine.js";
import { Playlist } from "./playlist.js";
import { words } from "./words.js";

const $ = (id) => document.getElementById(id);
const decode = (bytes) => new TextDecoder().decode(bytes);
const encode = (text) => new TextEncoder().encode(text);

const wasm = WebAssembly.compileStreaming(fetch("carve_web_app.wasm"));
const reader = wasm.then((module) => new Engine(module));

let song = null; // the view (web/src/view.rs), with its file's bytes
let opened = 0; // counts songs, to tell the answers about an old one
let state = { beat: 0, playing: false };
let audio = null; // { context, node }, once something has played

const playlist = new Playlist($("playlist"), { onSeek: seek });

function say(message) {
  $("message").textContent = message ?? "";
  $("message").hidden = !message;
}

// ---------------------------------------------------------------- opening

async function open(name, bytes) {
  try {
    const engine = await reader;
    const json = engine.read(bytes);
    if (!json) throw new Error(decode(engine.error()));
    song = { ...JSON.parse(decode(json)), bytes };
  } catch (e) {
    say(words.cannotOpen(name, e.message));
    return;
  }
  opened++;
  document.title = `${song.name || name} – Carve`;
  $("name").textContent = song.name || name;
  $("welcome").hidden = true;
  say(null);
  showProblems();
  playlist.setSong(song);
  show({ beat: 0, playing: false, peaks: [] });
  $("play").disabled = $("start").disabled = false;
  if (audio) sendSong();
}

function showProblems() {
  const silent = [...new Set(song.rows.flatMap((r) => r.problems.map((p) => `${r.name}: ${words.problems[p]}`)))];
  const others = [...new Set(song.otherProblems)].map((p) => words.problems[p]);
  $("problems").hidden = silent.length + others.length === 0;
  $("problems-title").textContent = silent.length ? words.silent : words.effects;
  $("problems-list").replaceChildren(...[...silent, ...others].map((text) => Object.assign(document.createElement("li"), { textContent: text })));
}

// ---------------------------------------------------------------- playing

// Made at the first play: a browser gives no sound before the user asks.
async function startAudio() {
  const context = new AudioContext({ latencyHint: "interactive" });
  await context.audioWorklet.addModule("worklet.js");
  const node = new AudioWorkletNode(context, "carve", {
    numberOfInputs: 0,
    outputChannelCount: [2],
    processorOptions: { module: await wasm },
  });
  node.connect(context.destination);
  node.port.onmessage = ({ data: m }) => {
    if (m.type === "at") show(m);
    else if (m.type === "error") say(words.noAudio(decode(m.message)));
  };
  node.onprocessorerror = () => say(words.noAudio("AudioWorklet"));
  audio = { context, node };
  sendSong();
  if (state.beat > 0) send({ type: "seek", beat: state.beat });
}

const send = (message) => audio.node.port.postMessage(message);

function sendSong() {
  send({ type: "open", id: opened, song: song.bytes, rows: song.rows.map((r) => encode(r.id)), loop: song.loop, end: song.length });
}

let starting = false;
async function togglePlay() {
  if (!song || starting) return;
  starting = true;
  try {
    if (!audio) await startAudio();
    await audio.context.resume();
    send({ type: state.playing ? "stop" : "play" });
  } catch (e) {
    say(words.noAudio(e.message));
  } finally {
    starting = false;
  }
}

function seek(beat) {
  if (!song) return;
  if (audio) send({ type: "seek", beat });
  show({ ...state, beat, peaks: [] });
}

function show({ beat, playing, peaks }) {
  if (playing !== state.playing || !$("play").textContent) {
    $("play").textContent = playing ? "■" : "▶";
    $("play").title = $("play").ariaLabel = playing ? words.stop : words.play;
  }
  state = { beat, playing };
  playlist.setPosition(beat, playing, peaks);
  $("position").textContent = positionText(beat);
}

// Bar.beat, as the app's transport has it, and the tempo there.
function positionText(beat) {
  if (!song) return "";
  let bar = song.bars.findLastIndex((b) => b[0] <= beat + 1e-6);
  if (bar < 0) bar = 0;
  const [at] = song.bars[bar] ?? [0];
  const bpm = song.tempoChanges.findLast((t) => t[0] <= beat)?.[1] ?? song.bpm;
  return `${bar + 1}.${Math.floor(beat - at + 1e-6) + 1}  ${Math.round(bpm * 100) / 100} BPM`;
}

// ---------------------------------------------------------------- controls

$("open-label").textContent = words.open;
$("samples").options[0].textContent = words.samples;
$("start").title = $("start").ariaLabel = words.toStart;
$("welcome").textContent = words.welcome;
show({ beat: 0, playing: false, peaks: [] });

$("file").addEventListener("change", async (e) => {
  const file = e.target.files[0];
  e.target.value = ""; // the same file can be opened again
  if (file) open(file.name, new Uint8Array(await file.arrayBuffer()));
});
$("samples").addEventListener("change", async (e) => {
  const name = e.target.value;
  e.target.selectedIndex = 0;
  e.target.blur(); // the space bar plays again
  const response = await fetch(`songs/${name}`);
  if (!response.ok) return say(words.cannotOpen(name, response.statusText));
  open(name, new Uint8Array(await response.arrayBuffer()));
});
$("play").addEventListener("click", togglePlay);
$("start").addEventListener("click", () => seek(0));
document.addEventListener("keydown", (e) => {
  if (e.target.closest("input, select, textarea") || e.metaKey || e.ctrlKey || e.altKey) return;
  if (e.code === "Space") togglePlay();
  else if (e.code === "Home") seek(0);
  else return;
  e.preventDefault();
});
// The space bar is the transport's even with a button focused.
document.addEventListener("keyup", (e) => {
  if (e.code === "Space" && e.target.closest("button")) e.preventDefault();
});
document.addEventListener("dragover", (e) => e.preventDefault());
document.addEventListener("drop", async (e) => {
  e.preventDefault();
  const file = e.dataTransfer.files[0];
  if (file) open(file.name, new Uint8Array(await file.arrayBuffer()));
});
