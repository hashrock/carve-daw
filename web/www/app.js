// The page: the song being edited (one instance of the wasm, here), what
// shows it (playlist.js, pianoroll.js) and what plays it (player.js in a
// Worker, worklet.js).

import { Choir } from "./choir.js";
import { newId } from "./draw.js";
import { ClipDetails } from "./details.js";
import { Engine } from "./engine.js";
import { Characters, placeOf } from "./faces.js";
import { isFollowing, isHeld } from "./follow.js";
import { Film } from "./film.js";
import { GeneratorPanel, paramsOf } from "./generator.js";
import { Materials, filesIn, isJunk } from "./materials.js";
import { menuAt, toggleMenu } from "./menu.js";
import { Mixer, levelIds } from "./mixer.js";
import { divider, keepLayout, layout } from "./panes.js";
import { PatternRow } from "./patterns.js";
import { PianoRoll } from "./pianoroll.js";
import { Preview, hasVisuals } from "./preview.js";
import { Playlist } from "./playlist.js";
import { setFace } from "./icons.js";
import { Media, isFont, isPicture, isSound, nameOf, wanted } from "./media.js";
import { fileProps, playsFiles, useFile } from "./sounds.js";
import { isBare, sfzsIn } from "./sfz.js";
import { forgetAll, forgetFiles, keep, keepBank, keepFile, keepRecording, keepSfz, kept, keptBanks, keptFiles, keptRecording, keptSfzs } from "./store.js";
import { backingAmong, isUst, readUsts, takesParts, ustOps } from "./ust.js";
import { videoRate } from "./video.js";
import { Portraits, referenceOf } from "./portraits.js";
import { NEEDED } from "./spectrum.js";
import { characterIn, characterOps, usualText, videoOps } from "./ustvideo.js";
import { Voices, singersOf } from "./voices.js";
import { characterOf, contentOf, lookOf, sceneJob } from "./visuals.js";
import { banksIn, plain, readBank, within } from "./voicebank.js";
import { words } from "./words.js";
import { unzip, zip } from "./zip.js";

const $ = (id) => document.getElementById(id);
const decode = (bytes) => new TextDecoder().decode(bytes);
const encode = (text) => new TextEncoder().encode(text);

// How the page was asked for, ?mode=...: "ust-video" makes a video of a .ust
// from what is dropped on it, "ust-sing" has it sung by one voicebank after
// another. Any other is the page for any song.
const mode = new URLSearchParams(location.search).get("mode"), makesVideo = mode === "ust-video", sings = mode === "ust-sing";
const modeWords = makesVideo ? words.ustVideo : sings ? words.ustSing : null;

// Caught here, so a browser that cannot is told so and not left with a page
// that does nothing (an old one has no compileStreaming to call at all).
const wasm = (async () => WebAssembly.compileStreaming(await fetch("carve_web_app.wasm")))();
let engine = null; // holds the document
let notStarted = null; // why there will be none: said in place of all that fails for it

let song = null; // what to draw (web/src/view.rs)
let fileName = "";
let renamed = false; // saved under another name than its own: it goes by its file's
let state = { beat: 0, playing: false };
let looping = layout.loop !== false;
// What it goes round: the range, or all of the song while there is none.
const loopOf = () => song.loop ?? (song.length > 0 ? [0, song.length] : null);
let mastering = false; // heard through the mastering chain
let audio = null; // { context, player, node }, once something has played
let row = null; // the chosen row's id
const media = new Media(() => engine);
const portraits = new Portraits(wasm, {
  changed: () => {
    if (!song) return;
    preview.refresh(song);
    film.refresh();
    playlist.surface.draw();
    showProblems();
    if (!$("details").hidden) showDetails();
  },
  failed: (problem, file) => say(words.portraits[problem] ? words.portraits[problem](file) : words.portraits.unread(file)),
  notKept: (e) => say(words.notKept(e.message)),
});
const patterns = new Map(); // the pattern each row last worked on
let focus = "playlist"; // whose keys the keyboard's are

const host = {
  edit, end, cancel,
  seek,
  looping: () => looping,
  mastering: () => mastering,
  master: () => actions.mastering(),
  // A place in the playlist: a row's knobs are for its name.
  choose: (id, pattern) => {
    choose(id, pattern);
    showKnobs(false);
  },
  patternOf: (r) => (r.patterns[patterns.get(r.id)] ? patterns.get(r.id) : r.patternOrder[0]),
  openPattern: (r) => {
    choose(r.id);
    // What is seen has no pattern: its settings are all there is.
    if (r.family === "visual") return showDetails(true);
    openRoll();
  },
  loop: () => looping || actions.loop(),
  change: openChange,
  words, paramsOf: (r) => paramsOf(r, engine, wasm, media),
  sound, lyric: askLyric,
  sungLine: (...of) => engine.sungLine(...of),
  tool: showPen,
  song: () => song, selected: () => {
    if (playlist.selected.size) showKnobs(false);
    showDetails();
    preview.chose();
  },
  patterns: patternMenu,
  rowMenu,
  media, pick, use, pickBank, pickSfz, useSfz,
  pickPictures: (r, beat) => pick("image/*", true, (files) => placePictures(files, r, beat)),
  newLook,
  isHere: (r, clip) => (contentOf(r) === "pictures" ? !clip.key || media.has(clip.key) : !characterOf(clip.look) || portraits.isKnown(characterOf(clip.look))),
  pickAudio: (r, beat) => pick("audio/*,.wav,.aif,.aiff,.flac,.mp3,.ogg,.m4a", true, (files) => place(files, r, beat)),
  rate: () => audio?.context.sampleRate ?? 48000,
  // A strip's knobs; a bus has no row to choose. They are shown in place of
  // the chosen clips' details.
  openStrip: (of, atEnd) => {
    if (of.generator) choose(of.generator);
    strip = of;
    playlist.selected = new Set();
    showKnobs(true);
    if (atEnd) $("generator-panel").scrollLeft = $("generator-panel").scrollWidth;
  },
};
let strip = null; // whose knobs are shown, when they are
const panels = { edit: $("editor"), mixer: $("mixer-panel") };
const playlist = new Playlist($("playlist"), host);
const roll = new PianoRoll($("roll"), { ...host, seek: seekInPattern, rows: (tall) => keepLayout({ tall }) }, layout.tall);
const characters = new Characters($("faces"), { portraits, song: () => song, edit, pick, say });
const details = new ClipDetails($("details"), {
  edit, end, song: () => song, media, playlist, setPatternLength, relocate, characters, keepPlace,
  job: (alone) => sceneJob(alone, partsOf, (key) => media.get(key)?.picture, (which) => portraits.get(which)),
});
const patternRow = new PatternRow($("pattern-row"), {
  pick: (id) => choose(row, id),
  clone: (id) => addPattern(id),
  rename: (id, name) => edit([{ op: "pattern", generator: row, id, set: { name } }]),
  remove: removePattern,
  // The one shown stays so, though it was only for being the first.
  move: (id, at) => {
    patterns.set(row, chosen().id);
    edit([{ op: "movePattern", generator: row, id, at }]);
  },
});
const generator = new GeneratorPanel($("generator-panel"), host, wasm);
const mixer = new Mixer($("mixer-panel"), host);
const film = new Film($("film-dialog"), {
  song: () => song, title: () => song.name || stem(), job: videoJob, credits: () => portraits.credits(song), ready: () => portraits.ready(), edit, media, words, seek,
  toggle: () => togglePlay(), rate: () => host.rate(), render, stop: stopExport, heard: justHeard,
});
const materials = modeWords ? new Materials($("materials"), {
  words: modeWords, slots: makesVideo ? ["ust", "banks", "backing", "character", "picture"] : ["ust", "banks", "backing"],
  engine: async () => (engine ??= await Engine.made(await wasm)), now: () => song && materialsNow(), pick, characters,
  addCharacter: (name, blob, source) => portraits.add(name, blob, source), make: makesVideo ? makeVideo : makeSung, resume: () => makesVideo && actions.film(), say,
}) : null;
const voices = sings ? new Voices($("voices"), {
  song: () => song, media, chosen: () => row, choose: (id) => choose(id), edit, use: singWith, add: pickBank, lack: () => lackOf(voices.row),
}) : null;
const preview = new Preview($("preview"), {
  job: videoJob, edit, end, write: () => actions.film(), heard: justHeard, isCovered: () => $("film-dialog").open, over: $("upper"), beside: $("details"),
  chosen: () => playlist.chosenClips(), keepPlace,
});

// The last of what was heard, for a spectrum.
const recent = new Float32Array(16384);
function justHeard() {
  if (!audio) return null;
  audio.analyser.getFloatTimeDomainData(recent);
  return { mono: recent.subarray(recent.length - NEEDED), rate: audio.context.sampleRate };
}

// `note`: nothing went wrong; "brief": and it need not stay. `offer`: [what a
// button says, what it does].
let saying = 0;
function say(message, note = false, offer = null) {
  clearTimeout(saying);
  if (notStarted) [message, note] = [notStarted, false];
  // Under a dialog it would not be seen.
  const over = materials?.isOpen ? materials : film.isOpen ? film : null;
  if (over && message) return over.say(message);
  if (note === "brief") saying = setTimeout(() => say(null), 4000);
  $("message").classList.toggle("note", !!note);
  $("message").textContent = message ?? "";
  if (offer && message) $("message").append(Object.assign(document.createElement("button"), { textContent: offer[0], onclick: offer[1] }));
  $("message").hidden = !message;
}

// ---------------------------------------------------------------- the song

// `files`: [{ path, blob }] that came with it; `held`: [[key, blob]] it had
// when last open here, `banks`, its voicebanks, and `sfzs`, [[key, path, files]].
async function open(name, bytes, { unsaved = false, renamed: other = false, files = [], held = [], banks = [], sfzs = [], usts = [] } = {}) {
  try {
    engine ??= await Engine.made(await wasm);
    if (!engine.openDocument(bytes)) throw new Error(decode(engine.error()));
  } catch (e) {
    say(words.cannotOpen(name, e.message));
    return false;
  }
  if (!unsaved) engine.markSaved();
  fileName = name;
  renamed = other;
  neverSaved = unsaved;
  media.clear();
  imported.clear();
  for (const [id, it] of usts) imported.set(id, it);
  if (!held.length && !banks.length && !sfzs.length) await forgetFiles().catch((e) => console.warn("files kept", e));
  await Promise.all(held.map(([key, blob]) => media.add(key, blob).catch((e) => console.warn(key, e))));
  for (const [key, bank] of banks)
    try {
      media.addBank(key, bank);
    } catch (e) {
      console.warn(key, e);
    }
  for (const [key, path, files] of sfzs)
    try {
      media.addSfz(key, await media.readSfz(files, path));
    } catch (e) {
      console.warn(key, e);
    }
  patterns.clear();
  $("welcome").hidden = true;
  say(null);
  refresh(true);
  choose(song.rows.find((r) => r.patternOrder.length)?.id ?? null);
  $("divider").hidden = $("add-track").hidden = false;
  // A phone's height is the playlist's until something is opened.
  if (!opened && innerHeight >= 600 && innerWidth > 700) showPanel("edit");
  showKnobs(false);
  focus = "playlist";
  show({ beat: 0, playing: false, peaks: [] });
  for (const id of ["play", "start", "loop", "save", "export", "copy", "paste", "bpm", ...Object.keys(panels)]) $(id).disabled = false;
  if (audio) sendSong("open");
  if (files.length) await give(files);
  preview.opened(song);
  return true;
}

