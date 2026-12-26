// A singer's portrait that sings along: a character drawn in parts, as artists
// hand them out, with a mouth for each vowel and eyes that shut. A drawing in
// layers (.psd, .psb, read by carve-core's psd), or a folder of pictures for
// each part, as YMM4 has it; alone or in a zip. src/visual/Portrait.cpp,
// PortraitGuess.cpp, PortraitLayers.cpp and PortraitPictures.cpp.
//
// Opened in a Worker of its own (at the end), which is let go of after: a
// drawing of any size takes a while, and a wasm's memory never gets smaller.
//
// Pixels here are four bytes, blue, green, red and alpha, the colours
// multiplied by it, as the wasm paints them. An area is [left, top, right,
// bottom].

import { decodeText } from "./voicebank.js";
import { unzip } from "./zip.js";

const CLOSED = 5, MOUTHS = 6; // a, i, u, e, o, shut
const isDrawing = (path) => /\.(psd|psb)$/i.test(path);
export const isPortraitFile = (path) => /\.(zip|psd|psb)$/i.test(path);
const isMac = (path) => /(^|\/)(__MACOSX\/|\._)/.test(path) || /(^|\/)\.DS_Store$/.test(path);
const lastOf = (path) => path.split("/").filter(Boolean).at(-1) ?? "";
const stemOf = (name) => name.replace(/\.[^.]*$/, "");

export const shared = (a, b) => [Math.max(a[0], b[0]), Math.max(a[1], b[1]), Math.min(a[2], b[2]), Math.min(a[3], b[3])];
const isEmpty = (a) => a[2] <= a[0] || a[3] <= a[1];
const union = (a, b) => (isEmpty(a) ? b : isEmpty(b) ? a : [Math.min(a[0], b[0]), Math.min(a[1], b[1]), Math.max(a[2], b[2]), Math.max(a[3], b[3])]);
const NOWHERE = [0, 0, 0, 0];

// Where `pixels` have more alpha than `least`, and how many have.
function painted(pixels, width, height, least = 0) {
  let [left, top, right, bottom, count] = [width, height, 0, 0, 0];
  for (let y = 0, at = 3; y < height; y++)
    for (let x = 0; x < width; x++, at += 4) {
      if (pixels[at] <= least) continue;
      count++;
      if (x < left) left = x;
      if (x >= right) right = x + 1;
      if (y < top) top = y;
      bottom = y + 1;
    }
  return { area: count ? [left, top, right, bottom] : NOWHERE, count };
}
function cut(pixels, width, [left, top, right, bottom]) {
  const out = new Uint8Array((right - left) * (bottom - top) * 4);
  for (let y = top, to = 0; y < bottom; y++, to += (right - left) * 4) out.set(pixels.subarray((y * width + left) * 4, (y * width + right) * 4), to);
  return out;
}
function put(whole, width, part, [left, top, right, bottom]) {
  const row = (right - left) * 4;
  for (let y = top, from = 0; y < bottom; y++, from += row) whole.set(part.subarray(from, from + row), (y * width + left) * 4);
}

// ---------------------------------------------------------------- finding them

// The characters in a file: [{ path, name, pictures }]. `path`: in the zip, the
// drawing's or the folder's, ending in "/"; "" when the file is the drawing.
export async function findPortraits(blob, fileName) {
  if (isDrawing(fileName)) return [{ path: "", name: stemOf(fileName), pictures: false }];
  const found = [], folders = new Map();
  for (const { path } of await unzip(blob).catch(() => [])) {
    if (isMac(path)) continue;
    if (isDrawing(path)) found.push({ path, name: stemOf(lastOf(path)), pictures: false });
    else if (/\.png$/i.test(path)) {
      const parts = path.split("/").filter(Boolean);
      if (parts.length < 2) continue;
      const folder = parts.slice(0, -2).map((p) => `${p}/`).join("");
      if (!folders.has(folder)) folders.set(folder, new Set());
      folders.get(folder).add(parts.at(-2));
    }
  }
  for (const folder of [...folders.keys()].sort()) if (folders.get(folder).has("口") && folders.get(folder).has("目")) found.push({ path: folder, name: lastOf(folder) || stemOf(fileName), pictures: true });
  return found;
}

// What came with it to be read, its terms among it (findPortraitNotes): a
// zip's entries. What is shown here is plain text; the rest is another
// program's to open.
export const isPlainNote = (path) => /\.(txt|md)$/i.test(path);
export async function notesIn(blob, fileName) {
  if (isDrawing(fileName)) return [];
  return (await unzip(blob).catch(() => [])).filter((e) => !isMac(e.path) && /\.(txt|md|pdf|html?|rtf)$/i.test(e.path));
}

// ---------------------------------------------------------------- which part is which

// Nobody writes down which layer is which vowel, but nearly everybody names
// them alike: a group called 口 with あ い う え お in it, one called 目 with
// the eyes. Read by those names, and by the mouths' shapes where the names say
// something else.
const like = (names) => {
  const all = names.split(" ").map((n) => n.replaceAll("_", " ").toLowerCase());
  return { is: (name) => all.includes(name.toLowerCase()), has: (name) => all.some((n) => name.toLowerCase().includes(n)) };
};

