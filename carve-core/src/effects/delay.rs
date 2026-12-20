//! The Delay: src/kernels/delay/Delay.cpp, ported line for line.
//!
//! A stereo delay with the front panel a delay is expected to have: note
//! sync, ping-pong as an amount, a right-side offset, a low cut and a high cut
//! in the feedback path, an LFO on the time (in quadrature between the sides),
//! width on the wet signal, mix and an output trim. The time glides to a new
//! setting rather than jumping, so turning it bends what is in the line.

use super::{Context, KernelEffect, db_to_gain, jlimit, round_to_int};
use std::f64::consts::TAU;

pub const NUM_PARAMS: usize = 12;
const SYNC: usize = 0;
const TIME_MS: usize = 1;
const OFFSET: usize = 2;
const FEEDBACK: usize = 3;
const PING_PONG: usize = 4;
const LOW_CUT: usize = 5;
const HIGH_CUT: usize = 6;
const MOD_RATE: usize = 7;
const MOD_DEPTH: usize = 8;
const WIDTH: usize = 9;
const MIX: usize = 10;
const OUTPUT_DB: usize = 11;

/// The note divisions Sync steps through, in beats; index 0 is Free.
const SYNC_BEATS: [f64; 9] = [0.0, 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75, 1.0, 1.5, 2.0];

const MAX_DELAY_SECONDS: f64 = 4.0;
const MAX_MOD_MILLISECONDS: f64 = 12.0;
const DELAY_GLIDE_SECONDS: f64 = 0.09;
const MIN_DELAY_SAMPLES: f64 = 4.0;

/// A circular buffer read between samples with Catmull-Rom.
#[derive(Default)]
struct Line {
    buffer: Vec<f32>,
    write_pos: i32,
}

impl Line {
    fn resize(&mut self, num_samples: i32) {
        self.buffer.clear();
        self.buffer.resize(num_samples.max(16) as usize, 0.0);
        self.write_pos = 0;
    }

    fn write(&mut self, x: f32) {
        if self.buffer.is_empty() {
            return;
        }
        self.buffer[self.write_pos as usize] = x;
        self.write_pos += 1;
        if self.write_pos >= self.buffer.len() as i32 {
            self.write_pos = 0;
        }
    }

    fn read(&self, delay_samples: f64) -> f32 {
        let size = self.buffer.len() as i32;
        if size == 0 {
            return 0.0;
        }

        let mut position = f64::from(self.write_pos) - delay_samples;
        while position < 0.0 {
            position += f64::from(size);
        }

        let index = position as i32;
        let fraction = position - f64::from(index);

        let at = |mut i: i32| {
            while i >= size {
                i -= size;
            }
            while i < 0 {
                i += size;
            }
            f64::from(self.buffer[i as usize])
        };

        let (x0, x1, x2, x3) = (at(index - 1), at(index), at(index + 1), at(index + 2));
        let a = 0.5 * (x3 - x0) + 1.5 * (x1 - x2);
        let b = x0 - 2.5 * x1 + 2.0 * x2 - 0.5 * x3;
        let c = 0.5 * (x2 - x0);

        (((a * fraction + b) * fraction + c) * fraction + x1) as f32
    }
}

/// A one-pole pair in the feedback loop.
#[derive(Clone, Copy)]
struct OnePole {
    a: f32,
    z: f32,
}

impl Default for OnePole {
    fn default() -> Self {
        OnePole { a: 1.0, z: 0.0 }
    }
}

impl OnePole {
    fn low_pass(&mut self, x: f32) -> f32 {
        self.z += self.a * (x - self.z);
        self.z
    }

    fn high_pass(&mut self, x: f32) -> f32 {
        self.z += self.a * (x - self.z);
        x - self.z
    }
}

fn one_pole_coefficient(hz: f64, sample_rate: f64) -> f32 {
    let x = (-TAU * jlimit(1.0, sample_rate * 0.45, hz) / sample_rate).exp();
    (1.0 - x) as f32
}

/// The beats of a Sync position, as the kernel clamps it.
pub fn sync_beats(index: i32) -> f64 {
    SYNC_BEATS[jlimit(0, SYNC_BEATS.len() as i32 - 1, index) as usize]
}

pub struct Delay {
    current_delay_l: f64,
    current_delay_r: f64,
    delay_slew: f64,
    sample_rate: f64,
    lfo_phase: f64,
    bpm: f64,
    lines: [Line; 2],
    low_cut: [OnePole; 2],
    high_cut: [OnePole; 2],
}

impl Default for Delay {
    fn default() -> Self {
        Delay {
            current_delay_l: 0.0,
            current_delay_r: 0.0,
            delay_slew: 0.0,
            sample_rate: 44100.0,
            lfo_phase: 0.0,
            bpm: 120.0,
            lines: Default::default(),
            low_cut: Default::default(),
            high_cut: Default::default(),
        }
    }
}

