//! Overtop: src/kernels/overtop/Overtop.cpp, ported line for line.
//!
//! Three-band upward *and* downward compression: above the threshold a band
//! is pushed down (Down Ratio), below it pulled up (Up Ratio), the two slopes
//! meeting through a soft knee. The bands are split with Linkwitz-Riley
//! crossovers (fourth order), and the dry side of Depth is the unprocessed
//! sum of the same bands, so the mix crossfades rather than combs.

use super::{KernelEffect, db_to_gain, gain_to_db, jlimit, jmax, jmin};
use crate::libm::sin_cos_f64;

pub const NUM_PARAMS: usize = 13;
const DEPTH: usize = 0;
const LOW_MID_HZ: usize = 1;
const MID_HIGH_HZ: usize = 2;
const THRESHOLD_DB: usize = 3;
const DOWNWARD_RATIO: usize = 4;
const UPWARD_RATIO: usize = 5;
const ATTACK_MS: usize = 6;
const RELEASE_MS: usize = 7;
const LOW_GAIN_DB: usize = 8;
const MID_GAIN_DB: usize = 9;
const HIGH_GAIN_DB: usize = 10;
const MAX_UPWARD_DB: usize = 11;
const OUTPUT_DB: usize = 12;

pub const NUM_BANDS: usize = 3;
const MAX_CHANNELS: usize = 2;

/// How often (in samples) a band's envelope is turned into a gain.
const GAIN_CONTROL_INTERVAL: i32 = 16;
const GAIN_SLEW_SECONDS: f64 = 0.002;
const KNEE_DB: f32 = 6.0;
/// Below this the upward compression lets go, over the 20dB above it.
const UPWARD_FLOOR_DB: f32 = -70.0;
const UPWARD_FADE_DB: f32 = 20.0;
const ENVELOPE_EPSILON: f32 = 1.0e-7;

#[inline]
fn smoothing_coefficient(seconds: f64, sample_rate: f64) -> f32 {
    (1.0 - (-1.0 / jmax(1.0, seconds * sample_rate)).exp()) as f32
}