// Reads the document again, after anything changed it.
function refresh(isNew = false) {
  song = JSON.parse(decode(engine.view()));
  counted.clear();
  // The wasm that draws has none of the files: whether they are here is
  // known here.
  const gone = new Set([...wanted(song)].filter(([key]) => !media.whole(key)).flatMap(([, w]) => [...w.rows]));
  for (const r of song.rows) {
    const english = r.problems.includes("english") || r.sounds.some((s) => media.get(s.key)?.bank?.english);
    r.problems = r.problems.filter((p) => p !== "english" && (p !== "files" || gone.has(r.id)));
    if (english && !dictionary) {
      if (dictionaryFailed) r.problems.push("english");
      else loadDictionary();
    }
    // It plays what it has.
    r.partly = r.type === "utau" || [...r.sounds, ...r.clips].some((s) => media.has(s.key));
  }
  portraits.want(song);
  playlist.setSong(song, isNew);
  // The chosen row was undone or deleted: another is, for the panels to show.
  if (!isNew && row && !song.rows.some((r) => r.id === row)) {
    row = song.rows.at(-1)?.id ?? null;
    strip = row && { generator: row };
    playlist.setRow(row);
    mixer.setRow(row);
    showKnobs(false);
  }
  showPosition();
  showChange();
  showProblems();
  showRow();
  // A bus undone out of the song leaves its row's.
  if (strip && strip !== "master" && !strip.generator && !song[strip.group ? "groups" : "returns"].some((b) => b.id === (strip.group ?? strip.return))) {
    strip = null;
    showKnobs(false);
  }
  generator.show(strip ?? (row && { generator: row }));
  mixer.refresh();
  showDetails();
  showStatus();
  $("film").disabled = !makesVideo && !hasVisuals(song);
  film.refresh();
  if (!isNew) preview.refresh(song);
}

// What English words sound like, read when a song first has some.
let dictionary = null, dictionaryFailed = false, loadingDictionary = null;
function loadDictionary() {
  loadingDictionary ??= (async () => {
    try {
      const response = await fetch("en-dict.txt");
      if (!response.ok) throw new Error(response.statusText);
      dictionary = new Uint8Array(await response.arrayBuffer());
      engine.giveDictionary(dictionary);
      if (audio) send({ type: "dictionary", text: dictionary });
    } catch (e) {
      console.warn("no dictionary", e);
      dictionaryFailed = true;
    }
    heardAnew();
  })();
}

let neverSaved = false; // brought back from the browser, not from a file
const isUnsaved = () => engine.status().unsaved || neverSaved;
function showStatus() {
  const status = engine.status();
  const unsaved = status.unsaved || neverSaved;
  $("undo").disabled = !status.canUndo;
  $("redo").disabled = !status.canRedo;
  const title = (!renamed && song.name) || stem();
  $("name").textContent = title;
  $("name").classList.toggle("unsaved", unsaved);
  $("name").title = unsaved ? words.unsaved(title) : title;
  document.title = `${title}${unsaved ? " *" : ""} – ${modeWords?.title ?? "Carve"}`;
  $("loop").setAttribute("aria-pressed", looping);
  $("mastering").hidden = !mastering;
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
    await keep({ name: fileName, file: engine.file(), unsaved: isUnsaved(), renamed, imported: [...imported] });
  } catch (e) {
    say(words.notKept(e.message));
  }
}

function download(bytes, type, name) {
  const link = Object.assign(document.createElement("a"), { href: URL.createObjectURL(new Blob([bytes], { type })), download: name });
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 10000);
}

const stem = () => fileName.replace(/\.(carve|zip)$/i, "");

// Each file's place in the packed song, as the app gives them
// (SongBundle.cpp): one name apart from another by a number.
function placesFor(keys) {
  const taken = new Set(), places = {};
  for (const key of keys) {
    const name = nameOf(key), dot = name.lastIndexOf("."), cut = dot > 0 ? dot : name.length;
    let free = name;
    for (let n = 2; taken.has(free.toLowerCase()); n++) free = `${name.slice(0, cut)} ${n}${name.slice(cut)}`;
    taken.add(free.toLowerCase());
    places[key] = `Media/${free}`;
  }
  return places;
}

const isPacked = ([, w]) => !w.bank && !w.sfz;

