// A .carve exported by the wasm, for scripts/check-web-song.sh to compare
// with the app: node export.mjs <in.carve> <out.f32> [rate]
import { readFileSync, writeFileSync } from "node:fs";
import { Engine } from "./www/engine.js";

const [song, out, rate = "44100"] = process.argv.slice(2);
const engine = new Engine(new WebAssembly.Module(readFileSync(new URL("www/carve_web_app.wasm", import.meta.url))));
engine.start(Number(rate));
const samples = engine.open(readFileSync(song)) && engine.export(Number(rate));
if (!samples) throw new Error(new TextDecoder().decode(engine.error()));
writeFileSync(out, new Uint8Array(samples.buffer));
