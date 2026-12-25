// The song being worked on, kept in this browser (IndexedDB) as it is edited,
// so closing the page loses nothing: the song, and the files it plays, which
// change seldom, apart. A copy to keep is a file: Save.

const open = () =>
  new Promise((resolve, reject) => {
    const request = indexedDB.open("carve", 2);
    request.onupgradeneeded = () => {
      const there = request.result.objectStoreNames;
      for (const name of ["songs", "files"]) if (!there.contains(name)) request.result.createObjectStore(name);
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
export const forgetFiles = () => run("files", "readwrite", (files) => files.clear());
export async function keptFiles() {
  const [keys, all] = await Promise.all([run("files", "readonly", (f) => f.getAllKeys()), run("files", "readonly", (f) => f.getAll())]);
  return keys.map((key, i) => [key, new Blob([all[i]])]);
}
