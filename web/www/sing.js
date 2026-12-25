// Sings notes, in a Worker of its own: each takes some ten milliseconds, far
// longer than a block of the song lasts. choir.js has several.

import { Engine } from "./engine.js";

// { name (the recording), blob, request } → { audio, rate, hz } or { error }.
export async function sing(engine, { name, blob, request }) {
  if (!engine.hasRecording(name)) {
    if (!blob) return { missing: true };
    if (!engine.giveRecording(name, new Uint8Array(await blob.arrayBuffer()))) return { error: engine.error() };
  }
  return engine.sing(name, request) ?? { error: engine.error() };
}

if (typeof WorkerGlobalScope !== "undefined" && self instanceof WorkerGlobalScope) {
  let engine = null;
  self.onmessage = async ({ data }) => {
    if (data.module) return (engine = new Engine(data.module));
    let sung;
    try {
      sung = await sing(engine, data);
    } catch (e) {
      sung = { error: new TextEncoder().encode(e.message) };
    }
    self.postMessage(sung, sung.audio ? [sung.audio.buffer] : []);
  };
}
