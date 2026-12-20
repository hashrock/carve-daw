//! The Reverb: src/kernels/effects/Reverb.cpp, ported line for line.
//!
//! Four all-passes smear the input into a wash; an eight-line feedback delay
//! network, mixed through a Householder matrix, makes it last. Room Size is
//! the decay time (RT60) the per-line gains are worked out from; Damping is a
//! one-pole low-pass in each line; Freeze holds what is in the network.

use super::{KernelEffect, jlimit, jmin, round_to_int};
use std::f64::consts::TAU;

pub const NUM_PARAMS: usize = 6;
const ROOM_SIZE: usize = 0;
const DAMPING: usize = 1;
const WET_LEVEL: usize = 2;
const DRY_LEVEL: usize = 3;
const WIDTH: usize = 4;
const FREEZE: usize = 5;

const NUM_LINES: usize = 8;
const NUM_DIFFUSERS: usize = 4;

const LINE_MS: [f64; NUM_LINES] = [29.7, 37.1, 41.1, 43.7, 53.0, 59.9, 67.7, 73.1];
const DIFFUSER_MS: [f64; NUM_DIFFUSERS] = [4.77, 3.59, 12.73, 9.30];
const DIFFUSION: f32 = 0.65;

const LEFT_SIGNS: [f32; NUM_LINES] = [1.0, -1.0, 1.0, -1.0, 1.0, -1.0, 1.0, -1.0];
const RIGHT_SIGNS: [f32; NUM_LINES] = [1.0, 1.0, -1.0, -1.0, 1.0, 1.0, -1.0, -1.0];

const WET_SCALE: f32 = 3.0;
const DRY_SCALE: f32 = 2.0;
const OUTPUT_TRIM: f32 = 0.2;

/// Room Size as the decay time it stands for, in seconds.
pub fn decay_seconds(room: f32) -> f64 {
    0.25 * 40.0f64.powf(f64::from(jlimit(0.0f32, 1.0, room)))
}

#[derive(Default)]
struct Delay {
    samples: Vec<f32>,
    at: usize,
}

impl Delay {
    fn resize(&mut self, length: usize) {
        self.samples.clear();
        self.samples.resize(length, 0.0);
        self.at = 0;
    }

    fn read(&self) -> f32 {
        self.samples[self.at]
    }

    fn write(&mut self, x: f32) {
        self.samples[self.at] = x;
        self.at = if self.at + 1 == self.samples.len() { 0 } else { self.at + 1 };
    }
}

pub struct Reverb {
    sample_rate: f64,
    lines: [Delay; NUM_LINES],
    diffusers: [Delay; NUM_DIFFUSERS],
    lowpass: [f32; NUM_LINES],
}

impl Default for Reverb {
    fn default() -> Self {
        Reverb { sample_rate: 44100.0, lines: Default::default(), diffusers: Default::default(), lowpass: [0.0; NUM_LINES] }
    }
}

fn length_for(ms: f64, sample_rate: f64) -> usize {
    round_to_int(ms * 0.001 * sample_rate).max(1) as usize
}

impl KernelEffect for Reverb {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        for (line, ms) in self.lines.iter_mut().zip(LINE_MS) {
            line.resize(length_for(ms, sample_rate));
        }
        for (diffuser, ms) in self.diffusers.iter_mut().zip(DIFFUSER_MS) {
            diffuser.resize(length_for(ms, sample_rate));
        }
    }

    fn process(&mut self, channels: &mut [&mut [f32]], p: &[f32]) {
        if channels.is_empty() || self.lines[0].samples.is_empty() {
            return;
        }
        let sr = self.sample_rate;

        let frozen = p[FREEZE] >= 0.5;
        let rt60 = decay_seconds(p[ROOM_SIZE]);

        let mut gains = [0.0f32; NUM_LINES];
        for (gain, line) in gains.iter_mut().zip(&self.lines) {
            *gain = if frozen { 1.0 } else { 10.0f64.powf(-3.0 * line.samples.len() as f64 / (rt60 * sr)) as f32 };
        }

        let damp = jlimit(0.0f32, 1.0, p[DAMPING]);
        let cutoff_hz = jmin(0.45 * sr, 18000.0 * (1500.0f64 / 18000.0).powf(f64::from(damp)));
        let smoothing = if frozen { 1.0 } else { (1.0 - (-TAU * cutoff_hz / sr).exp()) as f32 };

        let wet = WET_SCALE * jlimit(0.0f32, 1.0, p[WET_LEVEL]) * OUTPUT_TRIM;
        let dry = DRY_SCALE * jlimit(0.0f32, 1.0, p[DRY_LEVEL]);
        let w = jlimit(0.0f32, 1.0, p[WIDTH]);
        let to_same = wet * (0.5 + 0.5 * w);
        let to_other = wet * (0.5 - 0.5 * w);

        let num_samples = channels[0].len();
        let (left, rest) = channels.split_at_mut(1);
        let left = &mut *left[0];
        let mut right = rest.first_mut().map(|r| &mut **r);

        for i in 0..num_samples {
            let in_l = left[i];
            let in_r = right.as_ref().map_or(in_l, |r| r[i]);
            let mut x = if frozen { 0.0 } else { 0.5 * (in_l + in_r) };

            for d in &mut self.diffusers {
                let delayed = d.read();
                let v = x + DIFFUSION * delayed;
                d.write(v);
                x = delayed - DIFFUSION * v;
            }

            let mut outs = [0.0f32; NUM_LINES];
            let (mut sum, mut wet_l, mut wet_r) = (0.0f32, 0.0f32, 0.0f32);

            for k in 0..NUM_LINES {
                let o = self.lines[k].read();
                wet_l += LEFT_SIGNS[k] * o;
                wet_r += RIGHT_SIGNS[k] * o;

                self.lowpass[k] += smoothing * (o - self.lowpass[k]);
                outs[k] = self.lowpass[k];
                sum += outs[k];
            }

            // Householder: each line gets itself less a share of all of them.
            let share = sum * (2.0 / NUM_LINES as f32);

            for k in 0..NUM_LINES {
                self.lines[k].write((outs[k] - share) * gains[k] + x);
            }

            left[i] = in_l * dry + wet_l * to_same + wet_r * to_other;
            if let Some(r) = right.as_mut() {
                r[i] = in_r * dry + wet_r * to_same + wet_l * to_other;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_to_int_rounds_halves_to_even_as_juce_does() {
        let cases = [(0.5, 0), (1.5, 2), (2.5, 2), (-0.5, 0), (-1.5, -2), (1310.0, 1310), (1309.6, 1310)];
        for (v, expected) in cases {
            assert_eq!(round_to_int(v), expected, "{v}");
        }
    }

    #[test]
    fn freeze_holds_the_tail() {
        let mut r = Reverb::default();
        r.prepare(48000.0, 512);
        let mut params = [0.5f32, 0.5, 1.0, 0.0, 1.0, 0.0];
        let mut l = vec![0.0f32; 512];
        let mut rr = vec![0.0f32; 512];
        l[0] = 1.0;
        rr[0] = 1.0;
        r.process(&mut [&mut l, &mut rr], &params);
        params[5] = 1.0;
        let mut level = 0.0f32;
        for _ in 0..400 {
            l.fill(0.0);
            rr.fill(0.0);
            r.process(&mut [&mut l, &mut rr], &params);
            level = l.iter().fold(0.0f32, |m, x| m.max(x.abs()));
        }
        // Four seconds on, a frozen room still sounds.
        assert!(level > 1e-3, "{level}");
    }
}
