//! Audio clips: a file played on a track at a place in the song.
//!
//! What tracktion's WaveNodeRealTime does for a clip that is neither
//! stretched nor looped, at unity gain, step for step, so a clip sounds here
//! as it does there. Each block is the clip's time range in the file
//! (EditToClipTimeReader), read through a resampler to the song's rate
//! (TimeRangeReader), with whatever of the block lies outside the clip
//! silenced. A file at the song's rate is copied through JUCE's Lagrange
//! interpolator at a ratio of one (carve-daw's
//! patches/tracktion-wave-clip-sinc-only-when-resampling.patch); any other
//! goes through libsamplerate's best sinc converter (`resample`).

use std::io::{Read, Seek, SeekFrom};
use std::path::Path;
use std::sync::Arc;

use serde::{Deserialize, Serialize};

use crate::resample::{CALLBACK_FRAMES, SincStereo};

/// A clip as a song gives it.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct AudioClip {
    /// Song beats.
    pub start: f64,
    /// Seconds.
    pub length: f64,
    /// Seconds into the file the clip starts at.
    #[serde(default)]
    pub offset: f64,
    pub file: String,
}

/// A file's samples, as float, per channel.
pub struct AudioFile {
    pub rate: f64,
    pub channels: Vec<Vec<f32>>,
}

impl AudioFile {
    /// A WAV file: 16-, 24- or 32-bit integer, or 32-bit float. Integers
    /// become floats as JUCE's readers make them (left-justified into 32
    /// bits, times 1 / 0x7fffffff in single precision).
    pub fn read_wav(path: &Path) -> Result<AudioFile, String> {
        let bad = |what: String| format!("{}: {what}", path.display());
        let mut file = std::fs::File::open(path).map_err(|e| bad(e.to_string()))?;
        let WavData { tag, count, rate, bits, at, len } = WavData::find(&mut file).map_err(bad)?;
        let mut bytes = Vec::new();
        file.seek(SeekFrom::Start(at)).and_then(|_| file.take(len).read_to_end(&mut bytes)).map_err(|e| bad(e.to_string()))?;

        let width = usize::from(bits / 8);
        let frames = bytes.len() / (width * count);
        let mut channels = vec![Vec::with_capacity(frames); count];
        let scale = 1.0f32 / 0x7fff_ffff as f32;
        for f in 0..frames {
            for (c, out) in channels.iter_mut().enumerate() {
                let s = &bytes[(f * count + c) * width..][..width];
                out.push(match (tag, bits) {
                    (3, _) => f32::from_le_bytes([s[0], s[1], s[2], s[3]]),
                    (_, 16) => (i32::from(i16::from_le_bytes([s[0], s[1]])) << 16) as f32 * scale,
                    (_, 24) => i32::from_le_bytes([0, s[0], s[1], s[2]]) as f32 * scale,
                    _ => i32::from_le_bytes([s[0], s[1], s[2], s[3]]) as f32 * scale,
                });
            }
        }
        Ok(AudioFile { rate, channels })
    }

    /// Whether `read_wav` reads this file, from its headers alone.
    pub fn is_readable_wav(path: &Path) -> bool {
        std::fs::File::open(path).is_ok_and(|mut f| WavData::find(&mut f).is_ok())
    }

    // A mono file plays on both sides, as tracktion's reader duplicates it.
    fn sample(&self, channel: usize, at: i64) -> f32 {
        let c = &self.channels[channel.min(self.channels.len() - 1)];
        usize::try_from(at).ok().and_then(|i| c.get(i)).copied().unwrap_or(0.0)
    }
}

/// Where a WAV file's samples are, and what they are.
struct WavData {
    /// 1: integers, 3: floats.
    tag: u16,
    count: usize,
    rate: f64,
    bits: u16,
    /// Bytes into the file, and how many (no more than the file has).
    at: u64,
    len: u64,
}