// Without PSDTool's marks (!, *, :flipx), full-width letters as plain ones.
export const plainName = (name) =>
  name.replace(/(:flip(xy|x|y))+$/, "").replace(/^(\*|!(?!\?))/, "").replace(/\u3000/g, " ").replace(/[\uff01-\uff5e]/g, (c) => String.fromCharCode(c.charCodeAt(0) - 0xfee0)).trim();

const VOWELS = ["あ ア a", "い イ i", "う ウ u", "え エ e", "お オ o"].map(like);
// "口あ", "mouth_a": the group's name again. -1 when it says more than a vowel.
export function vowelNamed(plain) {
  for (const group of ["口", "くち", "mouth"]) if (plain.toLowerCase().startsWith(group)) plain = plain.slice(group.length).replace(/^[_\- ]+/, "");
  return VOWELS.findIndex((v) => v.is(plain));
}

// How much like shut eyes a name is, 0 the most; -1 for not at all.
const SHUT_EYES = ["閉じ 目閉じ 閉じた目 閉じ目 目閉じ1 つぶり つむり closed close", null, "伏せ 伏せ目", "-_- ━_━ ー_ー -- 線目", "UU ∪∪ なごみ なごみ目 ∩∩ にっこり 笑顔目"].map((n) => n && like(n));
export const shutEyesRank = (plain) => SHUT_EYES.findIndex((names) => (names ? names.is(plain) : plain.includes("閉じ") && !plain.includes("涙")));

const SHUT_MOUTH = like("閉じ 口閉じ 閉口 とじ closed close"), HUMS = ["ん", "んー", "む", "むー", "へ", "n"];
function shutMouthRank(plain) {
  if (SHUT_MOUTH.is(plain)) return 0;
  if (plain === "普通・閉じ") return 1;
  if (plain.includes("閉じ") && !plain.includes("八重歯")) return 2;
  const hum = HUMS.indexOf(plain.toLowerCase());
  return hum < 0 ? -1 : 3 + hum;
}

// A face made rather than a vowel sung: no use for one by its shape.
const GRIMACE = like("べ ぺ ペ 舌 よだれ じゅる 吐 歯 あわわ おほ はへ いしし きしし ぷく モグ もぐ ロボ うぬぬ 閉じ ω Д");
const isGrimace = (plain) => plain === "ん" || GRIMACE.has(plain);

const isMouths = (name) => /^(口|くち|mouth)/i.test(name);
const isEyes = (name) => /^eye(?!brow)/i.test(name) || name === "め" || /^目(?!パチ)/.test(name);
const isNumbered = (name) => /^[0-9]+[a-z]?$/.test(name);

// Which are the mouths, by shape, and the eyes: numbers of parts, -1 for none.
const noLook = () => ({ mouths: Array(MOUTHS).fill(-1), open: -1, shut: -1 });
const copyOf = ({ mouths, open, shut }) => ({ mouths: [...mouths], open, shut });
// One chosen by hand, for parts there are: what was kept of a drawing may be
// of another one.
const onlyParts = ({ mouths, open, shut }, parts) => {
  const there = (part) => (Number.isInteger(part) && part >= 0 && part < parts.length ? part : -1);
  return { mouths: Array.from({ length: MOUTHS }, (_, i) => there(mouths[i])), open: there(open), shut: there(shut) };
};

// From pictures of one mouth opening, shut first.
const OPEN = [1, 0.4, 0.3, 0.6, 0.7, 0];
function fillByStages(look, stages) {
  if (stages.length) OPEN.forEach((open, v) => look.mouths[v] < 0 && (look.mouths[v] = stages[Math.round(Math.fround(open) * (stages.length - 1))]));
}

// With the most like them of `from`: as wide and as tall as each is, of the
// widest and the tallest there. `outlineOf(part)`: { width, height, filled },
// slow, so asked for only here.
const SHAPES = [[0.9, 1], [0.8, 0.4], [0.35, 0.45], [0.75, 0.55], [0.45, 0.75]];
function fillByOutline(look, from, parts, outlineOf) {
  const drawn = [];
  for (const part of from) {
    if (isGrimace(plainName(parts[part].name))) continue;
    // One that is only a line is shut, however far it bends.
    const o = outlineOf(part);
    if (o.width > 0 && o.filled >= 0.5) drawn.push({ part, ...o });
  }
  if (!drawn.length) return;
  const widest = Math.max(...drawn.map((d) => d.width)), tallest = Math.max(...drawn.map((d) => d.height));
  const least = (of) => drawn.reduce((a, b) => (of(b) < of(a) ? b : a)).part;
  SHAPES.forEach(([w, h], v) => look.mouths[v] < 0 && (look.mouths[v] = least((d) => Math.abs(d.width / widest - w) + Math.abs(d.height / tallest - h))));
  if (look.mouths[CLOSED] < 0) look.mouths[CLOSED] = least((d) => d.height);
}

