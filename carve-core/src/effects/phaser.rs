//! The Phaser: src/kernels/effects/Phaser.cpp, ported line for line.
//!
//! Six first-order all-passes added back to the input: where the chain has
//! turned the phase half a cycle the sum has a notch. A slow sine sweeps the
//! all-passes (exponentially, up from 200 Hz by Depth octaves); Feedback
//! sharpens the notches. The right side runs a quarter cycle behind.

use super::{KernelEffect, jlimit, jmin};
use std::f64::consts::{PI, TAU};

pub const NUM_PARAMS: usize = 3;
const DEPTH: usize = 0;
const RATE: usize = 1;
const FEEDBACK: usize = 2;

const NUM_STAGES: usize = 6;
pub const LOWEST_HZ: f64 = 200.0;
pub const MAX_DEPTH: f32 = 7.0;
const MAX_FEEDBACK: f32 = 0.9;

pub struct Phaser {
    sample_rate: f64,
    /// Of the left side's sweep, in cycles.
    phase: f64,
    state: [[f32; NUM_STAGES]; 2],
    /// Each side's chain output, fed back.
    last: [f32; 2],
}

impl Default for Phaser {
    fn default() -> Self {
        Phaser { sample_rate: 44100.0, phase: 0.0, state: [[0.0; NUM_STAGES]; 2], last: [0.0; 2] }
    }
}

/// The all-passes' corner at a point of the sweep (0 to 1), as the kernel
/// works it out: exponential up from 200 Hz, held under 0.45 of the rate.
pub fn sweep_hz(octaves: f64, lfo: f64, sample_rate: f64) -> f64 {
    jmin(0.45 * sample_rate, LOWEST_HZ * (octaves * lfo).exp2())
}

impl KernelEffect for Phaser {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], p: &[f32]) {
        let sr = self.sample_rate;
        let octaves = f64::from(jlimit(0.0f32, MAX_DEPTH, p[DEPTH]));
        let increment = f64::from(p[RATE].max(0.0)) / sr;
        let fb = jlimit(0.0f32, MAX_FEEDBACK, p[FEEDBACK]);
        let num_channels = channels.len().min(2);
        let num_samples = channels.first().map_or(0, |c| c.len());

        for i in 0..num_samples {
            for (channel, samples) in channels[..num_channels].iter_mut().enumerate() {
                let lfo = 0.5 - 0.5 * (TAU * (self.phase + if channel == 1 { 0.25 } else { 0.0 })).cos();
                let hz = sweep_hz(octaves, lfo, sr);

                // A first-order all-pass at hz: a = (tan - 1) / (tan + 1).
                let t = (PI * hz / sr).tan();
                let a = ((t - 1.0) / (t + 1.0)) as f32;

                let sample = &mut samples[i];
                let mut x = *sample + fb * self.last[channel];

                for s in &mut self.state[channel] {
                    let y = a * x + *s;
                    *s = x - a * y;
                    x = y;
                }

                self.last[channel] = x;
                *sample = 0.5 * (*sample + x);
            }

            self.phase += increment;
            self.phase -= self.phase.floor();
        }
    }
}
