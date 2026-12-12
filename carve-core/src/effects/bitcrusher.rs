//! The Bitcrusher: src/kernels/bitcrusher/Bitcrusher.cpp, ported line for line.
//!
//! A sample-and-hold with no anti-aliasing filter in front of it (Rate), then
//! a rounding onto a coarser grid (Bits); Mix blends it over the dry signal
//! and Output trims the level. The hold runs on a fractional phase and the
//! step is 2^(1-bits) for any real bit count, so both glide under automation.

use super::{KernelEffect, db_to_gain, jlimit};

pub const NUM_PARAMS: usize = 4;
const BITS: usize = 0;
const RATE_HZ: usize = 1;
const MIX: usize = 2;
const OUTPUT_DB: usize = 3;

const MIN_BITS: f32 = 1.0;
const MAX_BITS: f32 = 16.0;

pub struct Bitcrusher {
    /// Shared by both channels, so stereo is decimated at the same instants.
    /// Starts at 1: the very first sample is taken rather than holding zero.
    hold_phase: f64,
    held: [f32; 2],
    sample_rate: f64,
}

impl Default for Bitcrusher {
    fn default() -> Self {
        Bitcrusher { hold_phase: 1.0, held: [0.0; 2], sample_rate: 44100.0 }
    }
}

/// Onto 2^(bits-1) steps either side of zero; at one bit, just the sign.
#[inline]
fn quantise(x: f32, steps_per_unit: f32) -> f32 {
    (jlimit(-1.0f32, 1.0, x) * steps_per_unit).round() / steps_per_unit
}

impl KernelEffect for Bitcrusher {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        let bit_depth = jlimit(MIN_BITS, MAX_BITS, params[BITS]);
        let steps_per_unit = 2.0f32.powf(bit_depth - 1.0);
        let wet = params[MIX];
        let out_gain = db_to_gain(params[OUTPUT_DB]);

        // How far through one held sample each output sample moves; at or
        // above the host rate a full step every sample, no decimation.
        let increment = jlimit(0.0f64, 1.0, f64::from(params[RATE_HZ]) / self.sample_rate);

        let num_channels = channels.len().min(2);
        let num_samples = channels.first().map_or(0, |c| c.len());

        for i in 0..num_samples {
            self.hold_phase += increment;
            let take_sample = self.hold_phase >= 1.0;

            if take_sample {
                self.hold_phase -= self.hold_phase.floor();
            }

            for (channel, held) in channels[..num_channels].iter_mut().zip(self.held.iter_mut()) {
                let sample = &mut channel[i];
                let dry = *sample;

                if take_sample {
                    *held = quantise(dry, steps_per_unit);
                }

                *sample = (dry * (1.0 - wet) + *held * wet) * out_gain;
            }
        }
    }
}