// A drawing in layers. `parts`: [{ name, parent, isGroup }] from the back to
// the front, `shown` as it was saved. → { look, mouths, eyes }, the last two
// the groups they were found in.
export function guessLayers(parts, shown, outlineOf) {
  const names = parts.map((p) => plainName(p.name)), top = [], inside = parts.map(() => []);
  parts.forEach((p, i) => (p.parent < 0 ? top : inside[p.parent]).push(i));
  const isTurned = (i) => parts[i].name.includes(":flip");
  const layersIn = (group) => inside[group].filter((i) => !parts[i].isGroup && !isTurned(i));
  const count = (group) => inside[group].reduce((n, i) => n + 1 + count(i), 0);

  // The group the faces are really in: a file may have 口 in 口 in 口, one for
  // each way they are drawn. None with no more in it than a pair of layers.
  const groupOf = (isWanted) => {
    const found = [], look = (i) => {
      if (!parts[i].isGroup) return;
      if (isWanted(names[i]) && count(i) > 3) found.push(i);
      inside[i].forEach(look);
    };
    top.forEach(look);
    let group = found[0] ?? -1;
    for (let next = group; next >= 0; ) {
      group = next;
      // One beside plain layers is one more face among them, not the way in.
      if (inside[group].some((i) => !parts[i].isGroup && !/非表示|なし/.test(names[i]))) break;
      const within = found.filter((i) => parts[i].parent === group);
      next = within.find((i) => shown[i]) ?? within[0] ?? -1;
    }
    return group;
  };
  // The best by `rank`, the front one of two alike.
  const best = (from, rank) => {
    let found = -1, lowest = Infinity;
    for (const i of from) {
      const r = rank(names[i]);
      if (r >= 0 && r <= lowest) [found, lowest] = [i, r];
    }
    return found;
  };

  const look = noLook(), mouths = groupOf(isMouths), eyes = groupOf(isEyes);
  if (mouths >= 0) {
    const layers = layersIn(mouths);
    for (const i of layers) {
      const vowel = vowelNamed(names[i]);
      if (vowel >= 0) look.mouths[vowel] = i;
    }
    look.mouths[CLOSED] = best(layers, shutMouthRank);
    if (look.mouths.includes(-1)) {
      // A group of numbered ones is one mouth opening.
      const stages = inside[mouths].toReversed().filter((i) => parts[i].isGroup).map(layersIn).find((s) => s.filter((i) => isNumbered(names[i])).length >= 2);
      if (stages) {
        const tall = new Map(stages.map((s) => [s, outlineOf(s).height]));
        fillByStages(look, stages.sort((a, b) => tall.get(a) - tall.get(b)));
      } else fillByOutline(look, layers, parts, outlineOf);
    }
  }
  if (eyes >= 0) {
    // Blinking, picture by picture.
    const blinks = inside[eyes].filter((i) => parts[i].isGroup && /目パチ|まばたき|瞬き|blink/i.test(names[i])).map(layersIn).find((s) => s.length >= 2);
    if (blinks) {
      blinks.sort((a, b) => (names[a] < names[b] ? -1 : names[a] > names[b] ? 1 : 0));
      [look.open, look.shut] = [blinks[0], blinks.at(-1)];
    } else {
      const layers = layersIn(eyes);
      look.open = inside[eyes].findLast((i) => shown[i] && !isTurned(i)) ?? layers.at(-1) ?? -1;
      look.shut = best(layers, shutEyesRank);
    }
  }
  return { look, mouths, eyes };
}

// ---------------------------------------------------------------- a drawing in layers

// Why one cannot be used that whoever drew it can do something about; any
// other is "unread" (carve-core/src/psd/read.rs).
const PROBLEMS = { "the picture is too large": "large", "only RGB with 8 bits a channel can be read": "kind", "the file has no layers": "layers" };