impl WavData {
    /// Err for what `AudioFile::read_wav` does not read.
    fn find(file: &mut (impl Read + Seek)) -> Result<WavData, String> {
        let io = |e: std::io::Error| e.to_string();
        let total = file.seek(SeekFrom::End(0)).map_err(io)?;
        let mut head = [0u8; 12];
        file.rewind().map_err(io)?;
        if total < 12 || file.read_exact(&mut head).is_err() || &head[0..4] != b"RIFF" || &head[8..12] != b"WAVE" {
            return Err("not a WAV file".into());
        }
        let mut pos = 12u64;
        let mut format = None;
        while pos + 8 <= total {
            let mut chunk = [0u8; 8];
            file.seek(SeekFrom::Start(pos)).and_then(|_| file.read_exact(&mut chunk)).map_err(io)?;
            let size = u64::from(u32::from_le_bytes([chunk[4], chunk[5], chunk[6], chunk[7]]));
            let body = pos + 8;
            if &chunk[..4] == b"fmt " && size >= 16 {
                // As much of it as is read below: up to the tag an
                // extensible format keeps at 24.
                let mut f = [0u8; 26];
                file.read_exact(&mut f[..size.min(26) as usize]).map_err(|_| "a WAV file cut short")?;
                let u16_at = |p: usize| u16::from_le_bytes([f[p], f[p + 1]]);
                let mut tag = u16_at(0);
                if tag == 0xFFFE && size >= 26 {
                    tag = u16_at(24);
                }
                format = Some((tag, usize::from(u16_at(2)), f64::from(u32::from_le_bytes([f[4], f[5], f[6], f[7]])), u16_at(14)));
            } else if &chunk[..4] == b"data" {
                let (tag, count, rate, bits) = format.ok_or("data before its format")?;
                if count == 0 || !matches!((tag, bits), (3, 32) | (1, 16) | (1, 24) | (1, 32)) {
                    return Err(format!("{count} channels of {bits}-bit format {tag} are not read"));
                }
                return Ok(WavData { tag, count, rate, bits, at: body, len: size.min(total - body) });
            }
            pos = body + size + (size & 1);
        }
        Err("no audio".into())
    }
}

/// JUCE's LagrangeInterpolator (GenericInterpolator with LagrangeTraits).
#[derive(Clone)]
pub(crate) struct Lagrange {
    last: [f32; 5],
    index: usize,
    pos: f64,
}

impl Lagrange {
    pub(crate) fn new() -> Self {
        Lagrange { last: [0.0; 5], index: 0, pos: 1.0 }
    }

    fn push(&mut self, v: f32) {
        self.last[self.index] = v;
        self.index = (self.index + 1) % 5;
    }

    // LagrangeTraits::valueAtOffset: each input weighted by the product of
    // (j - 2 - offset) / (j - k) over the other four points, in that order.
    fn value_at(&self, offset: f32) -> f32 {
        let mut result = 0.0f32;
        let mut index = self.index;
        for k in 0..5i32 {
            let mut input = self.last[index];
            for j in 0..5i32 {
                if j != k {
                    input *= (j as f32 - 2.0 - offset) * (1.0f32 / (j - k) as f32);
                }
            }
            result += input;
            index = (index + 1) % 5;
        }
        result
    }

    // process: `out[i] = value`, pulling input as it goes; how much it used.
    // Past the end of `input` it reads silence (the C++ reads on into the
    // buffer, which callers size so that it never needs to).
    pub(crate) fn process(&mut self, ratio: f64, input: &[f32], out: &mut [f32]) -> usize {
        let mut used = 0;
        let mut pos = self.pos;
        for o in out.iter_mut() {
            while pos >= 1.0 {
                self.push(input.get(used).copied().unwrap_or(0.0));
                used += 1;
                pos -= 1.0;
            }
            *o = self.value_at(pos as f32);
            pos += ratio;
        }
        self.pos = pos;
        used
    }

    // processAdding: `out[i] += gain * value`, pulling input as it goes.
    fn process_adding(&mut self, ratio: f64, input: &[f32], out: &mut [f32], gain: f32) {
        let mut used = 0;
        let mut pos = self.pos;
        for o in out.iter_mut() {
            while pos >= 1.0 {
                self.push(input.get(used).copied().unwrap_or(0.0));
                used += 1;
                pos -= 1.0;
            }
            *o += gain * self.value_at(pos as f32);
            pos += ratio;
        }
        self.pos = pos;
    }
}

