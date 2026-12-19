//! The Multiband Limiter: src/kernels/multiband/MultibandLimiter.cpp,
//! ported line for line.
//!
//! A limiter (limiter.rs) of its own on each of three bands, then one over
//! their sum, which is what promises the ceiling. Two look-aheads in a row
//! are its latency.

use super::crossover::{GlidingCorners, NUM_BANDS, Splitter};
use super::limiter::{MinWindow, smoothing_coefficient};
use super::{Context, KernelEffect, db_to_gain, gain_to_db, jlimit, jmax, jmin};

pub const NUM_PARAMS: usize = 11;
const INPUT_DB: usize = 0;
const CEILING_DB: usize = 1;
const RELEASE_MS: usize = 2;
const LOW_MID_HZ: usize = 3;
const MID_HIGH_HZ: usize = 4;
const LOW_THRESHOLD_DB: usize = 5;
const LOW_GAIN_DB: usize = 8;

/// Host inputs: what comes out, as multiband_compressor.rs's.
pub const INPUT_LISTEN_TO: usize = 0;

const MAX_CHANNELS: usize = 2;
const NUM_STAGES: usize = NUM_BANDS + 1;
const LOOKAHEAD_SECONDS: f64 = 0.002;
const ATTACK_SECONDS: f64 = 0.0004;

/// One limiter: its look ahead, its gain, and the sound it delays.
struct Stage {
    delay: [Vec<f32>; MAX_CHANNELS],
    position: usize,
    window: MinWindow,
    gain: f32,
    lowest: f32,
}

impl Default for Stage {
    fn default() -> Self {
        Stage { delay: [Vec::new(), Vec::new()], position: 0, window: MinWindow::default(), gain: 1.0, lowest: 1.0 }
    }
}

impl Stage {
    fn prepare(&mut self, lookahead: i32) {
        for side in &mut self.delay {
            *side = vec![0.0; lookahead as usize + 1];
        }
        self.position = 0;
        self.window.resize(lookahead);
        self.gain = 1.0;
        self.lowest = 1.0;
    }

    /// Takes a sample of each side and gives back the pair from a look ahead
    /// earlier, turned down (or, not `limiting`, only delayed).
    #[inline]
    fn process(&mut self, left: f32, right: f32, ceiling: f32, attack: f32, release: f32, limiting: bool) -> (f32, f32) {
        let length = self.delay[0].len();
        self.delay[0][self.position] = left;
        self.delay[1][self.position] = right;

        let peak = jmax(left.abs(), right.abs());
        let target = self.window.push(if limiting && peak > ceiling { ceiling / peak } else { 1.0 });
        self.gain += (target - self.gain) * if target < self.gain { attack } else { release };
        self.lowest = jmin(self.lowest, self.gain);

        // The sample the window was deciding about is the one arriving now.
        self.position = (self.position + 1) % length;
        (self.delay[0][self.position] * self.gain, self.delay[1][self.position] * self.gain)
    }
}

#[derive(Default)]
pub struct MultibandLimiter {
    sample_rate: f64,
    lookahead_samples: i32,
    attack_coefficient: f32,
    corners: GlidingCorners,
    splitters: [Splitter; MAX_CHANNELS],
    stages: [Stage; NUM_STAGES],
    /// The most each band took off in the last block, then the last stage,
    /// in positive dB.
    meters: [f32; NUM_STAGES],
}

impl KernelEffect for MultibandLimiter {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        self.lookahead_samples = jmax(1, (LOOKAHEAD_SECONDS * sample_rate).ceil() as i32);
        for stage in &mut self.stages {
            stage.prepare(self.lookahead_samples);
        }
        self.attack_coefficient = smoothing_coefficient(ATTACK_SECONDS, sample_rate);
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }

    fn latency_samples(&self) -> f64 {
        f64::from(2 * self.lookahead_samples)
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        let num_channels = channels.len().min(MAX_CHANNELS);
        if num_channels == 0 || self.stages[0].delay[0].is_empty() {
            return;
        }
        let num_samples = channels[0].len();
        let listen_to = ctx.inputs.get(INPUT_LISTEN_TO).copied().unwrap_or(0.0) as usize;
        let dry = listen_to > NUM_BANDS;

        let corners = self.corners.next(p[LOW_MID_HZ], p[MID_HIGH_HZ], num_samples, self.sample_rate);
        let input = db_to_gain(p[INPUT_DB]);
        let ceiling = db_to_gain(p[CEILING_DB]);
        let attack = self.attack_coefficient;
        let release = smoothing_coefficient(f64::from(p[RELEASE_MS]) * 0.001, self.sample_rate);
        let thresholds: [f32; NUM_BANDS] = std::array::from_fn(|b| db_to_gain(p[LOW_THRESHOLD_DB + b]));
        let gains: [f32; NUM_BANDS] = std::array::from_fn(|b| db_to_gain(p[LOW_GAIN_DB + b]));

        let (bands, last) = self.stages.split_at_mut(NUM_BANDS);
        let last = &mut last[0];
        for stage in bands.iter_mut() {
            stage.lowest = 1.0;
        }
        last.lowest = 1.0;

        for i in 0..num_samples {
            let split1 = self.splitters[0].split(&corners, f64::from(channels[0][i] * input));
            let split2 = if num_channels > 1 { self.splitters[1].split(&corners, f64::from(channels[1][i] * input)) } else { [0.0; NUM_BANDS] };

            let (mut left, mut right) = (0.0f32, 0.0f32);
            for (band, stage) in bands.iter_mut().enumerate() {
                let (l, r) = stage.process(split1[band] as f32, split2[band] as f32, thresholds[band], attack, release, !dry);
                if listen_to > 0 && (listen_to - 1) % NUM_BANDS != band {
                    continue;
                }
                let gain = if dry { 1.0 } else { gains[band] };
                left += l * gain;
                right += r * gain;
            }

            // One band alone only passes through: what the last stage takes
            // off is the whole sound's.
            let whole = listen_to == 0;
            let (mut left, mut right) = last.process(left, right, ceiling, attack, release, whole);
            if whole {
                left = jlimit(-ceiling, ceiling, left);
                right = jlimit(-ceiling, ceiling, right);
            }

            channels[0][i] = left;
            if num_channels > 1 {
                channels[1][i] = right;
            }
        }

        for (meter, stage) in self.meters.iter_mut().zip(bands.iter().chain(std::iter::once(&*last))) {
            *meter = if stage.lowest < 1.0 { -gain_to_db(stage.lowest) } else { 0.0 };
        }

        for channel in channels.iter_mut().skip(num_channels) {
            channel.fill(0.0);
        }
    }
}
