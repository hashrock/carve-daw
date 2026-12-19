//! The 4-band EQ: src/kernels/effects/Equaliser.cpp, ported line for line.
//!
//! A low shelf, two peaks and a high shelf, each a second-order filter from
//! the Audio EQ Cookbook's formulas, run in transposed direct form II. A band
//! at 0 dB is left out of the signal path, so an EQ with nothing turned up
//! passes its input through to the bit.
//!
//! A band can duck under a track on the sidechain (the third channel): a
//! second filter behind it, a state variable one, takes it down by up to its
//! range while that track sounds there.

use super::{Context, KernelEffect, jlimit, jmax, jmin};

const NUM_BANDS: usize = 4;
/// The bands' own parameters, three each.
const NUM_BAND_PARAMS: usize = NUM_BANDS * 3;
/// A band's ducking, from its first (`duck_parameter`).
const DUCK_ON: usize = 0;
const DUCK_RANGE: usize = 1;
const DUCK_THRESHOLD: usize = 2;
const DUCK_ATTACK: usize = NUM_BAND_PARAMS + NUM_BANDS * 3;
const DUCK_RELEASE: usize = DUCK_ATTACK + 1;
pub const NUM_PARAMS: usize = DUCK_RELEASE + 1;

const fn duck_parameter(band: usize, which: usize) -> usize {
    NUM_BAND_PARAMS + band * 3 + which
}

/// Host input: whether a sidechain source is wired into channel 2.
pub const INPUT_USE_SIDECHAIN: usize = 0;

/// A band is down while a sound of the other track is near its own peak there:
/// all the way within the first of these under that, not at all past the
/// second.
const FULL_WITHIN_DB: f64 = 3.0;
const GONE_BY_DB: f64 = 12.0;
/// A sound is a new one, with a peak of its own, once it has risen by this
/// from where the last had sunk to.
const NEW_BY_DB: f64 = 6.0;
/// One whose peak is this far under the loudest there lately counts for less,
/// and past the second for nothing.
const FAINT_FROM_DB: f64 = 18.0;
const FAINT_BY_DB: f64 = 30.0;
/// How fast that loudest is forgotten.
const FORGET_DB_PER_SECOND: f64 = 12.0;
/// Over the threshold by this, a sound counts in full.
const THRESHOLD_FADE_DB: f64 = 6.0;
/// How long the detector holds on to a peak.
const HOLD_MS: f64 = 20.0;
/// Less than this off a band on its way back is none.
const RESTING_DB: f64 = 1.0e-4;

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

/// A band's ducking: the detector's filter, its envelope and the loudest that
/// has lately been (powers), how far down the band is (dB, zero or more), and the filter that takes it
/// there, a channel each.
#[derive(Clone, Copy, Default)]
struct Duck {
    running: bool,
    heard1: [f64; 2],
    heard2: [f64; 2],
    envelope: f64,
    peak: f64,
    lowest: f64,
    loudest: f64,
    reduction: f64,
    s1: [f64; 2],
    s2: [f64; 2],
}

fn per_sample(ms: f64, sample_rate: f64) -> f64 {
    (-1.0 / (jmax(0.01, ms) * 0.001 * sample_rate)).exp()
}

pub struct Equaliser {
    sample_rate: f64,
    designed_for: [f32; NUM_BAND_PARAMS],
    designed: bool,
    bands: [Coefficients; NUM_BANDS],
    z1: [[f32; 2]; NUM_BANDS],
    z2: [[f32; 2]; NUM_BANDS],
    ducks: [Duck; NUM_BANDS],
    /// The most each band was ducked in the last block, in dB, zero or less.
    meters: [f32; NUM_BANDS],
}

impl Default for Equaliser {
    fn default() -> Self {
        Equaliser {
            sample_rate: 44100.0,
            designed_for: [0.0; NUM_BAND_PARAMS],
            designed: false,
            bands: [Coefficients::default(); NUM_BANDS],
            z1: [[0.0; 2]; NUM_BANDS],
            z2: [[0.0; 2]; NUM_BANDS],
            ducks: [Duck::default(); NUM_BANDS],
            meters: [0.0; NUM_BANDS],
        }
    }
}

impl KernelEffect for Equaliser {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], params: &[f32], ctx: &Context) {
        // std::equal: == on each value, so a NaN never matches and designs again.
        let same = self.designed && self.designed_for.iter().zip(params).all(|(a, b)| a == b);

