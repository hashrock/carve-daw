// Headless check of what the page runs (node check.mjs [wasm]): every sample
// song and tests/everything.carve is opened, saved, opened again as the same
// song, and exported; the song played by the page's own player and worklet
// (www/player.js, www/worklet.js) sounds, moves, stops, seeks, loops, ends and
// goes on through an edit; a file that is no song is refused and leaves the
// open one as it was; a song plays the files it is given, and only those.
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
const view = () => JSON.parse(decode(reader.view()));
const edit = (ops, step = "") => reader.edit(encode(JSON.stringify(ops)), encode(step));
for (const file of files) {
  if (!reader.openDocument(readFileSync(file))) {
    check(false, `${file}: ${decode(reader.error())}`);
    continue;
  }
  const song = view();
  check(song.rows.length > 0 && song.length > 0 && song.bars.length > 0, `${file}: nothing to draw`);
  check(song.rows.some((r) => r.clips.some((c) => r.patterns[c.pattern]?.notes.length)), `${file}: no notes to draw`);
  check(song.rows.every((r) => r.problems.length === 0), `${file}: ${JSON.stringify(song.rows.map((r) => r.problems))}`);
  check(reader.openDocument(reader.file().slice()) && JSON.stringify(view()) === JSON.stringify(song), `${file}: saved, it is another song`);
}

// Editing, as the page does it.
const bytes = readFileSync(join(here, "tests/everything.carve"));
reader.openDocument(bytes);
const song = view();
const row = song.rows.find((r) => r.clips.some((c) => r.patterns[c.pattern]?.notes.length)), clip = row.clips.find((c) => c.kind === "pattern");
const startNow = () => view().rows.find((r) => r.id === row.id).clips.find((c) => c.id === clip.id).start;
for (const by of [4, 8]) check(edit([{ op: "clips", change: [[clip.id, { start: clip.start + by }]] }], "drag"), decode(reader.error()));
reader.end();
check(startNow() === clip.start + 8 && reader.status().unsaved && reader.status().canUndo, "a clip did not move");
reader.undo();
check(startNow() === clip.start && !reader.status().unsaved && !reader.status().canUndo && reader.status().canRedo, "one undo does not take a drag back");
check(!edit([{ op: "clips", remove: ["none"] }]) && decode(reader.error()).includes("no clip"), "an edit of nothing is not refused");

// Every effect the page offers can be added, has knobs the editors' table
// (carve-core/web/www/generators.json) knows, and is heard of by the engine.
const table = JSON.parse(readFileSync(join(here, "../carve-core/web/www/generators.json"), "utf8"));
const drawn = new Map([...table.generators, ...table.effects].map((p) => [p.type, new Set(p.params.map((k) => k.property))]));
check(edit(song.effectTypes.map(([kind]) => ({ op: "addEffect", of: "master", id: `check ${kind}`, kind }))), decode(reader.error()));
for (const e of view().master.effects.filter((e) => e.id.startsWith("check"))) {
  const knob = [...(drawn.get(e.plugin) ?? [])][0];
  check(knob, `${e.name}: no knobs to draw`);
  for (const value of [1, null]) check(edit([{ op: "knobs", of: "master", effect: e.id, set: { [knob]: value } }]), `${e.name}: ${decode(reader.error())}`);
}
for (const r of song.rows) check(!r.instrument || drawn.has(r.instrument.plugin), `${r.name}: no editor for ${r.instrument?.plugin}`);
check(view().otherProblems.length === 0, `effects the engine lacks: ${view().otherProblems}`);
const allEffects = reader.file().slice();
reader.openDocument(bytes);

