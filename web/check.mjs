// Headless check of what the page runs (node check.mjs [wasm]): every sample
// song and tests/everything.carve is opened, saved, opened again as the same
// song, and exported; the song played by the page's own player and worklet
// (www/player.js, www/worklet.js) sounds, moves, stops, seeks, loops, ends and
// goes on through an edit; a file that is no song is refused and leaves the
// open one as it was; a song plays the files it is given, and only those; a
// UTAU voicebank is found in a folder, and its notes are sung beside the song;
// a .ust begins a cover; an SFZ is found with its recordings; a video's rows
// are put in the song, and its MP4 holds what it was given.
import { readFileSync, readdirSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { hits } from "./www/cuts.js";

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

// Chrome refuses a larger one where the knobs' drawings make theirs at once
// (carve-core/web/www/effects.js).
check(readFileSync(wasm).length <= 8 << 20, `the wasm is past the 8 MB a page may make at once: ${readFileSync(wasm).length}`);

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
{
  // Patterns in another order: the same song, and one undo puts them back.
  const order = () => view().rows.find((r) => r.id === row.id).patternOrder, was = order(), added = "check order";
  edit([{ op: "addPattern", generator: row.id, id: added, set: { name: "Another", lengthBeats: 4 } }]);
  check(edit([{ op: "movePattern", generator: row.id, id: added, at: 0 }]) && String(order()) === String([added, ...was]), `a pattern did not move: ${order()}`);
  const moved = reader.file().slice();
  reader.undo();
  check(String(order()) === String([...was, added]), "one undo does not put a pattern back");
  reader.undo();
  check(reader.openDocument(moved) && String(order()) === String([added, ...was]), "saved, the patterns are in another order");
  reader.openDocument(bytes);
}
{
  // Every instrument can take a row's notes, and a copy is another row.
  const rows = () => view().rows, of = (id) => rows().find((r) => r.id === id), notes = (r) => r.clips.length;
  const kinds = JSON.parse(readFileSync(join(here, "src/tables.json"), "utf8")).generators.filter((g) => g.family === "instrument" && g.type !== "plugin").map((g) => g.type);
  for (const kind of kinds) check(edit([{ op: "replaceInstrument", id: row.id, kind }]) && of(row.id).type === kind && notes(of(row.id)) === notes(row), `${kind}: ${decode(reader.error())}`);
  for (const _ of kinds) reader.undo();
  check(JSON.stringify(view()) === JSON.stringify(song), "undone, a row is not as it was");
  for (const r of song.rows) {
    check(edit([{ op: "duplicateGenerator", id: r.id, copy: "copied" }]), `${r.name}: ${decode(reader.error())}`);
    const { id, name, clips, patterns, patternOrder, effects, ...copy } = of("copied"), next = rows()[rows().findIndex((o) => o.id === r.id) + 1];
    check(next.id === "copied" && copy.type === r.type && clips.length === r.clips.length && effects.length === r.effects.length, `${r.name}: the copy is another`);
    check(clips.every((c, i) => c.start === r.clips[i].start && patternOrder.indexOf(c.pattern) === r.patternOrder.indexOf(r.clips[i].pattern)), `${r.name}: the copy plays something else`);
    reader.undo();
  }
}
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
let asked = null; // what the UTAU singers are short of
const player = new Player(module, RATE, (m) => toWorklet.onmessage({ data: m }), (m) => (m.type === "asks" ? (asked = JSON.parse(decode(m.asks))) : errors.push(decode(m.message))));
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
// Past the loop it plays to the song's end, and goes round from there.
send({ type: "seek", beat: song.length - 0.5 });
run(1);
check(at().playing && at().beat >= 4 && at().beat <= 5, `past the loop and the end, it is at ${at().beat}`);

// The export is the same sound as the player's.
const engine = new Engine(module);
engine.start(RATE);
check(engine.open(bytes), "not opened");
const exported = engine.export(RATE);
check(exported && peak(exported) > 0.1 && exported.every(Number.isFinite), "the export is silent or broken");

// A file at another rate is converted far sooner than it plays: it once took
// half as long, by multiply-adds wasm has no instruction for. Ten times what it
// takes is let by, for a slow machine.
{
  const seconds = 4, other = new Engine(module), side = Float32Array.from({ length: 44100 * seconds }, (_, i) => 0.5 * Math.sin(i * 0.05));
  other.start(RATE);
  other.giveFile(encode("Media/b.wav"), { channels: [side, side], rate: 44100 });
  check(other.open(encode('<SONG tempo="120"><GENERATORS><GENERATOR id="g" name="B" type="audio"/></GENERATORS><PLAYLIST><AUDIOCLIP id="c" generatorId="g" relPath="Media/b.wav" start="0" length="4"/></PLAYLIST></SONG>')), "a backing not opened");
  const from = performance.now(), converted = other.export(RATE), took = (performance.now() - from) / 1000;
  check(peak(converted) > 0.1 && took < seconds / 4, `a backing at another rate: ${took.toFixed(2)} s for ${seconds} s of it`);
}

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

// A voicebank, somewhere in a folder, its text half in Shift_JIS.
const { banksIn, bankNamed, readBank } = await import("./www/voicebank.js");
const { sing } = await import("./www/sing.js");
const kana = Uint8Array.of(0x82, 0xa0); // あ
const aOto = Buffer.concat([kana, encode(".wav="), kana, encode(",100,60,-1200,40,20\r\n")]);
const vowel = Float32Array.from({ length: RATE * 3 }, (_, i) => [1, 2, 3, 4, 5].reduce((sum, h) => sum + (0.1 / h) * Math.sin(((i >> 1) * h * 220 * 2 * Math.PI) / RATE), 0));
const bankFiles = [["Banks/声/high/oto.ini", aOto], ["Banks/声/high/あ.wav".normalize("NFD"), new Uint8Array(wav(vowel, RATE))], ["Banks/声/character.txt", encode("name=こえ")], ["Banks/readme.txt", encode("")]].map(([path, bytes]) => ({ path, blob: new Blob([bytes]) }));
check(banksIn(bankFiles).join() === "Banks/声" && bankNamed(bankFiles, "声") === "Banks/声" && bankNamed(bankFiles, "other") === null, `voicebanks: ${banksIn(bankFiles)}`);
check(banksIn(bankFiles.filter((f) => !f.path.includes("character"))).join() === "Banks", "a bank without a character.txt");
const bank = await readBank(bankFiles, "Banks/声");
check(bank.name === "こえ" && JSON.parse(decode(bank.text)).otos[0][1].startsWith("あ.wav=あ"), `a voicebank's text: ${decode(bank.text)}`);
const sungSong = fileSong([[row1("a", "utau", '<SOUNDS><SOUND file="/of somebody/声"/></SOUNDS>').replace("<NOTE", '<NOTE lyric="あ"'), clipOf("a")]]);
check(reader.openDocument(sungSong) && view().rows[0].problems.join() === "files", "a singer does not ask for its voicebank");
media.clear();
for (const [key, found] of await media.matchBanks(view(), bankFiles)) media.addBank(key, found);
check(media.has("/of somebody/声"), "the voicebank is not found by its name");
const sungOpen = { type: "open", song: sungSong, rows: [encode("a")], loop: null, end: 4 };
send({ type: "forget" });
send(sungOpen);
check(asked.length === 0, "a singer without a voicebank asks for notes");
send({ type: "file", ...media.message("/of somebody/声") });
send({ ...sungOpen, type: "update" });
// The recording as a held key plays it, and the note.
check(asked.length === 2 && asked.every((a) => a[2] === "high/あ.wav"), `asked for: ${JSON.stringify(asked)}`);
send({ type: "play" });
check(peak(run(0.3)) === 0, "a note sounds before it is sung");
const singer = new Engine(module);
check((await sing(singer, { name: "x", blob: null, request: encode(asked[0][3]) })).missing, "a recording that is not there is not missed");
for (const [serial, , path, request] of asked) {
  const made = await sing(singer, { name: "x", blob: bank.files.get(path), request: encode(request) });
  check(made.audio && peak(made.audio) > 0.01, `not sung: ${made.error && decode(made.error)}`);
  send({ type: "sung", serial, sung: made });
}
send({ type: "seek", beat: 0 });
check(peak(run(0.6)) > 0.01, "a note sung is silent");
send({ ...sungOpen, type: "update" });
check(asked.length === 0, "a note sung is asked for again");
send({ type: "stop" });

// A cover: a .ust and its backing, begun as the page does, and timed once the
// voicebank it names is here.
const { backingAmong, readUsts, singerName, takesParts, ustOps } = await import("./www/ust.js");
const ustText = "[#SETTING]\nTempo=90\nVoiceDir=C:\\UTAU\\voice\\声\n[#0000]\nLength=480\nLyric=あ\nNoteNum=60\nPreUtterance=70\n[#0001]\nLength=480\nLyric=あ\nNoteNum=62\nPBS=-40\nPBW=240\nFlags=g1\n";
const { parts, unreadable } = await readUsts(reader, [{ path: "short.ust", blob: new Blob([ustText.split("[#0001]")[0]]) }, { path: "x/cover.ust", blob: new Blob([ustText]) }, { path: "no.ust", blob: new Blob(["?"]) }]);
check(parts.map((p) => p.name).join() === "cover,short" && unreadable.join() === "no.ust" && singerName(parts[0].singer) === "声" && parts[0].leftOut.flags === 1, `USTs read: ${JSON.stringify(parts)}`);
const sized = (path, n) => ({ path, blob: new Blob([new Uint8Array(n)]) });
check(backingAmong([sized("song vocal.wav", 9), sized("song.mp3", 8), sized("song off vocal.mp3", 2), sized("readme.txt", 1)]).path === "song off vocal.mp3", "another backing");
reader.openDocument(encode('<SONG tempo="120"><GENERATORS/><PLAYLIST/></SONG>'));
check(takesParts(view()), "an empty song takes no UST");
const { ops, made } = ustOps(view(), { parts, signatures: [] }, (name) => ({ key: `Media/${name}`, text: null }), { props: { relPath: "Media/t.wav" }, seconds: 2 }, "Backing");
check(edit(ops), decode(reader.error()));
const cover = view(), sungRow = cover.rows[0];
check(cover.bpm === 90 && cover.rows.map((r) => r.name).join() === "cover,short,Backing" && cover.rows.every((r) => r.clips.length === 1) && [...wanted(cover).keys()].join() === "Media/声,Media/t.wav", `a cover: ${JSON.stringify(cover.rows.map((r) => [r.name, r.clips.length]))}`);
const written = decode(reader.file());
check(written.includes('kind="pitch"') && !written.includes("singPre"), "a UST's pitch and timing");
check(edit([{ op: "ustTiming", generator: made[0].row, id: made[0].pattern, ...made[0].of, tempos: made[0].tempos, bank: decode(bank.text) }]) && decode(reader.file()).includes('singPre="30"'), `a UST is not timed: ${decode(reader.error())}`);
check(!takesParts(view()), "a song with singers in it gives its tempo up");
// What a video is made of, by what it is, however it is packed.
{
  const { sortMaterials } = await import("./www/materials.js");
  const file = (path, text = "x") => ({ path, blob: new Blob([text]) }), bytes = (text) => encode(text);
  const packed = (path, names) => ({ path, blob: zip(names.map((n) => [n, bytes("x")])) });
  const drawn = ["who/体/a.png", "who/口/a.png", "who/目/a.png"], bank = ["koe/oto.ini", "koe/a.wav", "koe/face.png", "koe/face.psd"];
  const say = (s) => JSON.stringify([s.usts.map((f) => f.path), s.sounds.map((f) => f.path), s.pictures.map((f) => f.path), s.banks.map((b) => b.folder), s.characters.map((c) => c.sources.map((x) => x.name)), s.others]);
  const loose = say(await sortMaterials([file("d/a.ust"), file("d/b.mp3"), file("d/c.png"), ...bank.map((p) => file(`d/${p}`)), packed("d/who.zip", drawn), file("d/.DS_Store"), file("d/note.txt")]));
  check(loose === '[["d/a.ust"],["d/b.mp3"],["d/c.png"],["d/koe"],[["who"]],["note.txt"]]', `materials: ${loose}`);
  const all = zip([["a.ust", bytes("x")], ["c.png", bytes("x")], ...bank.map((n) => [n, bytes("x")]), ["who.zip", new Uint8Array(await zip(drawn.map((n) => [n, bytes("x")])).arrayBuffer())]]);
  const whole = say(await sortMaterials([{ path: "all.zip", blob: all }]));
  check(whole === '[["all/a.ust"],[],["all/c.png"],["all/koe"],[["who"]],[]]', `materials in one zip: ${whole}`);
  const pitches = say(await sortMaterials(["d/a.ust", "d/koe/C4/oto.ini", "d/koe/D4/oto.ini", "d/koe/readme.txt"].map((p) => file(p))));
  check(pitches === '[["d/a.ust"],[],[],["d/koe"],[],[]]', `a voicebank of two pitches: ${pitches}`);
  const parts = say(await sortMaterials(drawn.map((p) => file(p))));
  check(parts === '[[],[],["who/体/a.png"],[],[],["a.png","a.png"]]', `a character unpacked: ${parts}`);
}
// The pen, over the line the singer sings.
const inked = Object.keys(sungRow.patterns)[0], [noteAt, , noteKey] = sungRow.patterns[inked].notes[0];
const lineAt = () => reader.sungLine(sungRow.id, inked, noteAt + 0.3, 1, 1).sung[0];
const pen = (reset) => edit([{ op: "pitch", generator: sungRow.id, pattern: inked, path: [[noteAt + 0.2, noteKey + 3], [noteAt + 0.4, noteKey + 3]], reset }]);
check(pen(false) && lineAt() === noteKey + 3, `a drawn pitch: ${lineAt()}`);
check(pen(true) && Math.abs(lineAt() - reader.sungLine(sungRow.id, inked, noteAt + 0.3, 1, 1).own[0]) < 0.002, `a pitch put back: ${lineAt()}`);
// The same pen on Modelled Voice, and the height it drew kept when UTAU takes the row.
reader.openDocument(bytes);
const modelled = view().rows.find((r) => r.type === "vocal-model"), voiced = Object.keys(modelled.patterns).find((p) => modelled.patterns[p].notes.length), [voicedAt, , voicedKey] = modelled.patterns[voiced].notes[0];
const modelledAt = () => reader.sungLine(modelled.id, voiced, voicedAt + 0.1, 1, 1).sung[0];
check(modelled.sungPitch && edit([{ op: "pitch", generator: modelled.id, pattern: voiced, path: [[voicedAt + 0.05, voicedKey + 3], [voicedAt + 0.15, voicedKey + 3]], reset: false }]) && Math.abs(modelledAt() - voicedKey - 3) < 0.01, `a pitch drawn on Modelled Voice: ${modelledAt()}`);
check(edit([{ op: "replaceInstrument", id: modelled.id, kind: "utau" }]) && Math.abs(modelledAt() - voicedKey - 3) < 0.05, `a drawn pitch, sung by UTAU: ${modelledAt()}`);
// Into a song with more in it, in seconds: a beat at 90 is two at 180.
reader.openDocument(encode('<SONG tempo="180"><GENERATORS><GENERATOR id="a" type="piano"/></GENERATORS><PLAYLIST/></SONG>'));
check(edit(ustOps(view(), { parts: parts.slice(0, 1), signatures: [] }, () => null, null, "Backing").ops) && view().bpm === 180 && Math.abs(view().rows[1].patterns[view().rows[1].patternOrder[0]].notes[1][0] - 2) < 1e-6, "a UST added to a song is not where it was in seconds");

// An OpenUtau project: a row a track, in its time signatures.
const project = await readUsts(reader, [{ path: "two.ustx", blob: new Blob([readFileSync(join(here, "../fuzz/corpus/ustx/two-tracks.ustx"))]) }]);
reader.openDocument(encode('<SONG tempo="120"><GENERATORS/><PLAYLIST/></SONG>'));
check(edit(ustOps(view(), project, () => null, null, "Backing").ops), decode(reader.error()));
const opened = view();
check(opened.bpm === 170 && opened.rows.map((r) => r.name).join() === "lead: main,talk,Backing" && Object.values(opened.rows[0].patterns)[0].notes.length === 2 && Object.values(opened.rows[1].patterns)[0].notes.length === 1, `a project: ${JSON.stringify([opened.bpm, opened.rows.map((r) => r.name)])}`);
check(decode(reader.file()).includes('numerator="3"'), "a project's time signatures");

// Tempo and signature changes, put on a beat, moved and taken off.
reader.openDocument(encode('<SONG tempo="120"><GENERATORS/><PLAYLIST/></SONG>'));
const changes = () => JSON.stringify([view().bpm, view().tempoChanges, view().signatures]);
check(edit([{ op: "tempoAt", at: 8, bpm: 90 }, { op: "tempoAt", at: 8, bpm: 95 }, { op: "signatureAt", at: 8, signature: [3, 4] }, { op: "tempoAt", at: 0, bpm: 130 }]) && changes() === "[130,[[8,95]],[[8,3,4]]]", `changes put: ${changes()}`);
check(view().bars.slice(0, 4).map((b) => b[0]).join() === "0,4,8,11", "the bars of a 3/4");
check(edit([{ op: "tempoAt", at: 12, bpm: 200 }, { op: "moveChange", signature: false, from: 8, to: 12 }]) && changes() === "[130,[[8,95],[12,200]],[[8,3,4]]]", "a change goes onto another");
check(edit([{ op: "moveChange", signature: false, from: 8, to: 5 }, { op: "moveChange", signature: true, from: 8, to: 4 }, { op: "tempoAt", at: 12 }]) && changes() === "[130,[[5,95]],[[4,3,4]]]", `changes moved: ${changes()}`);
check(edit([{ op: "tempoAt", at: 5 }, { op: "signatureAt", at: 4 }, { op: "signatureAt", at: 0 }]) && changes() === "[130,[],[]]", "changes taken off");

// A row carried to another place; it plays the same song.
reader.openDocument(encode('<SONG tempo="120"><GENERATORS><GENERATOR id="a" type="piano"/><GENERATOR id="b" type="piano"/><GENERATOR id="c" type="piano"/></GENERATORS><PLAYLIST/></SONG>'));
const order = () => view().rows.map((r) => r.id).join("");
check(edit([{ op: "moveGenerator", id: "a", at: 1 }]) && order() === "bac" && edit([{ op: "moveGenerator", id: "a", at: 9 }]) && order() === "bca" && edit([{ op: "moveGenerator", id: "c", at: 0 }]) && order() === "cba", `rows moved: ${order()}`);

// Points of what moves a knob: the first makes the lane, each by its place.
const lane = (what) => edit([{ op: "automation", generator: "a", target: "instrument", param: "filterFreq", ...what }]);
const curve = () => JSON.stringify(view().rows.find((r) => r.id === "a").automation);
check(lane({ add: [{ beat: 4, value: 50 }, { beat: 0, value: 20 }] }) && lane({ change: [[0, { beat: 3 }]] }) && lane({ remove: [1] }) && curve() === '[{"param":"filterFreq","points":[[3,50]],"target":"instrument"}]', `automation: ${curve()}`);
check(reader.params("carveCompressor").some(([id, property]) => id === "output gain" && property === "outputDb"), "a plugin's knobs");

// A stroke on a pattern's controller, kept within its range, and rubbed out.
const bent = "bent";
edit([{ op: "addPattern", generator: "a", id: bent, set: { lengthBeats: 4 } }]);
const wheel = (what) => edit([{ op: "curve", generator: "a", pattern: bent, kind: "bend", ...what }]);
const bend = () => JSON.stringify(view().rows.find((r) => r.id === "a").patterns[bent].curves.bend);
check(wheel({ path: [[0, 0], [0.0625, 2]] }) && bend() === "[[0,0],[0.03125,0.5],[0.0625,1]]" && wheel({ path: [[0, 0], [1, 0]], erase: true }) && bend() === undefined, `a curve: ${bend()}`);

// A loop cut at its hits: a click every quarter second over silence.
const clicks = { rate: 8000, channels: [Float32Array.from({ length: 8000 }, (_, i) => (i % 2000 < 200 ? Math.cos(i) * Math.exp((-i % 2000) / 40) : 0))] };
const found = hits(clicks, 0.5);
check(found.length === 4 && found.every((cut, i) => cut <= i / 4 && cut > i / 4 - 0.01), `cuts at the hits: ${found}`);
reader.openDocument(encode('<SONG tempo="120"><GENERATORS><GENERATOR id="k" type="break" breakBars="1"/></GENERATORS><PLAYLIST/></SONG>'));
const cut = (how) => edit([{ op: "break", generator: "k", seconds: 1, cut: how }]);
const broken = () => JSON.stringify([view().rows[0].slices, Object.values(view().rows[0].patterns).map((p) => p.notes.map((n) => [n[0], n[2]]))]);
check(cut({ load: { was: null, bars: 1, starts: [0, 0.5], pattern: null, id: "p", name: "P" } }) && cut({ add: 0.25 }) && cut({ move: [2, 0.75] }) && cut({ remove: 0 }) && broken() === "[[0.25,0.75],[[[1,36],[3,37]]]]", `a break: ${broken()}`);

// The mastering chain is heard only when asked for, and always exported.
const loudest = (sides) => sides.reduce((most, side) => side.reduce((m, v) => Math.max(m, Math.abs(v)), most), 0);
const mastered = new Engine(module);
mastered.start(48000);
const chained = encode('<SONG tempo="120"><GENERATORS><GENERATOR id="g" type="piano"><PATTERNS><PATTERN id="p" lengthBeats="4"><NOTE start="0" length="4" pitch="60" velocity="100"/></PATTERN></PATTERNS></GENERATOR></GENERATORS><PLAYLIST><CLIP id="c" generatorId="g" patternId="p" start="0" length="4"/></PLAYLIST><MASTER><MASTERING><EFFECTS><EFFECT id="e" type="compressor"><PLUGIN type="carveCompressor" outputDb="-24"/></EFFECT></EFFECTS></MASTERING></MASTER></SONG>');
const levelWith = (on) => {
  mastered.mastering(on);
  mastered.open(chained);
  mastered.play();
  let most = 0;
  for (let i = 0; i < 60; i++) most = Math.max(most, loudest(mastered.process(512)));
  return most;
};
const [without, through] = [levelWith(false), levelWith(true)];
levelWith(false);
const inFile = loudest([mastered.export(48000)]);
check(without > 0 && through < without / 4 && inFile < without / 4, `mastering: ${[without, through, inFile]}`);

// An SFZ in a folder of others, its text from Windows, one recording gone.
const { sfzsIn } = await import("./www/sfz.js");
const sfzText = '<control> default_path=Wav\\ label_cc7=Tone set_cc7=20\r\n#include "more.txt"\r\n<region> key=60 sample=TONE.wav tune_oncc7=5\r\n<region> key=61 sample=gone.wav\r\n';
const sfzFiles = [["Lib/B/x.sfz", encode(sfzText)], ["Lib/B/more.txt", encode("<region> key=62 sample=..\\..\\up.wav")], ["Lib/B/Wav/tone.wav", toneFile], ["Lib/up.wav", toneFile], ["Lib/a.sfz", encode("<region> sample=up.wav")]].map(([path, bytes]) => ({ path, blob: new Blob([bytes]) }));
check(sfzsIn(sfzFiles).join() === "Lib/a.sfz,Lib/B/x.sfz", `the instruments of a folder: ${sfzsIn(sfzFiles)}`);
const sfzSong = fileSong([[row1("a", "sfz", '<SOUNDS><SOUND file="C:\\somebody\\x.sfz"/></SOUNDS>'), clipOf("a")]]);
check(reader.openDocument(sfzSong) && view().rows[0].problems.join() === "files", "an SFZ player does not ask for its file");
media.clear();
for (const [key, found] of await media.matchSfz(view(), sfzFiles)) media.addSfz(key, found);
const [[sfzKey, { sfz } = {}] = []] = [...media.held];
check(sfz?.about.regions === 3 && sfz.missing.join() === "Wav/gone.wav" && sfz.samples.map(([name]) => name).join() === "Wav/../../up.wav,Wav/TONE.wav" && sfz.about.controls.join() === "7,Tone,20", `an SFZ read: ${JSON.stringify([sfz?.about, sfz?.missing])}`);
send({ type: "forget" });
send({ type: "open", song: sfzSong, rows: [encode("a")], loop: null, end: 4 });
send({ type: "play" });
run(0.3); // what the song before left
check(peak(run(0.3)) === 0, "an SFZ sounds before it is given");
send({ type: "stop" });
send({ type: "file", ...media.message(sfzKey) });
send({ type: "open", song: sfzSong, rows: [encode("a")], loop: null, end: 4 });
send({ type: "play" });
check(peak(run(0.3)) > 0, "an SFZ is not heard");
send({ type: "stop" });
send({ type: "drop", key: encode(sfzKey) });
send({ type: "open", song: sfzSong, rows: [encode("a")], loop: null, end: 4 });
send({ type: "play" });
run(0.3);
check(peak(run(0.3)) === 0, "an SFZ let go is still heard");
send({ type: "stop" });
// Its text alone is not it.
check((await media.matchSfz({ rows: [] }, sfzFiles)).length === 0 && !(media.clear(), await media.matchSfz(view(), sfzFiles.slice(0, 1))).length, "an SFZ without its recordings is taken for it");

// English, once the dictionary is there.
const english = encode(decode(sungSong).replace('"utau"', '"vocal-model-en"').replace(/<SOUNDS>.*<.SOUNDS>/, "").replace("あ", "hello"));
check(reader.openDocument(english) && view().rows[0].problems.join() === "english", "English is sung without its dictionary");
reader.giveDictionary(readFileSync(join(here, "../assets/voice/en-dict.txt")));
check(reader.openDocument(english) && view().rows[0].problems.length === 0, `English is not sung with its dictionary: ${view().rows[0].problems}`);

// A singer whose voicebank is not here is stood in for, when that is asked.
const alone = new Engine(module);
alone.start(RATE);
check(alone.open(sungSong) && peak(alone.export(RATE)) === 0, "a singer without a voicebank sounds unasked");
alone.standIn(true);
check(alone.open(sungSong) && peak(alone.export(RATE)) > 0.05, "nobody stands in for a singer without a voicebank");

// The video: its rows in the song, the tempo it goes by, and its file.
const { beatAt, secondsAt } = await import("./www/scene.js");
const { aacConfig, mp4 } = await import("./www/mp4.js");
reader.openDocument(sungSong);
check(edit([{ op: "quickVideo", set: { portrait: false, source: "a", lyrics: true, picture: null, colour: "ff102030", text: "x" } }]), decode(reader.error()));
check(view().video?.source === "a" && view().video.portrait === false && view().rows.length === 4 && reader.parts(["a"])[0].notes[0][4] === "あ" && reader.parts(["a"])[0].lines.length > 0, `a video's rows: ${JSON.stringify(view().video)}`);
{
  // The rows of any song: read as the app reads them, from the back to the
  // front, moved as VisualRenderer.cpp moves them.
  const { layersOf, lookOf, motionAt, roundAt, sceneJob, shownAt } = await import("./www/visuals.js");
  const visual = (id, type, props, clips) => `<GENERATOR id="${id}" name="${id}" type="visual-${type}" ${props}/>|${clips}`;
  const rows = [
    visual("words", "text", "", `<VISUALCLIP id="t" generatorId="words" start="4" length="2" visualText="One&#10;Two" visualWeight="400" visualShadow="0.8"/>`),
    visual("pics", "sampler", `quickVideo="background"`, `<VISUALCLIP id="p2" generatorId="pics" start="4" length="4" relPath="Media/a.png" visualFit="fill"/><VISUALCLIP id="p1" generatorId="pics" start="0" length="4" relPath="Media/b.png" visualEffect="strobe"/>`),
    visual("back", "colour", `mute="1"`, `<VISUALCLIP id="c" generatorId="back" start="0" length="8" visualColour="ff102030"/>`),
  ].map((r) => r.split("|"));
  reader.openDocument(encode(`<SONG tempo="120" videoShape="portrait"><GENERATORS>${rows.map((r) => r[0]).join("")}</GENERATORS><PLAYLIST>${rows.map((r) => r[1]).join("")}</PLAYLIST></SONG>`));
  const song = view(), layers = layersOf(song);
  check(song.portrait && layers.map((l) => `${l.content} ${l.drawn}`).join() === "colour false,pictures true,text true", `the layers: ${JSON.stringify(layers)}`);
  const [colour, pictures, text] = layers;
  check(colour.hits[0].look.colour === "ff102030" && text.hits[0].look.text === "One\nTwo" && text.hits[0].look.weight === 400 && text.hits[0].look.position === 0.2 && text.hits[0].look.shadow === 0.8, `their looks: ${JSON.stringify(text.hits)}`);
  // In the order of the song, and past its end where the row is a video's.
  check(pictures.hits.map((h) => [h.key, h.start, h.end, h.look.interval, h.look.fit].join()).join(" ") === "Media/b.png,0,4,1/8,whole Media/a.png,4,72,1/4,fill", `the pictures: ${JSON.stringify(pictures.hits)}`);
  check(shownAt(pictures.hits, 4).length === 1 && shownAt(text.hits, 6).length === 0, "a clip ends where it ends");
  check([...wanted(song)].map(([key, w]) => `${key} ${w.picture}`).join() === "Media/a.png true,Media/b.png true", "the pictures are asked for");
  const job = sceneJob(song, () => [], (key) => key.endsWith("a.png") && "a");
  check(job.portrait && job.pictures.size === 1 && job.tempo.bpm === 120 && structuredClone(job).layers.length === 3, "what a video is drawn from");
  // Somebody in a .ust's video, by the marks the app finds its own by, and gone
  // again. What was put somewhere by hand stays there.
  const { characterIn, characterOps } = await import("./www/ustvideo.js");
  reader.openDocument(sungSong);
  const film = (text) => ({ op: "quickVideo", set: { portrait: true, source: "a", lyrics: true, picture: null, colour: "ff102030", text } });
  const seen = () => view().rows.filter((r) => r.quickVideo).map((r) => `${r.quickVideo} ${r.clips[0].look.visualPosition ?? "-"}`).join();
  check(edit([film("x")]) && edit(characterOps(view(), { hash: "h", path: "", file: "a.psd", name: "a", bytes: 1, size: 0.62, across: 0.5, down: 0.5 })), decode(reader.error()));
  check(seen() === "title 0.075,roll 0.27,portrait -,background -" && characterIn(view()).file === "a.psd", `a character in a video: ${seen()}`);
  check(layersOf(view()).every((l) => l.hits[0].end > view().length + 1), "a character is gone before the sound has died away");
  check(edit([film("y"), { op: "clips", change: [[view().rows.find((r) => r.quickVideo === "roll").clips[0].id, { visualPosition: 0.4 }]] }]) && edit(characterOps(view(), null)) && seen() === "title -,roll 0.4,background -", `a character taken out: ${seen()}`);

  // Made with what is said for it, and changed in one thing: the rest stays.
  const { usualText, videoOps } = await import("./www/ustvideo.js");
  reader.openDocument(sungSong);
  check(edit(videoOps(view(), { colour: "ff102030" }, "a title")) && view().video.text === "a title" && view().video.source === "a" && view().video.portrait, decode(reader.error()));
  check(edit(videoOps(view(), { text: "another" }, "")) && view().video.text === "another" && view().video.colour === "ff102030", `a video changed: ${decode(reader.error())}`);
  check(usualText(view(), "T", { get: () => ({ bank: { name: "N" } }) }).startsWith("T\n"), "the usual title");

  // How high it is sung, and with what (?mode=ust-sing).
  const { backingToggleOps, heightOf, heightOps } = await import("./www/voices.js");
  reader.openDocument(sungSong);
  const singer = () => view().rows.find((r) => r.id === "a");
  check(edit(heightOps(singer(), 3)) && heightOf(singer()) === 3 && edit(heightOps(singer(), -3)) && heightOf(singer()) === 0 && !decode(reader.file()).includes("transpose"), "a singer raised and put back");
  check(!heightOps(singer(), 25).length, "a singer raised out of reach");
  const backed = { rows: [{ id: "x", type: "audio", clips: [{}], mute: true }, { id: "y", type: "audio", clips: [{}], mute: false }, { id: "z", type: "utau", clips: [{}], mute: false }] };
  check(JSON.stringify(backingToggleOps(backed).map((o) => [o.id, o.set.mute])) === '[["x",1],["y",1]]', "a backing silenced");

  // 3/4 for two bars, 7/8 from beat 6: the rounds begin again at each bar line.
  const signatures = [[0, 3, 4], [6, 7, 8]], at = (beat, interval) => {
    const { index, phase } = roundAt(signatures, beat, interval);
    return `${index} ${phase.toFixed(3)}`;
  };
  check([at(2.5, "1/2"), at(3, "1/2"), at(6, "bar"), at(9.25, "1/4"), at(9.5, "1/4")].join() === "1 0.500,2 0.000,2 0.000,9 0.500,10 0.000", `rounds: ${[at(2.5, "1/2"), at(3, "1/2"), at(6, "bar"), at(9.25, "1/4"), at(9.5, "1/4")]}`);
  const moved = (effect, amount, index, phase, seed = 0) => motionAt({ effect, amount }, { index, phase }, seed);
  const near = (a, b) => Math.abs(a - b) < 1e-6;
  check(near(moved("bounce", 0.5, 0, 0.5).y, -90) && near(moved("zoom", 0.5, 0, 0).scale, 1.4) && near(moved("flash", 0.5, 0, 0).flash, 0.65) && near(moved("spin", 0, 1, 0).radians, Math.PI / 2)
    && near(moved("spin", 0.5, 3, 0.25).radians, Math.PI / 2) && moved("strobe", 0.5, 0, 0.5).hidden && !moved("strobe", 0.6, 0, 0.5).hidden && near(moved("wobble", 0.5, 0, 0).radians, 0.225), "the effects move otherwise than the app's");
  const shake = moved("shake", 0.5, 0, 0, 12345);
  check(near(Math.hypot(shake.x, shake.y), 36) && near(moved("shake", 0.5, 0, 0, 12345).x, shake.x), "a shake");
  check(lookOf("roll", { visualLyrics: "0", amount: "7", visualTint: "mauve" }, false).lyrics === false && lookOf("roll", { amount: "7" }, false).amount === 1 && lookOf("roll", { visualTint: "mauve" }, false).tint === "auto", "a look that says nonsense");
}
{
  // GIFs, and the flipbooks that are GIFs, frame by frame (fuzz/corpus/gif).
  const { framesOf, pixelsOf, readGif } = await import("./www/gif.js");
  const { frameAt } = await import("./www/visuals.js");
  const gif = (name) => new Uint8Array(readFileSync(join(dirname(fileURLToPath(import.meta.url)), "../fuzz/corpus/gif", name)));
  const moving = await readGif(gif("animated.gif")), book = await readGif(gif("flipbook-upright.gif"));
  check(moving.width === 8 && moving.height === 6 && !moving.fills && moving.delays.join() === "0.1,0.05" && pixelsOf(moving, 1).length === 8 * 6 * 4, `a GIF: ${JSON.stringify([moving.width, moving.height, moving.delays])}`);
  check(book.width === 360 && book.height === 640 && book.fills && book.frames.length === 2 && !book.delays.length, "a flipbook");
  check((await readGif(gif("frame-bigger-than-canvas.gif"))) === null && (await readGif(new Uint8Array(40))) === null, "a broken GIF");
  const whole = gif("animated.gif"), counted = [...framesOf(whole)].length;
  for (let n = 0; n < whole.length; n++) check([...framesOf(whole.subarray(0, n))].length <= counted, `a GIF cut at ${n}`);
  const three = { frames: [0, 1, 2], delays: [0.1, 0.2, 0.3] }, up = (rate, play, times) => times.map((t) => frameAt(three, { rate, play }, t, t)).join("");
  check(up("source", "loop", [0, 0.11, 0.31, 0.61, 0.75]) === "01201" && up("8fps", "once", [0, 0.13, 9]) === "012" && up("1/4", "pingpong", [0, 1, 2, 3, 4, 5]) === "012101" && up("1/8", "loop", [0.4, 0.5, 1.5]) === "010"
    && frameAt({ ...three, delays: [] }, { rate: "source", play: "loop" }, 0, 1 / 12 + 1e-6) === 1, "the frame of an animation");

  // A sine reads as loud as it is, in its own band, and is gone in time.
  const { BANDS, levelsOf, NEEDED } = await import("./www/spectrum.js");
  const tone = (hz, gain, until = NEEDED) => levelsOf(Float32Array.from({ length: NEEDED }, (_, i) => (i < until ? gain * Math.sin((2 * Math.PI * hz * i) / 48000) : 0)), 48000);
  const band = (hz) => Math.floor((BANDS * Math.log2(hz / 40)) / Math.log2(400)), quiet = tone(1000, 0.01), high = tone(8000, 0.01);
  check(tone(1000, 1)[band(1000)] === 1 && Math.abs(quiet[band(1000)] - 18 / 44) < 0.04 && quiet[band(8000)] === 0 && Math.abs(high[band(8000)] - quiet[band(1000)] - 10.5 / 44) < 0.04, `a sine: ${quiet[band(1000)]}, ${high[band(8000)]}`);
  const fell = tone(1000, 1, NEEDED - 4096 - 1600)[band(1000)];
  check(fell > 0.6 && fell < 0.9 && tone(1000, 0).every((l) => l === 0), `a sine gone quiet: ${fell}`);
}
{
  // Characters: those tests/PortraitTests.cpp has, drawn for it (fuzz/corpus).
  const p = await import("./www/portrait.js"), { inflateSync } = await import("node:zlib");
  const { characterOf, lookOf, sceneJob } = await import("./www/visuals.js"), { charactersIn } = await import("./www/portraits.js");
  const corpus = (name) => new Blob([readFileSync(join(here, "../fuzz/corpus", name))]);
  // The browser's part: a PNG of eight bits a channel.
  const decodePng = async (bytes) => {
    const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.length), [width, height, kind] = [v.getUint32(16), v.getUint32(20), bytes[25]], each = { 2: 3, 6: 4 }[kind], data = [];
    for (let at = 8; at < bytes.length; at += v.getUint32(at) + 12) if (decode(bytes.subarray(at + 4, at + 8)) === "IDAT") data.push(bytes.subarray(at + 8, at + 8 + v.getUint32(at)));
    const raw = inflateSync(Buffer.concat(data)), row = width * each, lines = new Uint8Array(row * height), pixels = new Uint8Array(width * height * 4);
    for (let y = 0; y < height; y++)
      for (let x = 0, filter = raw[y * (row + 1)]; x < row; x++) {
        const [a, b, c] = [x >= each ? lines[y * row + x - each] : 0, y ? lines[(y - 1) * row + x] : 0, x >= each && y ? lines[(y - 1) * row + x - each] : 0];
        const near = [a, b, c].reduce((best, w) => (Math.abs(a + b - c - w) < Math.abs(a + b - c - best) ? w : best));
        lines[y * row + x] = raw[y * (row + 1) + 1 + x] + [0, a, b, (a + b) >> 1, near][filter];
      }
    for (let i = 0; i < width * height; i++) {
      const alpha = each === 4 ? lines[i * 4 + 3] : 255;
      [2, 1, 0].forEach((c, to) => (pixels[i * 4 + to] = (lines[i * each + c] * alpha) / 255 + 0.5));
      pixels[i * 4 + 3] = alpha;
    }
    return { width, height, pixels };
  };
  const openAs = async (name, source) => p.openDrawing(reader.w, corpus(name), source ?? (await p.findPortraits(corpus(name), name))[0], decodePng);
  const named = ({ look, parts }) => [...look.mouths, look.open, look.shut].map((i) => parts[i]?.name ?? "-").join(" ");
  const pixel = (pixels, width, x, y) => [...pixels.subarray((y * width + x) * 4, (y * width + x) * 4 + 4)]; // blue, green, red, alpha

  const psd = await openAs("psd/mouths.psd");
  check(psd.width === 16 && named(psd) === "*あ *い *う *え *お *閉じ *普通 *閉じ" && psd.moving().join() === "4,4,12,14", `a drawing in layers: ${named(psd)} ${psd.moving()}`);
  const figure = p.pictureOf(psd), at = (face, x, y) => pixel(figure.faces[face], 8, x + 2 - 4, y + 2 - 4); // as PortraitTests counts them, from (2, 2)
  check(figure.width === 12 && figure.height === 14 && figure.moving.join() === "2,2,10,12" && at(0, 5, 11)[2] > 200 && at(0, 5, 11)[1] < 80 && at(11, 5, 11)[1] > 200 && at(0, 5, 3)[0] > 200 && at(11, 5, 3)[2] > 200, "a drawing's mouths and eyes");
  for (const name of ["psd/large.psb", "psd/raw.psd", "portrait/layers.zip"]) check(named(await openAs(name)) === named(psd), name);
  const pictures = await openAs("portrait/pictures.zip"), found = await p.findPortraits(corpus("portrait/pictures.zip"), "pictures.zip");
  check(found.length === 1 && found[0].pictures && found[0].name === "子" && named(pictures) === "歌.a 歌.i 歌.u 歌.e 歌.o 歌.0 目パチ.0 目パチ.1", `pictures in folders: ${JSON.stringify(found)} ${named(pictures)}`);
  check(p.pictureOf(pictures).faces.length === 12, "pictures in folders drawn");
  check((await p.findPortraits(new Blob(["hello"]), "not.zip")).length === 0 && (await openAs("psd/mouths.psd", { path: "x.psd" }).catch((e) => e.message)) === "unread", "what is no character");

  // By the names and the shapes.
  // Another layer for a mouth, and what there is to choose from.
  const { layerMenu } = await import("./www/faces.js"), about = { ...psd, isPictures: false }, first = psd.look;
  await psd.wear({ ...first, mouths: first.mouths.with(0, first.mouths[5]) });
  const swapped = p.pictureOf(psd), box = (f) => [...f.faces].map((x) => x.join());
  check(box(swapped)[0] === box(swapped)[5] && box(figure)[0] !== box(figure)[5], "a mouth shown by another layer");
  await psd.wear(first);
  check(box(p.pictureOf(psd)).join("|") === box(figure).join("|"), "and by its own again");
  const chosen = [], menuOf = (d, isPictures) => layerMenu({ ...d, isPictures }, d.look, 0, (part) => chosen.push(part)), listed = menuOf(about, false);
  listed.find((i) => i?.checked).act();
  listed[0].act();
  check(chosen.join() === `${first.mouths[0]},-1` && listed.at(-1).items.length && listed.filter((i) => i?.checked).length === 1 && menuOf(pictures, true).every((i) => !i?.items), "the layers for a mouth");
  check((await p.notesIn(corpus("portrait/pictures.zip"), "pictures.zip")).every((n) => /\.(txt|md|pdf|html?|rtf)$/i.test(n.path)) && (await p.notesIn(corpus("psd/mouths.psd"), "mouths.psd")).length === 0 && p.isPlainNote("a/README.TXT") && !p.isPlainNote("a.html"), "what is written beside a character");

  const parts = [..."むふ ほあー ほー お ω んー".split(" ").map((name) => ({ name, parent: 6, isGroup: false })), { name: "口", parent: -1, isGroup: true }];
  const outlines = [[50, 4, 0.2], [60, 40, 0.8], [20, 18, 0.8], [25, 30, 0.8], [60, 40, 0.8]];
  const guessed = p.guessLayers(parts, parts.map(() => 1), (i) => { const [width, height, filled] = outlines[i] ?? outlines[3]; return { width, height, filled }; });
  check(guessed.look.mouths.join() === "1,2,2,2,3,5" && guessed.look.open === -1, `mouths by their shapes: ${guessed.look.mouths}`);
  check(["*あ:flipx", "ウ", "!Ｅ", "mouth_o", "ああ"].map((n) => p.vowelNamed(p.plainName(n))).join() === "0,2,3,4,-1" && ["閉じ", "半閉じ", "涙閉じ", "- -", "普通"].map(p.shutEyesRank).join() === "0,1,-1,3,-1", "the names of mouths and eyes");

  // Smaller, with its mouths where they were.
  for (const height of [7, 5, 1]) {
    const small = p.shrunkTo(figure, height);
    check(small.height === height && small.faces.length === 12 && small.moving[3] <= height && small.body.length === small.width * height * 4 && pixel(small.body, small.width, 0, 0)[3] === 255, `a figure ${height} tall`);
  }
  check(p.shrunkTo(figure, 100) === figure, "a figure made no larger");

  let blinks = 0, shut = 0, was = false;
  const phases = new Set();
  for (let f = 0; f < 30 * 120; f++) {
    const is = p.isBlinkingAt(f / 30);
    if (is) shut++;
    if (is && !was) phases.add(f % 120), blinks++;
    was = is;
  }
  check(blinks === 30 && shut >= 90 && shut <= 120 && phases.size > 10 && !p.isBlinkingAt(-1), `blinks: ${blinks}, ${shut}`);
  check([0.5, 1, 1.5, 2].map((b) => p.mouthAt([[1, 1.5, 0], [1.5, 2, 3]], b)).join() === "5,0,3,5", "a mouth at a moment");
  const place = (size, across = 0.5, position = 0.5) => p.placeOf({ size, across, position }, figure, [720, 1280]);
  check(place(0.5).y === 640 && place(0.5).height === 640 && place(1.5).y === 0.36 * 1280 && place(1.5).height === 1920 && place(0.5, 0.5, 0.25).y === 320, "where it stands");

  // In a song: only which it is, and what a video is drawn from.
  const props = `portraitHash="ab" portraitPath="c/" portraitFile="c.zip" portraitName="c" portraitBytes="9"`;
  reader.openDocument(sungSong);
  const xml = decode(reader.file()).replace("</GENERATORS>", `<GENERATOR id="who" name="Who" type="visual-portrait"/></GENERATORS>`).replace("</PLAYLIST>", `<VISUALCLIP id="w1" generatorId="who" start="0" length="4" ${props} visualSize="1.5"/><VISUALCLIP id="w2" generatorId="who" start="4" length="4" ${props}/></PLAYLIST>`);
  check(reader.openDocument(encode(xml)), decode(reader.error()));
  const song = view(), job = sceneJob(song, (...of) => reader.parts(...of), () => null, ({ hash }) => hash === "ab" && figure);
  check([...charactersIn(song)].map(([, c]) => `${c.character.file} ${c.character.bytes} ${c.clips}`).join() === "c.zip 9 w1,w2" && characterOf({}) === null, "a song's characters");
  check(job.portraits.size === 2 && job.parts.some((part) => part.mouths.length) && lookOf("portrait", {}, false).size === 0.62 && lookOf("portrait", { visualSize: "1.5" }, false).size === 1.5, "a character in a video");
  // One clip alone, and where it is put.
  const { withOnly } = await import("./www/visuals.js"), { Scene } = await import("./www/scene.js"), { placeProps } = await import("./www/cliplook.js");
  const who = song.rows.find((r) => r.id === "who"), alone = withOnly(song, who, who.clips[1]);
  check(alone.from === 4 && alone.song.rows.length === 1 && alone.song.rows[0].clips.length === 1 && withOnly(song, { ...who, type: "visual-text" }, who.clips[1]).song.rows.length === 2, "a clip alone");
  globalThis.OffscreenCanvas ??= class { getContext() { return {}; } }; // nothing is drawn here
  const scene = new Scene(job), stands = scene.boundsOf("w2");
  // A part silent at first is seen from where it is not.
  const late = new Scene({ ...job, parts: [{ id: "x", heard: true, notes: [[1, 2, 60]], lines: [] }, { id: "y", heard: true, notes: [[260, 261, 60], [262, 263, 60]], lines: [], mouths: [[260, 261, 0]] }], portraits: new Map(), layers: [["roll", "y"], ["roll", ""], ["roll", "none"], ["portrait", ""], ["text", ""]].map(([content, source], i) => ({ content, drawn: true, hits: [{ id: String(i), start: i === 2 ? 1.5 : 0, end: 300, look: { source } }] })) });
  check(["0", "1", "2", "3", "4", "5"].map((id) => late.firstNote(id)).join() === "260,1,1.5,260,,", `the first notes: ${["0", "1", "2", "3", "4", "5"].map((id) => late.firstNote(id))}`);
  check(Math.abs(stands.height - 0.62 * scene.height) < 1 && scene.boundsOf("w1").height > stands.height && scene.boundsOf("none") === null, "where a character is");
  check(JSON.stringify([placeProps(who, { across: 0.5, down: 0.5 }), placeProps({ type: "visual-text" }, { across: 0.2, down: 0.5 })]) === '[{"visualAcross":null,"visualPosition":null},{"visualAcross":0.2,"visualPosition":0.5}]', "a place that goes unsaid");
  const sent = structuredClone(job);
  check(sent.portraits.has(sent.layers.find((l) => l.content === "portrait").hits[0]), "a character sent to the Worker");
}
const tempo = { bpm: 120, changes: [[4, 60], [8, 240]] };
check(secondsAt(tempo, 9) === 6.25 && [0, 1, 2, 5, 6.25, 20].every((s) => Math.abs(secondsAt(tempo, beatAt(tempo, s)) - s) < 1e-9), "beats and seconds do not go there and back");
{
  // 65 pictures, the second and third encoded the other way round.
  const order = Array.from({ length: 65 }, (_, i) => ({ 1: 2, 2: 1 })[i] ?? i);
  const pictures = order.map((frame, i) => ({ data: new Uint8Array(10 + i).fill(i), key: i % 60 === 0, frame })), packets = Array.from({ length: 100 }, (_, i) => new Uint8Array(5 + (i % 3)).fill(100 + i));
  const file = Buffer.concat(mp4({ width: 720, height: 1280, fps: 30, config: Uint8Array.of(1, 100, 0, 31), colour: null, samples: pictures }, { rate: 48000, channels: 2, bitrate: 256000, config: aacConfig(48000, 2), samples: packets, frames: 100000, skip: 2112 }));
  const find = (path, from = 0, to = file.length) => {
    const out = [];
    for (let at = from; at < to; at += file.readUInt32BE(at)) {
      if (file.toString("latin1", at + 4, at + 8) !== path[0]) continue;
      const end = at + file.readUInt32BE(at);
      out.push(...(path.length === 1 ? [file.subarray(at + 8, end)] : find(path.slice(1), at + 8, end)));
    }
    return out;
  };
  const table = (name) => find(["moov", "trak", "mdia", "minf", "stbl", name]);
  // Every sample, found again by what the tables say.
  [pictures.map((x) => x.data), packets].forEach((samples, track) => {
    const [sizes, chunks, per] = ["stsz", "stco", "stsc"].map((name) => table(name)[track]);
    let n = 0, wrong = 0;
    for (let c = 0, run = 0; c < chunks.readUInt32BE(4); c++) {
      if (run + 1 < per.readUInt32BE(4) && per.readUInt32BE(8 + (run + 1) * 12) <= c + 1) run++;
      let at = chunks.readUInt32BE(8 + c * 4);
      for (let k = per.readUInt32BE(12 + run * 12); k > 0; k--, n++) {
        const size = sizes.readUInt32BE(12 + n * 4);
        if (!file.subarray(at, at + size).equals(Buffer.from(samples[n]))) wrong++;
        at += size;
      }
    }
    check(n === samples.length && !wrong, `an MP4's track ${track}: ${n} of ${samples.length} samples, ${wrong} wrong`);
  });
  const shifts = table("ctts")[0], shown = [];
  for (let i = 0, n = 0; i < shifts.readUInt32BE(4); i++) for (let k = shifts.readUInt32BE(8 + i * 8); k > 0; k--, n++) shown.push(n + shifts.readUInt32BE(12 + i * 8) / 512 - 1);
  check(shown.join() === order.join(), `pictures shown in another order: ${shown.slice(0, 5)}`);
  const lists = find(["moov", "trak", "edts", "elst"]);
  check(lists[0].readUInt32BE(12) === 512 && lists[1].readUInt32BE(8) === 100000 && lists[1].readUInt32BE(12) === 2112 && table("stss")[0].readUInt32BE(12) === 61, "an MP4's times");
}

// The playhead is followed until the user scrolls away, and again once the page
// has scrolled to show something else.
{
  const { Follower } = await import("./www/follow.js");
  const scroller = { scrollLeft: 0, clientWidth: 100, scrollWidth: 1000 }, follower = new Follower(scroller);
  const at = (x) => (follower.update(true, x, 0), scroller.scrollLeft);
  check(at(50) === 0 && at(150) === 140, "the playhead was not followed");
  scroller.scrollLeft = 0;
  check(at(160) === 0, "scrolled away by hand, it was pulled back");
  follower.restart();
  check(at(170) === 160, "another pattern shown, the playhead was no longer followed");
}

console.log(failed ? `${failed} failed` : `OK: ${files.length} songs`);
process.exit(failed ? 1 : 0);
