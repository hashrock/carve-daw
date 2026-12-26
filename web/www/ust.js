// A cover begun from UTAU sequences and the backing they are sung over: what
// to do to the song for it (the app's Open UST, model/UstSongImport.cpp). How a
// .ust is read is web/src/ust.rs.

import { newId } from "./draw.js";
import { isSound, nameOf } from "./media.js";
import { decodeText } from "./voicebank.js";

export const isUst = (name) => /\.ustx?$/i.test(name);
const isProject = (name) => /\.ustx$/i.test(name);
const stem = (name) => name.replace(/\.[^.]*$/, "");

// The .ust and .ustx among `files` ([{ path, blob }]), the one with the most
// notes first: it is the song, and sets the tempo and the time signatures.
// { parts, signatures, unreadable: names }.
export async function readUsts(engine, files) {
  const read = [], unreadable = [];
  for (const { path, blob } of files.filter((f) => isUst(f.path))) {
    const text = decodeText(new Uint8Array(await blob.arrayBuffer())).replace(/^\uFEFF/, "");
    const name = nameOf(path), project = isProject(name), it = engine.readUst(new TextEncoder().encode(text), project);
    if (!it) unreadable.push(name);
    else read.push({
      notes: it.parts.reduce((sum, p) => sum + p.notes, 0),
      signatures: it.signatures,
      // A .ust goes by its file's name; a project's tracks by their own.
      parts: it.parts.map((p, i) => ({ ...p, name: it.parts.length > 1 ? p.name : p.name || stem(name), text, ...(project && { part: i }) })),
    });
  }
  read.sort((a, b) => b.notes - a.notes);
  const parts = read.flatMap((r) => r.parts);
  parts.forEach((p, i) => (p.name ||= `UTAU Singer ${i + 1}`));
  return { parts, signatures: read[0]?.signatures ?? [], unreadable };
}

// The likeliest backing among several: by its name -- "off vocal" says vocal
// too, so what says there is none is looked for first -- then the better copy,
// then the bigger.
export function backingAmong(files) {
  const rank = ({ path, blob }) => {
    const name = nameOf(path).normalize("NFC").toLowerCase();
    const backing = /off|inst|karaoke|backing|minus|オフ|オケ|伴奏/.test(name);
    const sung = !backing && /vocal|guide|acapella|ボーカル|歌/.test(name);
    return [backing, !sung, /\.(wav|aiff?|flac)$/.test(name), blob.size];
  };
  const better = (a, b) => {
    const [x, y] = [rank(a), rank(b)], i = x.findIndex((v, k) => v !== y[k]);
    return i < 0 ? 0 : y[i] - x[i];
  };
  return files.filter((f) => isSound(f.path)).sort(better)[0] ?? null;
}

// VoiceDir is where the voicebank was on its maker's disk: its folder's name
// is what the two machines have in common.
export const singerName = (dir) => dir.replaceAll("\\", "/").replace(/\/+$/, "").split("/").at(-1).replace(/^%VOICE%/i, "").trim();

// Whether the parts belong in this song, taking its tempo over: it is empty,
// or holds nothing but its backing.
export function takesParts(song) {
  const rows = song.rows.filter((r) => r.family !== "visual");
  return rows.length === 0 || (rows.length === 1 && rows[0].type === "audio" && rows[0].clips.length <= 1);
}

// `bankFor(name)`: { key, text } for a voicebank, its text only when it is
// here. `backing`: { props, seconds } or null. → { ops, made: [{ row, pattern, of: what of a .ust it is, tempos, timed }] }.
export function ustOps(song, { parts, signatures }, bankFor, backing, backingName) {
  const first = takesParts(song), ops = [], made = [];
  // Joining a song with more in it, the notes go where they are in seconds:
  // what is there keeps its tempo.
  const tempos = first ? parts[0].tempos : [[0, song.bpm], ...song.tempoChanges.filter(([beat]) => beat > 0)];
  if (first) ops.push({ op: "tempos", tempos, signatures });
  parts.forEach(({ name, singer, text, part }, i) => {
    const of = { text, ...(part !== undefined && { part }) };
    const row = newId(), pattern = newId(), wanted = singerName(singer), bank = wanted ? bankFor(wanted) : null;
    ops.push(
      { op: "addGenerator", id: row, name, kind: "utau", ...(first && { at: i }) },
      { op: "ust", generator: row, id: pattern, name, ...of, tempos, bank: bank?.text ?? null },
      { op: "clips", add: [{ id: newId(), generatorId: row, patternId: pattern, start: 0 }] },
    );
    if (bank) ops.push({ op: "sounds", generator: row, add: [{ id: newId(), relPath: bank.key, name: wanted }] });
    made.push({ row, pattern, of, tempos, timed: Boolean(bank?.text) });
  });
  const track = song.rows.find((r) => r.type === "audio" && r.clips.length) ?? song.rows.find((r) => r.type === "audio");
  const id = track?.id ?? newId();
  if (!track) ops.push({ op: "addGenerator", id, name: backingName, kind: "audio" });
  if (backing && !track?.clips.length) ops.push({ op: "clips", add: [{ id: newId(), generatorId: id, ...backing.props, start: 0, length: backing.seconds }] });
  return { ops, made };
}