// `w`: the wasm's exports. Each kind of drawing is { width, height, look,
// parts, mouths, eyes, wear(look), isApproximate(), moving(), paint(mouth,
// isShut, area) }: `look` as it was guessed, `mouths` and `eyes` the groups it
// was found in, and what is painted by the look last worn.
function openLayers(w, bytes) {
  const memory = () => new Uint8Array(w.memory.buffer), text = (at, n) => memory().slice(at, at + n);
  const given = w.wa_alloc(bytes.length), why = w.wa_alloc(128);
  memory().set(bytes, given);
  const psd = w.carve_psd_open(given, bytes.length, why, 128);
  w.wa_dealloc(given, bytes.length);
  if (!psd) {
    const reason = text(why, 128);
    throw new Error(PROBLEMS[new TextDecoder().decode(reason.subarray(0, reason.indexOf(0)))] ?? "unread");
  }
  const width = w.carve_psd_width(psd), height = w.carve_psd_height(psd), count = w.carve_psd_layers(psd);
  // carve_psd.h's CarvePsdLayer, 36 bytes here.
  const parts = [], bounds = [], approximate = [], record = w.wa_alloc(36), flags = w.wa_alloc(count);
  for (let i = 0; i < count; i++) {
    w.carve_psd_layer(psd, i, record);
    const v = new DataView(w.memory.buffer, record, 36), [name, length, parent, left, top, wide, tall] = [0, 4, 8, 12, 16, 20, 24].map((at) => v.getInt32(at, true));
    const letters = text(name, length);
    parts.push({ name: v.getUint8(32) ? new TextDecoder("utf-8", { ignoreBOM: true }).decode(letters) : decodeText(letters), parent, isGroup: v.getUint8(33) !== 0 });
    approximate.push(v.getUint32(28, true) !== 0);
    // In a file that has been damaged, an edge can be anywhere.
    bounds.push(shared([left, top, left + wide, top + tall], [0, 0, width, height]));
  }
  w.carve_psd_shown_at_first(psd, flags);
  const atFirst = text(flags, count);

  const paint = (shown, area) => {
    const [wide, tall] = [area[2] - area[0], area[3] - area[1]], size = wide * tall * 4, out = w.wa_alloc(size);
    memory().set(shown, flags);
    w.carve_psd_paint(psd, flags, area[0], area[1], wide, tall, out, wide);
    const pixels = text(out, size);
    w.wa_dealloc(out, size);
    return pixels;
  };
  const above = function* (i) { for (; i >= 0; i = parts[i].parent) yield i; };
  const isSeen = (shown, i) => [...above(i)].every((at) => shown[at]);
  const outlineOf = (i) => {
    const alone = new Uint8Array(count), area = bounds[i];
    if (isEmpty(area)) return { width: 0, height: 0, filled: 0 };
    for (const at of above(i)) alone[at] = 1;
    const { area: [l, t, r, b], count: n } = painted(paint(alone, area), area[2] - area[0], area[3] - area[1], 127);
    return { width: r - l, height: b - t, filled: n / ((r - l) * (b - t) || 1) };
  };
  const { look: guessed, mouths, eyes } = guessLayers(parts, atFirst, outlineOf);
  let look = guessed;

  const isKept = (i) => /^!(?!\?)/.test(parts[i].name); // always shown (PSDTool's !)
  // Shows one of a look's parts in place of the others.
  const choose = (shown, part, group, others) => {
    if (part < 0) return;
    for (const other of others) if (other >= 0 && other !== part) shown[other] = 0;
    // Of the mouths in a group of mouths one is shown, marked as choices (*)
    // or not.
    if (group >= 0 && part !== group && [...above(part)].includes(group))
      for (const at of above(part)) {
        if (at === group) break;
        if (!parts[at].name.startsWith("*")) parts.forEach((p, i) => p.parent === parts[at].parent && !isKept(i) && (shown[i] = 0));
      }
    memory().set(shown, flags);
    w.carve_psd_choose(psd, flags, part);
    shown.set(text(flags, count));
  };
  const momentOf = (mouth, isShut) => {
    const shown = atFirst.slice();
    choose(shown, isShut && look.shut >= 0 ? look.shut : look.open, eyes, [look.open, look.shut]);
    choose(shown, look.mouths[mouth], mouths, look.mouths);
    return shown;
  };
  const momentsOf = () => [false, true].flatMap((isShut) => look.mouths.map((_, mouth) => momentOf(mouth, isShut)));
  return {
    width, height, look: copyOf(guessed), parts, mouths, eyes,
    wear: async (wanted) => (look = onlyParts(wanted, parts)),
    isApproximate: () => momentsOf().some((shown) => approximate.some((is, i) => is && isSeen(shown, i))),
    moving() {
      const moments = momentsOf();
      return parts.reduce((area, p, i) => (!p.isGroup && moments.some((m) => isSeen(m, i) !== isSeen(moments[0], i)) ? union(area, bounds[i]) : area), NOWHERE);
    },
    paint: (mouth, isShut, area) => paint(momentOf(mouth, isShut), area),
  };
}

// ---------------------------------------------------------------- pictures in folders

const MOST_PIXELS = 40e6, MOST_BYTES = 64 << 20, MOST_SIDE = 30000;

// How a picture goes over those behind it, by YMM4's numbers, from the .ini
// beside it; one not here is painted as it is.
const BLENDS = [
  (under, over) => over,
  (under, over) => Math.min(1, under + over),
  (under, over) => Math.max(0, under - over),
  (under, over) => under * over,
  (under, over) => under + over - under * over,
  (under, over) => (under <= 0.5 ? 2 * under * over : 1 - 2 * (1 - under) * (1 - over)),
  Math.max,
  Math.min,
];

