//! The Bus Compressor: src/kernels/buscompressor/BusCompressor.cpp and the
//! fx::BusCompressor it runs (src/kernels/fx/InstrumentFx.h), ported line for
//! line.
//!
//! A feed-forward compressor with a soft knee, stereo-linked (the louder
//! channel drives one gain for both), with a dry/wet Mix that makes parallel
//! compression one knob. Unlike the insert Compressor it follows the peak
//! level, and its envelope smooths the reduction in dB.

use super::{Context, KernelEffect, decibels_to_gain, gain_to_decibels, jmax};

pub const NUM_PARAMS: usize = 6;
const THRESHOLD: usize = 0;
const RATIO: usize = 1;
const ATTACK: usize = 2;
const RELEASE: usize = 3;
const MAKEUP: usize = 4;
const MIX: usize = 5;

/// Outputs: the most reduction in the block (dB, zero or more), and the
/// block's input peak (a gain), which the app keeps as the window's history.
pub const OUTPUT_REDUCTION_DB: usize = 0;
pub const OUTPUT_PEAK_IN: usize = 1;

pub const KNEE_DB: f32 = 6.0;

pub struct BusCompressor {
    fs: f64,
    envelope_db: f32,
}

impl Default for BusCompressor {
    fn default() -> Self {
        BusCompressor { fs: 44100.0, envelope_db: 0.0 }
    }
}

/// fx::BusCompressor::outputDb, the gain computer: output level for an input
/// level, in dB.
pub fn output_db(input_db: f32, threshold_db: f32, ratio: f32) -> f32 {
    let over = input_db - threshold_db;

    if 2.0 * over < -KNEE_DB {
        return input_db;
    }

    if 2.0 * over > KNEE_DB {
        return threshold_db + over / ratio;
    }

    let x = over + KNEE_DB / 2.0;
    input_db + (1.0 / ratio - 1.0) * x * x / (2.0 * KNEE_DB)
}

impl KernelEffect for BusCompressor {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.fs = sample_rate;
        self.envelope_db = 0.0;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        let mut outputs = [0.0f32; 2];
        self.process_with(channels, params, &mut Context::idle(&[], &mut outputs));
    }

    fn num_outputs(&self) -> usize {
        2
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], params: &[f32], ctx: &mut Context) {
        let num_channels = channels.len().min(2);
        if num_channels == 0 {
            return;
        }
        let channels = &mut channels[..num_channels];
        let num_samples = channels[0].len();

        let (threshold_db, ratio, mix) = (params[THRESHOLD], params[RATIO], params[MIX]);
        let attack = (-1.0f32 / ((f64::from(jmax(0.05f32, params[ATTACK])) * 0.001 * self.fs) as f32)).exp();
        let release = (-1.0f32 / ((f64::from(jmax(1.0f32, params[RELEASE])) * 0.001 * self.fs) as f32)).exp();
        let makeup = decibels_to_gain(params[MAKEUP]);
        let mut peak_in = 0.0f32;
        let mut most_reduction = 0.0f32;

        for i in 0..num_samples {
            let mut level = 0.0f32;
            for channel in channels.iter() {
                level = jmax(level, channel[i].abs());
            }

            peak_in = jmax(peak_in, level);

            let in_db = gain_to_decibels(level, -120.0);
            let wanted = in_db - output_db(in_db, threshold_db, ratio);

            // Attack while the reduction grows, release while it shrinks.
            let coefficient = if wanted > self.envelope_db { attack } else { release };
            self.envelope_db = wanted + coefficient * (self.envelope_db - wanted);
            most_reduction = jmax(most_reduction, self.envelope_db);

            let gain = decibels_to_gain(-self.envelope_db) * makeup;

            for channel in channels.iter_mut() {
                let x = channel[i];
                channel[i] = x + mix * (x * gain - x);
            }
        }

        if let Some(out) = ctx.outputs.get_mut(OUTPUT_REDUCTION_DB) {
            *out = most_reduction;
        }
        if let Some(out) = ctx.outputs.get_mut(OUTPUT_PEAK_IN) {
            *out = peak_in;
        }
    }
}

/// The static curve: output level (dB) for a steady input level (dB) in
/// `xs`, with Makeup added, fully wet.
pub fn transfer_db(params: &[f32], _sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        *y = output_db(*x, params[THRESHOLD], params[RATIO]) + params[MAKEUP];
    }
}