// The song and its files, as a zip's bytes. A voicebank is not packed: it is a
// folder of its maker's, often large, and seldom ours to hand on. An SFZ's
// folder is no other.
async function pack() {
  const keys = [...wanted(song)].filter(isPacked).map(([key]) => key);
  const places = placesFor(keys), folder = safeStem();
  const files = await Promise.all(keys.filter((k) => media.has(k)).map(async (k) => [`${folder}/${places[k]}`, new Uint8Array(await media.get(k).blob.arrayBuffer())]));
  return zip([[`${folder}/${folder}.carve`, engine.packed(encode(JSON.stringify(places)))], ...files]);
}
const safeStem = () => stem().replace(/[/\\:*?"<>|]/g, "_") || "Song";
const sayNotPacked = () => say([...wanted(song)].some((w) => !isPacked(w)) ? words.bankNotPacked : null, true);

// A song that names files by where they are on somebody's disk is saved as it
// came. One with files that have no such place goes with them, as a zip.
async function save() {
  if ([...wanted(song)].some((w) => isPacked(w) && media.has(w[0]) && fileProps(w[0]).relPath)) {
    try {
      download(await pack(), "application/zip", `${safeStem()}.zip`);
      sayNotPacked();
    } catch (e) {
      return say(words.cannotRead(fileName, e.message));
    }
  } else download(engine.file(), "application/octet-stream", `${stem()}.carve`);
  engine.markSaved();
  neverSaved = false;
  showStatus();
  keepSong();
}

// Under another name, which the song then goes by.
function saveAs() {
  $("save-as-name").value = stem();
  $("save-as").returnValue = "";
  $("save-as").showModal();
  $("save-as-name").select();
}
$("save-as").addEventListener("close", () => {
  const name = $("save-as-name").value.trim().replace(/\.carve$/i, "");
  if ($("save-as").returnValue !== "save" || !name) return;
  fileName = `${name}.carve`;
  renamed = true;
  save();
});

// With its files whatever they are, to hand on. Not a save: the song is as
// unsaved afterwards as it was before, as in the app.
async function exportBundle() {
  try {
    download(await pack(), "application/zip", `${safeStem()}.zip`);
    sayNotPacked();
  } catch (e) {
    say(words.cannotExport(e.message));
  }
}

// The song as it is now, as the app exports it: a WAV's bytes, or with `video`
// (film.js) a Blob. Null when it was given up. One at a time.
let exporting = null; // { worker, stop }
function stopExport() {
  exporting?.stop(null);
}
async function render(video = null, progress = () => {}) {
  stopExport();
  const worker = new Worker("export.js", { type: "module" }), module = await wasm;
  try {
    return await new Promise((resolve, reject) => {
      exporting = { worker, stop: resolve };
      worker.onmessage = ({ data }) => {
        if (data.asks) sung("export", data.asks, (m, transfer) => worker.postMessage(m, transfer), () => worker.postMessage({ go: true }));
        else if (data.progress !== undefined) progress(data.progress);
        else if (data.file) resolve(data.file);
        else reject(new Error(typeof data.error === "string" ? data.error : decode(data.error)));
      };
      worker.onerror = (e) => reject(new Error(e.message));
      const rate = audio?.context.sampleRate ?? 44100;
      const files = [...wanted(song).keys()].filter((k) => media.isHeard(k)).map((k) => media.message(k));
      worker.postMessage({ module, song: engine.file(), dictionary, files, rate: video ? videoRate(rate) : rate, video });
    });
  } finally {
    worker.terminate();
    if (exporting?.worker === worker) {
      exporting = null;
      choir?.drop("export");
    }
  }
}

// Pressed again, it is given up.
let writingWav = false;
async function exportWav() {
  if (writingWav) return stopExport();
  writingWav = true;
  setFace($("export"), "exportFile", words.exporting);
  $("export").setAttribute("aria-busy", "true");
  const name = `${stem()}.wav`;
  try {
    const file = await render();
    if (file) {
      download(file, "audio/wav", name);
      if (!mastering && song.master.mastering.some((effect) => effect.enabled)) say(words.exportMastered, true);
    }
  } catch (e) {
    say(words.cannotExport(e.message));
  }
  writingWav = false;
  setFace($("export"), "exportFile", "WAV");
  $("export").removeAttribute("aria-busy");
}

// The notes and mouths a picture is drawn from, once for all that show the song
// as it is.
const counted = new Map();
function partsOf(sources, mouths = false) {
  const key = JSON.stringify([sources, mouths]);
  if (!counted.has(key)) counted.set(key, engine.parts(sources, mouths));
  return counted.get(key);
}

function videoJob() {
  return sceneJob(song, partsOf, (key) => media.get(key)?.picture, (which) => portraits.get(which));
}

// Sung by a stand-in, its voicebank not being here.
const isLacking = (r) => r.type === "utau" && !media.whole(r.sounds[0]?.key) && r.clips.some((c) => r.patterns[c.pattern]?.notes.length);
const lacking = () => song?.rows.find(isLacking) ?? null;

// Asks for the voicebank of one singer after another.
function showLacking() {
  voices?.refresh();
  const r = sings ? null : lacking(); // the band of singers asks there
  $("singer").hidden = !r;
  $("singer-text").textContent = lackOf(r);
}
function lackOf(r) {
  if (!r || !isLacking(r)) return "";
  const key = r.sounds[0]?.key, name = key ? nameOf(key) : null;
  return media.has(key) ? words.singer.again(name) : words.singer.lacking(name);
}

const missingShown = () => !$("missing").hidden;
function showProblems() {
  showLacking();
  const asked = new Set(song.rows.filter(isLacking).map((r) => r.sounds[0]?.key));
  const names = [...new Set([...wanted(song)].filter(([key, w]) => !media.whole(key) && !asked.has(key)).map(([, w]) => w.name).concat(portraits.missing(song).map(({ character }) => character.file || character.name)))];
  $("missing").hidden = !names.length;
  $("missing-text").textContent = words.missing(names.length > 4 ? `${names.slice(0, 3).join(", ")} … (${names.length})` : names.join(", "));
  const silent = [...new Set(song.rows.flatMap((r) => r.problems.filter((p) => p !== "files").map((p) => `${r.name}: ${words.problems[p]}`)))];
  const others = [...new Set(song.otherProblems)].map((p) => words.problems[p]);
  $("problems").hidden = silent.length + others.length === 0;
  $("problems-title").textContent = silent.length ? words.silent : words.effects;
  $("problems-list").replaceChildren(...[...silent, ...others].map((text) => Object.assign(document.createElement("li"), { textContent: text })));
}

// ---------------------------------------------------------------- its files

// Reads a file as the one the song calls `key`, for the page, the player and
// the browser's own copy.
async function hold(key, blob) {
  await media.add(key, blob);
  if (audio && media.isHeard(key)) send({ type: "file", ...media.message(key) });
  keepFile(key, blob).catch((e) => say(words.notKept(e.message)));
}

function holdBank(key, bank) {
  media.addBank(key, bank);
  if (audio) send({ type: "file", ...media.message(key) });
  keepBank(key, bank).catch((e) => say(words.notKept(e.message)));
}

function holdSfz(key, sfz) {
  media.addSfz(key, sfz);
  if (audio) send({ type: "file", ...media.message(key) });
  keepSfz(key, sfz).catch((e) => say(words.notKept(e.message)));
}
const readingSfz = (done, all) => done % 10 === 0 && say(done < all ? words.readingSfz(done, all) : null, true);

// The characters the song misses, among `files`: how many, and the files left.
async function givePortraits(files) {
  const { left, found, ops, several } = await portraits.give(song, files);
  const given = (changes) => {
    if (changes.length) edit(changes);
    else refresh();
    say(words.portraits.kept, "brief");
  };
  if (found) given(ops);
  // Which of the ones in a file it is, asked for one file after another.
  const ask = () => {
    const next = several.shift();
    if (next) characters.which($(missingShown() ? "missing" : "playlist").getBoundingClientRect(), next.sources, (source) => {
      given(next.take(source));
      ask();
    });
  };
  const asks = several.length > 0;
  if (asks) ask();
  return { left, found, several: asks };
}

// Files looked through for the ones the song misses; how many were found.
async function give(files) {
  const characters = await givePortraits(files);
  files = characters.several ? [] : await unpacked(characters.left);
  if (!files.length) return characters.found || Boolean(characters.several);
  const found = [...media.match(song, files)], banks = await media.matchBanks(song, files);
  for (const [key, bank] of banks)
    try {
      holdBank(key, bank);
    } catch (e) {
      say(words.cannotRead(nameOf(key), e.message));
    }
  let unread = null;
  const sfzs = await media.matchSfz(song, files, readingSfz).catch((e) => ((unread = e), []));
  for (const [key, sfz] of sfzs) holdSfz(key, { ...sfz, files });
  timeUsts();
  const results = await Promise.allSettled(found.map(([key, blob]) => hold(key, blob)));
  heardAnew();
  const failed = results.findIndex((r) => r.status === "rejected");
  say(failed >= 0 ? words.cannotRead(nameOf(found[failed][0]), results[failed].reason.message) : unread && words.cannotRead("SFZ", unread.message));
  return characters.found + found.length + banks.length + sfzs.length;
}

// A row's voicebank, from a folder or a zip.
function pickBank(r, asZip) {
  pick(asZip ? ".zip" : "", false, async (files) => {
    try {
      await useBank(r, asZip ? await zipped(files[0]) : files.map((f) => ({ path: f.webkitRelativePath || f.name, blob: f })), files[0].name.replace(/\.zip$/i, ""));
    } catch (e) {
      say(words.cannotRead(files[0].name, e.message));
    }
  }, !asZip);
}
// Its files as they are asked for: they are unpacked one at a time.
const zipped = async (file) => (await unzip(file)).filter((f) => !f.path.startsWith("__MACOSX/")).map((f) => ({ path: f.path, blob: { arrayBuffer: async () => (await f.bytes()).buffer } }));

// `r`: the row that is to sing it, or null for a new one.
async function useBank(r, files, fallback = "UTAU") {
  const folders = banksIn(files);
  // More to choose from, where they are chosen from a band.
  if (sings && r && folders.length > 1) {
    for (const folder of folders.slice(1)) holdBank(`Media/${nameOf(folder)}`, await readBank(files, folder));
    folders.length = 1;
  }
  if (folders.length !== 1) return say(folders.length ? words.manyBanks(folders.map((f) => nameOf(f)).slice(0, 5).join(", ")) : words.noBank);
  const bank = await readBank(files, folders[0]), name = nameOf(folders[0]) || fallback;
  // The one the song already names stays named as it is.
  const own = r?.sounds[0]?.key, key = own && plain(nameOf(own)) === plain(name) ? own : `Media/${name}`;
  holdBank(key, bank);
  say(null);
  if (key === own) {
    timeUsts();
    return heardAnew();
  }
  const id = r?.id ?? newId();
  if (r) edit(singOps(r, key));
  else edit([...newTrack(id, bank.name || name, "utau"), { op: "sounds", generator: id, add: [{ id: newId(), ...fileProps(key), name }] }]);
  choose(id);
}

// `r` sung by the voicebank `key`, which is here, and what its .ust says timed
// for that one: in one edit, to be undone as one.
function singOps(r, key) {
  return [{ op: "sounds", generator: r.id, remove: r.sounds.map((_, i) => i), add: [{ id: newId(), ...fileProps(key), name: nameOf(key) }] }, ...timingOps(r, key)];
}
function timingOps(r, key) {
  const it = imported.get(r.id), text = media.get(key)?.bank?.text;
  if (!it || !text || !r.patterns[it.pattern]) return [];
  it.bank = decode(text);
  return [{ op: "ustTiming", generator: r.id, id: it.pattern, ...it.of, tempos: it.tempos, bank: it.bank }];
}
function singWith(r, key) {
  if (r.sounds[0]?.key !== key) edit(singOps(r, key));
}

// ---------------------------------------------------------------- SFZ instruments

function pickSfz(r, asZip) {
  pick(asZip ? ".zip" : "", false, async (files) => {
    try {
      await useSfz(r, asZip ? await zipped(files[0]) : files.map((f) => ({ path: f.webkitRelativePath || f.name, blob: f })));
    } catch (e) {
      say(words.cannotRead(files[0].name, e.message));
    }
  }, !asZip);
}

// More than this of recordings, and those no row plays any more are let go.
// Undo then asks for their folder again.
const MOST_UNUSED = 256 << 20;
function letGo() {
  const played = wanted(song);
  const unused = [...media.held].filter(([key, { sfz }]) => sfz && !played.has(key));
  for (let over = unused.reduce((sum, [, { sfz }]) => sum + sfz.bytes, 0) - MOST_UNUSED; over > 0; ) {
    const [key, { sfz }] = unused.shift();
    media.held.delete(key);
    if (audio) send({ type: "drop", key: encode(key) });
    over -= sfz.bytes;
  }
}

// `r`: the row that is to play it, or null for a new one. `path`: which of
// the folder's; the first, with the others a menu away.
let choosing = 0;
async function useSfz(r, files, path = sfzsIn(files)[0]) {
  if (!path) return say(words.noSfz);
  const mine = ++choosing;
  let sfz;
  try {
    sfz = await media.readSfz(files, path, readingSfz);
  } catch (e) {
    return say(words.cannotRead(nameOf(path), e.message));
  }
  // Another was chosen while this one was read, or its row is gone.
  if (mine !== choosing || (r && !song.rows.some((other) => other.id === r.id))) return;
  say(null);
  if (isBare(sfz)) return say(words.sfzNeedsFolder);
  const own = r?.sounds[0]?.key, name = nameOf(path);
  const free = (key) => {
    const there = media.get(key)?.sfz;
    return !there || (there.path === path && decode(there.text) === decode(sfz.text));
  };
  // The one the song already names stays named as it is.
  let key = own && plain(nameOf(own)) === plain(name) && !media.has(own) ? own : `Media/${name}`;
  for (let n = 2; !free(key); n++) key = `Media/${sfz.name} ${n}.sfz`;
  holdSfz(key, { ...sfz, files });
  if (key === own) return heardAnew();
  const id = r?.id ?? newId(), ops = [];
  if (!r) ops.push(...newTrack(id, sfz.name, "sfz"));
  ops.push({ op: "sounds", generator: id, remove: (r?.sounds ?? []).map((_, i) => i), add: [{ id: newId(), ...fileProps(key), name: sfz.name }] });
  // One named after its instrument goes by the next one's.
  if (r && (!own || r.name === media.get(own)?.sfz?.name)) ops.push({ op: "generator", id, set: { name: sfz.name } });
  edit(ops);
  letGo();
  choose(id);
}

// ---------------------------------------------------------------- UTAU sequences

const imported = new Map(); // row → what its .ust said, and the voicebank it is timed for

// The .ust among `files`, and the backing there is with them. `anew`: as a
// song of their own, unless this one waits for them.
const BLANK = `<SONG name="" tempo="120"><GENERATORS/><PLAYLIST/></SONG>`;
async function openUsts(files, anew) {
  engine ??= await Engine.made(await wasm);
  const read = await readUsts(engine, files), { parts, unreadable } = read;
  if (!parts.length) return void say(words.cannotOpen(unreadable[0], words.noNotes));
  if (!song || (anew && !takesParts(song))) {
    if (song && isUnsaved() && !confirm(words.loses)) return;
    if (!(await open(`${parts[0].name}.carve`, encode(BLANK)))) return;
  }
  const bankFor = (name) => {
    const here = [...media.held].find(([key, { bank }]) => bank && plain(nameOf(key)) === plain(name));
    return here ? { key: here[0], text: decode(here[1].bank.text) } : { key: `Media/${name}`, text: null };
  };
  const sound = backingAmong(files);
  let backing = null, failed = unreadable[0] && words.cannotOpen(unreadable[0], words.noNotes);
  if (sound && !song.rows.some((r) => r.type === "audio" && r.clips.length))
    try {
      const key = await bring(sound.blob, nameOf(sound.path));
      backing = { props: fileProps(key), seconds: media.get(key).seconds };
    } catch (e) {
      failed = words.cannotRead(nameOf(sound.path), e.message);
    }
  const { ops, made } = ustOps(song, read, bankFor, backing, words.backing);
  edit(ops);
  for (const m of made) imported.set(m.row, { ...m, bank: m.timed ? decode(media.get(song.rows.find((r) => r.id === m.row).sounds[0].key).bank.text) : null });
  choose(made[0].row);
  openRoll();
  const left = parts.reduce((sum, p) => Object.fromEntries(Object.entries(p.leftOut).map(([k, n]) => [k, n + (sum[k] ?? 0)])), {});
  if (failed) say(failed);
  else say(words.ustLeftOut(Object.entries(left).filter(([, n]) => n).map(([k]) => k)), true);
  return true;
}

// What the .ust say of the consonants' timing is against the voicebank's own.
function timeUsts() {
  const ops = [];
  for (const [id, it] of imported) {
    const r = song.rows.find((other) => other.id === id), key = r?.sounds[0]?.key, text = media.get(key)?.bank?.text;
    if (text && decode(text) !== it.bank) ops.push(...timingOps(r, key));
  }
  if (ops.length) edit(ops);
}

// ------------------------------------------------- a video of a .ust (ustvideo.js)

// What the song is made of, as materials.js has it.
function materialsNow() {
  const singers = song.rows.filter((r) => r.type === "utau"), clip = song.rows.find((r) => r.type === "audio" && r.clips.length)?.clips[0], character = characterIn(song);
  const file = (key) => key && { name: nameOf(key), blob: media.get(key)?.blob };
  // Those that sing, and before the rest where there are more to choose from.
  const rest = sings ? [...media.held].filter(([, { bank }]) => bank).map(([key]) => key) : [];
  const banks = [...new Set([...singers.map((r) => r.sounds[0]?.key), ...rest])].filter((key) => media.has(key)).map((key) => ({ name: nameOf(key), bank: media.get(key).bank }));
  return {
    ust: singers.length ? { name: singers.map((r) => r.name).join(", "), singers: singers.map((r) => r.sounds[0]?.key).filter(Boolean).map(nameOf) } : null,
    banks: banks.length ? banks : null, backing: file(clip?.key) || null, picture: file(song.video?.picture) || null,
    character: character && (portraits.characters.get(character.key) ?? character),
  };
}

// The song out of `given`: another when there is a .ust in it, with what the
// one before was made of unless `isFresh`; or this one with only that changed.
// → all it was given, or null when it was not made.
async function makeSong(given, isFresh) {
  const isNew = Boolean(given.ust), was = !isFresh && isNew && song ? materialsNow() : {};
  // What this browser kept from the last visit gives way unasked.
  if (isNew && !isFresh && isUnsaved() && !confirm(words.loses)) return null;
  // A file that is not here cannot be carried over.
  for (const id of ["backing", "picture"]) if (was[id] && !was[id].blob) delete was[id];
  given = { ...was, ...given };
  if (isNew) {
    if (!(await open(`${stemOf(given.ust.name.split(", ")[0])}.carve`, encode(BLANK)))) return null;
    if (!(await openUsts(given.ust.files, false))) return null;
  }
  const ops = [];
  if (given.banks !== undefined) ops.push(...singersOps(given.banks));
  if (given.backing !== undefined) ops.push(...(await backingOps(given.backing)));
  if (ops.length) edit(ops);
  timeUsts();
  return given;
}

// To be heard at once.
async function makeSung(given, isFresh) {
  if (!(await makeSong(given, isFresh))) return false;
  voices.refresh(); // of the voicebanks, one may be here that nobody sings with yet
  if (given.ust)
    // Not waited for: where the sound may not start by itself, that is never.
    wake().then(() => {
      seek(0);
      send({ type: "play" });
    }, (e) => say(words.noAudio(e.message)));
  return true;
}

async function makeVideo(given, isFresh) {
  const isNew = Boolean(given.ust), look = isFresh ? null : song?.video, usual = () => usualText(song, song.name || stem(), media), wasUsual = !isNew && song.video?.text === usual();
  given = await makeSong(given, isFresh);
  if (!given) return false;
  const change = isNew && look ? { portrait: look.portrait, lyrics: look.lyrics, colour: look.colour } : {};
  if (given.picture !== undefined) change.picture = given.picture ? await bring(given.picture.blob, given.picture.name) : "";
  if (wasUsual) change.text = usual();
  edit(videoOps(song, change, usual()));
  if (given.character !== undefined) {
    if (given.character) portraits.usual = given.character;
    const changes = characterOps(song, given.character);
    if (changes.length) edit(changes);
  }
  film.open();
  return true;
}
const stemOf = (name) => name.replace(/\.[^.]*$/, "");

// Each singer's own voicebank by the name the .ust has for it, or else the first.
function singersOps(banks) {
  for (const { name, bank } of banks ?? []) holdBank(`Media/${name}`, bank);
  return song.rows.filter((r) => r.type === "utau").flatMap((r) => {
    const own = r.sounds[0]?.key, remove = r.sounds.map((_, i) => i);
    if (!banks) return remove.length ? [{ op: "sounds", generator: r.id, remove }] : [];
    const { name } = banks.find((b) => own && plain(b.name) === plain(nameOf(own))) ?? banks[0], key = `Media/${name}`;
    return key === own ? [] : singOps(r, key);
  });
}
async function backingOps(backing) {
  const r = song.rows.find((r) => r.type === "audio" && r.clips.length) ?? song.rows.find((r) => r.type === "audio"), id = r?.id ?? newId();
  const key = backing && (await bring(backing.blob, backing.name));
  return [
    ...(!r && key ? [{ op: "addGenerator", id, name: words.backing, kind: "audio" }] : []),
    { op: "clips", remove: r?.clips.map((c) => c.id) ?? [], add: key ? [{ id: newId(), generatorId: id, ...fileProps(key), start: 0, length: media.get(key).seconds }] : [] },
  ];
}

// ------------------------------------------------------ what UTAU singers sing

let choir = null;
// Has `asks` (web/src/singer.rs) sung for the player or an export: `to` it
// each, then `done`.
async function sung(who, asks, to, done) {
  asks = JSON.parse(decode(asks));
  if (!choir && !asks.length) return done?.();
  choir ??= new Choir(await wasm, recording, () => {
    const left = choir.left("player");
    $("singing").textContent = left ? words.singing(left) : "";
  });
  choir.want(who, asks.map((a) => [...a, media.get(a[1])?.bank?.version]), (serial, made) => to({ type: "sung", serial, sung: made }, [made.audio.buffer]), done);
}

const keptAlready = new WeakMap(); // bank → the recordings written down
async function recording(key, path) {
  path = plain(path);
  const bank = media.get(key)?.bank, own = bank?.files?.get(path);
  if (!own) {
    const blob = await keptRecording(key, path);
    if (!blob && bank && !bank.files && !bank.short) {
      // A note it had not sung before: the folder is needed again.
      bank.short = true;
      refresh();
    }
    return blob;
  }
  const blob = own instanceof Blob ? own : new Blob([await own.arrayBuffer()]);
  if (!keptAlready.has(bank)) keptAlready.set(bank, new Set());
  if (!keptAlready.get(bank).has(path)) {
    keptAlready.get(bank).add(path);
    keepRecording(key, path, blob).catch((e) => console.warn("not kept", path, e));
  }
  return blob;
}

// The song has not changed, but what it sounds like has.
function heardAnew() {
  refresh();
  if (audio) sendSong("update");
}

// A new file's name in the song: its place in the packed one.
async function bring(blob, name) {
  const taken = new Set([...wanted(song).keys(), ...media.held.keys()].map((k) => k.toLowerCase()));
  const dot = name.lastIndexOf("."), cut = dot > 0 ? dot : name.length;
  let key = `Media/${name}`;
  for (let n = 2; taken.has(key.toLowerCase()); n++) key = `Media/${name.slice(0, cut)} ${n}${name.slice(cut)}`;
  await hold(key, blob);
  return key;
}

async function bringEach(files, act) {
  for (const file of files)
    try {
      act(await bring(file, file.name), file.name);
    } catch (e) {
      say(words.cannotRead(file.name, e.message));
    }
}

// Files for a row's instrument. One that takes one takes the first.
async function use(r, files, index) {
  await bringEach(r.type === "drum-sampler" && index === undefined ? files : files.slice(0, 1), (key, name) => {
    const now = song.rows.find((other) => other.id === r.id);
    if (!now) return;
    const id = newId(), was = media.get(now.sounds[0]?.key)?.seconds ?? null;
    edit(useFile(now, key, name, media.get(key), song, index, { was, pattern: host.patternOf(now) ?? null, id, name: nextName(now) }));
    // One made to play a break.
    if (song.rows.find((other) => other.id === r.id)?.patterns[id]) choose(r.id, id);
  });
}

// Sounds as clips, one after another from `beat`: on an audio row, or on a
// new one.
async function place(files, r, beat) {
  const step = newId(), ops = [];
  let id = r?.family === "audio" && r.type === "audio" ? r.id : null, at = beat;
  await bringEach(files, (key, name) => {
    if (!id) {
      id = newId();
      ops.push({ op: "addGenerator", id, name: name.replace(/\.[^.]*$/, ""), kind: "audio" });
    }
    const clip = newId(), { seconds } = media.get(key);
    ops.push({ op: "clips", add: [{ id: clip, generatorId: id, ...fileProps(key), start: at, length: seconds }] });
    edit(ops, step);
    const placed = song.rows.find((other) => other.id === id)?.clips.find((c) => c.id === clip);
    if (placed) at = playlist.barAfter(placed.start + placed.length);
  });
  end();
  if (id) choose(id);
}

// Pictures as clips of a bar each, one after another from `beat`, on a visual
// row that shows them or on a new one; past what the row already holds, and all
// of them chosen (PlaylistComponent::dropPictures).
async function placePictures(files, r, beat) {
  const step = newId(), ops = [], made = [];
  let id = r && contentOf(r) === "pictures" ? r.id : null, at = beat;
  await bringEach(files, (key) => {
    const now = song.rows.find((other) => other.id === id), long = playlist.barLengthAt(at);
    if (!now) {
      id = newId();
      ops.push({ op: "addGenerator", id, name: "Video", kind: "visual-sampler" });
    } else while (!playlist.isRoom(now, at, long)) at += playlist.fineStep;
    made.push(newId());
    ops.push({ op: "clips", add: [{ id: made.at(-1), generatorId: id, ...fileProps(key), start: at, length: long }] });
    at += long;
    edit(ops, step);
  });
  if (!made.length) return;
  end();
  choose(id);
  playlist.selected = new Set(made);
  playlist.reveal(id);
}

let picked = null;
function pick(accept, multiple, done, folder = false) {
  picked = done;
  Object.assign($("pick"), { accept, multiple, webkitdirectory: folder, value: "" });
  $("pick").click();
}
$("pick").addEventListener("change", (e) => {
  const files = [...e.target.files];
  if (files.length) picked?.(files);
});

// What was dropped, folders looked into.
async function dropped(transfer) {
  const out = [];
  const walk = async (entry, path) => {
    if (entry.isFile) out.push({ path: path + entry.name, blob: await new Promise((yes, no) => entry.file(yes, no)) });
    else {
      const reader = entry.createReader();
      // It hands out a hundred at a time.
      for (let some; (some = await new Promise((yes, no) => reader.readEntries(yes, no))).length; ) for (const e of some) await walk(e, `${path}${entry.name}/`);
    }
  };
  const entries = [...(transfer.items ?? [])].map((i) => i.webkitGetAsEntry?.()).filter(Boolean);
  if (!entries.length) return [...transfer.files].map((f) => ({ path: f.name, blob: f }));
  for (const entry of entries) await walk(entry, "");
  return out;
}

async function takeDrop(e) {
  const where = song && e.target.closest?.("#playlist") ? playlist.dropAt(e) : null;
  try {
    await take(await dropped(e.dataTransfer), { where });
  } catch (error) {
    say(words.cannotRead("", error.message));
  }
}

const listOf = (files) => [...files].map((f) => ({ path: f.webkitRelativePath || f.name, blob: f }));

// A zip's files; null for a song's.
async function inside(file) {
  const packed = await filesIn(file);
  return packed.some((f) => /\.carve$/i.test(f.path)) ? null : packed;
}

// The same files with what is in their zips in place of those.
const unpacked = async (files) => (await Promise.all(files.map(async (f) => (/\.zip$/i.test(f.path) ? ((await inside(f)) ?? []) : [f])))).flat();

// Files, dropped or picked, in any order and in or out of zips: a song, a .ust
// with or without its backing, a voicebank, what the song misses, sounds, a
// picture. `where`: the row and the beat they were dropped at. `anew`: a .ust
// is a song of its own.
async function take(files, { where = null, anew = false } = {}) {
  let brought = 0;
  // Before zips are opened: a character's is kept whole.
  if (song && !files.some((f) => /\.carve$/i.test(f.path))) {
    const { left, found, several } = await givePortraits(files);
    if (several || (found && !left.length)) return;
    [files, brought] = [left, found];
  }
  const found = [];
  for (const file of files) {
    if (/\.carve$/i.test(file.path)) return openFile(file.blob, files.filter((f) => f !== file));
    if (!/\.zip$/i.test(file.path)) {
      if (!isJunk(file.path)) found.push(file);
      continue;
    }
    try {
      const packed = await inside(file);
      if (!packed) return openFile(file.blob, files.filter((f) => f !== file));
      found.push(...packed);
    } catch (e) {
      return say(words.cannotOpen(nameOf(file.path), e.message));
    }
  }
  const banks = banksIn(found), loose = found.filter((f) => !banks.some((folder) => within(folder, f.path)));
  const sounds = loose.filter((f) => isSound(f.path)), pictures = loose.filter((f) => isPicture(f.path)), beat = where?.beat ?? 0;
  const placeSeen = async () => placePictures(await Promise.all(pictures.map(async (f) => new File([await f.blob.arrayBuffer()], nameOf(f.path)))), where?.row, where?.fine ?? 0);

  if (loose.some((f) => isUst(f.path))) {
    if (!(await openUsts(loose, anew))) return;
    if (banks.length && lacking()) await useBank(lacking(), found);
    return pictures.length ? placeSeen() : undefined;
  }
  if (!song) {
    if (banks.length > 1) return useBank(null, found);
    // A song of its own for whatever it is.
    if (!banks.length && !sfzsIn(found).length && !sounds.length && !pictures.length) return say(words.cannotOpen(nameOf(files[0].path), words.noSong));
    const name = sounds.length && !sfzsIn(found).length ? nameOf(sounds[0].path).replace(/\.[^.]*$/, "") : words.untitled;
    if (!(await open(`${name}.carve`, encode(BLANK)))) return;
  } else if (await give(found)) return;
  if (banks.length) {
    const chosenRow = song.rows.find((r) => r.id === row && r.voice);
    return useBank(where?.row?.voice ? where.row : (lacking() ?? (anew ? chosenRow : null) ?? voices?.row ?? null), found);
  }
  if (sfzsIn(found).length) {
    const r = where?.row ?? (anew ? song.rows.find((other) => other.id === row) : null);
    return useSfz(r?.type === "sfz" ? r : null, found);
  }
  const r = where?.row;
  if (r && playsFiles(r.type)) {
    const fit = loose.filter((f) => (r.type === "soundfont" ? isFont : isSound)(f.path)).map((f) => f.blob);
    if (fit.length) return use(r, fit);
  }
  // A backing goes where a .ust left room for it.
  if (sounds.length) await place(sounds.map((f) => f.blob), r ?? song.rows.find((other) => other.type === "audio" && !other.clips.length), beat);
  if (pictures.length) await placeSeen();
  if (!sounds.length && !pictures.length && !brought) say(files.some((f) => /\.zip$/i.test(f.path)) ? words.cannotOpen(nameOf(files[0].path), words.noSongInZip) : words.noneMatched);
}

// ---------------------------------------------------------------- tracks

// What a new one can be: the app's names and order, and for the instruments
// the menu each is in, the name it gave rows before, and whether it is empty
// at first and opens to be filled (GeneratorController.cpp).
const TRACKS = [
  ["internal-synth", "Slate Synth", "keys", "Slate"], ["wavetable", "Wavetable Synth", "keys", "Wavetable"], ["piano", "Modelled Piano", "keys", "Piano"],
  ["electric-bass", "Electric Bass", "keys", "Bass"], ["bass-model", "Modelled Bass", "keys", "Bass Model"],
  ["drum-synth", "Drum Synth", "drums", "Drums"], ["acoustic-drums", "Acoustic Drums", "drums", "Drums"], ["drum-sampler", "Drum Sampler", "drums", "Drum Kit"],
  ["gabber-kick", "Kick Designer", "drums", "Gabber Kick", true],
  ["vocal-model", "Modelled Voice (JP)", "voice", "Vocal"], ["vocal-model-en", "Modelled Voice (EN)", "voice", "Vocal EN"], ["utau", "UTAU Singer", "voice", "Singer", true],
  ["sampler", "Sampler", "sampler", "Sampler", true], ["sfz", "SFZ Player", "sampler", "SFZ", true], ["soundfont", "SF2 Player", "sampler", "SF2", true], ["break", "Break Slicer", "sampler", "Break", true],
  ["visual-sampler", "Video track"], ["visual-piano-roll", "Piano Roll"], ["visual-spectrum", "Spectrum"], ["visual-text", "Text"], ["visual-colour", "Solid Colour"], ["visual-portrait", "Character"],
  ["audio", "Audio"],
];
const isSeen = (kind) => kind.startsWith("visual-");
// Its first pattern is on the playlist too, at bar 1, so what is drawn there is
// heard at once (GeneratorController::addGenerator).
function newTrack(id, name, kind) {
  const ops = [{ op: "addGenerator", id, name, kind }], pattern = newId();
  if (kind === "audio") return ops;
  return [
    ...ops,
    { op: "addPattern", generator: id, id: pattern, set: { name: `${name.slice(0, 2)}1`, lengthBeats: barLength() } },
    { op: "clips", add: [{ id: newId(), generatorId: id, patternId: pattern, start: 0 }] },
  ];
}
function addTrack(kind) {
  const [, name] = TRACKS.find(([type]) => type === kind);
  const taken = new Set(song.rows.map((r) => r.name));
  let n = 1;
  while (taken.has(`${name} ${n}`)) n++;
  const id = newId();
  if (isSeen(kind)) return addVisual(id, `${name} ${n}`, kind);
  edit(newTrack(id, `${name} ${n}`, kind));
  host.openStrip({ generator: id });
  $("playlist").scrollTop = $("playlist").scrollHeight;
}

// A row's menu (GeneratorController::buildGeneratorMenu), but for what there
// is none of here: web/README.md.
function rowMenu({ id }, at) {
  choose(id);
  const r = song.rows.find((r) => r.id === id), w = words.rowMenu;
  const groups = Object.entries(w.groups).map(([group, text]) => {
    const items = TRACKS.filter((t) => t[2] === group).map(([type, text]) => ({ text, checked: type === r.type, act: () => replaceInstrument(id, type) }));
    return { text, items, checked: items.some((i) => i.checked) };
  });
  menuAt(at, [
    { text: w.rename, act: () => renameRow(id) },
    { text: w.duplicate, act: () => duplicateRow(id) },
    ...(r.type === "utau" ? [{ text: w.bank, items: [{ text: words.singer.folder, act: () => pickBank(r, false) }, { text: words.singer.zip, act: () => pickBank(r, true) }] }] : []),
    ...(r.family === "instrument" ? [{ text: w.replace, items: groups }] : []),
    null,
    { text: w.remove, act: () => edit([{ op: "removeGenerator", id }]) },
  ]);
}

function renameRow(id) {
  playlist.reveal(id);
  renaming = id;
  placeRename();
  const { name } = song.rows.find((r) => r.id === id);
  typeOver($("row-rename"), name, (typed) => typed && typed !== name && song.rows.some((r) => r.id === id) && edit([{ op: "generator", id, set: { name: typed } }]));
}
let renaming = null;
function placeRename() {
  if (!song?.rows.some((r) => r.id === renaming)) return;
  const { x, y, width, height } = playlist.nameBox(renaming);
  Object.assign($("row-rename").style, { left: `${x}px`, top: `${y}px`, width: `${width}px`, height: `${height}px` });
}
$("playlist").addEventListener("scroll", placeRename);
addEventListener("resize", placeRename);

// The copy is chosen, on the pattern its source was showing.
function duplicateRow(id) {
  const copy = newId(), r = song.rows.find((r) => r.id === id), shown = r.patternOrder.indexOf(host.patternOf(r));
  edit([{ op: "duplicateGenerator", id, copy }]);
  const made = song.rows.find((r) => r.id === copy);
  if (!made) return;
  choose(copy, made.patternOrder[shown]);
  playlist.reveal(copy);
}

// Everything but what plays the notes stays. A name the app gave goes with the
// instrument it named: "Modelled Piano 3" (replaceInstrumentNow). A singer
// takes a voicebank there is here already, if it sings what was written.
function replaceInstrument(id, kind) {
  const r = song.rows.find((r) => r.id === id), of = (type) => TRACKS.find((t) => t[0] === type), [, name, , , isEmpty] = of(kind);
  if (kind === r.type) return;
  const given = (of(r.type) ?? []).filter((_, i) => i === 1 || i === 3).find((stem) => /^ \d+$/.test(r.name.slice(stem.length)) && r.name.startsWith(stem));
  const ops = [{ op: "replaceInstrument", id, kind }];
  if (given) ops.push({ op: "generator", id, set: { name: name + r.name.slice(given.length) } });
  const bank = kind === "utau" && [...media.held].findLast(([, { bank }]) => bank && (!r.sings || !!bank.english === (r.type === "vocal-model-en")));
  if (bank) ops.push({ op: "sounds", generator: id, add: [{ id: newId(), ...fileProps(bank[0]), name: nameOf(bank[0]) }] });
  imported.delete(id); // its .ust was for the singer it had
  edit(ops);
  if (isEmpty && !bank) host.openStrip({ generator: id });
  else choose(id);
}

// What a clip drawn from the song says when it is made: words to be seen at
// all, and the character last chosen, where it was put
// (GeneratorController::addOverlayClip).
function newLook({ type }) {
  if (type === "visual-text") return { visualText: words.visual.words };
  const usual = type === "visual-portrait" ? portraits.usual : null;
  return usual ? Object.fromEntries(Object.entries({ ...referenceOf(usual), ...placeOf(usual) }).filter(([, v]) => v !== null)) : {};
}

// A row for the picture (GeneratorController::addGenerator). What is drawn from
// the song goes in front of the pictures, a character behind the notes and the
// words, and has a clip to begin with: words a bar, the others all the way
// through.
function addVisual(id, name, kind) {
  const content = contentOf({ type: kind }), behind = ["pictures", "colour", "portrait"];
  const at = song.rows.findIndex((r) => contentOf(r) && (content !== "portrait" || behind.includes(contentOf(r))));
  const ops = [{ op: "addGenerator", id, name, kind, ...(at >= 0 && content !== "pictures" && content !== "colour" && { at }) }], clip = newId();
  if (content !== "pictures") {
    const start = content === "text" ? playlist.barStartAt(state.beat) : 0;
    ops.push({ op: "clips", add: [{ ...newLook({ type: kind }), id: clip, generatorId: id, start, length: content === "text" ? playlist.barLengthAt(start) : Math.max(4 * barLength(), song.length) }] });
  }
  edit(ops);
  choose(id);
  showKnobs(false);
  if (content !== "pictures") playlist.selected = new Set([clip]);
  playlist.reveal(id);
  playlist.surface.draw();
}

// Where a character is put goes for its next song too.
function keepPlace(clip) {
  const now = song.rows.flatMap((r) => r.clips).find((c) => c.id === clip.id), character = now && characterOf(now.look);
  if (!character) return;
  const { size, across, position: down } = lookOf("portrait", now.look, song.portrait);
  portraits.set(character.key, { size, across, down });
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
  voices?.refresh();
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
  // Audio and pictures have none.
  const has = now !== null && now.row.family === "instrument";
  $("new-pattern").hidden = !has;
  patternRow.show(has ? now.row : null, now?.id);
  for (const id of ["new-pattern", "shorter", "longer"]) $(id).disabled = !has || (id !== "new-pattern" && !pattern);
  $("bars").textContent = pattern ? words.bars(Math.round((pattern.length / barLength()) * 100) / 100) : "";
  roll.show(now?.row ?? null, now?.index ?? 0, now?.id, barLength());
  showPen();
  followRow();
}

// The pitch pen, for the rows whose pitch it draws.
function showPen() {
  $("pen").hidden = !roll.hasLine();
  $("unpen").hidden = !roll.pen;
  $("pen").setAttribute("aria-pressed", roll.pen !== null);
  $("unpen").setAttribute("aria-pressed", roll.pen === "reset");
}

// One at a time under the playlist, or none.
let opened = null, before = null; // what is open; what the mixer took the place of
function showPanel(name) {
  if (name === "mixer" && opened !== "mixer") before = opened;
  opened = name;
  layPanels();
  focus = isUp("edit") ? "roll" : "playlist";
  if (name === "edit") {
    roll.id = null; // finds its notes again at its new size
    showRow();
    showPosition();
  } else if (name) mixer.refresh();
}
divider($("divider"), $("knobs"), { isOpen: () => isUp("mixer") || isUp("edit"), open: openRoll, close: () => showPanel(null) });

// The piano roll is not there beside a row's knobs, nor for a row that is seen,
// which has no notes, and comes back once they have gone.
let isAway = false; // for a row that is seen
function isUp(name) {
  return opened === name && !(name === "edit" && (isAway || document.body.classList.contains("knobs")));
}
// Not under a press, nor under a double click's second one: the playlist gets
// another height by it.
let following = 0;
function followRow(now = false) {
  clearTimeout(following);
  const away = song?.rows.find((r) => r.id === row)?.family === "visual";
  if (away === isAway) return;
  if (!now) return void (following = setTimeout(() => followRow(!isHeld()), CLICKS_MS));
  const slides = opened === "edit" && !document.body.classList.contains("knobs");
  if (slides) readyToSlide();
  isAway = away;
  if (!slides) return layPanels();
  $("editor").classList.toggle("aside", away);
  if (away && focus === "roll") focus = "playlist";
  if (!away) {
    showRow();
    showPosition();
  }
  slid(() => playlist.reveal(row));
}
function layPanels() {
  for (const [id, panel] of Object.entries(panels)) {
    panel.hidden = !isUp(id);
    $(id).setAttribute("aria-pressed", isUp(id));
  }
  $("edit").disabled = !song || isAway;
  $("editor").classList.toggle("aside", opened === "edit" && !isUp("edit"));
}
// Asked for, it takes the knobs' place.
function openRoll() {
  followRow(true);
  if (opened !== "edit") showPanel("edit");
  showKnobs(false);
  focus = "roll";
}

// The knobs of a row chosen by its name, or of a strip of the mixer: up from
// the bottom of the page, and down again when something else is chosen. The
// mixer gives them the room, so the playlist stays where it is; the piano roll
// goes down as they come up.
const SLIDE_MS = 180;
let sliding = 0;
function showKnobs(on) {
  const body = document.body.classList;
  if (on) {
    $("generator-panel").hidden = false;
    generator.show(strip);
  }
  if (body.contains("knobs") === on) return;
  const editor = $("editor"), hasRoll = opened === "edit" && !isAway;
  readyToSlide(hasRoll);
  body.toggle("knobs", on);
  if (hasRoll) {
    editor.classList.toggle("aside", on);
    $("edit").setAttribute("aria-pressed", !on);
    if (on && focus === "roll") focus = "playlist";
    if (!on) {
      showRow();
      showPosition();
    }
  }
  slid(() => {
    if (on) playlist.reveal(row);
    else $("generator-panel").hidden = true;
  });
}
// Before what moves the panels, and after it.
function readyToSlide(hasRoll = true) {
  const body = document.body.classList, editor = $("editor");
  clearTimeout(sliding);
  if (hasRoll) {
    if (editor.hidden) {
      body.remove("sliding");
      editor.classList.add("aside");
      editor.hidden = false;
    }
    editor.style.setProperty("--away", `${editor.offsetHeight}px`);
  }
  $("knobs").getBoundingClientRect(); // from where it is
  body.add("sliding");
}
function slid(done) {
  sliding = setTimeout(() => {
    document.body.classList.remove("sliding");
    layPanels();
    done();
  }, SLIDE_MS + 20);
}

// The chosen clips' settings, beside the playlist while any is chosen. They
// come a moment after the click: under a double click's second one, they would
// be what it hit.
const CLICKS_MS = 300;
let coming = 0;
function showDetails(now = false) {
  const clips = song ? playlist.chosenClips() : [], pane = $("details");
  if (!clips.length) {
    clearTimeout(coming);
    coming = 0;
    pane.hidden = true;
    details.hide();
  } else if (!pane.hidden || now) {
    coming = 0;
    pane.hidden = false;
    details.show(clips);
  } else coming ||= setTimeout(() => showDetails(true), CLICKS_MS);
}

// Another file for an audio clip to play, or a picture to show, from where it is.
function relocate(clip) {
  pick(clip.kind === "visual" ? "image/*" : "audio/*,.wav,.aif,.aiff,.flac,.mp3,.ogg,.m4a", false, (files) => bringEach(files, (key) => edit([{ op: "clips", change: [[clip.id, fileProps(key)]] }])));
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

// What a clip plays, from the arrow at its corner: another of its row's
// patterns, a new one or a copy, and its length against the pattern's. The
// app's (PlaylistComponent::showPatternMenu), but for Split and Bounce.
function patternMenu(r, clip, at) {
  const w = words.patternMenu, { length } = r.patterns[clip.pattern];
  const differs = clip.own && Math.abs(clip.length - clip.played) > 1e-6;
  const play = (id) => {
    const next = r.patterns[id].length, long = clip.own ? clip.length : Math.max(1 / 16, next - clip.offset);
    if (id === clip.pattern) return;
    // A longer one still has to fit.
    if (!playlist.isFree(r, clip, long)) return say(w.noRoom, "brief");
    edit([{ op: "clips", change: [[clip.id, { patternId: id }]] }]);
    choose(r.id, id);
  };
  // As long as the one it plays now, so there is always room for it.
  const make = (from) => {
    const id = newId();
    edit([{ op: "addPattern", generator: r.id, id, ...(from && { from }), set: { name: nextName(r), ...(!from && { lengthBeats: length }) } }, { op: "clips", change: [[clip.id, { patternId: id }]] }]);
    choose(r.id, id);
    openRoll();
  };
  menuAt(at, [
    ...r.patternOrder.map((id) => ({ text: r.patterns[id].name || "–", checked: id === clip.pattern, act: () => play(id) })),
    null,
    { text: w.new, act: () => make(null) },
    { text: w.clone, act: () => make(clip.pattern) },
    null,
    { text: w.toClip, disabled: !differs, act: () => setPatternLength(r, clip.pattern, clip.offset + clip.length) },
    { text: w.toPattern, disabled: !differs, act: () => (playlist.isFree(r, clip, clip.played) ? edit([{ op: "clips", change: [[clip.id, { length: null }]] }]) : say(w.noRoom, "brief")) },
  ]);
}

// The chosen clip, when it plays the pattern being copied, goes to the copy.
function addPattern(from) {
  const now = chosen(), id = newId();
  const set = { name: nextName(now.row), ...(!from && { lengthBeats: now.row.patterns[now.id]?.length ?? barLength() }) };
  const clips = from ? now.row.clips.filter((c) => playlist.selected.has(c.id) && c.pattern === from) : [];
  patterns.set(row, id);
  edit([{ op: "addPattern", generator: row, id, ...(from && { from }), set }, { op: "clips", change: clips.map((c) => [c.id, { patternId: id }]) }]);
}

// Its clips go with it, some of them maybe out of sight: that is said. The one
// beside it is next.
function removePattern(id) {
  const { row: r } = chosen(), at = r.patternOrder.indexOf(id), { name } = r.patterns[id];
  if (patterns.get(r.id) === id || host.patternOf(r) === id) patterns.set(r.id, r.patternOrder[at + 1] ?? r.patternOrder[at - 1]);
  edit([{ op: "removePattern", generator: r.id, id }]);
  say(words.patternRow.removed(name, r.clips.filter((c) => c.pattern === id).length), "brief");
}

function resizePattern(bars) {
  const { row: r, id } = chosen(), { length } = r.patterns[id], to = length + bars * barLength();
  if (to < barLength() - 1e-6) return;
  setPatternLength(r, id, to);
}

// With it goes every clip that is as long as it is.
function setPatternLength(r, id, to) {
  const { length } = r.patterns[id];
  const same = r.clips.filter((c) => c.pattern === id && c.own && !c.offset && Math.abs(c.length - length) < 1e-6);
  edit([{ op: "pattern", generator: r.id, id, set: { lengthBeats: to } }, { op: "clips", change: same.map((c) => [c.id, { length: to }]) }]);
}

function askLyric({ x, y, height }, text, done) {
  Object.assign($("lyric").style, { left: `${x}px`, top: `${y - 3}px`, height: `${height + 6}px` });
  typeOver($("lyric"), text, done);
}

// `done` is told what was typed, or null, and which way Tab goes on.
function typeOver(input, text, done) {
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
  // For what is drawn of the sound: the last of it, both sides as one.
  const analyser = new AnalyserNode(context, { fftSize: 16384 });
  node.connect(analyser);
  node.port.onmessage = ({ data }) => heard(data);
  player.onmessage = ({ data }) => {
    if (data.type === "asks") sung("player", data.asks, (m, transfer) => player.postMessage(m, transfer));
    else say(words.noAudio(decode(data.message)));
  };
  player.onerror = (e) => say(words.noAudio(e.message));
  node.onprocessorerror = () => say(words.noAudio("AudioWorklet"));
  audio = { context, player, node, analyser };
  if (dictionary) send({ type: "dictionary", text: dictionary });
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
  if (type === "open") {
    send({ type: "forget" });
    for (const key of media.held.keys()) if (media.isHeard(key)) send({ type: "file", ...media.message(key) });
  }
  send({ type, song: engine.file(), rows: levelIds(song).map(encode), loop: looping ? loopOf() : null, end: song.length, mastering });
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
  if (playing !== state.playing || !$("play").firstChild) {
    setFace($("play"), playing ? "pause" : "play");
    $("play").title = $("play").ariaLabel = playing ? words.stop : words.play;
  }
  state = { beat, playing };
  playlist.setPosition(beat, playing, peaks);
  film.setPosition(beat, playing);
  preview.setPosition(beat);
  mixer.setLevels(peaks);
  showPosition();
}

// The clip whose pattern is being edited: the chosen one, or the one the song
// is in, or the first there is.
function editedClip() {
  const now = chosen(), clips = now?.row.clips.filter((c) => c.pattern === now.id) ?? [];
  return clips.find((c) => playlist.selected.has(c.id)) ?? clips.findLast((c) => isIn(c, state.beat)) ?? clips.toSorted((a, b) => a.start - b.start)[0];
}
const isIn = (c, beat) => beat >= c.start && beat < c.start + c.length;

// Where in the pattern being edited the song is, if it is in it.
function inPattern(beat) {
  const now = chosen(), clip = now?.row.clips.findLast((c) => c.pattern === now.id && isIn(c, beat));
  return clip ? ((beat - clip.start) % clip.played) + clip.offset : null;
}

// Placed nowhere, the pattern has no place in the song to go to.
function seekInPattern(beat) {
  const clip = editedClip();
  if (clip) seek(Math.max(0, clip.start - clip.offset + beat));
}

// Bar.beat, as the app's transport has it, and the tempo there.
const tempoAt = (beat) => song.tempoChanges.findLast((t) => t[0] <= beat)?.[1] ?? song.bpm;
function showPosition() {
  if (!song) return;
  const { beat } = state;
  $("position").textContent = barAndBeat(beat);
  if (!$("editor").hidden) roll.setPosition(inPattern(beat), state.playing);
  if (document.activeElement !== $("bpm")) $("bpm").value = Math.round(tempoAt(beat) * 100) / 100;
}

// The tempo typed, for where the song is: what holds there.
let typedAt = 0;
function setTempo(bpm) {
  if (bpm >= 20 && bpm <= 999 && Math.abs(bpm - tempoAt(typedAt)) > 0.005) edit([{ op: "tempo", at: typedAt, bpm }]);
  $("bpm").value = Math.round(tempoAt(typedAt) * 100) / 100;
}
$("bpm").addEventListener("focus", (e) => {
  typedAt = state.beat;
  e.target.select();
});
$("bpm").addEventListener("blur", (e) => setTempo(parseFloat(e.target.value)));
$("bpm").addEventListener("keydown", (e) => {
  const by = { ArrowUp: 1, ArrowDown: -1 }[e.key];
  if (by) setTempo(Math.round(tempoAt(typedAt)) + by);
  else if (e.key === "Escape") e.target.value = tempoAt(typedAt);
  if (e.key === "Enter" || e.key === "Escape") e.target.blur();
  else if (!by) return;
  e.preventDefault();
});

// The tempo and the time signature from a beat on, edited where the lane was
// clicked. What is typed or chosen holds at once; it closes by a click anywhere
// else, Enter or Esc.
const SIGNATURES = ["4/4", "3/4", "2/4", "5/4", "6/4", "6/8", "7/8", "9/8", "12/8"];
let changing = null; // { beat, x, y, bar: where a signature goes }
const on = (list, beat) => list.some((c) => Math.abs(c[0] - beat) < 1e-6);
const barAndBeat = (beat) => {
  const bar = Math.max(0, song.bars.findLastIndex((b) => b[0] <= beat + 1e-6));
  return `${bar + 1}.${Math.floor(beat - (song.bars[bar]?.[0] ?? 0) + 1e-6) + 1}`;
};
function openChange(beat, x, y) {
  const [at, length] = song.bars.findLast((b) => b[0] <= beat + 1e-6) ?? [0, 4];
  changing = { beat, x, y, bar: on(song.signatures, beat) ? beat : beat - at > length / 2 ? at + length : at };
  $("change").hidden = false;
  showChange();
  if (matchMedia("(pointer: fine)").matches) $("change-bpm").select();
}
function showChange() {
  if ($("change").hidden) return;
  const { beat, bar, x, y } = changing;
  const [, n, d] = song.signatures.findLast((s) => s[0] <= bar + 1e-6) ?? [0, 4, 4], now = `${n}/${d}`;
  $("change-at").textContent = barAndBeat(beat);
  $("change-bpm").value = Math.round(tempoAt(beat) * 100) / 100;
  $("change-signature").replaceChildren(...[...new Set([now, ...SIGNATURES])].map((s) => new Option(s, s, false, s === now)));
  $("change-remove").hidden = !on(song.tempoChanges, beat) && !on(song.signatures, bar);
  const box = $("playlist").getBoundingClientRect();
  $("change").style.left = `${Math.max(4, Math.min(box.left + x, innerWidth - $("change").offsetWidth - 4))}px`;
  $("change").style.top = `${box.top + y + 2}px`;
}
function closeChange() {
  if (!$("change").hidden) typeChange();
  $("change").hidden = true;
}
function typeChange(by = 0) {
  const { beat } = changing, bpm = (parseFloat($("change-bpm").value) || 0) + by;
  if (bpm >= 20 && bpm <= 999 && Math.abs(bpm - tempoAt(beat)) > 0.005) edit([{ op: "tempoAt", at: beat, bpm }]);
  else showChange();
}
$("change-bpm").addEventListener("change", () => $("change").hidden || typeChange());
$("change").addEventListener("keydown", (e) => {
  const by = e.target === $("change-bpm") && { ArrowUp: 1, ArrowDown: -1 }[e.key];
  if (by) typeChange(by);
  else if (e.key === "Escape") {
    $("change-bpm").value = "";
    closeChange();
  } else if (e.key === "Enter") closeChange();
  else return;
  e.preventDefault();
  e.stopPropagation();
});
$("change-signature").addEventListener("change", (e) => edit([{ op: "signatureAt", at: changing.bar, signature: e.target.value.split("/").map(Number) }]));
$("change-remove").addEventListener("click", () => {
  const { beat, bar } = changing;
  $("change").hidden = true;
  edit([...(on(song.tempoChanges, beat) ? [{ op: "tempoAt", at: beat }] : []), ...(on(song.signatures, bar) ? [{ op: "signatureAt", at: bar }] : [])]);
});
addEventListener("pointerdown", (e) => $("change").contains(e.target) || closeChange(), true);

// The clipboard is the app's too. A button may not read it unasked, so it
// pastes what was last copied here, if anything was.
let copiedHere = null;
function copied() {
  const text = song && engine.copy((focus === "roll" ? roll : playlist).copied());
  if (text) copiedHere = text;
  return text;
}
function paste(text) {
  if (text.includes("<CARVENOTES")) {
    if (!isUp("edit")) openRoll();
    roll.paste(text);
  } else if (!text.includes("<CARVECLIPS")) say(words.nothingToPaste, "brief");
  else if (!playlist.paste(text)) say(words.noRoom, "brief");
}
const typing = (e) => !song || e.target.closest?.("input, select, textarea");
for (const kind of ["copy", "cut"])
  document.addEventListener(kind, (e) => {
    if (typing(e) || !focus) return;
    const text = copied();
    if (!text) return;
    e.clipboardData.setData("text/plain", text);
    e.preventDefault();
    if (kind === "cut") (focus === "roll" ? roll : playlist).remove();
  });
document.addEventListener("paste", (e) => {
  if (typing(e)) return;
  e.preventDefault();
  paste(e.clipboardData.getData("text/plain"));
});
// Safari has nothing to copy or paste otherwise, with no text selected.
for (const kind of ["beforecopy", "beforecut", "beforepaste"]) document.addEventListener(kind, (e) => typing(e) || e.preventDefault());

// ---------------------------------------------------------------- controls

for (const [id, text] of Object.entries(words.buttons)) $(id).title = $(id).ariaLabel = text;
for (const el of document.querySelectorAll("[data-group]")) {
  el.ariaLabel = words.groups[el.dataset.group];
  for (const caption of el.querySelectorAll(".caption")) caption.textContent = el.ariaLabel;
}
$("follow").setAttribute("aria-pressed", isFollowing());
for (const el of document.querySelectorAll("[data-icon]")) setFace(el, el.dataset.icon, el.textContent);
setFace($("save"), "save", words.save);
setFace($("film"), "video", words.film.button);
for (const id of ["title", "open", "samples", "hint"]) $(`welcome-${id}`).textContent = words.welcome[id];
// Some 5 MB come first: a button that did nothing yet would look broken.
$("welcome-new").textContent = words.loading;
wasm.then(
  () => {
    $("welcome-new").textContent = words.welcome.new;
    for (const id of ["new", "open", "samples"]) $(`welcome-${id}`).disabled = false;
  },
  (e) => {
    notStarted = words.cannotStart(e.message);
    say(notStarted);
  },
);
$("welcome-new").addEventListener("click", () => newSong());
$("welcome-open").addEventListener("click", () => $("file").click());
$("welcome-samples").addEventListener("click", () => toggleMenu($("welcome-samples"), sampleItems()));
$("beta").textContent = words.about.badge;
$("beta").title = $("about-title").textContent = words.about.title;
$("welcome-beta").textContent = words.about.more;
$("about-list").replaceChildren(...words.about.facts.map((text) => Object.assign(document.createElement("li"), { textContent: text })));
$("about-links").replaceChildren(...words.about.links.map(([text, href]) => Object.assign(document.createElement("a"), { textContent: text, href, target: "_blank", rel: "noopener" })));
$("about-close").textContent = words.about.close;
for (const id of ["beta", "welcome-beta"]) $(id).addEventListener("click", () => $("about").showModal());
for (const [id, asZip] of [["folder", false], ["zip", true]]) {
  $(`singer-${id}`).textContent = words.singer[id];
  $(`singer-${id}`).addEventListener("click", () => pickBank(lacking(), asZip));
}
for (const option of $("grid").options) if (option.value === "bar") option.textContent = words.bar;
show({ beat: 0, playing: false, peaks: [] });

// A .carve, or a zip with one in it; `files` came with it.
async function openFile(file, files = []) {
  let bytes;
  try {
    if (/\.zip$/i.test(file.name)) {
      const packed = (await unzip(file)).filter((f) => !isJunk(f.path));
      bytes = await packed.find((f) => /\.carve$/i.test(f.path)).bytes();
      const rest = packed.filter((f) => isSound(f.path) || isFont(f.path) || isPicture(f.path));
      files = [...files, ...(await Promise.all(rest.map(async (f) => ({ path: f.path, blob: new Blob([await f.bytes()]) }))))];
    } else bytes = new Uint8Array(await file.arrayBuffer());
  } catch (e) {
    return say(words.cannotOpen(file.name, e.message));
  }
  // Asked only when there is something to lose.
  if (song && isUnsaved() && !confirm(words.loses)) return;
  if (await open(file.name, bytes, { files })) keepSong();
}
$("file").addEventListener("change", (e) => {
  const files = listOf(e.target.files);
  e.target.value = ""; // the same file can be opened again
  if (files.length) take(files, { anew: true });
});
for (const id of ["give", "give-folder"])
  $(id).addEventListener("change", async (e) => {
    const files = [...e.target.files].map((f) => ({ path: f.webkitRelativePath || f.name, blob: f }));
    e.target.value = "";
    try {
      if (files.length && !(await give(files))) say(words.noneMatched);
    } catch (error) {
      say(words.cannotRead(files[0].path, error.message));
    }
  });
$("give-label").textContent = words.giveFiles;
$("give-folder-label").textContent = words.giveFolder;
$("add-track").append(new Option(words.addTrack, ""), ...TRACKS.map(([type, name]) => new Option(isSeen(type) ? `Visual: ${words.visual.rows[type] ?? name}` : name, type)));
$("add-track").addEventListener("change", (e) => {
  const kind = e.target.value;
  e.target.value = "";
  e.target.blur();
  if (kind) addTrack(kind);
});

// ---------------------------------------------------------------- the File menu

// The app's (src/app/FileMenu.h), item for item and in its order, but for what
// there is nothing of here: web/README.md has the list.
const isMac = /Mac|iP(hone|ad|od)/.test(navigator.platform);
const keyName = (key, shift = false) => (isMac ? `${shift ? "⇧" : ""}⌘${key}` : `Ctrl+${shift ? "Shift+" : ""}${key}`);
const SAMPLES = [["upstream.carve", "Upstream"], ["beyond-dusk.carve", "Beyond Dusk"]];
const link = (href) => window.open(href, "_blank", "noopener");
const newSong = () => openFile(new File([BLANK], `${words.untitled}.carve`));
const sampleItems = () => SAMPLES.map(([file, name]) => ({ text: `${name}  -  ${words.menu.about[name]}`, act: () => openSample(file) }));
function fileMenu() {
  const w = words.menu, disabled = !song;
  return [
    { text: w.new, act: newSong },
    { text: w.open, act: () => $("file").click() },
    { text: w.samples, items: sampleItems() },
    { text: w.close, act: closeSong, disabled },
    ...(portraits.isEmpty ? [] : [{ text: w.forgetPortraits, act: forgetPortraits }]),
    null,
    { text: w.save, key: keyName("S"), act: save, disabled },
    { text: w.saveAs, key: keyName("S", true), act: saveAs, disabled },
    null,
    ...(materials ? [{ text: modeWords.menu, act: () => materials.open(!song) }] : []),
    { text: w.import, items: [{ text: w.ust, act: () => pick("", true, (files) => take(listOf(files), { anew: true })) }] },
    { text: w.export, disabled, items: [{ text: writingWav ? words.exporting : w.exportSong, key: keyName("E"), act: exportWav }, { text: w.exportVideo, act: () => actions.film(), disabled: disabled || !hasVisuals(song) }, { text: w.bundle, act: exportBundle }] },
    { text: w.preview, act: () => preview.show(true), disabled: disabled || !hasVisuals(song) },
    null,
    { text: "Mixer", act: () => actions.mixer(), disabled },
    { text: w.reset, key: keyName("."), act: resetSound, disabled },
    null,
    { text: w.help, items: [{ text: w.guide, act: () => link(w.guideAt) }, null, { text: w.aboutCarve, act: () => $("about").showModal() }, { text: w.notices, act: () => link("https://github.com/hashrock/carve-daw/blob/main/THIRD_PARTY_NOTICES.txt") }] },
  ];
}
$("menu").addEventListener("click", () => toggleMenu($("menu"), fileMenu()));
$("menu").title = words.menu.title;
$("menu").ariaLabel = words.menu.file;
// Where the app has no menu bar to hold File, it writes the word by its mark.
$("menu-word").textContent = words.menu.file;
$("menu-word").hidden = isMac;
$("save-as-title").textContent = words.menu.saveAs.replace("...", "");
$("save-as-save").textContent = words.save;
$("save-as-cancel").textContent = words.menu.cancel;
$("save-as-cancel").addEventListener("click", () => $("save-as").close());
$("save-as-name").ariaLabel = words.menu.name;

async function openSample(name) {
  const response = await fetch(`songs/${name}`);
  if (!response.ok) return say(words.cannotOpen(name, response.statusText));
  openFile(new File([await response.blob()], name));
}

// As the page first opens: with no song, and nothing kept of this one.
async function closeSong() {
  if (isUnsaved() && !confirm(words.menu.closes)) return;
  clearTimeout(keeping);
  keeping = 0;
  try {
    await forgetAll();
  } catch (e) {
    return say(e.message);
  }
  location.reload();
}

// The characters kept in this browser, let go of.
async function forgetPortraits() {
  if (!confirm(words.portraits.forgets)) return;
  characters.close();
  await portraits.forget().catch((e) => say(e.message));
  if (song) refresh();
}

// For a sound that is stuck, whatever it is: the instruments and effects are
// made again, and the song and the transport left as they are.
function resetSound() {
  if (!audio) return;
  const { beat, playing } = state;
  held = null;
  sendSong("open");
  seek(beat);
  if (playing) send({ type: "play" });
}

document.addEventListener("dragover", (e) => e.preventDefault());
document.addEventListener("drop", (e) => {
  e.preventDefault();
  // Over the video or what it is made of, it is one of those.
  if (!materials || !(materials.isOpen || film.isOpen)) return takeDrop(e);
  const files = dropped(e.dataTransfer); // at once: it is gone after the event
  if (!materials.isOpen) materials.open();
  files.then((files) => materials.take(files), (error) => materials.say(error.message));
});

const actions = {
  play: togglePlay, start: () => seek(looping && song.loop ? song.loop[0] : 0), save, undo, redo,
  copy: () => {
    const text = copied();
    if (!text) return say(words.nothingToCopy, "brief");
    navigator.clipboard?.writeText(text).catch(() => {}); // it is still copied here
  },
  paste: async () => paste(copiedHere ?? (await navigator.clipboard?.readText().catch(() => "")) ?? ""),
  loop: () => {
    keepLayout({ loop: (looping = !looping) });
    showStatus();
    playlist.surface.draw();
    if (audio) sendSong("update");
  },
  // As in the app: a mix is balanced without it, and what is exported always
  // goes through it.
  mastering: () => {
    mastering = !mastering;
    showStatus();
    generator.refresh();
    mixer.refresh();
    if (audio) sendSong("update");
  },
  export: exportWav,
  film: () => {
    focus = null;
    if (!song) return materials?.open(true);
    film.open();
  },
  follow: () => {
    keepLayout({ follow: !isFollowing() });
    $("follow").setAttribute("aria-pressed", isFollowing());
  },
  edit: () => (isUp("edit") ? showPanel(null) : openRoll()),
  mixer: () => showPanel(opened === "mixer" ? before : "mixer"),
  "knobs-close": () => showKnobs(false),
  "rows-shorter": () => roll.setRows(roll.tall / 1.25),
  "rows-taller": () => roll.setRows(roll.tall * 1.25),
  "new-pattern": () => addPattern(null),
  shorter: () => resizePattern(-1),
  longer: () => resizePattern(1),
  pen: () => roll.setPen(roll.pen ? null : "draw"),
  unpen: () => roll.setPen(roll.pen === "reset" ? "draw" : "reset"),
  delete: () => (focus === "roll" ? roll.remove() : playlist.remove()),
};
for (const [id, act] of Object.entries(actions)) $(id).addEventListener("click", act);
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
  if (!song || e.target.closest("input, select, textarea, dialog[open]")) return;
  if (e.key === "Escape" && focus !== "roll" && document.body.classList.contains("knobs")) return showKnobs(false);
  const command = e.metaKey || e.ctrlKey, key = e.key.toLowerCase();
  if (command && key === "z") (e.shiftKey ? redo : undo)();
  else if (command && key === "y") redo();
  else if (command && key === "s") (e.shiftKey ? saveAs : save)();
  else if (command && key === "e") exportWav();
  else if (command && key === ".") resetSound();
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

if (materials) {
  document.title = modeWords.title;
  if (makesVideo) $("film").disabled = false;
  $("film-dialog").addEventListener("close", () => characters.close());
  $("materials").addEventListener("close", () => characters.close());
  materials.open(true);
}

// The song there was when the page was last open.
try {
  await portraits.load().catch((e) => console.warn("no characters kept", e));
  if (song) refresh();
  materials?.refresh();
  const last = await kept();
  if (last && !song) await open(last.name, last.file, { unsaved: last.unsaved, renamed: last.renamed, held: await keptFiles(), banks: await keptBanks(), sfzs: await keptSfzs(), usts: last.imported });
  materials?.refresh();
} catch (e) {
  console.warn("nothing kept", e);
}
