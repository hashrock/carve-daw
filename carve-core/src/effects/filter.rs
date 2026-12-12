//! "Low / High Pass": src/kernels/effects/Filter.cpp, ported line for line.
//!
//! One 12dB/octave Butterworth filter, low-pass or high-pass: a trapezoidal
//! state-variable filter, whose coefficients can move every sample without
//! clicking, so the cutoff glides per sample towards its target.

use super::{KernelEffect, jlimit};

pub const NUM_PARAMS: usize = 2;
const FREQUENCY: usize = 0;
const HIGH_PASS: usize = 1;

const MIN_HZ: f32 = 10.0;
const MAX_HZ: f32 = 22000.0;

/// 1/Q for a Butterworth response: no bump at the cutoff.
const DAMPING: f32 = 1.414_213_56;

/// How long the cutoff takes to settle on a new value, roughly.
const GLIDE_SECONDS: f64 = 0.01;

pub struct Filter {
    sample_rate: f64,
    /// log2 of the cutoff; < 0: not yet set, start at the target.
    smoothed_hz: f32,
    glide: f32,
    ic1: [f32; 2],
    ic2: [f32; 2],
}

impl Default for Filter {
    fn default() -> Self {
        Filter { sample_rate: 44100.0, smoothed_hz: -1.0, glide: 0.0, ic1: [0.0; 2], ic2: [0.0; 2] }
    }
}

/// The highest cutoff the kernel lets through at a rate, as it computes it.
fn ceiling(sample_rate: f64) -> f32 {
    (0.49 * sample_rate) as f32
}

/// The prewarped integrator gain for a cutoff (log2 Hz), as the kernel
/// computes it: in double, rounded to float.
fn gain_for(log2_hz: f32, sample_rate: f64) -> f32 {
    (std::f64::consts::PI * f64::from(log2_hz).exp2() / sample_rate).tan() as f32
}

impl KernelEffect for Filter {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        self.glide = (1.0 - (-1.0 / (GLIDE_SECONDS * sample_rate)).exp()) as f32;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        let target = jlimit(MIN_HZ, MAX_HZ.min(ceiling(self.sample_rate)), params[FREQUENCY]).log2();
        let high = params[HIGH_PASS] >= 0.5;
        let num_channels = channels.len().min(2);
        let num_samples = channels.first().map_or(0, |c| c.len());

        if self.smoothed_hz < 0.0 {
            self.smoothed_hz = target;
        }

        // Worked out again only while the cutoff is moving.
        let (mut a1, mut a2, mut a3) = (0.0f32, 0.0f32, 0.0f32);
        let mut coefficients_for = -1.0f32;

        for i in 0..num_samples {
            self.smoothed_hz += self.glide * (target - self.smoothed_hz);

            if self.smoothed_hz != coefficients_for {
                coefficients_for = self.smoothed_hz;
                let g = gain_for(self.smoothed_hz, self.sample_rate);
                a1 = 1.0 / (1.0 + g * (g + DAMPING));
                a2 = g * a1;
                a3 = g * a2;
            }

            for (channel, (s1, s2)) in channels[..num_channels].iter_mut().zip(self.ic1.iter_mut().zip(self.ic2.iter_mut())) {
                let sample = &mut channel[i];

                let v3 = *sample - *s2;
                let v1 = a1 * *s1 + a2 * v3;
                let v2 = *s2 + a2 * *s1 + a3 * v3;
                *s1 = 2.0 * v1 - *s1;
                *s2 = 2.0 * v2 - *s2;

                *sample = if high { *sample - DAMPING * v1 - v2 } else { v2 };
            }
        }
    }
}

/// The filter's magnitude response in dB at each frequency in `xs` (Hz), at
/// the cutoff it settles on. The trapezoidal SVF is the bilinear transform of
/// the analogue prototype with the cutoff prewarped, so its response at a
/// frequency is the prototype's at the warped frequency w = tan(pi f / fs) / g
/// exactly: low-pass 1 / (1 - w^2 + j k w), high-pass -w^2 / (the same).
pub fn response_db(params: &[f32], sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let cutoff = jlimit(MIN_HZ, MAX_HZ.min(ceiling(sample_rate)), params[FREQUENCY]);
    let high = params[HIGH_PASS] >= 0.5;
    let g = f64::from(gain_for(cutoff.log2(), sample_rate));
    let k = f64::from(DAMPING);
    let nyquist = sample_rate * 0.5;

    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        let f = f64::from(*x).clamp(0.0, nyquist * 0.999_999);
        let w = (std::f64::consts::PI * f / sample_rate).tan() / g;
        let w2 = w * w;
        let denominator = (1.0 - w2) * (1.0 - w2) + k * k * w2;
        let numerator = if high { w2 * w2 } else { 1.0 };
        let power = numerator / denominator;
        *y = (10.0 * power.max(1e-30).log10()) as f32;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn response_is_butterworth_at_the_cutoff() {
        let mut y = [0.0f32; 3];
        response_db(&[1000.0, 0.0], 48000.0, &[100.0, 1000.0, 10000.0], &mut y);
        assert!(y[0].abs() < 0.1, "passband {y:?}");
        assert!((y[1] + 3.01).abs() < 0.05, "-3dB at the cutoff {y:?}");
        assert!(y[2] < -38.0, "12dB/octave above {y:?}");

        response_db(&[1000.0, 1.0], 48000.0, &[100.0, 1000.0, 10000.0], &mut y);
        assert!(y[0] < -38.0 && (y[1] + 3.01).abs() < 0.05 && y[2].abs() < 0.1, "high-pass {y:?}");
    }

    #[test]
    fn a_sine_through_the_filter_matches_the_response() {
        let rate = 48000.0;
        let params = [1000.0f32, 0.0];
        let mut f = Filter::default();
        f.prepare(rate, 4096);
        for &hz in &[200.0f32, 1000.0, 4000.0] {
            let mut f = Filter::default();
            f.prepare(rate, 4096);
            let n = 48000;
            let mut l: Vec<f32> = (0..n).map(|i| (2.0 * std::f32::consts::PI * hz * i as f32 / rate as f32).sin()).collect();
            let mut r = l.clone();
            for (cl, cr) in l.chunks_mut(512).zip(r.chunks_mut(512)) {
                f.process(&mut [cl, cr], &params);
            }
            let peak = l[n / 2..].iter().fold(0.0f32, |m, s| m.max(s.abs()));
            let mut y = [0.0f32];
            response_db(&params, rate, &[hz], &mut y);
            let measured = 20.0 * peak.log10();
            assert!((measured - y[0]).abs() < 0.1, "{hz} Hz: measured {measured}, graph {}", y[0]);
        }
        let _ = f;
    }
}
