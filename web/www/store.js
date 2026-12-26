// The song being worked on, kept in this browser (IndexedDB) as it is edited,
// so closing the page loses nothing: the song, and the files it plays, which
// change seldom, apart. A copy to keep is a file: Save.

const open = () =>
  new Promise((resolve, reject) => {
    const request = indexedDB.open("carve", 6);
    request.onupgradeneeded = () => {
      const there = request.result.objectStoreNames;
      for (const name of ["songs", "files", "banks", "recordings", "sfz", "portraits", "characters"]) if (!there.contains(name)) request.result.createObjectStore(name);
    };
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });

async function run(store, mode, use) {
  const db = await open();
  try {
    return await new Promise((resolve, reject) => {
      const transaction = db.transaction(store, mode);
      const request = use(transaction.objectStore(store));
      transaction.oncomplete = () => resolve(request.result);
      transaction.onerror = transaction.onabort = () => reject(transaction.error);
    });
  } finally {
    db.close();
  }
}

// { name, file, unsaved }: the file's name and its bytes.
export const keep = (song) => run("songs", "readwrite", (songs) => songs.put(song, "current"));
export const kept = () => run("songs", "readonly", (songs) => songs.get("current"));

// By what the song calls them. Their bytes, not the Blob they came in: one
// from a file on disk is gone when the file is.
export const keepFile = async (key, blob) => {
  const bytes = await blob.arrayBuffer();
  return run("files", "readwrite", (files) => files.put(bytes, key));
};
export const forgetFiles = () => Promise.all(["files", "banks", "recordings", "sfz"].map((name) => run(name, "readwrite", (store) => store.clear())));
export const forgetAll = () => Promise.all([run("songs", "readwrite", (songs) => songs.clear()), forgetFiles()]);
// An SFZ, with the recordings it plays, unless they are too many to write
// down: it is asked for again then.
const MOST_KEPT = 256 << 20;
export async function keepSfz(key, { path, texts, given }) {
  const files = await Promise.all([...texts, ...given].map(async ([name, blob]) => [name, await blob.arrayBuffer()]));
  if (files.reduce((sum, [, bytes]) => sum + bytes.byteLength, 0) > MOST_KEPT) return;
  await run("sfz", "readwrite", (store) => store.put({ path, files }, key));
}
export async function keptSfzs() {
  const [keys, all] = await Promise.all([run("sfz", "readonly", (s) => s.getAllKeys()), run("sfz", "readonly", (s) => s.getAll())]);
  return keys.map((key, i) => [key, all[i].path, all[i].files.map(([path, bytes]) => ({ path, blob: new Blob([bytes]) }))]);
}
// The files characters were chosen from, by their SHA-256: for every song that
// names them, so they stay as songs come and go.
export const keepPortrait = async (hash, name, blob) => {
  const bytes = await blob.arrayBuffer();
  return run("portraits", "readwrite", (p) => p.put({ name, bytes }, hash));
};
export const keptPortraits = () => run("portraits", "readonly", (p) => p.getAllKeys());
export async function keptPortrait(hash) {
  const kept = await run("portraits", "readonly", (p) => p.get(hash));
  return kept ? { name: kept.name, blob: new Blob([kept.bytes]) } : null;
}
export const forgetPortrait = (hash) => run("portraits", "readwrite", (p) => p.delete(hash));
// What is chosen of each character in them (portraits.js), by its key.
export const keepCharacter = (key, chosen) => run("characters", "readwrite", (c) => c.put(chosen, key));
export const keptCharacters = () => run("characters", "readonly", (c) => c.getAll());
export const forgetCharacter = (key) => run("characters", "readwrite", (c) => c.delete(key));
export const forgetPortraits = () => Promise.all(["portraits", "characters"].map((name) => run(name, "readwrite", (store) => store.clear())));
// A voicebank: its text, and of its recordings those the song has sung. The
// rest can be hundreds of megabytes.
export const keepBank = (key, { name, text }) => run("banks", "readwrite", (banks) => banks.put({ name, text }, key));
export async function keptBanks() {
  const [keys, all] = await Promise.all([run("banks", "readonly", (b) => b.getAllKeys()), run("banks", "readonly", (b) => b.getAll())]);
  return keys.map((key, i) => [key, all[i]]);
}
export const keepRecording = async (key, path, blob) => {
  const bytes = await blob.arrayBuffer();
  return run("recordings", "readwrite", (r) => r.put(bytes, [key, path]));
};
export async function keptRecording(key, path) {
  const bytes = await run("recordings", "readonly", (r) => r.get([key, path]));
  return bytes ? new Blob([bytes]) : null;
}
export async function keptFiles() {
  const [keys, all] = await Promise.all([run("files", "readonly", (f) => f.getAllKeys()), run("files", "readonly", (f) => f.getAll())]);
  return keys.map((key, i) => [key, new Blob([all[i]])]);
}
