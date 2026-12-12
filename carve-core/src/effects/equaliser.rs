//! The 4-band EQ: src/kernels/effects/Equaliser.cpp, ported line for line.
//!
//! A low shelf, two peaks and a high shelf, each a second-order filter from
//! the Audio EQ Cookbook's formulas, run in transposed direct form II. A band
//! at 0 dB is left out of the signal path, so an EQ with nothing turned up
//! passes its input through to the bit.

use super::{KernelEffect, jlimit, jmax};

pub const NUM_PARAMS: usize = 12;
const NUM_BANDS: usize = 4;

const MIN_FREQ: f32 = 20.0;
const MIN_Q: f32 = 0.1;
const MAX_Q: f32 = 4.0;

/// Below this a band is not heard, and is left out.
const SILENT_DB: f32 = 0.001;

#[derive(Clone, Copy, PartialEq)]
enum Shape {
    LowShelf,
    Peak,
    HighShelf,
}

const SHAPES: [Shape; NUM_BANDS] = [Shape::LowShelf, Shape::Peak, Shape::Peak, Shape::HighShelf];

#[derive(Clone, Copy)]
struct Coefficients {
    b0: f32,
    b1: f32,
    b2: f32,
    a1: f32,
    a2: f32,
    active: bool,
}

impl Default for Coefficients {
    fn default() -> Self {
        Coefficients { b0: 1.0, b1: 0.0, b2: 0.0, a1: 0.0, a2: 0.0, active: false }
    }
}

/// The Audio EQ Cookbook (R. Bristow-Johnson), normalised by a0.
fn design(shape: Shape, sample_rate: f64, hz: f32, db: f32, q: f32) -> Coefficients {
    let mut c = Coefficients::default();

    if db.abs() < SILENT_DB {
        return c;
    }

    let f = jlimit(f64::from(MIN_FREQ), 0.49 * sample_rate, f64::from(hz));
    let a = 10.0f64.powf(f64::from(db) / 40.0);
    let w0 = std::f64::consts::TAU * f / sample_rate;
    let cos_w = w0.cos();
    let alpha = w0.sin() / (2.0 * jlimit(f64::from(MIN_Q), f64::from(MAX_Q), f64::from(q)));
    let shelf = 2.0 * a.sqrt() * alpha;

    let (b0, b1, b2, a0, a1, a2) = match shape {
        Shape::Peak => (1.0 + alpha * a, -2.0 * cos_w, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * cos_w, 1.0 - alpha / a),
        Shape::LowShelf => (
            a * ((a + 1.0) - (a - 1.0) * cos_w + shelf),
            2.0 * a * ((a - 1.0) - (a + 1.0) * cos_w),
            a * ((a + 1.0) - (a - 1.0) * cos_w - shelf),
            (a + 1.0) + (a - 1.0) * cos_w + shelf,
            -2.0 * ((a - 1.0) + (a + 1.0) * cos_w),
            (a + 1.0) + (a - 1.0) * cos_w - shelf,
        ),
        Shape::HighShelf => (
            a * ((a + 1.0) + (a - 1.0) * cos_w + shelf),
            -2.0 * a * ((a - 1.0) + (a + 1.0) * cos_w),
            a * ((a + 1.0) + (a - 1.0) * cos_w - shelf),
            (a + 1.0) - (a - 1.0) * cos_w + shelf,
            2.0 * ((a - 1.0) - (a + 1.0) * cos_w),
            (a + 1.0) - (a - 1.0) * cos_w - shelf,
        ),
    };

    c.b0 = (b0 / a0) as f32;
    c.b1 = (b1 / a0) as f32;
    c.b2 = (b2 / a0) as f32;
    c.a1 = (a1 / a0) as f32;
    c.a2 = (a2 / a0) as f32;
    c.active = true;
    c
}

fn design_band(band: usize, v: &[f32], sample_rate: f64) -> Coefficients {
    let at = band * 3;
    design(SHAPES[band], sample_rate, v[at], v[at + 1], v[at + 2])
}

pub struct Equaliser {
    sample_rate: f64,
    designed_for: [f32; NUM_PARAMS],
    designed: bool,
    bands: [Coefficients; NUM_BANDS],
    z1: [[f32; 2]; NUM_BANDS],
    z2: [[f32; 2]; NUM_BANDS],
}

