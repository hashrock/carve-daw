//! The Stereo Imager: src/kernels/stereoimager/StereoImager.cpp, ported line
//! for line.
//!
//! Width scales the side signal (0% mono, 100% as it is, 200% twice as
//! wide); below Mono Below the side is taken out with a fourth-order
//! Linkwitz-Riley high pass, so the low end sits in the middle. The mid is
//! never touched, so a mono fold-down of the output is that of the input.

use super::KernelEffect;
use crate::libm::sin_cos_f64;

pub const NUM_PARAMS: usize = 2;
const WIDTH: usize = 0;
const MONO_BELOW: usize = 1;

/// Mono Below at its bottom: off, the side kept all the way down.
pub const MONO_OFF: f32 = 20.0;

#[derive(Clone, Copy)]
struct Biquad {
    b0: f64,
    b1: f64,
    b2: f64,
    a1: f64,
    a2: f64,
    z1: f64,
    z2: f64,
}

impl Default for Biquad {
    fn default() -> Self {
        Biquad { b0: 1.0, b1: 0.0, b2: 0.0, a1: 0.0, a2: 0.0, z1: 0.0, z2: 0.0 }
    }
}

impl Biquad {
    #[inline]
    fn process(&mut self, x: f64) -> f64 {
        let y = self.b0 * x + self.z1;
        self.z1 = self.b1 * x - self.a1 * y + self.z2;
        self.z2 = self.b2 * x - self.a2 * y;
        y
    }
}

pub struct StereoImager {
    /// Two Butterworths in series: a Linkwitz-Riley high pass.
    high_pass: [Biquad; 2],
    designed_hz: f32,
    fs: f64,
    /// The width the last block ended on; the first block starts where it
    /// is set rather than gliding there.
    width_now: f32,
    started: bool,
}

impl Default for StereoImager {
    fn default() -> Self {
        StereoImager { high_pass: [Biquad::default(); 2], designed_hz: -1.0, fs: 48000.0, width_now: 1.0, started: false }
    }
}

impl StereoImager {
    /// A second-order Butterworth high pass (RBJ, Q = 1/sqrt 2), twice.
    fn design(&mut self, hz: f32) {
        let w0 = std::f64::consts::TAU * f64::from(hz).min_juce(self.fs * 0.45) / self.fs;
        // One sincos, as the optimised C++ makes of its sin and cos.
        let (sin_w0, cw) = sin_cos_f64(w0);
        let alpha = sin_w0 / (2.0 * (1.0 / std::f64::consts::SQRT_2));
        let a0 = 1.0 + alpha;

        for f in &mut self.high_pass {
            f.b0 = (1.0 + cw) / 2.0 / a0;
            f.b1 = -(1.0 + cw) / a0;
            f.b2 = f.b0;
            f.a1 = -2.0 * cw / a0;
            f.a2 = (1.0 - alpha) / a0;
        }

        self.designed_hz = hz;
    }
}

/// juce::jmin on doubles: `b < a ? b : a`.
trait MinJuce {
    fn min_juce(self, other: Self) -> Self;
}

impl MinJuce for f64 {
    #[inline]
    fn min_juce(self, other: f64) -> f64 {
        if other < self { other } else { self }
    }
}

impl KernelEffect for StereoImager {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.fs = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        let [l, r] = channels else { return };
        let n = l.len().min(r.len());

        let cutoff = params[MONO_BELOW];
        let mono_bass = cutoff > MONO_OFF + 0.5;

        if mono_bass && (cutoff - self.designed_hz).abs() > 0.01 {
            self.design(cutoff);
        }

        // The width glides to where it is set over the block.
        let target = params[WIDTH] / 100.0;

        if !self.started {
            self.width_now = target;
            self.started = true;
        }

        let step = (target - self.width_now) / (n.max(1) as i32) as f32;

        for i in 0..n {
            self.width_now += step;
            let mid = 0.5 * (f64::from(l[i]) + f64::from(r[i]));
            let mut side = 0.5 * (f64::from(l[i]) - f64::from(r[i]));

            if mono_bass {
                let first = self.high_pass[0].process(side);
                side = self.high_pass[1].process(first);
            }

            side *= f64::from(self.width_now);
            l[i] = (mid + side) as f32;
            r[i] = (mid - side) as f32;
        }

        self.width_now = target;
    }
}

/// How much of the side is kept at each frequency in `xs` (Hz), in dB: the
/// Linkwitz-Riley high pass's magnitude (when Mono Below is on) plus the
/// width's gain. What the help page draws next to the knobs.
pub fn side_db(params: &[f32], sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let width = f64::from(params[WIDTH] / 100.0);
    let width_db = if width <= 0.0 { -120.0 } else { 20.0 * width.log10() };
    let cutoff = params[MONO_BELOW];
    let mono_bass = cutoff > MONO_OFF + 0.5;
    let fc = f64::from(cutoff).min(sample_rate * 0.45);

    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        let mut db = width_db;
        if mono_bass {
            // A Butterworth high pass squared: |H|^2 = r^4 / (1 + r^4), twice.
            let r = (f64::from(*x) / fc).powi(4);
            db += 2.0 * 10.0 * (r / (1.0 + r)).max(1e-30).log10();
        }
        *y = db.max(-120.0) as f32;
    }
}
