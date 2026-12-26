// A song packed with its files is a zip, as the app packs one
// (src/model/SongBundle.h): read and written here with nothing but what a
// browser has.

import { decodeText } from "./voicebank.js";

const CRC = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1;
  return n >>> 0;
});
function crcOf(bytes) {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) c = CRC[(c ^ bytes[i]) & 255] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

const END = 0x06054b50, ENTRY = 0x02014b50, LOCAL = 0x04034b50;

// The files in a zip: [{ path, size, bytes() }]. Throws for what is not one.
export async function unzip(blob) {
  const tail = new DataView(await blob.slice(Math.max(0, blob.size - 65557)).arrayBuffer());
  let end = tail.byteLength - 22;
  while (end >= 0 && tail.getUint32(end, true) !== END) end--;
  if (end < 0) throw new Error("not a zip");
  const count = tail.getUint16(end + 10, true), size = tail.getUint32(end + 12, true), start = tail.getUint32(end + 16, true);
  if (start === 0xffffffff) throw new Error("a zip over 4 GB");
  const list = new DataView(await blob.slice(start, start + size).arrayBuffer());
  const files = [];
  for (let i = 0, at = 0; i < count && at + 46 <= list.byteLength && list.getUint32(at, true) === ENTRY; i++) {
    const [flags, method] = [list.getUint16(at + 8, true), list.getUint16(at + 10, true)];
    const [packed, unpacked, name, extra, comment] = [list.getUint32(at + 20, true), list.getUint32(at + 24, true), list.getUint16(at + 28, true), list.getUint16(at + 30, true), list.getUint16(at + 32, true)];
    const from = list.getUint32(at + 42, true);
    // UTAU's voicebanks were packed on Windows, their names in Shift_JIS.
    const path = decodeText(new Uint8Array(list.buffer, at + 46, name)).replaceAll("\\", "/");
    at += 46 + name + extra + comment;
    if (path.endsWith("/")) continue;
    files.push({
      path,
      size: unpacked,
      async bytes() {
        if (flags & 1 || (method !== 0 && method !== 8)) throw new Error(`${path}: a kind of zip this cannot read`);
        const head = new DataView(await blob.slice(from, from + 30).arrayBuffer());
        if (head.byteLength < 30 || head.getUint32(0, true) !== LOCAL) throw new Error(`${path}: a broken zip`);
        const body = from + 30 + head.getUint16(26, true) + head.getUint16(28, true);
        const data = blob.slice(body, body + packed);
        return new Uint8Array(await (method === 0 ? data : new Response(data.stream().pipeThrough(new DecompressionStream("deflate-raw")))).arrayBuffer());
      },
    });
  }
  return files;
}

// `files`: [path, bytes]. Stored as they are: sound hardly gets smaller.
export function zip(files) {
  const parts = [], entries = [];
  let at = 0;
  for (const [path, bytes] of files) {
    const name = new TextEncoder().encode(path);
    // Shared by the file's own head and its entry in the list: made by a
    // version 2.0, names in UTF-8, stored, on 1 January 1980.
    const about = (view, p) => {
      [20, 0x800, 0, 0, 0x21].forEach((v, i) => view.setUint16(p + i * 2, v, true));
      [crcOf(bytes), bytes.length, bytes.length].forEach((v, i) => view.setUint32(p + 10 + i * 4, v, true));
      view.setUint16(p + 22, name.length, true);
    };
    const head = new DataView(new ArrayBuffer(30)), entry = new DataView(new ArrayBuffer(46));
    head.setUint32(0, LOCAL, true);
    about(head, 4);
    entry.setUint32(0, ENTRY, true);
    entry.setUint16(4, 20, true);
    about(entry, 6);
    entry.setUint32(42, at, true);
    parts.push(head, name, bytes);
    entries.push(entry, name);
    at += 30 + name.length + bytes.length;
  }
  const size = entries.reduce((n, e) => n + e.byteLength, 0);
  if (at + size > 0xffffffff || files.length > 0xffff) throw new Error("over 4 GB");
  const end = new DataView(new ArrayBuffer(22));
  end.setUint32(0, END, true);
  for (const p of [8, 10]) end.setUint16(p, files.length, true);
  end.setUint32(12, size, true);
  end.setUint32(16, at, true);
  return new Blob([...parts, ...entries, end], { type: "application/zip" });
}
