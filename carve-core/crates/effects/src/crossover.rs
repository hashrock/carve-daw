//! Splitting a sound into a low, a mid and a high band that add back up:
//! src/kernels/multiband/Crossover.{h,cpp}, ported line for line. What
//! Overtop, the Multiband Compressor and the Multiband Limiter stand on.

use super::{jlimit, jmax};
use carve_dsp::libm::sin_cos_f64;

pub const NUM_BANDS: usize = 3;

const GLIDE_SECONDS: f64 = 0.02;

#[derive(Clone, Copy, Default)]
pub struct Coefficients {
    b0: f64,
    b1: f64,
    b2: f64,
    a1: f64,
    a2: f64,
}

#[derive(Clone, Copy, Default)]
struct BiquadState {
    z1: f64,
    z2: f64,
}

impl BiquadState {
    #[inline]
    fn process(&mut self, c: &Coefficients, x: f64) -> f64 {
        let y = c.b0 * x + self.z1;
        self.z1 = c.b1 * x - c.a1 * y + self.z2;
        self.z2 = c.b2 * x - c.a2 * y;
        y
    }
}

/// Two identical Butterworth sections in series.
#[derive(Clone, Copy, Default)]
struct LinkwitzRiley {
    first: BiquadState,
    second: BiquadState,
}

impl LinkwitzRiley {
    #[inline]
    fn process(&mut self, c: &Coefficients, x: f64) -> f64 {
        let y = self.first.process(c, x);
        self.second.process(c, y)
    }
}

fn butterworth(hz: f64, rate: f64, high: bool) -> Coefficients {
    let w = std::f64::consts::TAU * jlimit(10.0, rate * 0.45, hz) / rate;
    // One sincos, as the optimised C++ makes of its sin and cos.
    let (sinw, cosw) = sin_cos_f64(w);
    let alpha = sinw / std::f64::consts::SQRT_2;
    let a0 = 1.0 + alpha;

    let (b0, b1) = if high {
        ((1.0 + cosw) * 0.5 / a0, -(1.0 + cosw) / a0)
    } else {
        ((1.0 - cosw) * 0.5 / a0, (1.0 - cosw) / a0)
    };
    Coefficients { b0, b1, b2: b0, a1: -2.0 * cosw / a0, a2: (1.0 - alpha) / a0 }
}

/// The two corners' filters, for a block.
pub struct Corners {
    low_pass_bass: Coefficients,
    high_pass_bass: Coefficients,
    low_pass_split: Coefficients,
    high_pass_split: Coefficients,
}

impl Corners {
    pub fn at(low_mid_hz: f64, mid_high_hz: f64, rate: f64) -> Self {
        Corners {
            low_pass_bass: butterworth(low_mid_hz, rate, false),
            high_pass_bass: butterworth(low_mid_hz, rate, true),
            low_pass_split: butterworth(mid_high_hz, rate, false),
            high_pass_split: butterworth(mid_high_hz, rate, true),
        }
    }
}

/// One channel's two crossovers, and the pair that puts the high band
/// through the low crossover's allpass so the three add back up.
#[derive(Clone, Copy, Default)]
pub struct Splitter {
    low_of_split: LinkwitzRiley,
    high_of_split: LinkwitzRiley,
    low_of_bass: LinkwitzRiley,
    high_of_bass: LinkwitzRiley,
    align_low: LinkwitzRiley,
    align_high: LinkwitzRiley,
}

impl Splitter {
    #[inline]
    pub fn split(&mut self, c: &Corners, x: f64) -> [f64; NUM_BANDS] {
        // Split the top off first, then the bottom out of what is left.
        let low_mid = self.low_of_split.process(&c.low_pass_split, x);
        let high = self.high_of_split.process(&c.high_pass_split, x);

        let low = self.low_of_bass.process(&c.low_pass_bass, low_mid);
        let mid = self.high_of_bass.process(&c.high_pass_bass, low_mid);

        let aligned_low = self.align_low.process(&c.low_pass_bass, high);
        let aligned_top = self.align_high.process(&c.high_pass_bass, high);
        [low, mid, aligned_low + aligned_top]
    }
}

/// The corners following their knobs, in time, from where the first block
/// has them.
#[derive(Default)]
pub struct GlidingCorners {
    low_mid: f64,
    mid_high: f64,
    started: bool,
}

impl GlidingCorners {
    pub fn next(&mut self, low_mid_hz: f32, mid_high_hz: f32, num_samples: usize, rate: f64) -> Corners {
        let low = f64::from(low_mid_hz);
        let high = jmax(low * 1.5, f64::from(mid_high_hz));

        if !self.started {
            self.low_mid = low;
            self.mid_high = high;
            self.started = true;
        }

        let glide = 1.0 - (-(num_samples as f64) / (GLIDE_SECONDS * rate)).exp();
        self.low_mid += (low - self.low_mid) * glide;
        self.mid_high += (high - self.mid_high) * glide;
        Corners::at(self.low_mid, self.mid_high, rate)
    }
}