#[derive(Clone, Copy, Default)]
struct Coefficients {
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

#[derive(Clone, Copy, Default)]
struct Splitter {
    low_of_split: LinkwitzRiley,
    high_of_split: LinkwitzRiley,
    low_of_bass: LinkwitzRiley,
    high_of_bass: LinkwitzRiley,
    align_low: LinkwitzRiley,
    align_high: LinkwitzRiley,
}

#[derive(Clone, Copy)]
struct BandDynamics {
    envelope: f32,
    fast_envelope: f32,
    gain: f32,
    target_gain: f32,
}

impl Default for BandDynamics {
    fn default() -> Self {
        BandDynamics { envelope: 0.0, fast_envelope: 0.0, gain: 1.0, target_gain: 1.0 }
    }
}

struct BlockSettings {
    low_pass_bass: Coefficients,
    high_pass_bass: Coefficients,
    low_pass_split: Coefficients,
    high_pass_split: Coefficients,
    attack: f32,
    release: f32,
    gain_slew: f32,
    threshold_db: f32,
    downward_slope: f32,
    upward_slope: f32,
    max_upward_db: f32,
    band_gain: [f32; NUM_BANDS],
    depth: f32,
    output_gain: f32,
}

fn butterworth(hz: f64, rate: f64, high: bool) -> Coefficients {
    let w = std::f64::consts::TAU * jlimit(10.0, rate * 0.45, hz) / rate;
    // One sincos, as the optimised C++ makes of its sin and cos.
    let (sinw, cosw) = sin_cos_f64(w);
    let alpha = sinw / std::f64::consts::SQRT_2;
    let a0 = 1.0 + alpha;

    let (b0, b1) = if high { ((1.0 + cosw) * 0.5 / a0, -(1.0 + cosw) / a0) } else { ((1.0 - cosw) * 0.5 / a0, (1.0 - cosw) / a0) };
    Coefficients { b0, b1, b2: b0, a1: -2.0 * cosw / a0, a2: (1.0 - alpha) / a0 }
}

pub struct Overtop {
    smoothed_low_mid_hz: f64,
    smoothed_mid_high_hz: f64,
    started: bool,
    sample_rate: f64,
    splitters: [Splitter; MAX_CHANNELS],
    dynamics: [BandDynamics; NUM_BANDS],
    /// What the editor reads: each band's level, then what the curve does
    /// with it (dB), as the C++ publishes them into its Shared.
    meters: [f32; 2 * NUM_BANDS],
}

impl Default for Overtop {
    fn default() -> Self {
        Overtop {
            smoothed_low_mid_hz: 90.0,
            smoothed_mid_high_hz: 2500.0,
            started: false,
            sample_rate: 44100.0,
            splitters: [Splitter::default(); MAX_CHANNELS],
            dynamics: [BandDynamics::default(); NUM_BANDS],
            meters: [-100.0, -100.0, -100.0, 0.0, 0.0, 0.0],
        }
    }
}

impl Overtop {
    fn read_settings(&mut self, p: &[f32]) -> BlockSettings {
        let glide = 0.25;

        if !self.started {
            self.smoothed_low_mid_hz = f64::from(p[LOW_MID_HZ]);
            self.smoothed_mid_high_hz = f64::from(p[MID_HIGH_HZ]);
            self.started = true;
        }

        self.smoothed_low_mid_hz += (f64::from(p[LOW_MID_HZ]) - self.smoothed_low_mid_hz) * glide;
        self.smoothed_mid_high_hz +=
            (f64::from(jmax(self.smoothed_low_mid_hz as f32 * 1.5, p[MID_HIGH_HZ])) - self.smoothed_mid_high_hz) * glide;

        let rate = self.sample_rate;
        BlockSettings {
            low_pass_bass: butterworth(self.smoothed_low_mid_hz, rate, false),
            high_pass_bass: butterworth(self.smoothed_low_mid_hz, rate, true),
            low_pass_split: butterworth(self.smoothed_mid_high_hz, rate, false),
            high_pass_split: butterworth(self.smoothed_mid_high_hz, rate, true),
            attack: smoothing_coefficient(f64::from(p[ATTACK_MS]) * 0.001, rate),
            release: smoothing_coefficient(f64::from(p[RELEASE_MS]) * 0.001, rate),
            gain_slew: smoothing_coefficient(GAIN_SLEW_SECONDS, rate),
            threshold_db: p[THRESHOLD_DB],
            downward_slope: 1.0 / jmax(1.0f32, p[DOWNWARD_RATIO]),
            upward_slope: 1.0 / jmax(1.0f32, p[UPWARD_RATIO]),
            max_upward_db: p[MAX_UPWARD_DB],
            band_gain: [db_to_gain(p[LOW_GAIN_DB]), db_to_gain(p[MID_GAIN_DB]), db_to_gain(p[HIGH_GAIN_DB])],
            depth: p[DEPTH] * 0.01,
            output_gain: db_to_gain(p[OUTPUT_DB]),
        }
    }
}

/// Both slopes, blended across the knee: the gain (dB) for a band at
/// `at_level_db`, before the upward limits.
#[inline]
fn curve_db(at_level_db: f32, threshold_db: f32, downward_slope: f32, upward_slope: f32) -> f32 {
    let over = at_level_db - threshold_db;
    let downward = over * downward_slope;
    let upward = over * upward_slope;
    let t = jlimit(0.0f32, 1.0, (over + KNEE_DB * 0.5) / KNEE_DB);
    let smooth = t * t * (3.0 - 2.0 * t);
    (upward + (downward - upward) * smooth) - over
}

fn gain_for_level(level_db: f32, instant_level_db: f32, s: &BlockSettings) -> f32 {
    let curve = |at: f32| curve_db(at, s.threshold_db, s.downward_slope, s.upward_slope);
    let mut gain_db = curve(level_db);

    if gain_db > 0.0 {
        gain_db = jmin(gain_db, s.max_upward_db);

        if level_db < UPWARD_FLOOR_DB + UPWARD_FADE_DB {
            gain_db *= jlimit(0.0f32, 1.0, (level_db - UPWARD_FLOOR_DB) / UPWARD_FADE_DB);
        }

        gain_db = jmin(gain_db, jmax(0.0, curve(instant_level_db)));
    }

    gain_db
}

impl KernelEffect for Overtop {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        let num_channels = channels.len().min(MAX_CHANNELS);
        if num_channels == 0 {
            return;
        }

