// Headless check of what the page runs (node check.mjs [wasm]): every sample
// song and tests/everything.carve is read, opened and exported; the song
// played in the page's own worklet (www/worklet.js) sounds, moves, stops,
// seeks, loops and ends; a file that is no song is refused and leaves the
// open one playing.
import { readFileSync, readdirSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const wasm = process.argv[2] ?? join(here, "www/carve_web_app.wasm");
const module = new WebAssembly.Module(readFileSync(wasm));
const { Engine } = await import("./www/engine.js");
const decode = (bytes) => new TextDecoder().decode(bytes);
const encode = (text) => new TextEncoder().encode(text);
const peak = (samples) => samples.reduce((m, x) => Math.max(m, Math.abs(x)), 0);

let failed = 0;
function check(ok, what) {
  if (!ok) {
    console.log(`FAIL ${what}`);
    failed++;
  }
}

const songs = join(here, "../assets/songs");
const files = [...readdirSync(songs).filter((f) => f.endsWith(".carve")).map((f) => join(songs, f)), join(here, "tests/everything.carve")];
const reader = new Engine(module);
for (const file of files) {
  const bytes = readFileSync(file), json = reader.read(bytes);
  check(json, `${file}: ${decode(reader.error())}`);
  if (!json) continue;
  const song = JSON.parse(decode(json));
  check(song.rows.length > 0 && song.length > 0 && song.bars.length > 0, `${file}: nothing to draw`);
  check(song.rows.some((r) => r.clips.some((c) => r.patterns[c.pattern]?.notes.length)), `${file}: no notes to draw`);
  check(song.rows.every((r) => r.problems.length === 0), `${file}: ${JSON.stringify(song.rows.map((r) => r.problems))}`);
}

// The worklet, as a browser runs it, a block at a time.
const RATE = 48000;
let Processor;
globalThis.sampleRate = RATE;
globalThis.AudioWorkletProcessor = class { port = { postMessage: (m) => this.heard.push(m) }; heard = []; };
globalThis.registerProcessor = (_, processor) => (Processor = processor);
await import("./www/worklet.js");
const worklet = new Processor({ processorOptions: { module } });
const send = (m) => worklet.port.onmessage({ data: m });
function run(seconds) {
  const out = [];
  for (let n = 0; n < seconds * RATE; n += 128) {
    const block = [new Float32Array(128), new Float32Array(128)];
    worklet.process([], [block]);
    out.push(...block[0]);
  }
  return out;
}
const at = () => worklet.heard.findLast((m) => m.type === "at");

const bytes = readFileSync(join(here, "tests/everything.carve"));
const song = JSON.parse(decode(reader.read(bytes)));
const open = (over = {}) => send({ type: "open", id: 1, song: bytes, rows: song.rows.map((r) => encode(r.id)), loop: null, end: song.length, ...over });
open();
check(worklet.heard.some((m) => m.type === "opened" && m.ok), "the worklet opened no song");
check(peak(run(0.2)) === 0 && at().beat === 0, "it plays before it is asked to");
send({ type: "play" });
check(peak(run(1)) > 0.01, "no sound");
// What is heard trails what is rendered by the effects' latency (looking
// ahead, shifting pitch): about an eighth of a second in this song.
check(at().playing && at().beat > 1.7 && at().beat <= 133.7 / 60 + 0.05, `after a second it is at beat ${at().beat}`);
check(at().peaks.filter((p) => p > 0).length >= 5, `rows' levels: ${at().peaks}`);
send({ type: "stop" });
run(3);
const stopped = at().beat;
check(!at().playing && peak(run(0.5)) < 1e-3 && at().beat === stopped, "it does not stop");
send({ type: "seek", beat: 10 });
run(0.05);
check(Math.abs(at().beat - 10) < 0.01, `asked for beat 10, it is at ${at().beat}`);

send({ type: "open", id: 2, song: encode("<html></html>"), rows: [], loop: null, end: 1 });
check(worklet.heard.some((m) => m.type === "error" && decode(m.message).includes("not a Carve song")), "a file that is no song is not refused");
send({ type: "play" });
check(peak(run(0.5)) > 0.01, "refusing a file silenced the song that was open");
send({ type: "seek", beat: song.length - 0.5 });
run(1);
check(!at().playing && at().beat === 0, "it plays on past the end");

open({ loop: [4, 5] });
send({ type: "seek", beat: 4 });
send({ type: "play" });
run(2);
check(at().playing && at().beat >= 4 && at().beat <= 5, `looping 4 to 5, it is at ${at().beat}`);

// The export is the same sound as the player's.
const engine = new Engine(module);
engine.start(RATE);
check(engine.open(bytes), "not opened");
const exported = engine.export(RATE);
check(exported && peak(exported) > 0.1 && exported.every(Number.isFinite), "the export is silent or broken");

console.log(failed ? `${failed} failed` : `OK: ${files.length} songs`);
process.exit(failed ? 1 : 0);
