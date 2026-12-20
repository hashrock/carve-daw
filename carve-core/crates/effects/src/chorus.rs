//! The Chorus: src/kernels/effects/Chorus.cpp, ported line for line.
//!
//! Each side is the input again a few milliseconds late, the delay swept by a
//! slow sine so its pitch wavers against the dry signal; Width offsets the two
//! sides' sweeps, and Mix crossfades at equal power.

use super::{KernelEffect, jlimit};
use std::f32::consts::FRAC_PI_2;
use std::f64::consts::TAU;

pub const NUM_PARAMS: usize = 4;
const DEPTH_MS: usize = 0;
const SPEED_HZ: usize = 1;
const WIDTH: usize = 2;
const MIX: usize = 3;

const CENTRE_MS: f64 = 12.0;
const MAX_DEPTH_MS: f32 = 10.0;

pub struct Chorus {
    sample_rate: f64,
    lines: [Vec<f32>; 2],
    write_at: i32,
    /// Of the left side's sweep, in cycles.
    phase: f64,
}

impl Default for Chorus {
    fn default() -> Self {
        Chorus { sample_rate: 44100.0, lines: Default::default(), write_at: 0, phase: 0.0 }
    }
}

/// Catmull-Rom through the four samples around `read_at`, in float.
fn cubic(line: &[f32], size: i32, read_at: f64) -> f32 {
    let whole = read_at.floor() as i32;
    let t = (read_at - f64::from(whole)) as f32;
    let at = |i: i32| line[((whole + i + size) % size) as usize];

    let (y0, y1, y2, y3) = (at(-1), at(0), at(1), at(2));
    y1 + 0.5 * t * (y2 - y0 + t * (2.0 * y0 - 5.0 * y1 + 4.0 * y2 - y3 + t * (3.0 * (y1 - y2) + y3 - y0)))
}

impl KernelEffect for Chorus {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        let size = ((CENTRE_MS + f64::from(MAX_DEPTH_MS)) * 0.001 * sample_rate).ceil() as usize + 4;
        for line in &mut self.lines {
            line.clear();
            line.resize(size, 0.0);
        }
    }

    fn process(&mut self, channels: &mut [&mut [f32]], p: &[f32]) {
        let size = self.lines[0].len() as i32;
        if size == 0 {
            return;
        }
        let ms_to_samples = 0.001 * self.sample_rate;
        let sweep = 0.5 * f64::from(jlimit(0.0f32, MAX_DEPTH_MS, p[DEPTH_MS])) * ms_to_samples;
        let centre = CENTRE_MS * ms_to_samples;
        let increment = f64::from(p[SPEED_HZ].max(0.0)) / self.sample_rate;
        let offset = 0.5 * f64::from(jlimit(0.0f32, 1.0, p[WIDTH]));

        let amount = jlimit(0.0f32, 1.0, p[MIX]);
        let dry_gain = (amount * FRAC_PI_2).cos();
        let wet_gain = (amount * FRAC_PI_2).sin();

        let num_channels = channels.len().min(2);
        let num_samples = channels.first().map_or(0, |c| c.len());

        for i in 0..num_samples {
            for (channel, (samples, line)) in channels[..num_channels].iter_mut().zip(self.lines.iter_mut()).enumerate() {
                let sample = &mut samples[i];
                line[self.write_at as usize] = *sample;

                let lfo = (TAU * (self.phase + if channel == 1 { offset } else { 0.0 })).sin();
                let delay = centre + sweep * lfo;
                let wet = cubic(line, size, f64::from(self.write_at) - delay);

                *sample = *sample * dry_gain + wet * wet_gain;
            }

            self.write_at = (self.write_at + 1) % size;
            self.phase += increment;
            self.phase -= self.phase.floor();
        }
    }
}
