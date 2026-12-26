// Writes the song as a WAV, or as a video, in a Worker of its own: it takes a
// while, and the song plays on meanwhile.

import { Engine } from "./engine.js";
import { makeVideo } from "./video.js";

// 24 bits, the app's default. `samples` are interleaved stereo.
export function wav(samples, rate) {
  const bytes = samples.length * 3;
  const out = new DataView(new ArrayBuffer(44 + bytes + (bytes % 2)));
  const text = (at, s) => [...s].forEach((c, i) => out.setUint8(at + i, c.charCodeAt(0)));
  text(0, "RIFF");
  out.setUint32(4, out.byteLength - 8, true);
  text(8, "WAVEfmt ");
  out.setUint32(16, 16, true);
  out.setUint16(20, 1, true);
  out.setUint16(22, 2, true);
  out.setUint32(24, rate, true);
  out.setUint32(28, rate * 6, true);
  out.setUint16(32, 6, true);
  out.setUint16(34, 24, true);
  text(36, "data");
  out.setUint32(40, bytes, true);
  for (let i = 0, at = 44; i < samples.length; i++, at += 3) {
    const v = Math.round(Math.min(1, Math.max(-1, samples[i])) * 8388607);
    out.setInt8(at + 2, v >> 16);
    out.setUint16(at, v & 0xffff, true);
  }
  return out.buffer;
}

if (typeof WorkerGlobalScope !== "undefined" && self instanceof WorkerGlobalScope)
  (() => {
    let engine = null, rate = 0, video = null;
    const failed = () => self.postMessage({ error: new TextDecoder().decode(engine.error()) });
    self.onmessage = async ({ data }) => {
      if (data.sung) return engine.giveSung(data.serial, data.sung);
      if (data.module) {
        engine = new Engine(data.module);
        engine.start((rate = data.rate));
        engine.standIn(true);
        video = data.video ?? null;
        if (data.dictionary) engine.giveDictionary(data.dictionary);
        for (const f of data.files) engine.giveFile(f.key, f);
        // Every note is sung before any is written: { go } comes after the
        // last of them.
        return engine.open(data.song) ? self.postMessage({ asks: engine.asks() }) : failed();
      }
      const samples = engine.export(rate);
      if (!samples) return failed();
      if (video) {
        try {
          return self.postMessage({ file: await makeVideo(samples, rate, video, (progress) => self.postMessage({ progress })) });
        } catch (e) {
          return self.postMessage({ error: e.message });
        }
      }
      const file = wav(samples, rate);
      self.postMessage({ file }, [file]);
    };
  })();
