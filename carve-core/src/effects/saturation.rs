//! The Saturation: src/kernels/saturation/Saturation.cpp, ported line for line.
//!
//! An asymmetric tanh waveshaper (the bias is what makes the even harmonics
//! that read as "warm"), run at twice the rate through polyphase IIR
//! halfband filters so what it adds above half the rate does not fold back
//! down, then a tilt EQ (Tone) and a DC blocker for the offset the asymmetry
//! leaves. Mix blends it over the dry signal; Output trims the level.

use super::{KernelEffect, db_to_gain, jmax, jmin};

pub const NUM_PARAMS: usize = 4;
const DRIVE_DB: usize = 0;
const TONE: usize = 1;
const MIX: usize = 2;
const OUTPUT_DB: usize = 3;

/// How far off-centre the tanh sits.
const SHAPER_BIAS: f32 = 0.25;
const TILT_CROSSOVER_HZ: f64 = 1000.0;
const TILT_RANGE_DB: f32 = 6.0;
const DC_BLOCKER_HZ: f64 = 10.0;

const MAX_CHANNELS: usize = 2;

/// The allpass coefficients of the up and down halfbands, as the C++ has
/// them (HalfBand2x in Saturation.h): JUCE's FilterDesign for 2x, not
/// maximum quality.
const UP: [f32; 5] = [
    f32::from_bits(0x3d99_085d),
    f32::from_bits(0x3ef9_dd7e),
    f32::from_bits(0x3f66_2fc6),
    f32::from_bits(0x3e86_1dd5),
    f32::from_bits(0x3f33_cf5f),
];
const DOWN: [f32; 4] = [
    f32::from_bits(0x3dc3_fb69),
    f32::from_bits(0x3f18_7bb1),
    f32::from_bits(0x3ea7_6882),
    f32::from_bits(0x3f5c_1081),
];

/// The halfbands' delay, in samples at the outer rate.
pub const LATENCY: f32 = f32::from_bits(0x4015_bc13);

/// A cascade of allpass sections over `coefficients[from..to]`.
#[inline]
fn allpasses(
    coefficients: &[f32],
    state: &mut [f32],
    from: usize,
    to: usize,
    mut input: f32,
) -> f32 {
    for n in from..to {
        let alpha = coefficients[n];
        let output = alpha * input + state[n];
        state[n] = input - alpha * output;
        input = output;
    }
    input
}

#[derive(Default)]
struct HalfBand2x {
    buffer: [Vec<f32>; MAX_CHANNELS],
    up_state: [[f32; UP.len()]; MAX_CHANNELS],
    down_state: [[f32; DOWN.len()]; MAX_CHANNELS],
    down_delay: [f32; MAX_CHANNELS],
}

impl HalfBand2x {
    fn prepare(&mut self, max_block: usize) {
        for channel in &mut self.buffer {
            *channel = vec![0.0; 2 * max_block];
        }
        self.up_state = Default::default();
        self.down_state = Default::default();
        self.down_delay = [0.0; MAX_CHANNELS];
    }

    fn up(&mut self, channel: usize, samples: &[f32]) {
        let direct = UP.len() - UP.len() / 2;
        let out = &mut self.buffer[channel];
        let state = &mut self.up_state[channel];
        for (i, &x) in samples.iter().enumerate() {
            out[i << 1] = allpasses(&UP, state, 0, direct, x);
            out[(i << 1) + 1] = allpasses(&UP, state, direct, UP.len(), x);
        }
    }

    fn down(&mut self, channel: usize, samples: &mut [f32]) {
        let direct = DOWN.len() - DOWN.len() / 2;
        let input = &self.buffer[channel];
        let state = &mut self.down_state[channel];
        let mut delay = self.down_delay[channel];
        for (i, sample) in samples.iter_mut().enumerate() {
            let direct_out = allpasses(&DOWN, state, 0, direct, input[i << 1]);
            let delayed_out = allpasses(&DOWN, state, direct, DOWN.len(), input[(i << 1) + 1]);
            *sample = (delay + direct_out) * 0.5;
            delay = delayed_out;
        }
        self.down_delay[channel] = delay;
    }
}

/// The biased tanh, re-centred so silence stays at zero and normalised so
/// unity in is unity out once drive is past 0dB.
#[derive(Clone, Copy)]
struct Shaper {
    gain: f32,
    offset: f32,
    scale: f32,
}

impl Shaper {
    fn new(drive_gain: f32) -> Self {
        Shaper {
            gain: drive_gain,
            offset: SHAPER_BIAS.tanh(),
            scale: 1.0 / ((jmax(1.0f32, drive_gain) + SHAPER_BIAS).tanh() - SHAPER_BIAS.tanh()),
        }
    }