impl Default for Equaliser {
    fn default() -> Self {
        Equaliser {
            sample_rate: 44100.0,
            designed_for: [0.0; NUM_PARAMS],
            designed: false,
            bands: [Coefficients::default(); NUM_BANDS],
            z1: [[0.0; 2]; NUM_BANDS],
            z2: [[0.0; 2]; NUM_BANDS],
        }
    }
}

impl KernelEffect for Equaliser {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        // std::equal: == on each value, so a NaN never matches and designs again.
        let same = self.designed && self.designed_for.iter().zip(params).all(|(a, b)| a == b);

        if !same {
            self.designed_for.copy_from_slice(&params[..NUM_PARAMS]);
            self.designed = true;

            for band in 0..NUM_BANDS {
                let was_active = self.bands[band].active;
                self.bands[band] = design_band(band, params, self.sample_rate);

                // A band coming back in starts from rest.
                if !was_active {
                    self.z1[band] = [0.0; 2];
                    self.z2[band] = [0.0; 2];
                }
            }
        }

        let num_channels = channels.len().min(2);

        for band in 0..NUM_BANDS {
            let c = self.bands[band];
            if !c.active {
                continue;
            }

            for (channel, samples) in channels[..num_channels].iter_mut().enumerate() {
                let mut s1 = self.z1[band][channel];
                let mut s2 = self.z2[band][channel];

                // Transposed direct form II.
                for sample in samples.iter_mut() {
                    let x = *sample;
                    let y = c.b0 * x + s1;
                    s1 = c.b1 * x - c.a1 * y + s2;
                    s2 = c.b2 * x - c.a2 * y;
                    *sample = y;
                }

                self.z1[band][channel] = s1;
                self.z2[band][channel] = s2;
            }
        }
    }
}

/// The four bands' gain in dB at each frequency in `xs` (Hz), from the same
/// coefficients process() runs.
pub fn response_db(params: &[f32], sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let bands: [Coefficients; NUM_BANDS] = std::array::from_fn(|b| design_band(b, params, sample_rate));

    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        let w = std::f64::consts::TAU * f64::from(*x) / sample_rate;
        let z1 = (w.cos(), -w.sin());
        let z2 = mul(z1, z1);
        let mut gain = 1.0f64;

        for c in bands.iter().filter(|c| c.active) {
            let numerator = add(add((f64::from(c.b0), 0.0), scale(z1, f64::from(c.b1))), scale(z2, f64::from(c.b2)));
            let denominator = add(add((1.0, 0.0), scale(z1, f64::from(c.a1))), scale(z2, f64::from(c.a2)));
            gain *= magnitude(numerator) / magnitude(denominator);
        }

        *y = (20.0 * jmax(1.0e-9, gain).log10()) as f32;
    }
}

type Complex = (f64, f64);

fn add(a: Complex, b: Complex) -> Complex {
    (a.0 + b.0, a.1 + b.1)
}

fn mul(a: Complex, b: Complex) -> Complex {
    (a.0 * b.0 - a.1 * b.1, a.0 * b.1 + a.1 * b.0)
}

fn scale(a: Complex, k: f64) -> Complex {
    (a.0 * k, a.1 * k)
}

fn magnitude(a: Complex) -> f64 {
    a.0.hypot(a.1)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn flat() -> [f32; NUM_PARAMS] {
        [80.0, 0.0, 0.5, 3000.0, 0.0, 0.5, 5000.0, 0.0, 0.5, 17000.0, 0.0, 0.5]
    }

    #[test]
    fn a_flat_eq_is_flat_and_passes_through() {
        let mut y = [1.0f32; 3];
        response_db(&flat(), 48000.0, &[50.0, 1000.0, 15000.0], &mut y);
        assert!(y.iter().all(|v| v.abs() < 1e-6), "{y:?}");

        let mut e = Equaliser::default();
        e.prepare(48000.0, 512);
        let mut l: Vec<f32> = (0..512).map(|i| (i as f32 * 0.1).sin()).collect();
        let original = l.clone();
        e.process(&mut [&mut l], &flat());
        assert_eq!(l, original);
    }

    #[test]
    fn a_peak_shows_its_gain_at_its_frequency() {
        let mut p = flat();
        p[4] = 9.0;
        p[3] = 1000.0;
        let mut y = [0.0f32];
        response_db(&p, 48000.0, &[1000.0], &mut y);
        assert!((y[0] - 9.0).abs() < 0.01, "{y:?}");
    }
}
