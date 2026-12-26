// Writes a video of the song: each picture drawn (scene.js, logo.js) and
// encoded by the browser (WebCodecs), with the song as it is exported, into
// one MP4 (mp4.js). In export.js's Worker.
// As the app's own: src/export/VideoEncoderCommon.cpp and VideoEncoderApple.mm.

import { drawLogo, LOGO_SECONDS } from "./logo.js";
import { aacConfig, mp4 } from "./mp4.js";
import { beatAt, FPS, Scene, sizeOf } from "./scene.js";
import { NEEDED, WINDOW } from "./spectrum.js";

const KEY_EVERY = 60;
// The song's last picture goes to black under the logo's first line.
const FADE = 0.3;
// Pictures handed over and not yet encoded: enough to keep it busy.
const AHEAD = 6;
const PACKET = 1024;

// H.264 High, Main and Baseline, at the level for 720p30.
const pictureConfigs = ([width, height]) =>
  ["64001f", "4d001f", "42001f"].map((profile) => ({ codec: `avc1.${profile}`, width, height, bitrate: 8e6, framerate: FPS, avc: { format: "avc" } }));
const soundConfigs = (rate) => [256e3, 192e3, 128e3].map((bitrate) => ({ codec: "mp4a.40.2", sampleRate: rate, numberOfChannels: 2, bitrate }));

async function firstSupported(encoder, configs) {
  for (const config of configs) if ((await encoder.isConfigSupported(config).catch(() => null))?.supported) return config;
  return null;
}

// Rates an AAC of any encoder's has.
export const videoRate = (rate) => (rate === 44100 ? 44100 : 48000);

// What this browser cannot do of it: "none", "picture" or "sound"; or null.
export async function cannotMakeVideo(rate) {
  if (typeof VideoEncoder === "undefined" || typeof VideoFrame === "undefined" || typeof OffscreenCanvas === "undefined") return "none";
  if (!(await firstSupported(VideoEncoder, pictureConfigs(sizeOf(true))))) return "picture";
  if (typeof AudioEncoder === "undefined" || !(await firstSupported(AudioEncoder, soundConfigs(videoRate(rate))))) return "sound";
  return null;
}

const bytesOf = (chunk) => {
  const data = new Uint8Array(chunk.byteLength);
  chunk.copyTo(data);
  return data;
};
const described = (config) => {
  const d = config?.description;
  return d ? new Uint8Array(ArrayBuffer.isView(d) ? d.buffer.slice(d.byteOffset, d.byteOffset + d.byteLength) : d.slice(0)) : null;
};

// Feeds an encoder no faster than it goes; what goes wrong in it is thrown
// where it is fed.
class Feeder {
  constructor(Encoder, config, output) {
    this.failed = null;
    this.encoder = new Encoder({ output, error: (e) => (this.failed = e) });
    this.encoder.configure(config);
  }
  async give(what, options) {
    if (this.failed) throw this.failed;
    this.encoder.encode(what, options);
    what.close();
    while (!this.failed && this.encoder.encodeQueueSize > AHEAD)
      await new Promise((resolve) => {
        // Not every browser says when.
        const late = setTimeout(resolve, 20);
        this.encoder.addEventListener?.("dequeue", () => (clearTimeout(late), resolve()), { once: true });
      });
  }
  async end() {
    if (!this.failed) await this.encoder.flush().catch((e) => (this.failed ??= e));
    if (this.failed) throw this.failed;
    this.encoder.close();
  }
}

// `samples(from, frames)`: interleaved stereo. → { config, packets }.
async function encodeSound(config, total, samples, progress = () => {}) {
  const packets = [], BLOCK = PACKET * 16;
  let told = null;
  const feeder = new Feeder(AudioEncoder, config, (chunk, about) => {
    told ??= described(about?.decoderConfig);
    packets.push(bytesOf(chunk));
  });
  for (let at = 0; at < total; at += BLOCK) {
    const frames = Math.min(BLOCK, total - at);
    await feeder.give(new AudioData({ format: "f32", sampleRate: config.sampleRate, numberOfFrames: frames, numberOfChannels: 2, timestamp: Math.round((at / config.sampleRate) * 1e6), data: samples(at, frames) }));
    progress(Math.min(1, (at + BLOCK) / total));
  }
  await feeder.end();
  // An ASC is two to five bytes; what is longer is wrapped in more.
  return { config: told && told.length <= 5 ? told : aacConfig(config.sampleRate, 2), packets };
}