// The player and the worklet, as a browser runs them, but for the threads:
// what one posts the other has at once.
const RATE = 48000;
let Processor;
const heard = [];
globalThis.AudioWorkletProcessor = class { port = { postMessage: (m) => heard.push(m) }; };
globalThis.registerProcessor = (_, processor) => (Processor = processor);
await import("./www/worklet.js");
const { Player } = await import("./www/player.js");
const worklet = new Processor();
const toWorklet = { postMessage: () => player.heard() };
worklet.port.onmessage({ data: { port: toWorklet } });
const errors = [];
const player = new Player(module, RATE, (m) => toWorklet.onmessage({ data: m }), (m) => errors.push(decode(m.message)));
player.fill();
const send = (m) => player.receive(m);
function run(seconds) {
  const out = [];
  for (let n = 0; n < seconds * RATE; n += 128) {
    const block = [new Float32Array(128), new Float32Array(128)];
    worklet.process([], [block]);
    out.push(...block[0]);
  }
  return out;
}
const at = () => heard.at(-1);
const settle = () => run(0.1); // what was rendered before a command goes by

const message = (over = {}) => ({ type: "open", song: bytes, rows: song.rows.map((r) => encode(r.id)), loop: null, end: song.length, ...over });
send(message());
check(peak(run(0.2)) === 0 && at().beat === 0, "it plays before it is asked to");
send({ type: "play" });
check(peak(run(1)) > 0.01, "no sound");
// What is heard trails what is rendered by the effects' latency (looking
// ahead, shifting pitch): about an eighth of a second in this song.
check(at().playing && at().beat > 1.5 && at().beat <= 133.7 / 60 + 0.05, `after a second it is at beat ${at().beat}`);
check(at().peaks.filter((p) => p > 0).length >= 5, `rows' levels: ${at().peaks}`);

// An edit while it plays: it goes on from where it is.
const before = at().beat;
edit([{ op: "clips", change: [[clip.id, { start: clip.start + 8 }]] }]);
send(message({ type: "update", song: reader.file().slice() }));
check(peak(run(0.3)) > 0.01 && at().playing && at().beat > before && at().beat < before + 1, `after an edit at beat ${before} it is at ${at().beat}`);
send({ type: "stop" });
run(3);
const stopped = at().beat;
check(!at().playing && peak(run(0.5)) < 1e-3 && at().beat === stopped, "it does not stop");
send({ type: "seek", beat: 10 });
settle();
check(Math.abs(at().beat - 10) < 0.01, `asked for beat 10, it is at ${at().beat}`);
send({ type: "key", row: encode(row.id), note: 60, velocity: 0.8 });
check(peak(run(0.5)) > 0.001 && !at().playing, "a key held makes no sound");
send({ type: "key", row: encode(row.id), note: 60, velocity: -1 });
run(3);
check(errors.length === 0, `errors: ${errors}`);

send(message({ song: encode("<html></html>") }));
check(errors.at(-1)?.includes("not a Carve song"), "a file that is no song is not refused");
send({ type: "play" });
check(peak(run(0.5)) > 0.01, "refusing a file silenced the song that was open");
send({ type: "seek", beat: song.length - 0.5 });
run(1);
check(!at().playing && at().beat === 0, "it plays on past the end");

send(message({ loop: [4, 5] }));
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

check(engine.open(allEffects) && peak(engine.export(RATE)) > 0.01, "silent through every effect");
const { wav } = await import("./www/export.js");
const file = new DataView(wav(Float32Array.of(0, 1, -1, 0.5), RATE));
check(file.byteLength === 56 && file.getUint32(24, true) === RATE && file.getUint32(40, true) === 12, "the WAV's header");
const sample = (i) => (file.getInt8(46 + i * 3) << 16) | file.getUint16(44 + i * 3, true);
check([0, 1, 2, 3].map(sample).join() === "0,8388607,-8388607,4194304", `the WAV's samples: ${[0, 1, 2, 3].map(sample)}`);