        let settings = self.read_settings(params);
        let num_samples = channels[0].len();
        let mut until_gain_update = 0;

        for i in 0..num_samples {
            let mut bands = [[0.0f64; NUM_BANDS]; MAX_CHANNELS];

            for (channel, split) in self.splitters.iter_mut().enumerate().take(num_channels) {
                let x = f64::from(channels[channel][i]);

                // Split the top off first, then the bottom out of what is left.
                let low_mid = split.low_of_split.process(&settings.low_pass_split, x);
                let high = split.high_of_split.process(&settings.high_pass_split, x);

                let low = split.low_of_bass.process(&settings.low_pass_bass, low_mid);
                let mid = split.high_of_bass.process(&settings.high_pass_bass, low_mid);

                // The high band through the low crossover's allpass too, so
                // the three add back up.
                let aligned_high = split.align_low.process(&settings.low_pass_bass, high)
                    + split.align_high.process(&settings.high_pass_bass, high);

                bands[channel] = [low, mid, aligned_high];
            }

            let update_gains = until_gain_update <= 0;
            if update_gains {
                until_gain_update = GAIN_CONTROL_INTERVAL;
            }
            until_gain_update -= 1;

            let (mut dry_l, mut dry_r, mut wet_l, mut wet_r) = (0.0f64, 0.0f64, 0.0f64, 0.0f64);

            for band in 0..NUM_BANDS {
                let dynamic = &mut self.dynamics[band];
                let band_l = bands[0][band];
                let band_r = bands[1][band];

                // Stereo-linked: one detector for both sides.
                let rectified = jmax(band_l.abs(), if num_channels > 1 { band_r.abs() } else { 0.0 }) as f32;

                dynamic.envelope += (rectified - dynamic.envelope)
                    * if rectified > dynamic.envelope { settings.attack } else { settings.release };

                dynamic.fast_envelope =
                    jmax(rectified, dynamic.fast_envelope + (rectified - dynamic.fast_envelope) * settings.release);

                if update_gains {
                    let level_db = gain_to_db(dynamic.envelope + ENVELOPE_EPSILON);
                    let instant_db = gain_to_db(dynamic.fast_envelope + ENVELOPE_EPSILON);
                    let dynamics_gain_db = gain_for_level(level_db, instant_db, &settings);

                    dynamic.target_gain = db_to_gain(dynamics_gain_db) * settings.band_gain[band];

                    self.meters[band] = level_db;
                    self.meters[NUM_BANDS + band] = dynamics_gain_db;
                }

                dynamic.gain += (dynamic.target_gain - dynamic.gain) * settings.gain_slew;

                dry_l += band_l;
                wet_l += band_l * f64::from(dynamic.gain);

                if num_channels > 1 {
                    dry_r += band_r;
                    wet_r += band_r * f64::from(dynamic.gain);
                }
            }

            let depth = f64::from(settings.depth);
            let output = f64::from(settings.output_gain);
            channels[0][i] = ((dry_l + (wet_l - dry_l) * depth) * output) as f32;

            if num_channels > 1 {
                channels[1][i] = ((dry_r + (wet_r - dry_r) * depth) * output) as f32;
            }
        }
    }
}

/// The static curve: output level (dB) for each input level in `xs` (dB),
/// knee, both slopes, the upward limits and the band's floor included, with
/// the band at that level steadily (so the instant level is the same). What
/// the help page draws.
pub fn transfer_db(params: &[f32], _sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let s = BlockSettings {
        low_pass_bass: Coefficients::default(),
        high_pass_bass: Coefficients::default(),
        low_pass_split: Coefficients::default(),
        high_pass_split: Coefficients::default(),
        attack: 1.0,
        release: 1.0,
        gain_slew: 1.0,
        threshold_db: params[THRESHOLD_DB],
        downward_slope: 1.0 / jmax(1.0f32, params[DOWNWARD_RATIO]),
        upward_slope: 1.0 / jmax(1.0f32, params[UPWARD_RATIO]),
        max_upward_db: params[MAX_UPWARD_DB],
        band_gain: [1.0; NUM_BANDS],
        depth: 1.0,
        output_gain: 1.0,
    };
    let depth = params[DEPTH] * 0.01;
    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        *y = *x + gain_for_level(*x, *x, &s) * depth;
    }
}
