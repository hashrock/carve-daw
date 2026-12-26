// An MP4 of one picture track (H.264) and one of sound (AAC), as WebCodecs
// makes them: the boxes around what is already encoded, and no more. No DOM
// here: check.mjs runs it in node.

const u8 = (...v) => Uint8Array.from(v);
const u16 = (...v) => u8(...v.flatMap((n) => [n >> 8, n]));
const u32 = (...v) => u8(...v.flatMap((n) => [n >>> 24, n >>> 16, n >>> 8, n]));
const text = (s) => Uint8Array.from(s, (c) => c.charCodeAt(0));

function box(type, ...parts) {
  const size = parts.reduce((sum, p) => sum + p.length, 8), out = new Uint8Array(size);
  out.set(u32(size));
  out.set(text(type), 4);
  let at = 8;
  for (const p of parts) {
    out.set(p, at);
    at += p.length;
  }
  return out;
}
const full = (type, version, flags, ...parts) => box(type, u32((version << 24) | flags), ...parts);

const MATRIX = u32(0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000);

// Equal ones in a row, counted: [value, how many].
function runs(values) {
  const out = [];
  for (const v of values) if (out.at(-1)?.[0] === v) out.at(-1)[1]++;
  else out.push([v, 1]);
  return out;
}

const COLOURS = {
  primaries: { bt709: 1, bt470bg: 5, smpte170m: 6, bt2020: 9, smpte432: 12 },
  transfer: { bt709: 1, smpte170m: 6, "iec61966-2-1": 13 },
  matrix: { bt709: 1, bt470bg: 5, smpte170m: 6, "bt2020-ncl": 9 },
};
function colourBox(space) {
  if (!space?.matrix) return [];
  const [p, t, m] = Object.entries(COLOURS).map(([key, codes]) => codes[space[key]] ?? 2);
  return [box("colr", text("nclx"), u16(p, t, m), u8(space.fullRange ? 0x80 : 0))];
}

// What an AAC decoder must be told, when the encoder did not say.
const AAC_RATES = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000];
export const aacConfig = (rate, channels) => u16((2 << 11) | (AAC_RATES.indexOf(rate) << 7) | (channels << 3));

function esds(config, bitrate) {
  const tag = (id, ...parts) => {
    const length = parts.reduce((sum, p) => sum + p.length, 0);
    return [u8(id, length), ...parts].flatMap((p) => [...p]);
  };
  const decoder = tag(4, u8(0x40, 0x15, 0, 0, 0), u32(bitrate, bitrate), tag(5, config));
  return full("esds", 0, 0, Uint8Array.from(tag(3, u16(0), u8(0), decoder, tag(6, u8(2)))));
}

