//! The insert Compressor ("compressor" in songs): src/kernels/compressor/
//! Compressor.cpp, ported line for line.
//!
//! Feed-forward, stereo-linked, with a soft knee. The detector follows the
//! signal's power (mean square), rising at the Attack time and falling at the
//! Release time; the gain computer turns how far that is over the threshold
//! into reduction. With the sidechain switched on (the host's input 0) and a
//! third channel there, the detector hears that channel instead.

use super::{Context, KernelEffect, db_to_gain, gain_to_db, jlimit, jmax};

pub const NUM_PARAMS: usize = 6;
const THRESHOLD: usize = 0;
const RATIO: usize = 1;
const ATTACK: usize = 2;
const RELEASE: usize = 3;
const OUTPUT_GAIN: usize = 4;
const DETECTOR_GAIN: usize = 5;

/// Host inputs: whether a sidechain source is wired into channel 2.
pub const INPUT_USE_SIDECHAIN: usize = 0;
/// Meters: the most taken off in the block, in dB, as zero or less.
pub const METER_REDUCTION_DB: usize = 0;

/// Around the threshold the ratio comes in over this many dB rather than at once.
const KNEE_DB: f32 = 4.0;

/// Below this the detector hears silence.
const FLOOR_POWER: f32 = 1.0e-12;

pub struct Compressor {
    sample_rate: f64,
    mean_square: f32,
    /// The last block's meters; none after a block with no audio (the C++
    /// leaves its meter as it was).
    meters: [f32; 1],
    num_meters: usize,
}

impl Default for Compressor {
    fn default() -> Self {
        Compressor { sample_rate: 44100.0, mean_square: 0.0, meters: [0.0], num_meters: 0 }
    }
}

fn coefficient(ms: f32, sample_rate: f64) -> f32 {
    (-1.0 / (jmax(0.01, f64::from(ms)) * 0.001 * sample_rate)).exp() as f32
}

/// The gain computer: dB of reduction for a detector level `over` dB above
/// the threshold, with the knee (none below it, the full slope above it, a
/// parabola joining the two across it).
fn reduction_for(over: f32, slope: f32) -> f32 {
    if over >= 0.5 * KNEE_DB {
        slope * over
    } else if over > -0.5 * KNEE_DB {
        let x = over + 0.5 * KNEE_DB;
        slope * (x * x) / (2.0 * KNEE_DB)
    } else {
        0.0
    }
}

fn threshold_db(params: &[f32]) -> f32 {
    gain_to_db(jlimit(0.01f32, 1.0, params[THRESHOLD]))
}

fn slope(params: &[f32]) -> f32 {
    1.0 - jlimit(0.0f32, 0.95, params[RATIO])
}

impl KernelEffect for Compressor {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn meters(&self) -> &[f32] {
        &self.meters[..self.num_meters]
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], params: &[f32], ctx: &Context) {
        let num_audio = channels.len().min(2);
        self.num_meters = 0;
        if num_audio < 1 {
            return;
        }
        let use_sidechain = ctx.inputs.get(INPUT_USE_SIDECHAIN).is_some_and(|v| *v >= 0.5);
        let num_samples = channels[0].len();

        let threshold_db = threshold_db(params);
        let slope = slope(params);
        let rise = coefficient(params[ATTACK], self.sample_rate);
        let fall = coefficient(params[RELEASE], self.sample_rate);
        let makeup = db_to_gain(params[OUTPUT_GAIN]);
        let detector_gain = db_to_gain(params[DETECTOR_GAIN]);
        let detector_power = detector_gain * detector_gain;

        let (audio, rest) = channels.split_at_mut(num_audio);
        let trigger: Option<&[f32]> = if use_sidechain { rest.first().map(|c| &**c) } else { None };

        let mut most = 0.0f32;

        for i in 0..num_samples {
            let mut power = 0.0f32;

            if let Some(t) = trigger {
                power = t[i] * t[i];
            } else {
                for channel in audio.iter() {
                    power = jmax(power, channel[i] * channel[i]);
                }
            }

            power *= detector_power;
            let k = if power > self.mean_square { rise } else { fall };
            self.mean_square = power + k * (self.mean_square - power);

            let over = 10.0 * jmax(FLOOR_POWER, self.mean_square).log10() - threshold_db;
            let reduction = reduction_for(over, slope);

            most = jmax(most, reduction);
            let gain = db_to_gain(-reduction) * makeup;

            for channel in audio.iter_mut() {
                channel[i] *= gain;
            }
        }

        self.meters[METER_REDUCTION_DB] = -most;
        self.num_meters = 1;
    }
}

/// The static curve: output level (dB) for a steady input level (dB) in
/// `xs`, as the gain computer sets it with the detector settled (a level the
/// detector hears is the input's, plus the sidechain gain) and the output
/// gain added.
pub fn transfer_db(params: &[f32], _sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let threshold_db = threshold_db(params);
    let slope = slope(params);
    let detector_db = params[DETECTOR_GAIN];
    let makeup_db = params[OUTPUT_GAIN];

    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        let over = *x + detector_db - threshold_db;
        *y = *x - reduction_for(over, slope) + makeup_db;
    }
}