/// How a clip's file reaches the song's rate.
enum Reader {
    /// The same rate: tracktion's LagrangeResamplerReader. Its first read
    /// reads its latency more and drops what that makes; from then on it
    /// reads that far ahead.
    Same { resamplers: [Lagrange; 2], reset: bool, ahead: f64, input: [Vec<f32>; 2], output: [Vec<f32>; 2] },
    /// Another rate: HighQualityResamplerReader, over libsamplerate.
    Sinc { sinc: Box<SincStereo>, read_position: f64, interleaved: Vec<f32> },
}

/// One clip made ready to play at one rate.
pub struct ClipPlayer {
    file: Arc<AudioFile>,
    /// Edit seconds the clip starts and ends at.
    start: f64,
    end: f64,
    offset: f64,
    rate: f64,
    /// The file frame the reader reads next.
    file_position: i64,
    reader: Reader,
}

// tracktion's toSamples: to the nearest sample, halves away from zero.
fn to_samples(seconds: f64, rate: f64) -> i64 {
    (seconds * rate + if seconds >= 0.0 { 0.5 } else { -0.5 }) as i64
}

// juce::LagrangeInterpolator::getBaseLatency.
const LAGRANGE_LATENCY: usize = 2;

impl ClipPlayer {
    /// `start`/`end` in edit seconds.
    pub fn new(file: Arc<AudioFile>, start: f64, end: f64, offset: f64, rate: f64, max_block: usize) -> ClipPlayer {
        let reader = if file.rate == rate {
            let len = max_block + 2 * LAGRANGE_LATENCY + 2;
            Reader::Same {
                resamplers: [Lagrange::new(), Lagrange::new()],
                reset: true,
                ahead: 0.0,
                input: [vec![0.0; len], vec![0.0; len]],
                output: [vec![0.0; len], vec![0.0; len]],
            }
        } else {
            Reader::Sinc { sinc: Box::new(SincStereo::new()), read_position: 0.0, interleaved: vec![0.0; CALLBACK_FRAMES * 2] }
        };
        ClipPlayer { file, start, end, offset, rate, file_position: 0, reader }
    }

    /// The sample after its last.
    pub fn end_sample(&self) -> i64 {
        to_samples(self.end, self.rate)
    }

    /// Adds the clip's share of the block of `left.len()` samples starting at
    /// song sample `at` into `left`/`right`. Never allocates.
    pub fn add_into(&mut self, at: i64, left: &mut [f32], right: &mut [f32]) {
        let n = left.len();
        let (from, to) = (at as f64 / self.rate, (at + n as i64) as f64 / self.rate);
        if to <= self.start || from >= self.end {
            return;
        }
        // EditToClipTimeReader: the block in the clip's file.
        let (t0, t1) = (from - self.start + self.offset, to - self.start + self.offset);
        // TimeRangeReader: nothing for a range under half a sample.
        if to_samples(t1 - t0, self.rate) == 0 {
            return;
        }
        let speed = (t1 - t0) / (to - from);
        let (mut l, mut r) = ([0.0f32; crate::player::SCRATCH], [0.0f32; crate::player::SCRATCH]);
        let (l, r) = (&mut l[..n], &mut r[..n]);
        self.read(t0, speed, l, r);

        // Silence what lies outside the clip, as a fraction of the block.
        let length = to - from;
        let clear = |time: f64| (n as f64 * (time / length) + 0.5) as usize;
        if from <= self.start && self.start < to && self.start - from > 0.0 {
            let k = clear(self.start - from).min(n);
            l[..k].fill(0.0);
            r[..k].fill(0.0);
        }
        if from <= self.end && self.end < to && to - self.end > 0.0 {
            let k = clear(to - self.end).min(n);
            l[n - k..].fill(0.0);
            r[n - k..].fill(0.0);
        }
        for (d, s) in left.iter_mut().zip(l.iter()) {
            *d += s;
        }
        for (d, s) in right.iter_mut().zip(r.iter()) {
            *d += s;
        }
    }