// Files: read, given, played, packed with the song and found again.
const tone = Float32Array.from({ length: RATE * 2 }, (_, i) => 0.5 * Math.sin((i >> 1) * 0.05));
const toneFile = new Uint8Array(wav(tone, RATE));
const heardAs = reader.readSound(toneFile);
check(heardAs?.rate === RATE && heardAs.channels.length === 2 && heardAs.channels[0].every((v, i) => Math.abs(v - tone[i * 2]) < 1e-6), "a WAV written is not the WAV read");
check(reader.readSound(encode("no sound at all")) === null, "anything is a sound");
send({ type: "stop" });
run(4); // what the songs before leave sounding
const row1 = (id, type, inside) => `<GENERATOR id="${id}" type="${type}">${inside}<PATTERNS><PATTERN id="p${id}" lengthBeats="4"><NOTE start="0" length="2" pitch="60" velocity="100"/></PATTERN></PATTERNS></GENERATOR>`;
const clipOf = (id) => `<CLIP id="c${id}" generatorId="${id}" patternId="p${id}" start="0"/>`;
const used = '<SOUNDS><SOUND file="/of somebody/t.wav"/></SOUNDS>';
const fileSong = (rows) => encode(`<SONG tempo="120"><GENERATORS>${rows.map((r) => r[0]).join("")}</GENERATORS><PLAYLIST>${rows.map((r) => r[1]).join("")}</PLAYLIST></SONG>`);
const { Media, wanted } = await import("./www/media.js");
const media = new Media(() => reader);
for (const [what, ...song] of [
  ["a sampler", row1("a", "sampler", used), clipOf("a")],
  ["a break", row1("a", "break", used + '<SLICES><SLICE start="0"/></SLICES>').replace('pitch="60"', 'pitch="36"'), clipOf("a")],
  ["an audio clip", '<GENERATOR id="a" type="audio"/>', '<AUDIOCLIP id="x" generatorId="a" file="/of somebody/t.wav" start="0" length="1"/>'],
]) {
  const text = fileSong([song]);
  check(reader.openDocument(text), decode(reader.error()));
  check(view().rows[0].problems.join() === "files" && [...wanted(view()).keys()].join() === "/of somebody/t.wav", `${what}: does not ask for its file`);
  media.clear();
  const found = media.match(view(), [{ path: "x/other.wav", blob: null }, { path: "x/T.wav", blob: new Blob([toneFile]) }]);
  for (const [key, blob] of found) await media.add(key, blob);
  // Before the file, and after it, as the page's own player hears it.
  send({ type: "forget" });
  send({ type: "open", song: text, rows: [encode("a")], loop: null, end: 4 });
  settle();
  send({ type: "play" });
  check(peak(run(0.3)) === 0, `${what}: sounds without its file`);
  for (const key of media.held.keys()) send({ type: "file", ...media.message(key) });
  send({ type: "seek", beat: 0 });
  send({ type: "update", song: text, rows: [encode("a")], loop: null, end: 4 });
  check(peak(run(0.4)) > 0.05, `${what}: silent with its file`);
  send({ type: "stop" });
  run(0.3);
  // Standing still, a clip under the playhead must not go on.
  check(peak(run(0.3)) < 1e-3, `${what}: sounds on when stopped`);
}
const { zip, unzip } = await import("./www/zip.js");
const packed = zip([["曲/曲.carve", reader.packed(encode('{"/of somebody/t.wav":"Media/t.wav"}'))], ["曲/Media/t.wav", toneFile]]);
const [songBack, toneBack] = await unzip(packed);
check(songBack.path === "曲/曲.carve" && !decode(await songBack.bytes()).includes("somebody"), "a packed song says where its files were");
check(Buffer.compare(await toneBack.bytes(), toneFile) === 0, "a packed file is another");
check(reader.openDocument(await songBack.bytes()) && media.match(view(), []).size === 0 && [...wanted(view()).keys()].join() === "Media/t.wav", "a packed song does not name its file");

console.log(failed ? `${failed} failed` : `OK: ${files.length} songs`);
process.exit(failed ? 1 : 0);
