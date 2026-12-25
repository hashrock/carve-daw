// The song being worked on, kept in this browser (IndexedDB) as it is edited,
// so closing the page loses nothing. A copy to keep is a file: Save.

const open = () =>
  new Promise((resolve, reject) => {
    const request = indexedDB.open("carve", 1);
    request.onupgradeneeded = () => request.result.createObjectStore("songs");
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });

async function run(mode, use) {
  const db = await open();
  try {
    return await new Promise((resolve, reject) => {
      const transaction = db.transaction("songs", mode);
      const request = use(transaction.objectStore("songs"));
      transaction.oncomplete = () => resolve(request.result);
      transaction.onerror = transaction.onabort = () => reject(transaction.error);
    });
  } finally {
    db.close();
  }
}

// { name, file, unsaved }: the file's name and its bytes.
export const keep = (song) => run("readwrite", (songs) => songs.put(song, "current"));
export const kept = () => run("readonly", (songs) => songs.get("current"));
