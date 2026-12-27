//! libsamplerate's best sinc converter (SRC_SINC_BEST_QUALITY), stereo, in
//! callback mode: what tracktion's HighQualityResamplerReader drives to play
//! an audio clip whose file is at another rate than the song.
//!
//! A port of src_sinc.c and samplerate.c (libsamplerate 0.2, as tracktion
//! bundles it), step for step, so a clip comes out the same samples:
//! `sinc_best_coeffs.bin` is its `high_qual_coeffs.h` table as 32-bit floats.
//! Its sums are written with `mul_add` where the C++ build contracts them
//! into fused multiply-adds (`fused`).
//!
//! libsamplerate: Copyright (c) 2002-2016, Erik de Castro Lopo. Released
//! under the 2-clause BSD license (see COPYING.libsamplerate in this folder).

use std::sync::OnceLock;

const INCREMENT: i32 = 2381;
const SHIFT_BITS: u32 = 12;
const FP_ONE: f64 = (1i32 << SHIFT_BITS) as f64;
const INV_FP_ONE: f64 = 1.0 / FP_ONE;
const MAX_RATIO: f64 = 256.0;
const CHANNELS: i32 = 2;

fn coeffs() -> &'static [f32] {
    static COEFFS: OnceLock<Vec<f32>> = OnceLock::new();
    COEFFS.get_or_init(|| {
        include_bytes!("sinc_best_coeffs.bin").chunks_exact(4).map(|b| f32::from_le_bytes([b[0], b[1], b[2], b[3]])).collect()
    })
}

// lrint, rounding to nearest even as the default rounding mode does.
fn lrint(x: f64) -> i32 {
    x.round_ties_even() as i32
}

fn fmod_one(x: f64) -> f64 {
    let res = x - f64::from(lrint(x));
    if res < 0.0 { res + 1.0 } else { res }
}

fn double_to_fp(x: f64) -> i32 {
    lrint(x * FP_ONE)
}

// a * b + c. wasm has no instruction for the fused one: it is worked out in
// software there, some twenty times as slowly, and a song's backing took half as
// long to convert as it lasts. Rounded twice, the sum differs only below what
// is left of it in the f32 written.
#[inline(always)]
fn fused(a: f64, b: f64, c: f64) -> f64 {
    if cfg!(target_arch = "wasm32") { a * b + c } else { a.mul_add(b, c) }
}

fn fp_to_int(x: i32) -> i32 {
    x >> SHIFT_BITS
}

fn fp_to_double(x: i32) -> f64 {
    f64::from(x & ((1 << SHIFT_BITS) - 1)) * INV_FP_ONE
}

fn int_div_ceil(dividend: i32, divisor: i32) -> i32 {
    (dividend + (divisor - 1)) / divisor
}

/// Frames the converter asks its source for at a time: tracktion's
/// chunkSize, which its read callback always fills.
pub const CALLBACK_FRAMES: usize = 256;

/// One stereo converter with its source's frames in hand.
pub struct SincStereo {
    coeffs: &'static [f32],
    coeff_half_len: i32,
    b_len: i32,
    b_current: i32,
    b_end: i32,
    b_real_end: i32,
    buffer: Vec<f32>,
    last_position: f64,
    last_ratio: f64,
    /// What the last callback gave, interleaved, and how many frames of it
    /// are left from sample `saved_at` (samplerate.c's saved_data /
    /// saved_frames).
    input: Vec<f32>,
    saved_at: usize,
    saved_frames: usize,
}

// One src_process call's view of its data (SRC_DATA).
struct Data {
    /// Where the input starts in `input`, in samples.
    at: usize,
    input_frames: usize,
    output_frames: usize,
    src_ratio: f64,
    input_frames_used: usize,
    output_frames_gen: usize,
}

impl Default for SincStereo {
    fn default() -> Self {
        Self::new()
    }
}

impl SincStereo {
    pub fn new() -> SincStereo {
        let coeffs = coeffs();
        let coeff_half_len = coeffs.len() as i32 - 2;
        let mut b_len = 3 * lrint((f64::from(coeff_half_len) + 2.0) / f64::from(INCREMENT) * MAX_RATIO + 1.0);
        b_len = b_len.max(4096) * CHANNELS + 1;
        let mut s = SincStereo {
            coeffs,
            coeff_half_len,
            b_len,
            b_current: 0,
            b_end: 0,
            b_real_end: -1,
            buffer: vec![0.0; (b_len + CHANNELS) as usize],
            last_position: 0.0,
            last_ratio: 0.0,
            input: vec![0.0; CALLBACK_FRAMES * 2],
            saved_at: 0,
            saved_frames: 0,
        };
        s.reset();
        s
    }

