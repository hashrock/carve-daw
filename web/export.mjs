// A .carve exported by the wasm, for scripts/check-web-song.sh to compare
// with the app: node export.mjs <in.carve> <out.f32> [rate]
import { existsSync, readFileSync, readdirSync, statSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { Engine } from "./www/engine.js";
import { isSfz } from "./www/sfz.js";
import { Media } from "./www/media.js";
import { sing } from "./www/sing.js";
import { plain, readBank } from "./www/voicebank.js";

const [song, out, rate = "44100"] = process.argv.slice(2);
const module = new WebAssembly.Module(readFileSync(new URL("www/carve_web_app.wasm", import.meta.url)));
const engine = new Engine(module);
engine.giveDictionary(readFileSync(new URL("../assets/voice/en-dict.txt", import.meta.url)));
const banks = new Map();
engine.start(Number(rate));
// The files the song names, as the page gives them.
if (engine.openDocument(readFileSync(song))) {
  const { rows } = JSON.parse(new TextDecoder().decode(engine.view()));
  for (const { key } of rows.flatMap((r) => [...r.sounds, ...r.clips])) {
    if (!key || !existsSync(key)) continue;
    if (statSync(key).isDirectory()) {
      const paths = readdirSync(key, { recursive: true }).filter((path) => statSync(join(key, path)).isFile());
      const bank = await readBank(paths.map((path) => ({ path: `bank/${path}`, blob: new Blob([/\.wav$/i.test(path) ? path : readFileSync(join(key, path))]) })), "bank");
      // What a recording's file is read from when it is sung.
      banks.set(key, new Map(paths.map((path) => [plain(path), join(key, path)])));
      engine.giveFile(new TextEncoder().encode(key), { bank: bank.text });
      continue;
    }
    if (isSfz(key)) {
      const folder = dirname(key), media = new Media(() => engine);
      const paths = readdirSync(folder, { recursive: true }).map((path) => join(folder, path)).filter((path) => statSync(path).isFile());
      media.addSfz(key, await media.readSfz(paths.map((path) => ({ path, blob: new Blob([readFileSync(path)]) })), key));
      const message = media.message(key);
      if (!engine.giveFile(message.key, message)) throw new Error(new TextDecoder().decode(engine.error()));
      continue;
    }
    const bytes = readFileSync(key);
    if (!engine.giveFile(new TextEncoder().encode(key), engine.readSound(bytes) ?? { font: bytes })) throw new Error(new TextDecoder().decode(engine.error()));
  }
}
const opened = engine.open(readFileSync(song));
if (opened) {
  const singer = new Engine(module);
  for (const [serial, bank, path, request] of JSON.parse(new TextDecoder().decode(engine.asks()))) {
    const file = banks.get(bank).get(plain(path));
    const sung = await sing(singer, { name: `${bank}|${path}`, blob: file && new Blob([readFileSync(file)]), request: new TextEncoder().encode(request) });
    if (sung.audio) engine.giveSung(serial, sung);
    else console.error(path, sung.missing ? "is not there" : new TextDecoder().decode(sung.error));
  }
}
const samples = opened && engine.export(Number(rate));
if (!samples) throw new Error(new TextDecoder().decode(engine.error()));
writeFileSync(out, new Uint8Array(samples.buffer));