impl KernelEffect for Delay {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        let line_length = (MAX_DELAY_SECONDS * sample_rate).ceil() as i32 + 8;
        for line in &mut self.lines {
            line.resize(line_length);
        }
        self.delay_slew = 1.0 - (-1.0 / (DELAY_GLIDE_SECONDS * sample_rate)).exp();
        self.current_delay_l = MIN_DELAY_SAMPLES;
        self.current_delay_r = MIN_DELAY_SAMPLES;
    }

    /// The tempo where the block starts (PluginInfo::readsTempo), then the
    /// block; a plain `process` keeps the last one.
    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        self.bpm = ctx.bpm;
        self.process(channels, p);
    }

    fn process(&mut self, channels: &mut [&mut [f32]], p: &[f32]) {
        let num_channels = channels.len().min(2);
        if num_channels == 0 || self.lines[0].buffer.is_empty() {
            return;
        }
        let sr = self.sample_rate;

        let division_index = round_to_int(f64::from(p[SYNC]));
        let mut delay_seconds = f64::from(p[TIME_MS]) * 0.001;
        if division_index > 0 {
            delay_seconds = sync_beats(division_index) * 60.0 / self.bpm;
        }

        let max_samples = self.lines[0].buffer.len() as f64 - 8.0;
        let offset_scale = f64::from(p[OFFSET]) * 0.01;
        let target_l = jlimit(MIN_DELAY_SAMPLES, max_samples, delay_seconds * sr);
        let target_r = jlimit(MIN_DELAY_SAMPLES, max_samples, target_l * offset_scale);

        let feedback = f64::from(p[FEEDBACK]) * 0.01;
        let ping = f64::from(p[PING_PONG]) * 0.01;
        let wet_amount = f64::from(p[MIX]) * 0.01;
        let dry_amount = 1.0 - wet_amount;
        let width = f64::from(p[WIDTH]) * 0.01;
        let output_gain = f64::from(db_to_gain(p[OUTPUT_DB]));

        let mod_samples = f64::from(p[MOD_DEPTH]) * 0.01 * MAX_MOD_MILLISECONDS * 0.001 * sr;
        let lfo_increment = f64::from(p[MOD_RATE]) / sr;

        for channel in 0..2 {
            self.low_cut[channel].a = one_pole_coefficient(f64::from(p[LOW_CUT]), sr);
            self.high_cut[channel].a = one_pole_coefficient(f64::from(p[HIGH_CUT]), sr);
        }

        let num_samples = channels[0].len();
        let (left, rest) = channels.split_at_mut(1);
        let left = &mut *left[0];
        let mut right = if num_channels > 1 { Some(&mut *rest[0]) } else { None };

        for i in 0..num_samples {
            self.current_delay_l += (target_l - self.current_delay_l) * self.delay_slew;
            self.current_delay_r += (target_r - self.current_delay_r) * self.delay_slew;

            let mod_l = mod_samples * (self.lfo_phase * TAU).sin();
            let mod_r = mod_samples * ((self.lfo_phase + 0.25) * TAU).sin();

            self.lfo_phase += lfo_increment;
            if self.lfo_phase >= 1.0 {
                self.lfo_phase -= self.lfo_phase.floor();
            }

            let in_l = f64::from(left[i]);
            let in_r = right.as_ref().map_or(in_l, |r| f64::from(r[i]));

            let wet_l = f64::from(self.lines[0].read(jlimit(MIN_DELAY_SAMPLES, max_samples, self.current_delay_l + mod_l)));
            let wet_r = f64::from(self.lines[1].read(jlimit(MIN_DELAY_SAMPLES, max_samples, self.current_delay_r + mod_r)));

            let fb_l = f64::from(self.high_cut[0].low_pass(self.low_cut[0].high_pass((wet_l * feedback) as f32)));
            let fb_r = f64::from(self.high_cut[1].low_pass(self.low_cut[1].high_pass((wet_r * feedback) as f32)));

            let mono = 0.5 * (in_l + in_r);
            let src_l = in_l * (1.0 - ping) + mono * ping;
            let src_r = in_r * (1.0 - ping);

            self.lines[0].write((src_l + fb_l * (1.0 - ping) + fb_r * ping) as f32);
            self.lines[1].write((src_r + fb_r * (1.0 - ping) + fb_l * ping) as f32);

            let mid = 0.5 * (wet_l + wet_r);
            let side = 0.5 * (wet_l - wet_r) * width;

            left[i] = ((in_l * dry_amount + (mid + side) * wet_amount) * output_gain) as f32;
            if let Some(r) = right.as_mut() {
                r[i] = ((in_r * dry_amount + (mid - side) * wet_amount) * output_gain) as f32;
            }
        }
    }
}