    /// src_reset.
    pub fn reset(&mut self) {
        self.b_current = 0;
        self.b_end = 0;
        self.b_real_end = -1;
        self.buffer[..self.b_len as usize].fill(0.0);
        self.last_position = 0.0;
        self.last_ratio = 0.0;
        self.saved_at = 0;
        self.saved_frames = 0;
    }

    /// src_callback_read: `out.len() / 2` frames, interleaved, at
    /// `src_ratio` (output rate over input rate). `fill` gives the next
    /// CALLBACK_FRAMES frames of input, interleaved, whenever it runs out.
    pub fn callback_read(&mut self, src_ratio: f64, out: &mut [f32], mut fill: impl FnMut(&mut [f32])) -> usize {
        let frames = out.len() / 2;
        if frames == 0 || !(1.0 / MAX_RATIO..=MAX_RATIO).contains(&src_ratio) {
            return 0;
        }
        let mut data = Data { at: self.saved_at, input_frames: self.saved_frames, output_frames: frames, src_ratio, input_frames_used: 0, output_frames_gen: 0 };
        let mut generated = 0;
        while generated < frames {
            if data.input_frames == 0 {
                fill(&mut self.input);
                data.at = 0;
                data.input_frames = CALLBACK_FRAMES;
            }
            self.process(&mut data, &mut out[generated * 2..]);
            data.at += data.input_frames_used * 2;
            data.input_frames -= data.input_frames_used;
            data.output_frames -= data.output_frames_gen;
            generated += data.output_frames_gen;
        }
        self.saved_at = data.at;
        self.saved_frames = data.input_frames;
        generated
    }

    // src_process, then sinc_stereo_vari_process (both of its entries).
    fn process(&mut self, data: &mut Data, out: &mut [f32]) {
        data.input_frames_used = 0;
        data.output_frames_gen = 0;
        if self.last_ratio < 1.0 / MAX_RATIO {
            self.last_ratio = data.src_ratio;
        }

        let in_count = (data.input_frames * 2) as i64;
        let out_count = (data.output_frames * 2) as i64;
        let mut in_used = 0i64;
        let mut out_gen = 0i64;

        let mut src_ratio = self.last_ratio;
        let mut count = (f64::from(self.coeff_half_len) + 2.0) / f64::from(INCREMENT);
        let least = self.last_ratio.min(data.src_ratio);
        if least < 1.0 {
            count /= least;
        }
        let half_filter_chan_len = CHANNELS * (lrint(count) + 1);

        let mut input_index = self.last_position;
        let mut rem = fmod_one(input_index);
        self.b_current = (self.b_current + CHANNELS * lrint(input_index - rem)) % self.b_len;
        input_index = rem;

        let terminate = 1.0 / src_ratio + 1e-20;

        while out_gen < out_count {
            let mut samples_in_hand = (self.b_end - self.b_current + self.b_len) % self.b_len;
            if samples_in_hand <= half_filter_chan_len {
                self.prepare_data(data, in_count, &mut in_used, half_filter_chan_len);
                samples_in_hand = (self.b_end - self.b_current + self.b_len) % self.b_len;
                if samples_in_hand <= half_filter_chan_len {
                    break;
                }
            }
            if self.b_real_end >= 0 && f64::from(self.b_current) + input_index + terminate >= f64::from(self.b_real_end) {
                break;
            }
            if out_count > 0 && (self.last_ratio - data.src_ratio).abs() > 1e-10 {
                src_ratio = self.last_ratio + out_gen as f64 * (data.src_ratio - self.last_ratio) / out_count as f64;
            }
            let float_increment = f64::from(INCREMENT) * if src_ratio < 1.0 { src_ratio } else { 1.0 };
            let increment = double_to_fp(float_increment);
            let start_filter_index = double_to_fp(input_index * float_increment);
            let o = out_gen as usize;
            self.calc_output_stereo(increment, start_filter_index, float_increment / f64::from(INCREMENT), &mut out[o..o + 2]);
            out_gen += 2;

            input_index += 1.0 / src_ratio;
            rem = fmod_one(input_index);
            self.b_current = (self.b_current + CHANNELS * lrint(input_index - rem)) % self.b_len;
            input_index = rem;
        }

        self.last_position = input_index;
        self.last_ratio = src_ratio;
        data.input_frames_used = (in_used / 2) as usize;
        data.output_frames_gen = (out_gen / 2) as usize;
    }