    #[inline]
    fn apply(&self, x: f32) -> f32 {
        ((x * self.gain + SHAPER_BIAS).tanh() - self.offset) * self.scale
    }
}

#[derive(Clone, Copy)]
struct Tilt {
    a: f32,
    z: f32,
}

impl Tilt {
    #[inline]
    fn process(&mut self, x: f32, low_gain: f32, high_gain: f32) -> f32 {
        self.z += self.a * (x - self.z);
        self.z * low_gain + (x - self.z) * high_gain
    }
}

#[derive(Clone, Copy)]
struct DcBlocker {
    r: f32,
    x1: f32,
    y1: f32,
}

impl DcBlocker {
    #[inline]
    fn process(&mut self, x: f32) -> f32 {
        let y = x - self.x1 + self.r * self.y1;
        self.x1 = x;
        self.y1 = y;
        y
    }
}

pub struct Saturation {
    oversampling: HalfBand2x,
    dry: [Vec<f32>; MAX_CHANNELS],
    capacity: usize,
    tilt: [Tilt; MAX_CHANNELS],
    dc_blocker: [DcBlocker; MAX_CHANNELS],
    sample_rate: f64,
}

impl Default for Saturation {
    fn default() -> Self {
        Saturation {
            oversampling: HalfBand2x::default(),
            dry: Default::default(),
            capacity: 0,
            tilt: [Tilt { a: 1.0, z: 0.0 }; MAX_CHANNELS],
            dc_blocker: [DcBlocker {
                r: 0.995,
                x1: 0.0,
                y1: 0.0,
            }; MAX_CHANNELS],
            sample_rate: 44100.0,
        }
    }
}

impl KernelEffect for Saturation {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        self.sample_rate = sample_rate;
        self.capacity = max_block.max(1);
        self.oversampling.prepare(self.capacity);
        for channel in &mut self.dry {
            *channel = vec![0.0; self.capacity];
        }
    }

    fn latency_samples(&self) -> f64 {
        f64::from(LATENCY)
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        let num_channels = channels.len().min(MAX_CHANNELS);
        let capacity = self.capacity;
        if num_channels == 0 || capacity == 0 {
            return;
        }

        let shape = Shaper::new(db_to_gain(params[DRIVE_DB]));
        let tilt_amount = params[TONE];
        let low_gain = db_to_gain(-TILT_RANGE_DB * tilt_amount);
        let high_gain = db_to_gain(TILT_RANGE_DB * tilt_amount);
        let wet = params[MIX];
        let out_gain = db_to_gain(params[OUTPUT_DB]);

        let tilt_coefficient = (1.0
            - (-2.0 * std::f64::consts::PI * TILT_CROSSOVER_HZ / self.sample_rate).exp())
            as f32;
        let dc_coefficient =
            (1.0 - 2.0 * std::f64::consts::PI * DC_BLOCKER_HZ / self.sample_rate) as f32;

        for channel in 0..num_channels {
            self.tilt[channel].a = tilt_coefficient;
            self.dc_blocker[channel].r = dc_coefficient;
        }

        let length = channels[0].len();
        let mut start = 0;
        while start < length {
            let n = jmin(capacity, length - start);

            for channel in 0..num_channels {
                let samples = &channels[channel][start..start + n];
                self.dry[channel][..n].copy_from_slice(samples);
                self.oversampling.up(channel, samples);

                for s in &mut self.oversampling.buffer[channel][..2 * n] {
                    *s = shape.apply(*s);
                }
            }

            for channel in 0..num_channels {
                let samples = &mut channels[channel][start..start + n];
                self.oversampling.down(channel, samples);

                let dry = &self.dry[channel];
                let t = &mut self.tilt[channel];
                let blocker = &mut self.dc_blocker[channel];
                for (sample, &d) in samples.iter_mut().zip(dry.iter()) {
                    let shaped = blocker.process(t.process(*sample, low_gain, high_gain));
                    *sample = (d * (1.0 - wet) + shaped * wet) * out_gain;
                }
            }

            start += capacity;
        }
    }
}

/// The shaper's transfer curve: output for each input level in `xs`, Tone
/// and the oversampling left out. What the editor draws.
pub fn curve(params: &[f32], _sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let shape = Shaper::new(db_to_gain(params[DRIVE_DB]));
    let out_gain = db_to_gain(params[OUTPUT_DB]);
    let wet = params[MIX];
    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        *y = (*x * (1.0 - wet) + shape.apply(*x) * wet) * out_gain;
    }
}