function paintOver(to, area, { pixels, area: own, opacity, blend }) {
  const both = shared(own, area);
  if (isEmpty(both)) return;
  for (let y = both[1]; y < both[3]; y++) {
    let u = ((y - area[1]) * (area[2] - area[0]) + both[0] - area[0]) * 4, o = ((y - own[1]) * (own[2] - own[0]) + both[0] - own[0]) * 4;
    for (let x = both[0]; x < both[2]; x++, u += 4, o += 4) {
      const alpha = (pixels[o + 3] / 255) * opacity, behind = to[u + 3] / 255;
      if (alpha <= 0) continue;
      for (let c = 0; c < 3; c++) {
        const over = Math.min(1, pixels[o + c] / pixels[o + 3]), under = behind > 0 ? Math.min(1, to[u + c] / to[u + 3]) : 0;
        to[u + c] = (alpha * (1 - behind) * over + alpha * behind * blend(under, over) + (1 - alpha) * behind * under) * 255 + 0.5;
      }
      to[u + 3] = (alpha + behind - alpha * behind) * 255 + 0.5;
    }
  }
}

// juce::String::compareNatural: numbers by their size, no case, and a letter
// after what is none.
function natural(a, b) {
  const cut = (s) => s.toUpperCase().match(/[0-9]+|[^0-9]/gu) ?? [], [p, q] = [cut(a), cut(b)];
  for (let i = 0; i < Math.min(p.length, q.length); i++) {
    if (p[i] === q[i]) continue;
    const [m, n] = [p[i], q[i]].map((s) => (/^[0-9]/.test(s) ? Number(s) : NaN));
    if (m !== n && m >= 0 && n >= 0) return m - n;
    const [isWord, isOther] = [p[i], q[i]].map((s) => /^[\p{L}\p{N}]/u.test(s));
    if (isWord !== isOther) return isWord ? 1 : -1;
    return p[i] < q[i] ? -1 : 1;
  }
  return p.length - q.length;
}