        if !same {
            self.designed_for.copy_from_slice(&params[..NUM_BAND_PARAMS]);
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

        let use_sidechain = ctx.inputs.get(INPUT_USE_SIDECHAIN).copied().unwrap_or(0.0) >= 0.5;
        let (audio, rest) = channels.split_at_mut(num_channels);
        let trigger: Option<&[f32]> = if use_sidechain { rest.first().map(|c| &**c) } else { None };
        for band in 0..NUM_BANDS {
            self.duck(band, audio, params, trigger);
        }
    }
}

impl Equaliser {
    fn duck(&mut self, band: usize, audio: &mut [&mut [f32]], p: &[f32], trigger: Option<&[f32]>) {
        let sample_rate = self.sample_rate;
        let d = &mut self.ducks[band];
        let depth = f64::from(-p[duck_parameter(band, DUCK_RANGE)]);
        let trigger = trigger.filter(|_| p[duck_parameter(band, DUCK_ON)] >= 0.5 && depth > 0.0);

        // Turned off, it goes on until the band is back where it was.
        if trigger.is_none() && d.reduction <= 0.0 {
            d.running = false;
            self.meters[band] = 0.0;
            return;
        }

        if !d.running {
            *d = Duck::default();
        }
        d.running = true;

        let shape = SHAPES[band];
        let hz = jlimit(f64::from(MIN_FREQ), 0.49 * sample_rate, f64::from(p[band * 3]));
        let q = jlimit(f64::from(MIN_Q), f64::from(MAX_Q), f64::from(p[band * 3 + 2]));
        let warped = (std::f64::consts::PI * hz / sample_rate).tan();

        // The detector's filter: the stretch the band moves, level 1 at its best.
        let heard_k = if shape == Shape::Peak { 1.0 / q } else { std::f64::consts::SQRT_2 };
        let heard_a1 = 1.0 / (1.0 + warped * (warped + heard_k));
        let heard_a2 = warped * heard_a1;

        let threshold_db = f64::from(p[duck_parameter(band, DUCK_THRESHOLD)]);
        let threshold_power = 10.0f64.powf(threshold_db * 0.1);
        let hold = per_sample(HOLD_MS, sample_rate);
        let is_new = 10.0f64.powf(0.1 * NEW_BY_DB);
        let forget = 10.0f64.powf(-0.1 * FORGET_DB_PER_SECOND / sample_rate);
        let rise = per_sample(f64::from(p[DUCK_ATTACK]), sample_rate);
        let fall = per_sample(f64::from(p[DUCK_RELEASE]), sample_rate);

        let mut most = 0.0f64;
        let num_samples = audio.first().map_or(0, |c| c.len());

        for i in 0..num_samples {
            let mut target = 0.0f64;

            if let Some(trigger) = trigger {
                // Twice through: once would let in enough of what sounds far
                // from the band to pass for something there.
                let mut heard = f64::from(trigger[i]);
                for pass in 0..2 {
                    let v3 = heard - d.heard2[pass];
                    let v1 = heard_a1 * d.heard1[pass] + heard_a2 * v3;
                    let v2 = d.heard2[pass] + warped * v1;
                    d.heard1[pass] = 2.0 * v1 - d.heard1[pass];
                    d.heard2[pass] = 2.0 * v2 - d.heard2[pass];
                    heard = match shape {
                        Shape::Peak => heard_k * v1,
                        Shape::LowShelf => v2,
                        Shape::HighShelf => heard - heard_k * v1 - v2,
                    };
                }
                d.envelope = jmax(heard * heard, d.envelope * hold);

                d.loudest = jmax(d.envelope, d.loudest * forget);
                if d.envelope > d.lowest * is_new {
                    d.peak = d.envelope;
                    d.lowest = d.envelope;
                }
                d.peak = jmax(d.peak, d.envelope);
                d.lowest = jmin(d.lowest, d.envelope);

                if d.envelope > threshold_power {
                    let level = 10.0 * d.envelope.log10();
                    let peak = 10.0 * d.peak.log10();
                    let under = peak - level;
                    let faint = 10.0 * d.loudest.log10() - peak;
                    target = depth
                        * jlimit(0.0, 1.0, (GONE_BY_DB - under) / (GONE_BY_DB - FULL_WITHIN_DB))
                        * jlimit(0.0, 1.0, (FAINT_BY_DB - faint) / (FAINT_BY_DB - FAINT_FROM_DB))
                        * jmin(1.0, (level - threshold_db) / THRESHOLD_FADE_DB);
                }
            }

            d.reduction = target + (if target > d.reduction { rise } else { fall }) * (d.reduction - target);
            if target <= 0.0 && d.reduction < RESTING_DB {
                d.reduction = 0.0;
            }
            most = jmax(most, d.reduction);

            // The band's own shape at this gain, as design() has it, in the
            // form whose state does not depend on the gain.
            let a = if d.reduction > 0.0 { 10.0f64.powf(-d.reduction / 40.0) } else { 1.0 };
            let (g, k, m0, m1, m2) = match shape {
                Shape::Peak => {
                    let k = 1.0 / (q * a);
                    (warped, k, 1.0, k * (a * a - 1.0), 0.0)
                }
                Shape::LowShelf => {
                    let k = 1.0 / q;
                    (warped / a.sqrt(), k, 1.0, k * (a - 1.0), a * a - 1.0)
                }
                Shape::HighShelf => {
                    let k = 1.0 / q;
                    (warped * a.sqrt(), k, a * a, k * (1.0 - a) * a, 1.0 - a * a)
                }
            };
            let a1 = 1.0 / (1.0 + g * (g + k));
            let a2 = g * a1;

            for (channel, samples) in audio.iter_mut().enumerate() {
                let x = f64::from(samples[i]);
                let v3 = x - d.s2[channel];
                let v1 = a1 * d.s1[channel] + a2 * v3;
                let v2 = d.s2[channel] + g * v1;
                d.s1[channel] = 2.0 * v1 - d.s1[channel];
                d.s2[channel] = 2.0 * v2 - d.s2[channel];
                if d.reduction > 0.0 {
                    samples[i] = (m0 * x + m1 * v1 + m2 * v2) as f32;
                }
            }
        }

        self.meters[band] = -most as f32;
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
        let mut p = [0.0; NUM_PARAMS];
        p[..NUM_BAND_PARAMS].copy_from_slice(&[80.0, 0.0, 0.5, 3000.0, 0.0, 0.5, 5000.0, 0.0, 0.5, 17000.0, 0.0, 0.5]);
        for band in 0..NUM_BANDS {
            p[duck_parameter(band, DUCK_RANGE)] = -9.0;
            p[duck_parameter(band, DUCK_THRESHOLD)] = -48.0;
        }
        p[DUCK_ATTACK] = 5.0;
        p[DUCK_RELEASE] = 80.0;
        p
    }

