//! The Limiter: src/kernels/limiter/Limiter.cpp, ported line for line.
//!
//! A brickwall limiter that looks ahead: the signal is delayed by two
//! milliseconds while the gain is worked out from what is about to arrive,
//! so the reduction is in place when the peak gets there. The gain is the
//! running minimum over that window (a monotonic deque), smoothed on the way
//! down and released slowly on the way up, with a hard clip at the ceiling
//! behind it. Stereo-linked. The delay is its latency, which the host lines
//! the rest of the mix up with.

use super::{KernelEffect, db_to_gain, gain_to_db, jlimit, jmax, jmin};

pub const NUM_PARAMS: usize = 3;
const INPUT_DB: usize = 0;
const CEILING_DB: usize = 1;
const RELEASE_MS: usize = 2;

/// Meters: the most reduction in the block, positive dB, 0 when doing nothing.
pub const METER_REDUCTION_DB: usize = 0;

const MAX_CHANNELS: usize = 2;
const LOOKAHEAD_SECONDS: f64 = 0.002;
const ATTACK_SECONDS: f64 = 0.0004;

/// The running minimum of the target gain over the lookahead window.
#[derive(Default)]
pub(super) struct MinWindow {
    values: Vec<f32>,
    indices: Vec<i32>,
    head: usize,
    tail: usize,
    position: i32,
    length: i32,
}

impl MinWindow {
    pub(super) fn resize(&mut self, window_length: i32) {
        self.length = jmax(1, window_length);
        self.values = vec![1.0; self.length as usize + 1];
        self.indices = vec![0; self.length as usize + 1];
        self.head = 0;
        self.tail = 0;
        self.position = 0;
    }

    /// Pushes the newest value and returns the minimum over the window.
    pub(super) fn push(&mut self, value: f32) -> f32 {
        let capacity = self.values.len();

        // Anything at the back no smaller than the new value can never be
        // the minimum again.
        while self.tail != self.head {
            let back = (self.tail + capacity - 1) % capacity;

            if self.values[back] < value {
                break;
            }

            self.tail = back;
        }

        self.values[self.tail] = value;
        self.indices[self.tail] = self.position;
        self.tail = (self.tail + 1) % capacity;

        // Drop the front once it has fallen out of the window.
        while self.head != self.tail && self.indices[self.head] <= self.position.wrapping_sub(self.length) {
            self.head = (self.head + 1) % capacity;
        }

        // Wraps where the C++ int would, after days of audio.
        self.position = self.position.wrapping_add(1);
        self.values[self.head]
    }
}

pub struct Limiter {
    sample_rate: f64,
    lookahead_samples: i32,
    attack_coefficient: f32,
    current_gain: f32,
    /// One ring per channel, lookahead + 1 long.
    delay: [Vec<f32>; MAX_CHANNELS],
    delay_write_pos: usize,
    min_window: MinWindow,
    /// The last block's meters; none after a block with no audio (the C++
    /// leaves its meter as it was).
    meters: [f32; 1],
    num_meters: usize,
}

impl Default for Limiter {
    fn default() -> Self {
        Limiter {
            sample_rate: 44100.0,
            lookahead_samples: 1,
            attack_coefficient: 1.0,
            current_gain: 1.0,
            delay: [Vec::new(), Vec::new()],
            delay_write_pos: 0,
            min_window: MinWindow::default(),
            meters: [0.0],
            num_meters: 0,
        }
    }
}

pub(super) fn smoothing_coefficient(seconds: f64, sample_rate: f64) -> f32 {
    (1.0 - (-1.0 / jmax(1.0, seconds * sample_rate)).exp()) as f32
}

impl KernelEffect for Limiter {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        self.lookahead_samples = jmax(1, (LOOKAHEAD_SECONDS * sample_rate).ceil() as i32);

        // The only allocations, made here so process never has to.
        let length = self.lookahead_samples as usize + 1;
        for ring in &mut self.delay {
            *ring = vec![0.0; length];
        }
        self.delay_write_pos = 0;
        self.min_window.resize(self.lookahead_samples);

        self.attack_coefficient = smoothing_coefficient(ATTACK_SECONDS, sample_rate);
    }

    fn meters(&self) -> &[f32] {
        &self.meters[..self.num_meters]
    }

    fn latency_samples(&self) -> f64 {
        f64::from(self.lookahead_samples)
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        let num_channels = channels.len().min(MAX_CHANNELS);
        let delay_length = self.delay[0].len();

        self.num_meters = 0;
        if num_channels == 0 || delay_length == 0 {
            return;
        }
        let num_samples = channels[0].len();

        let input_gain = db_to_gain(params[INPUT_DB]);
        let ceiling = db_to_gain(params[CEILING_DB]);
        let release_coefficient = smoothing_coefficient(f64::from(params[RELEASE_MS]) * 0.001, self.sample_rate);

        let mut lowest_gain = 1.0f32;

        for i in 0..num_samples {
            // Stereo-linked: one peak, one gain, both channels.
            let mut peak = 0.0f32;

            for (channel, ring) in channels[..num_channels].iter().zip(self.delay.iter_mut()) {
                let x = channel[i] * input_gain;
                ring[self.delay_write_pos] = x;
                peak = jmax(peak, x.abs());
            }

            let wanted = if peak > ceiling { ceiling / peak } else { 1.0 };
            let target = self.min_window.push(wanted);

            self.current_gain += (target - self.current_gain)
                * if target < self.current_gain { self.attack_coefficient } else { release_coefficient };
            lowest_gain = jmin(lowest_gain, self.current_gain);

            // The sample the window was deciding about is the one arriving now.
            let read_pos = (self.delay_write_pos + 1) % delay_length;

            for (channel, ring) in channels[..num_channels].iter_mut().zip(self.delay.iter()) {
                let delayed = ring[read_pos] * self.current_gain;
                channel[i] = jlimit(-ceiling, ceiling, delayed);
            }

            self.delay_write_pos = read_pos;
        }

        self.meters[METER_REDUCTION_DB] = if lowest_gain < 1.0 { -gain_to_db(lowest_gain) } else { 0.0 };
        self.num_meters = 1;

        for channel in channels.iter_mut().skip(num_channels) {
            channel.fill(0.0);
        }
    }
}

/// The static curve: output level (dB) for a steady input level (dB) in
/// `xs`: the input gain added, then held at the ceiling.
pub fn transfer_db(params: &[f32], _sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let ceiling_db = gain_to_db(db_to_gain(params[CEILING_DB]));
    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        *y = (*x + params[INPUT_DB]).min(ceiling_db);
    }
}