// What an encoder puts before the sound it was given differs from one to the
// next, and none says: a click encoded and decoded again tells.
const CLICK = 6000, USUAL_SKIP = 2112;
async function leadOf(config) {
  if (typeof AudioDecoder === "undefined") return USUAL_SKIP;
  try {
    const { config: description, packets } = await encodeSound(config, CLICK * 2, (from, frames) => {
      const out = new Float32Array(frames * 2);
      for (let i = 0; i < frames; i++) {
        const off = Math.abs(from + i - CLICK) / 5;
        if (off < 1) out.fill(0.9 * Math.cos((off * Math.PI) / 2) ** 2, i * 2, i * 2 + 2);
      }
      return out;
    });
    let at = 0, loudest = 0, found = 0;
    const decoder = new AudioDecoder({
      output(data) {
        const samples = new Float32Array(data.numberOfFrames);
        data.copyTo(samples, { planeIndex: 0, format: "f32-planar" });
        samples.forEach((v, i) => Math.abs(v) > loudest && ([loudest, found] = [Math.abs(v), at + i]));
        at += data.numberOfFrames;
        data.close();
      },
      error() {},
    });
    decoder.configure({ codec: config.codec, sampleRate: config.sampleRate, numberOfChannels: 2, description });
    packets.forEach((data, i) => decoder.decode(new EncodedAudioChunk({ type: "key", timestamp: Math.round((i * PACKET * 1e6) / config.sampleRate), data })));
    await decoder.flush();
    decoder.close();
    const lead = found - CLICK;
    return loudest > 0.1 && lead > -16 && lead < 8192 ? Math.max(0, lead) : USUAL_SKIP;
  } catch {
    return USUAL_SKIP;
  }
}

// What a spectrum at a moment is of: the last of its windows centred on the
// frame, so that a hit shows as it is heard. Silence outside the song.
function around(samples, rate, seconds) {
  const first = Math.floor(seconds * rate) + WINDOW / 2 - NEEDED, mono = new Float32Array(NEEDED);
  for (let i = Math.max(0, -first); i < NEEDED && (first + i) * 2 < samples.length; i++) mono[i] = (samples[(first + i) * 2] + samples[(first + i) * 2 + 1]) / 2;
  return mono;
}

// `samples`: the song, interleaved stereo at `rate`. `job`: visuals.js's
// sceneJob, with `logo`. → the MP4 as a Blob.
export async function makeVideo(samples, rate, job, progress) {
  const size = sizeOf(job.portrait), [width, height] = size;
  const pictureConfig = await firstSupported(VideoEncoder, pictureConfigs(size)), soundConfig = await firstSupported(AudioEncoder, soundConfigs(rate));
  if (!pictureConfig || !soundConfig) throw new Error("no encoder");

  const songFrames = Math.max(1, Math.ceil((samples.length / 2 / rate) * FPS));
  const total = songFrames + (job.logo ? Math.round(LOGO_SECONDS * FPS) : 0);
  // The sound to the last picture's end: silence, past the song's.
  const soundFrames = Math.round((total * rate) / FPS);
  const lead = await leadOf(soundConfig);
  const padded = soundFrames + lead; // so that the last of it comes out too
  const sound = await encodeSound(soundConfig, padded, (from, frames) => {
    const out = new Float32Array(frames * 2);
    if (from * 2 < samples.length) out.set(samples.subarray(from * 2, (from + frames) * 2));
    return out;
  }, (p) => progress(p * 0.1));

  const scene = new Scene(job), canvas = new OffscreenCanvas(width, height), g = canvas.getContext("2d", { alpha: false });
  const pictures = [];
  let config = null, colour = null;
  const feeder = new Feeder(VideoEncoder, pictureConfig, (chunk, about) => {
    config ??= described(about?.decoderConfig);
    colour ??= about?.decoderConfig?.colorSpace ?? null;
    pictures.push({ data: bytesOf(chunk), key: chunk.type === "key", frame: Math.round((chunk.timestamp * FPS) / 1e6) });
  });
  for (let i = 0; i < total; i++) {
    const after = (i - songFrames) / FPS;
    if (after < FADE) {
      const seconds = Math.min(i, songFrames - 1) / FPS;
      scene.draw(g, beatAt(job.tempo, seconds), () => ({ mono: around(samples, rate, seconds), rate }), seconds);
      g.globalAlpha = 1;
    }
    if (after >= 0) {
      if (after < FADE) {
        g.fillStyle = `rgba(0, 0, 0, ${after / FADE})`;
        g.fillRect(0, 0, width, height);
      }
      drawLogo(g, width, height, after, after >= FADE);
    }
    await feeder.give(new VideoFrame(canvas, { timestamp: Math.round((i * 1e6) / FPS), duration: Math.round(1e6 / FPS) }), { keyFrame: i % KEY_EVERY === 0 });
    if (i % 10 === 0) progress(0.1 + (0.9 * i) / total);
  }
  await feeder.end();
  if (!config || pictures.length !== total) throw new Error(`${pictures.length} of ${total} pictures came out`);
  const parts = mp4(
    { width, height, fps: FPS, config, colour, samples: pictures },
    { rate, channels: 2, bitrate: soundConfig.bitrate, config: sound.config, samples: sound.packets, frames: soundFrames, skip: lead },
  );
  return new Blob(parts, { type: "video/mp4" });
}