    fn tone(hz: f32, level: f32) -> Vec<f32> {
        (0..48000).map(|i| level * (std::f32::consts::TAU * hz * i as f32 / 48000.0).sin()).collect()
    }

    fn level_at(samples: &[f32], hz: f32) -> f32 {
        let (mut re, mut im) = (0.0f64, 0.0f64);
        for (i, x) in samples.iter().enumerate() {
            let w = std::f64::consts::TAU * f64::from(hz) * i as f64 / 48000.0;
            re += f64::from(*x) * w.cos();
            im += f64::from(*x) * w.sin();
        }
        (20.0 * (2.0 * re.hypot(im) / samples.len() as f64).log10()) as f32
    }

    fn ducked(p: &[f32], trigger: &[f32], use_sidechain: bool) -> Vec<f32> {
        let mut e = Equaliser::default();
        e.prepare(48000.0, 512);
        let mut l: Vec<f32> = tone(60.0, 0.3).iter().zip(tone(2000.0, 0.3)).map(|(a, b)| a + b).collect();
        let mut t = trigger.to_vec();
        let inputs = [if use_sidechain { 1.0f32 } else { 0.0 }];
        let ctx = Context { inputs: &inputs, ..Context::IDLE };
        for (l, t) in l.chunks_mut(512).zip(t.chunks_mut(512)) {
            let mut r = l.to_vec();
            e.process_with(&mut [l, &mut r, t], p, &ctx);
        }
        l
    }

    /// The band goes down by its range under a sound in it, the rest stays;
    /// a sound elsewhere, silence and no sidechain leave every bit alone.
    #[test]
    fn a_band_ducks_by_its_range_under_what_sounds_in_it() {
        let mut p = flat();
        p[3] = 60.0;
        p[5] = 2.0;
        p[duck_parameter(1, DUCK_ON)] = 1.0;
        let plain = ducked(&p, &vec![0.0; 48000], true);
        assert_eq!(plain, ducked(&p, &tone(60.0, 0.8), false));
        let mut off = p;
        off[duck_parameter(1, DUCK_ON)] = 0.0;
        assert_eq!(plain, ducked(&off, &tone(60.0, 0.8), true));
        // A click's worth of highs, 2 kHz at -14 dB, does not move it.
        assert_eq!(plain, ducked(&p, &tone(2000.0, 0.2), true));

        let down = ducked(&p, &tone(60.0, 0.8), true);
        let change = |hz| level_at(&down[24000..], hz) - level_at(&plain[24000..], hz);
        assert!((change(60.0) + 9.0).abs() < 0.1, "{}", change(60.0));
        assert!(change(2000.0).abs() < 0.1, "{}", change(2000.0));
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
