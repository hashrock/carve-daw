// A UTAU voicebank found among files somebody chose: its folder, its text and
// its recordings. What the text says is carve-core's to read (web/src/
// singer.rs). No DOM here: check.mjs and export.mjs run it in node.

// Names are compared as text, and macOS writes が as two characters.
export const plain = (path) => path.replaceAll("\\", "/").normalize("NFC").toLowerCase();
const encode = (text) => new TextEncoder().encode(text);

// UTF-8 when it is valid UTF-8, or else the Shift_JIS Windows' UTAU wrote.
export function decodeText(bytes) {
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(bytes);
  } catch {
    return new TextDecoder("shift_jis").decode(bytes);
  }
}

const folderOf = (path) => path.slice(0, Math.max(0, path.lastIndexOf("/")));
const lastOf = (path) => path.slice(path.lastIndexOf("/") + 1);
export const within = (folder, path) => folder === "" || path.startsWith(`${folder}/`);

// The folders in `files` ([{ path, blob }]) that are voicebanks: a
// character.txt with an oto.ini beside it or under it, or, for a bank with
// none, the highest folder an app would look for its oto.ini from (two down).
export function banksIn(files) {
  const paths = files.map((f) => f.path.replaceAll("\\", "/"));
  const otos = paths.filter((p) => plain(lastOf(p)) === "oto.ini").map(folderOf);
  const named = [...new Set(paths.filter((p) => plain(lastOf(p)) === "character.txt").map(folderOf))].filter((f) => otos.some((o) => o === f || within(f, o)));
  const outer = named.filter((f) => !named.some((g) => g !== f && within(g, f)));
  const found = new Set(outer);
  for (const oto of otos) {
    if (outer.some((f) => f === oto || within(f, oto))) continue;
    let folder = oto;
    for (let up = 0; up < 2 && folder.includes("/"); up++) folder = folderOf(folder);
    found.add(folder);
  }
  return [...found].filter((f) => ![...found].some((g) => g !== f && within(g, f)));
}

// The one `name` is the folder of; null for none.
export function bankNamed(files, name) {
  const folders = new Set();
  for (const { path } of files) {
    if (plain(lastOf(path)) !== "oto.ini") continue;
    let folder = folderOf(path.replaceAll("\\", "/"));
    for (let up = 0; up < 3 && folder; up++, folder = folderOf(folder)) if (plain(lastOf(folder)) === plain(name)) folders.add(folder);
  }
  return [...folders].sort((a, b) => a.length - b.length)[0] ?? null;
}

// `folder`'s bank: { name, text (for Engine.giveFile), files: path from the
// folder, plain → blob }.
export async function readBank(files, folder) {
  const inside = new Map();
  const otos = [];
  for (const { path, blob } of files) {
    const whole = path.replaceAll("\\", "/");
    if (!within(folder, whole)) continue;
    const from = whole.slice(folder ? folder.length + 1 : 0);
    inside.set(plain(from), blob);
    if (plain(lastOf(from)) === "oto.ini" && from.split("/").length <= 3) otos.push([folderOf(from), blob]);
  }
  const read = async (blob) => (blob ? decodeText(new Uint8Array(await blob.arrayBuffer())) : "");
  // Its own first, then its subfolders' by name, each with its own after it:
  // of two recordings with one name the first is sung.
  otos.sort(([a], [b]) => {
    const [x, y] = [a, b].map((f) => (f ? plain(f).split("/") : []));
    for (let i = 0; i < Math.min(x.length, y.length); i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1;
    return x.length - y.length;
  });
  const character = await read(inside.get("character.txt"));
  const text = {
    otos: await Promise.all(otos.map(async ([f, blob]) => [f, (await read(blob)).normalize("NFC")])),
    prefixMap: (await read(inside.get("prefix.map"))).normalize("NFC"),
    characterYaml: await read(inside.get("character.yaml")),
  };
  return {
    name: character.match(/^\s*name\s*[=:：]\s*(.+?)\s*$/im)?.[1] || lastOf(folder),
    text: encode(JSON.stringify(text)),
    // What is not a recording is not asked for again.
    files: new Map([...inside].filter(([path]) => path.endsWith(".wav"))),
  };
}
