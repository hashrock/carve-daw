// Sings the page's notes off its thread. One recording takes a third of a
// second or so to take apart and a tenth to sing from, so what was taken
// apart lately is kept, as the app keeps it.

import { Singer } from "./singer.js";

const KEPT = 24; // recordings; a few MB each

let module = null, singer = null;
let kept = new Map(); // key -> recording, the latest last

function recordingFor({ key, samples, rate }) {
  let recording = kept.get(key);
  if (recording) kept.delete(key);
  else recording = singer.analyse(samples, rate);
  kept.set(key, recording);
  if (kept.size > KEPT) {
    const [oldest, r] = kept.entries().next().value;
    kept.delete(oldest);
    singer.free(r);
  }
  return recording;
}

onmessage = ({ data }) => {
  if (data.module) {
    module = data.module;
    return;
  }
  try {
    singer ??= new Singer(module);
    const audio = singer.sing(recordingFor(data), data.request);
    postMessage({ id: data.id, audio, rate: data.rate }, [audio.buffer]);
  } catch (e) {
    // A trap leaves the wasm unusable: the next note starts a fresh one.
    if (e instanceof WebAssembly.RuntimeError) {
      singer = null;
      kept = new Map();
    }
    postMessage({ id: data.id, error: e.message });
  }
};