    // prepare_data: never the end of input, as tracktion's callback always
    // has more.
    fn prepare_data(&mut self, data: &Data, in_count: i64, in_used: &mut i64, half: i32) {
        if self.b_real_end >= 0 {
            return;
        }
        let mut len;
        if self.b_current == 0 {
            len = self.b_len - 2 * half;
            self.b_current = half;
            self.b_end = half;
        } else if self.b_end + half + CHANNELS < self.b_len {
            len = (self.b_len - self.b_current - half).max(0);
        } else {
            len = self.b_end - self.b_current;
            let from = (self.b_current - half) as usize;
            self.buffer.copy_within(from..from + (half + len) as usize, 0);
            self.b_current = half;
            self.b_end = self.b_current + len;
            len = (self.b_len - self.b_current - half).max(0);
        }
        len = ((in_count - *in_used) as i32).min(len);
        len -= len % CHANNELS;
        if len < 0 || self.b_end + len > self.b_len {
            return;
        }
        let src = data.at + *in_used as usize;
        let end = self.b_end as usize;
        self.buffer[end..end + len as usize].copy_from_slice(&self.input[src..src + len as usize]);
        self.b_end += len;
        *in_used += i64::from(len);
    }

    fn calc_output_stereo(&self, increment: i32, start_filter_index: i32, scale: f64, output: &mut [f32]) {
        let coeff = |filter_index: i32| {
            let fraction = fp_to_double(filter_index);
            let indx = fp_to_int(filter_index) as usize;
            let (c0, c1) = (self.coeffs[indx], self.coeffs[indx + 1]);
            fused(fraction, f64::from(c1 - c0), f64::from(c0))
        };
        let max_filter_index = self.coeff_half_len << SHIFT_BITS;

        // The left half of the filter.
        let mut filter_index = start_filter_index;
        let coeff_count = (max_filter_index - filter_index) / increment;
        filter_index += coeff_count * increment;
        let mut data_index = self.b_current - CHANNELS * coeff_count;
        if data_index < 0 {
            let steps = int_div_ceil(-data_index, 2);
            filter_index -= increment * steps;
            data_index += steps * 2;
        }
        let mut left = [0.0f64; 2];
        while filter_index >= 0 {
            let icoeff = coeff(filter_index);
            for (ch, l) in left.iter_mut().enumerate() {
                *l = fused(icoeff, f64::from(self.buffer[data_index as usize + ch]), *l);
            }
            filter_index -= increment;
            data_index += 2;
        }

        // The right half.
        filter_index = increment - start_filter_index;
        let coeff_count = (max_filter_index - filter_index) / increment;
        filter_index += coeff_count * increment;
        data_index = self.b_current + CHANNELS * (1 + coeff_count);
        let mut right = [0.0f64; 2];
        loop {
            let icoeff = coeff(filter_index);
            for (ch, r) in right.iter_mut().enumerate() {
                *r = fused(icoeff, f64::from(self.buffer[data_index as usize + ch]), *r);
            }
            filter_index -= increment;
            data_index -= 2;
            if filter_index <= 0 {
                break;
            }
        }

        for ch in 0..2 {
            output[ch] = (scale * (left[ch] + right[ch])) as f32;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_tone_comes_through_at_the_new_rate() {
        // 1 kHz at 44.1k to 48k: the same tone, at the same level.
        let mut s = SincStereo::new();
        let mut n = 0usize;
        let mut out = vec![0.0f32; 48000 * 2];
        let mut done = 0;
        while done < 48000 {
            done += s.callback_read(48000.0 / 44100.0, &mut out[done * 2..(done + 256).min(48000) * 2], |input| {
                for f in input.as_chunks_mut::<2>().0 {
                    let v = (2.0 * std::f64::consts::PI * 1000.0 * n as f64 / 44100.0).sin() as f32;
                    f[0] = v;
                    f[1] = -v;
                    n += 1;
                }
            });
        }
        for i in 1000..47000 {
            let want = (2.0 * std::f64::consts::PI * 1000.0 * i as f64 / 48000.0).sin() as f32;
            assert!((out[i * 2] - want).abs() < 1e-4, "{i}: {} vs {want}", out[i * 2]);
            assert_eq!(out[i * 2 + 1], -out[i * 2]);
        }
    }
}