    // The reader at `t0` (file seconds), into `l`/`r` (zeros).
    fn read(&mut self, t0: f64, speed: f64, l: &mut [f32], r: &mut [f32]) {
        let n = l.len();
        let rate = self.rate;
        let file = &*self.file;
        match &mut self.reader {
            Reader::Same { resamplers, reset, ahead, input, output } => {
                self.file_position = to_samples(t0 + *ahead, file.rate);
                let ratio = speed;
                let frames = (n as f64 * ratio + 0.5) as usize;
                let (read, drop) = if std::mem::take(reset) {
                    *ahead = LAGRANGE_LATENCY as f64 / rate;
                    (frames + LAGRANGE_LATENCY, (LAGRANGE_LATENCY as f64 / ratio).round() as usize)
                } else {
                    (frames, 0)
                };
                let resampler_ratio = read as f64 / (n + drop) as f64;
                for (c, dest) in [l, r].into_iter().enumerate() {
                    for (i, s) in input[c][..read].iter_mut().enumerate() {
                        *s = file.sample(c, self.file_position + i as i64);
                    }
                    let out = &mut output[c][..n + drop];
                    out.fill(0.0);
                    resamplers[c].process_adding(resampler_ratio, &input[c][..read], out, 1.0);
                    dest.copy_from_slice(&out[drop..]);
                }
                self.file_position += read as i64;
            }
            Reader::Sinc { sinc, read_position, interleaved } => {
                // setPosition: only a jump of more than a sample moves it.
                let t = to_samples(t0, rate);
                if (t - (*read_position + 0.5) as i64).abs() > 1 {
                    *read_position = t as f64;
                    self.file_position = to_samples(t as f64 / rate, file.rate);
                    sinc.reset();
                }
                let ratio = file.rate / rate * speed;
                let file_position = &mut self.file_position;
                let mut done = 0;
                while done < n {
                    let chunk = CALLBACK_FRAMES.min(n - done);
                    let out = &mut interleaved[..chunk * 2];
                    sinc.callback_read(1.0 / ratio, out, |input| {
                        for (i, f) in input.as_chunks_mut::<2>().0.iter_mut().enumerate() {
                            f[0] = file.sample(0, *file_position + i as i64);
                            f[1] = file.sample(1, *file_position + i as i64);
                        }
                        *file_position += CALLBACK_FRAMES as i64;
                    });
                    for (i, f) in out.as_chunks::<2>().0.iter().enumerate() {
                        l[done + i] = f[0];
                        r[done + i] = f[1];
                    }
                    done += chunk;
                    *read_position += chunk as f64;
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn play(clip: &mut ClipPlayer, len: usize) -> (Vec<f32>, Vec<f32>) {
        let (mut l, mut r) = (vec![0.0f32; len], vec![0.0f32; len]);
        for b in 0..len / 512 {
            clip.add_into(b as i64 * 512, &mut l[b * 512..(b + 1) * 512], &mut r[b * 512..(b + 1) * 512]);
        }
        (l, r)
    }

    #[test]
    fn a_file_at_the_songs_rate_plays_as_it_is() {
        let samples: Vec<f32> = (0..2000).map(|i| ((i as f32) * 0.01).sin()).collect();
        let file = Arc::new(AudioFile { rate: 48000.0, channels: vec![samples.clone()] });
        let mut clip = ClipPlayer::new(file, 1000.0 / 48000.0, 3000.0 / 48000.0, 0.0, 48000.0, 512);
        let (l, r) = play(&mut clip, 4096);
        assert!(l[..1000].iter().all(|&s| s == 0.0));
        assert!(l[3000..].iter().all(|&s| s == 0.0));
        assert_eq!(&l[1000..3000], &samples[..]);
        assert_eq!(l, r);
    }

    #[test]
    fn a_file_at_another_rate_keeps_its_time() {
        // A click at 44.1k sample 4410 (0.1 s) lands at 48k sample 4800.
        let mut samples = vec![0.0f32; 44100];
        samples[4410] = 1.0;
        let file = Arc::new(AudioFile { rate: 44100.0, channels: vec![samples] });
        let mut clip = ClipPlayer::new(file, 0.0, 1.0, 0.0, 48000.0, 512);
        let (l, _) = play(&mut clip, 48000);
        let peak = l.iter().enumerate().max_by(|a, b| a.1.abs().total_cmp(&b.1.abs())).unwrap().0;
        assert_eq!(peak, 4800);
    }

    #[test]
    fn lagrange_at_one_lags_two_samples() {
        let mut l = Lagrange::new();
        let input: Vec<f32> = (0..20).map(|i| i as f32).collect();
        let mut out = vec![0.0; 10];
        l.process_adding(1.0, &input, &mut out, 1.0);
        assert_eq!(out[5], 3.0);
    }
}