// `video`: { width, height, fps, config: the avcC, colour: a WebCodecs
// colorSpace, samples: [{ data, key, frame: which picture it is }] in the order
// they were encoded }. `audio`: { rate, channels, bitrate, config, samples:
// [data], frames: how long it is, skip: what the encoder put before it }.
// → the file's parts, for a Blob.
export function mp4(video, audio) {
  const scale = audio.rate; // the movie's, so that the sound's length is told to the sample
  const SAMPLE = 1024, TICKS = 512, videoScale = video.fps * TICKS;
  const pictures = video.samples.length, seconds = pictures / video.fps;

  // A second of each in turn, for a player that reads as it goes.
  const chunks = [[], []]; // per track: { samples, bytes, at }
  const data = [];
  let bytes = 0;
  const put = (track, samples) => {
    if (!samples.length) return;
    const size = samples.reduce((sum, s) => sum + s.length, 0);
    chunks[track].push({ samples: samples.length, at: bytes });
    data.push(...samples);
    bytes += size;
  };
  for (let s = 0, v = 0, a = 0; v < pictures || a < audio.samples.length; s++) {
    const [toV, toA] = [(s + 1) * video.fps, Math.ceil(((s + 1) * audio.rate) / SAMPLE)];
    put(0, video.samples.slice(v, toV).map((x) => x.data));
    put(1, audio.samples.slice(a, toA));
    [v, a] = [toV, toA];
  }

  // Pictures may be encoded in another order than they are shown in.
  const late = Math.max(0, ...video.samples.map((s, i) => i - s.frame));
  const shifts = video.samples.map((s, i) => s.frame - i + late);

  const tables = (track, entry, sizes, delta, more, from) => {
    const list = chunks[track], per = [];
    list.forEach((c, i) => c.samples !== list[i - 1]?.samples && per.push([i + 1, c.samples, 1]));
    const at = list.map((c) => c.at + from);
    // 32 bits do for 4 GB, over an hour of this.
    return box("stbl",
      full("stsd", 0, 0, u32(1), entry),
      full("stts", 0, 0, u32(1, sizes.length, delta)),
      ...more,
      full("stsc", 0, 0, u32(per.length, ...per.flat())),
      full("stsz", 0, 0, u32(0, sizes.length), bigU32(sizes)),
      full("stco", 0, 0, u32(at.length), bigU32(at)));
  };
  const trak = (id, isSound, length, skip, mediaScale, mediaLength, size, table) => box("trak",
    full("tkhd", 0, 3, u32(0, 0, id, 0, length, 0, 0), u16(0, 0, isSound ? 0x100 : 0, 0), MATRIX, u32(size[0] << 16, size[1] << 16)),
    box("edts", full("elst", 0, 0, u32(1, length, skip, 0x10000))),
    box("mdia",
      full("mdhd", 0, 0, u32(0, 0, mediaScale, mediaLength), u16(0x55c4, 0)),
      full("hdlr", 0, 0, u32(0), text(isSound ? "soun" : "vide"), u32(0, 0, 0), u8(0)),
      box("minf",
        isSound ? full("smhd", 0, 0, u32(0)) : full("vmhd", 0, 1, u16(0, 0, 0, 0)),
        box("dinf", full("dref", 0, 0, u32(1), full("url ", 0, 1))),
        table)));

  const pictureEntry = box("avc1",
    u32(0), u16(0, 1), u32(0, 0, 0, 0), u16(video.width, video.height), u32(0x480000, 0x480000, 0), u16(1), new Uint8Array(32), u16(24, 0xffff),
    box("avcC", video.config), ...colourBox(video.colour), box("pasp", u32(1, 1)));
  const soundEntry = box("mp4a", u32(0), u16(0, 1), u32(0, 0), u16(audio.channels, 16, 0, 0), u32(audio.rate * 65536), esds(audio.config, audio.bitrate));
  const keys = video.samples.flatMap((s, i) => (s.key ? [i + 1] : []));
  const order = runs(shifts);

  const length = Math.round(seconds * scale);
  const moov = (from) => box("moov",
    full("mvhd", 0, 0, u32(0, 0, scale, Math.max(length, audio.frames), 0x10000), u16(0x100, 0), u32(0, 0), MATRIX, u32(0, 0, 0, 0, 0, 0, 3)),
    trak(1, false, length, late * TICKS, videoScale, pictures * TICKS, [video.width, video.height],
      tables(0, pictureEntry, video.samples.map((s) => s.data.length), TICKS, [
        ...(late ? [full("ctts", 0, 0, u32(order.length, ...order.flatMap(([v, n]) => [n, v * TICKS])))] : []),
        full("stss", 0, 0, u32(keys.length), bigU32(keys)),
      ], from)),
    trak(2, true, audio.frames, audio.skip, audio.rate, audio.samples.length * SAMPLE, [0, 0],
      tables(1, soundEntry, audio.samples.map((s) => s.length), SAMPLE, [], from)));

  const head = box("ftyp", text("isom"), u32(0x200), text("isomiso2avc1mp41"));
  // As long wherever the data is: made once to know that.
  const from = head.length + moov(0).length + 8;
  if (from + bytes > 0xffffffff) throw new Error("over 4 GB");
  return [head, moov(from), u32(bytes + 8), text("mdat"), ...data];
}

// As u32, for more than a call takes arguments.
function bigU32(values) {
  const out = new DataView(new ArrayBuffer(values.length * 4));
  values.forEach((v, i) => out.setUint32(i * 4, v));
  return new Uint8Array(out.buffer);
}