// What an .ini says, [key, value] a line; of a preset, its first look: the
// character as it is.
const valuesOf = (text) => text.split(/\r\n|\r|\n/).filter((l) => l.includes("=")).map((l) => [l.slice(0, l.indexOf("=")).trim(), l.slice(l.indexOf("=") + 1).trim()]);
const firstLook = (text) => new Map(valuesOf(text.split(/^\s*\[/m).slice(0, 2).join("\n")));

// `decode(bytes)`: a PNG's { width, height, pixels }.
async function openPictures(entries, folder, decode) {
  const files = new Map(); // part → [{ name, entry }]
  let preset = new Map();
  const textOf = async (entry) => (entry.size <= 1 << 20 ? decodeText(await entry.bytes()) : "");
  for (const entry of entries) {
    if (isMac(entry.path) || !entry.path.startsWith(folder)) continue;
    const inside = entry.path.slice(folder.length).split("/").filter(Boolean);
    if (inside.length === 1 && inside[0].toLowerCase() === "preset.ini") preset = firstLook(await textOf(entry));
    else if (inside.length === 2) (files.get(inside[0]) ?? files.set(inside[0], []).get(inside[0])).push({ name: inside[1], entry });
  }
  for (const list of files.values()) list.sort((a, b) => natural(a.name, b.name));
  // Whatever the case its ending is in.
  const find = (part, name) => files.get(part)?.find((f) => f.name.toLowerCase() === name.toLowerCase());

  let size = null; // the first picture's: one of another is put in the middle
  const read = async (part, { name, entry }) => {
    if (entry.size > MOST_BYTES || entry.size < 24) return null;
    const bytes = await entry.bytes().catch(() => new Uint8Array(24)), v = new DataView(bytes.buffer, bytes.byteOffset);
    // Its size stands where every PNG has it, and is looked at before room is
    // made for that many pixels.
    const width = v.getUint32(16), height = v.getUint32(20);
    if (bytes[1] !== 0x50 || !width || !height || width > MOST_SIDE || height > MOST_SIDE || width * height > MOST_PIXELS) return null;
    const whole = await decode(bytes).catch(() => null);
    if (!whole) return null;
    const { area } = painted(whole.pixels, width, height);
    size ??= [width, height];
    const [x, y] = [(size[0] >> 1) - (width >> 1), (size[1] >> 1) - (height >> 1)];
    const picture = { pixels: cut(whole.pixels, width, area), area: [area[0] + x, area[1] + y, area[2] + x, area[3] + y], opacity: 1, blend: BLENDS[0] };
    const ini = find(part, `${stemOf(name)}.ini`);
    for (const [key, value] of ini ? valuesOf(await textOf(ini.entry)) : []) {
      if (key.toLowerCase() === "opacity") picture.opacity = Math.min(1, Math.max(0, parseFloat(value) || 0));
      else if (key.toLowerCase() === "blend") {
        const blend = BLENDS[parseInt(value, 10) || 0];
        picture.approximate = !blend;
        picture.blend = blend ?? BLENDS[0];
      }
    }
    return picture;
  };

  const parts = [], fileOf = [];
  const addGroup = (part) => {
    const group = parts.push({ name: part, parent: -1, isGroup: true }) - 1;
    for (const f of files.get(part) ?? []) if (/\.png$/i.test(f.name)) fileOf[parts.push({ name: f.name.slice(0, -4), parent: group, isGroup: false }) - 1] = f;
    return group;
  };
  const mouths = addGroup("口"), eyes = addGroup("目");

  // What a part looks like at first: the preset's, or the plain one.
  const firstName = (part) => {
    const chosen = preset.has(part) ? stemOf(preset.get(part)) : null;
    if (chosen !== null && find(part, `${chosen}.png`)) return chosen;
    return ["デフォルト", "普通", "通常"].find((name) => find(part, `${name}.png`)) ?? files.get(part)?.find((f) => /\.png$/i.test(f.name))?.name.slice(0, -4) ?? "";
  };
  // From the back to the front. 他1 to 他3 are three from the folder 他.
  const still = async (keys) => {
    const out = [];
    for (const key of keys) {
      const part = key.replace(/[123]+$/, "");
      if (!files.has(part)) continue;
      // What a face can do without -- a blush, a drop of sweat -- only when
      // the preset puts it there.
      const file = preset.has(key) ? find(part, preset.get(key)) : part === key && key !== "顔色" ? find(part, `${firstName(part)}.png`) : null;
      const picture = file && (await read(part, file));
      if (picture) out.push(picture);
    }
    return out;
  };
  const behind = await still(["後3", "後2", "後1", "後", "体", "顔色"]);
  if (!behind.length) throw new Error("unread");
  const before = await still(["眉", "髪", "他1", "他2", "他3"]);

  // Read when it is first wanted: most of a character's mouths are never sung.
  const known = new Map();
  const get = async (i) => {
    if (!fileOf[i]) return null;
    if (!known.has(i)) known.set(i, await read(parts[parts[i].parent].name, fileOf[i]));
    return known.get(i);
  };
  const isSame = (a, b) => (isEmpty(a.area) || isEmpty(b.area) ? isEmpty(a.area) && isEmpty(b.area) : a.area.join() === b.area.join() && a.pixels.every((v, i) => v === b.pixels[i]));
  const within = (group) => parts.map((_, i) => i).filter((i) => parts[i].parent === group);
  const named = (group, name) => within(group).find((i) => parts[i].name.toLowerCase() === name.toLowerCase()) ?? -1;
  // `name`, `name.0`, `name.1`...: one opening or shutting, shut first. Which
  // end is which differs between characters, so by the pictures.
  const stagesOf = async (group, name) => {
    const found = [];
    for (const i of within(group)) {
      const own = parts[i].name;
      if (!own.toLowerCase().startsWith(name.toLowerCase()) || !/^(\.[0-9]+)?$/.test(own.slice(name.length))) continue;
      const picture = await get(i);
      if (picture) found.push({ i, picture, height: picture.area[3] - picture.area[1] });
    }
    found.sort((a, b) => a.height - b.height);
    // The plain one is the same picture as one of the numbered.
    return found.filter((f, k) => k === 0 || !isSame(found[k - 1].picture, f.picture)).map((f) => f.i);
  };

  let look = noLook();
  const vowelsOf = (name) => [..."aiueo"].map((v) => named(mouths, `${name}.${v}`));
  let mouth = firstName("口");
  // With nothing to say which is the character's own, one that has the vowels.
  if (!preset.has("口")) {
    const stem = within(mouths).map((i) => parts[i].name).filter((n) => /\.a$/i.test(n)).map((n) => n.slice(0, -2)).find((n) => !vowelsOf(n).includes(-1));
    mouth = stem ?? mouth;
  }
  look.mouths.splice(0, 5, ...vowelsOf(mouth));
  const stages = await stagesOf(mouths, mouth);
  if (stages.length > 1) fillByStages(look, stages);
  else {
    // A mouth that does not move by itself: from all of them, as a drawing's.
    const outlines = new Map();
    for (const i of within(mouths)) {
      const vowel = vowelNamed(plainName(parts[i].name)), picture = await get(i);
      if (vowel >= 0 && look.mouths[vowel] < 0) look.mouths[vowel] = i;
      const [width, height] = picture ? [picture.area[2] - picture.area[0], picture.area[3] - picture.area[1]] : [0, 0];
      outlines.set(i, { width, height, filled: width ? painted(picture.pixels, width, height, 127).count / (width * height) : 0 });
    }
    fillByOutline(look, within(mouths), parts, (i) => outlines.get(i));
  }
  if (look.mouths.every((m) => m < 0)) throw new Error("unread");
  const blink = await stagesOf(eyes, firstName("目"));
  if (blink.length) look.open = blink.at(-1);
  if (blink.length > 1) look.shut = blink[0];
  else {
    const ranks = within(eyes).map((i) => [i, shutEyesRank(plainName(parts[i].name))]).filter(([, rank]) => rank >= 0);
    if (ranks.length) look.shut = ranks.reduce((a, b) => (b[1] < a[1] ? b : a))[0];
  }

  const used = new Map(), wear = async (wanted) => {
    look = onlyParts(wanted, parts);
    for (const i of [...look.mouths, look.open, look.shut]) used.set(i, await get(i));
    for (const i of [...used.keys()]) if (![...look.mouths, look.open, look.shut].includes(i)) used.delete(i);
  };
  const guessed = copyOf(look);
  await wear(guessed);
  const [width, height] = size;
  return {
    width, height, look: guessed, parts, mouths, eyes, wear,
    isApproximate: () => [...behind, ...before].some((p) => p.approximate),
    moving: () => shared([...used.values()].reduce((area, p) => (p ? union(area, p.area) : area), NOWHERE), [0, 0, width, height]),
    paint(mouth, isShut, area) {
      const out = new Uint8Array((area[2] - area[0]) * (area[3] - area[1]) * 4);
      for (const p of [...behind, used.get(look.mouths[mouth]), used.get(isShut && look.shut >= 0 ? look.shut : look.open), ...before]) if (p) paintOver(out, area, p);
      return out;
    },
  };
}

// ---------------------------------------------------------------- what a video is drawn from

// `path` of what findPortraits found in `blob`. Throws one of PROBLEMS' or
// "unread".
export async function openDrawing(w, blob, { path, pictures }, decode) {
  const entries = path || pictures ? await unzip(blob).catch(() => []) : [];
  if (pictures) return openPictures(entries, path, decode);
  const own = path ? entries.find((e) => e.path === path) : null;
  if (path && !own) throw new Error("unread");
  return openLayers(w, own ? await own.bytes() : new Uint8Array(await blob.arrayBuffer()));
}

// The whole figure once, with no room left around it, and what moves of it for
// each mouth with the eyes open, then shut: { width, height, body, moving,
// faces }.
export function pictureOf(drawing) {
  const { width, height } = drawing, whole = drawing.paint(CLOSED, false, [0, 0, width, height]), figure = painted(whole, width, height).area;
  if (isEmpty(figure)) throw new Error("unread");
  const moving = shared(drawing.moving(), figure), faces = [];
  if (!isEmpty(moving)) for (const isShut of [false, true]) for (let mouth = 0; mouth < MOUTHS; mouth++) faces.push(drawing.paint(mouth, isShut, moving));
  return {
    width: figure[2] - figure[0], height: figure[3] - figure[1], body: cut(whole, width, figure), faces,
    moving: faces.length ? [moving[0] - figure[0], moving[1] - figure[1], moving[2] - figure[0], moving[3] - figure[1]] : NOWHERE,
  };
}

// How much of each pixel of the smaller picture each of the larger's covers,
// one way: from `first` on, adding up to 1.
function spansOf(from, to, scale, length) {
  return Array.from({ length: to - from }, (_, k) => {
    const start = Math.min(length, (from + k) / scale), end = Math.min(length, (from + k + 1) / scale), first = Math.min(Math.trunc(start), length - 1);
    const weights = [];
    for (let at = first; at < Math.min(Math.max(first + 1, Math.ceil(end)), length); at++) weights.push(Math.max(1e-6, Math.min(end, at + 1) - Math.max(start, at)));
    const total = weights.reduce((a, b) => a + b, 0);
    return { first, weights: weights.map((v) => v / total) };
  });
}
// `wanted` of a picture made `scale` as large, every pixel the average of what
// it covers: a canvas's own scaling leaves out some of a line drawing's lines.
function shrunk(pixels, width, height, wanted, scale) {
  const across = spansOf(wanted[0], wanted[2], scale, width), down = spansOf(wanted[1], wanted[3], scale, height);
  const out = new Uint8Array(across.length * down.length * 4), sums = new Float32Array(across.length * 4);
  down.forEach(({ first, weights }, y) => {
    sums.fill(0);
    weights.forEach((row, r) => {
      const line = (first + r) * width;
      for (let x = 0; x < across.length; x++) {
        const span = across[x];
        for (let k = 0, at = (line + span.first) * 4; k < span.weights.length; k++, at += 4) {
          const weight = span.weights[k] * row;
          for (let c = 0; c < 4; c++) sums[x * 4 + c] += weight * pixels[at + c];
        }
      }
    });
    for (let i = 0, to = y * sums.length; i < sums.length; i++) out[to + i] = sums[i] + 0.5;
  });
  return out;
}

// The same figure `height` tall, no larger than it is.
export function shrunkTo(picture, height) {
  if (height <= 0 || height >= picture.height) return picture;
  const scale = height / picture.height, width = Math.max(1, Math.round(picture.width * scale)), all = [0, 0, width, height];
  const shrink = (pixels, wanted) => shrunk(pixels, picture.width, picture.height, wanted, scale), small = { width, height, body: shrink(picture.body, all), moving: NOWHERE, faces: [] };
  if (!picture.faces.length) return small;
  // Whole pixels of the small one, each averaged over what it covers of the
  // whole figure: no seam round what moves.
  const [left, top, right, bottom] = picture.moving.map((v) => v * scale), figure = picture.body.slice();
  small.moving = shared([Math.floor(left), Math.floor(top), Math.ceil(right), Math.ceil(bottom)], all);
  small.faces = picture.faces.map((face) => {
    put(figure, picture.width, face, picture.moving);
    return shrink(figure, small.moving);
  });
  return small;
}

// As a canvas has them.
function forCanvas(pixels) {
  const out = new Uint8ClampedArray(pixels.length);
  for (let i = 0; i < pixels.length; i += 4) {
    const alpha = pixels[i + 3];
    if (!alpha) continue;
    out[i] = (pixels[i + 2] * 255) / alpha;
    out[i + 1] = (pixels[i + 1] * 255) / alpha;
    out[i + 2] = (pixels[i] * 255) / alpha;
    out[i + 3] = alpha;
  }
  return out;
}
// The picture as scene.js draws it, about `height` tall. A size being dragged
// stops at every so many pixels only (PortraitShelf.cpp).
const STEP = 32, fitted = new WeakMap();
export function fittedTo(picture, height) {
  const wanted = Math.min(picture.height, Math.ceil(Math.max(1, height) / STEP) * STEP);
  if (!fitted.has(picture)) fitted.set(picture, new Map());
  const made = fitted.get(picture);
  if (!made.has(wanted)) {
    if (made.size > 6) made.clear();
    const small = shrunkTo(picture, wanted);
    made.set(wanted, { ...small, body: forCanvas(small.body), faces: small.faces.map(forCanvas) });
  }
  return made.get(wanted);
}

// ---------------------------------------------------------------- at a moment

// Whether the eyes are shut: a blink every four seconds or so, worked out from
// the time alone, so a preview and an export blink alike. Somewhere in the
// middle of each stretch, and where is different for each: a blink on the dot
// is a machine's.
const EVERY = 4, SHUT = 0.12;
export function isBlinkingAt(seconds) {
  if (seconds < 0) return false;
  const turn = Math.floor(seconds / EVERY), whole = (v) => BigInt.asUintN(64, v);
  let mixed = whole(BigInt(turn) * 0x9e3779b97f4a7c15n + 0x632be59bd9b4e019n);
  mixed = whole((mixed ^ (mixed >> 30n)) * 0xbf58476d1ce4e5b9n);
  mixed ^= mixed >> 31n;
  const start = turn * EVERY + 1 + (2 * Number(mixed % 1024n)) / 1024;
  return seconds >= start && seconds < start + SHUT;
}

// What the mouth of whoever sings is at: `mouths` are web/src/video.rs's.
export function mouthAt(mouths, beat) {
  const last = mouths.findLast((m) => m[0] <= beat);
  return last && beat < last[1] ? last[2] : CLOSED;
}

// Where it stands in the frame (VisualRenderer.cpp's getPortraitPlace): on the
// bottom, and nearer rather than higher once its head is as high as it goes.
const HIGHEST_HEAD = 0.36;
export function placeOf({ size, across, position }, picture, [width, height]) {
  const tall = size * height, wide = (tall * picture.width) / picture.height;
  return { x: across * width - wide / 2, y: Math.max(height - tall, HIGHEST_HEAD * height) + (position - 0.5) * height, width: wide, height: tall };
}

// ---------------------------------------------------------------- the Worker

async function decodePng(bytes) {
  const picture = await createImageBitmap(new Blob([bytes], { type: "image/png" }), { colorSpaceConversion: "none" }), { width, height } = picture;
  const g = new OffscreenCanvas(width, height).getContext("2d", { willReadFrequently: true });
  g.drawImage(picture, 0, 0);
  picture.close();
  const { data } = g.getImageData(0, 0, width, height), pixels = new Uint8Array(data.length);
  for (let i = 0; i < data.length; i += 4) {
    const alpha = data[i + 3];
    for (let c = 0; c < 3; c++) pixels[i + c] = (data[i + 2 - c] * alpha) / 255 + 0.5;
    pixels[i + 3] = alpha;
  }
  return { width, height, pixels };
}

// First { module, blob, source, look }, `look` null for the one guessed; then,
// from who tries others, { look } each. → { picture, about } or { problem },
// in turn: `about` is what there is to choose from.
if (typeof WorkerGlobalScope !== "undefined" && self instanceof WorkerGlobalScope) {
  let drawing = null, isPictures = false, turn = Promise.resolve();
  const answer = async ({ module, blob, source, look }) => {
    try {
      if (source) isPictures = source.pictures;
      drawing ??= await openDrawing((await WebAssembly.instantiate(module, {})).exports, blob, source, decodePng);
      if (look) await drawing.wear(look);
      const picture = pictureOf(drawing), { parts, mouths, eyes } = drawing;
      self.postMessage({ picture, about: { parts, mouths, eyes, isPictures, look: drawing.look, isApproximate: drawing.isApproximate() } }, [picture.body.buffer, ...picture.faces.map((f) => f.buffer)]);
    } catch (e) {
      self.postMessage({ problem: e.message });
    }
  };
  self.onmessage = ({ data }) => (turn = turn.then(() => answer(data)));
}
