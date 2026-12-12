//! The Distortion: src/kernels/distortion/Distortion.cpp, ported line for line.
//!
//! A drive stage into a tanh soft clipper, normalised so more drive is dirtier
//! rather than louder, then a one-pole low pass (Tone) to take the fizz off
//! the top, a dry/wet Mix and an Output trim.

use super::{KernelEffect, db_to_gain, jlimit, jmax};

pub const NUM_PARAMS: usize = 4;
const DRIVE_DB: usize = 0;
const TONE: usize = 1;
const MIX: usize = 2;
const OUTPUT_DB: usize = 3;

#[derive(Clone, Copy)]
struct OnePole {
    a: f32,
    z: f32,
}

impl OnePole {
    #[inline]
    fn process(&mut self, x: f32) -> f32 {
        self.z += self.a * (x - self.z);
        self.z
    }
}

pub struct Distortion {
    tone_filter: [OnePole; 2],
    sample_rate: f64,
}

impl Default for Distortion {
    fn default() -> Self {
        Distortion {
            tone_filter: [OnePole { a: 1.0, z: 0.0 }; 2],
            sample_rate: 44100.0,
        }
    }
}

/// tanh soft clip, normalised by the drive gain.
#[inline]
fn soft_clip(x: f32, drive_gain: f32) -> f32 {
    (x * drive_gain).tanh() / jmax(1.0f32, drive_gain).tanh()
}

/// The one-pole's coefficient for Tone at a rate: the low pass runs from
/// about 800Hz (dark) to past the top of the band (off).
fn tone_coefficient(tone: f32, sample_rate: f64) -> f32 {
    let cutoff = 800.0 * 25.0f64.powf(f64::from(tone));
    jlimit(
        0.0f64,
        1.0,
        1.0 - (-2.0 * std::f64::consts::PI * cutoff / sample_rate).exp(),
    ) as f32
}

impl KernelEffect for Distortion {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        let drive_gain = db_to_gain(params[DRIVE_DB]);
        let wet = params[MIX];
        let out_gain = db_to_gain(params[OUTPUT_DB]);
        let coefficient = tone_coefficient(params[TONE], self.sample_rate);

        for (channel, filter) in channels.iter_mut().take(2).zip(self.tone_filter.iter_mut()) {
            filter.a = coefficient;

            for sample in channel.iter_mut() {
                let dry = *sample;
                let distorted = filter.process(soft_clip(dry, drive_gain));
                *sample = (dry * (1.0 - wet) + distorted * wet) * out_gain;
            }
        }
    }
}

/// The shaper's transfer curve: output for each input level in `xs`
/// (-1..1 and past), Tone and Mix left out. What the editor draws.
pub fn curve(params: &[f32], _sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let drive_gain = db_to_gain(params[DRIVE_DB]);
    let out_gain = db_to_gain(params[OUTPUT_DB]);
    let wet = params[MIX];
    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        *y = (*x * (1.0 - wet) + soft_clip(*x, drive_gain) * wet) * out_gain;
    }
}
