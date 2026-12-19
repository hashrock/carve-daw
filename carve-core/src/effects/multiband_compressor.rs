//! The Multiband Compressor: src/kernels/multiband/MultibandCompressor.cpp,
//! ported line for line.
//!
//! A compressor (compressor.rs) of its own on each of three bands, each with
//! a switch for whether its detector hears the sidechain (the third channel)
//! or the band itself. With nothing on the sidechain every band hears itself.

use super::crossover::{GlidingCorners, NUM_BANDS, Splitter};
use super::{Context, KernelEffect, db_to_gain, jmax};

const LOW_MID_HZ: usize = 0;
const MID_HIGH_HZ: usize = 1;
const FIRST_BAND: usize = 2;
/// A band's parameters, from its first.
const THRESHOLD_DB: usize = 0;
const RATIO: usize = 1;
const ATTACK_MS: usize = 2;
const RELEASE_MS: usize = 3;
const GAIN_DB: usize = 4;
const SIDECHAIN_ON: usize = 5;
const PER_BAND: usize = 6;
const SIDECHAIN_DB: usize = FIRST_BAND + NUM_BANDS * PER_BAND;
const OUTPUT_DB: usize = SIDECHAIN_DB + 1;
pub const NUM_PARAMS: usize = OUTPUT_DB + 1;

/// Host inputs: whether a sidechain source is wired into channel 2.
pub const INPUT_USE_SIDECHAIN: usize = 0;
/// What comes out, for a window's picture: 0 the whole sound, 1 to 3 one
/// band alone, 4 to 6 that band before its compression.
pub const INPUT_LISTEN_TO: usize = 1;

const MAX_CHANNELS: usize = 2;
const KNEE_DB: f32 = 4.0;

#[derive(Default)]
pub struct MultibandCompressor {
    sample_rate: f64,
    corners: GlidingCorners,
    splitters: [Splitter; MAX_CHANNELS],
    mean_square: [f32; NUM_BANDS],
    /// The most each band took off in the last block, in dB, as zero or less.
    meters: [f32; NUM_BANDS],
}

struct Band {
    threshold: f32,
    slope: f32,
    rise: f32,
    fall: f32,
    gain: f32,
    knee_power: f32,
    hears_sidechain: bool,
    heard: bool,
    dry: bool,
    most: f32,
}

fn coefficient(ms: f32, sample_rate: f64) -> f32 {
    (-1.0 / (jmax(0.01, f64::from(ms)) * 0.001 * sample_rate)).exp() as f32
}

impl KernelEffect for MultibandCompressor {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        let num_audio = channels.len().min(MAX_CHANNELS);
        if num_audio < 1 {
            return;
        }
        let num_samples = channels[0].len();
        let input = |i: usize| ctx.inputs.get(i).copied().unwrap_or(0.0);
        let listen_to = input(INPUT_LISTEN_TO) as usize;

        let (audio, rest) = channels.split_at_mut(num_audio);
        let trigger: Option<&[f32]> = if input(INPUT_USE_SIDECHAIN) >= 0.5 { rest.first().map(|c| &**c) } else { None };

        let rate = self.sample_rate;
        let corners = self.corners.next(p[LOW_MID_HZ], p[MID_HIGH_HZ], num_samples, rate);
        let sidechain_gain = db_to_gain(p[SIDECHAIN_DB]);
        let sidechain_power = sidechain_gain * sidechain_gain;
        let output = f64::from(db_to_gain(p[OUTPUT_DB]));

        let mut bands: [Band; NUM_BANDS] = std::array::from_fn(|i| {
            let value = |which: usize| p[FIRST_BAND + i * PER_BAND + which];
            let threshold = value(THRESHOLD_DB);
            Band {
                threshold,
                slope: 1.0 - 1.0 / jmax(1.0f32, value(RATIO)),
                rise: coefficient(value(ATTACK_MS), rate),
                fall: coefficient(value(RELEASE_MS), rate),
                gain: db_to_gain(value(GAIN_DB)),
                knee_power: 10.0f32.powf((threshold - 0.5 * KNEE_DB) * 0.1),
                hears_sidechain: trigger.is_some() && value(SIDECHAIN_ON) >= 0.5,
                heard: listen_to == 0 || (listen_to - 1) % NUM_BANDS == i,
                dry: listen_to > NUM_BANDS,
                most: 0.0,
            }
        });

        for i in 0..num_samples {
            let split1 = self.splitters[0].split(&corners, f64::from(audio[0][i]));
            let split2 = if num_audio > 1 { self.splitters[1].split(&corners, f64::from(audio[1][i])) } else { [0.0; NUM_BANDS] };

            let trigger_power = trigger.map_or(0.0, |t| t[i] * t[i] * sidechain_power);
            let (mut left, mut right) = (0.0f64, 0.0f64);

            for (k, b) in bands.iter_mut().enumerate() {
                let (l, r) = (split1[k] as f32, split2[k] as f32);

                // Stereo-linked: one detector for both sides.
                let power = if b.hears_sidechain { trigger_power } else { jmax(l * l, r * r) };
                let mean = &mut self.mean_square[k];
                *mean = power + (if power > *mean { b.rise } else { b.fall }) * (*mean - power);

                let mut gain = 1.0f32;
                if *mean > b.knee_power {
                    let over = 10.0 * mean.log10() - b.threshold;
                    let into_knee = over + 0.5 * KNEE_DB;
                    let reduction = if over >= 0.5 * KNEE_DB {
                        b.slope * over
                    } else {
                        b.slope * (into_knee * into_knee) / (2.0 * KNEE_DB)
                    };
                    b.most = jmax(b.most, reduction);
                    gain = db_to_gain(-reduction);
                }

                if !b.heard {
                    continue;
                }
                let applied = f64::from(if b.dry { 1.0 } else { gain * b.gain });
                left += split1[k] * applied;
                right += split2[k] * applied;
            }

            audio[0][i] = (left * output) as f32;
            if num_audio > 1 {
                audio[1][i] = (right * output) as f32;
            }
        }

        for (meter, b) in self.meters.iter_mut().zip(&bands) {
            *meter = -b.most;
        }
    }
}
