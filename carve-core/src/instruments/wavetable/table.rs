//! Tables: single-cycle frames, each kept as a ladder of band-limited copies,
//! and the factory tables, which are computed. Port of the first half of
//! carve-daw's src/kernels/wavetable/WavetableDsp.cpp.
//!
//! A table is up to 256 single-cycle frames of 2048 samples. Each frame is kept
//! as a ladder of band-limited copies, an octave apart (512 harmonics, 256,
//! ... 1), and an oscillator reads the copy whose top harmonic stays below
//! the alias limit at the pitch it is playing.

use std::sync::{Arc, Mutex, OnceLock, Weak};

use super::fft::RealFft;
use super::util::{F32_PI, F32_TWO_PI, jlimit, max, powf, powf64};

pub const FRAME_SIZE: usize = 2048;
/// Level k keeps harmonics 1 ..= (512 >> k).
pub const NUM_LEVELS: usize = 10;
pub const MAX_FRAMES: usize = 256;
/// A band-limited copy, with one sample of wrap before and three after so the
/// cubic read never wraps an index.
pub const STRIDE: usize = FRAME_SIZE + 4;

const FFT_ORDER: u32 = 11;
const TOP_HARMONICS: usize = 512;
const TWO_PI: f64 = 2.0 * std::f64::consts::PI;

pub struct Table {
    pub name: String,
    pub num_frames: usize,
    /// The frames as they were given, normalised.
    pub raw: Vec<f32>,
    mips: Vec<f32>,
}

/// One band-limited copy of a frame. Index `j` here is the C++'s `t[j - 1]`:
/// the copy starts one sample early, so the read can look one behind.
pub type Mip = [f32; STRIDE];

impl Table {
    pub fn get(&self, frame: usize, level: usize) -> &Mip {
        let at = (frame * NUM_LEVELS + level) * STRIDE;
        self.mips[at..at + STRIDE].try_into().unwrap()
    }

    /// `frames` holds numFrames * FRAME_SIZE samples. DC is removed and the
    /// whole table is scaled to a peak of 1 (one gain for every frame, so a
    /// quiet frame stays quiet).
    pub fn build(name: &str, frames: &[f32]) -> Table {
        let n = (frames.len() / FRAME_SIZE).clamp(1, MAX_FRAMES);
        let mut raw = vec![0.0f32; n * FRAME_SIZE];
        let copy = frames.len().min(raw.len());
        raw[..copy].copy_from_slice(&frames[..copy]);

        // DC off each frame, then one gain for the whole table.
        let mut peak = 0.0f32;
        for x in raw.chunks_exact_mut(FRAME_SIZE) {
            let mut sum = 0.0f64;
            for &s in x.iter() {
                sum += f64::from(s);
            }
            let dc = (sum / FRAME_SIZE as f64) as f32;
            for s in x.iter_mut() {
                *s -= dc;
                peak = max(peak, s.abs());
            }
        }
        if peak > 1.0e-9 {
            for s in raw.iter_mut() {
                *s /= peak;
            }
        }

        let mut mips = vec![0.0f32; n * NUM_LEVELS * STRIDE];
        let fft = RealFft::new(FFT_ORDER);
        let mut spectrum = vec![0.0f32; 2 * FRAME_SIZE];
        let mut work = vec![0.0f32; 2 * FRAME_SIZE];

        for f in 0..n {
            spectrum.fill(0.0);
            spectrum[..FRAME_SIZE].copy_from_slice(&raw[f * FRAME_SIZE..(f + 1) * FRAME_SIZE]);
            fft.forward_real(&mut spectrum);
            spectrum[0] = 0.0;
            spectrum[1] = 0.0;

            for level in 0..NUM_LEVELS {
                let keep = TOP_HARMONICS >> level;
                work.copy_from_slice(&spectrum);
                work[2 * (keep + 1)..].fill(0.0);
                fft.inverse_real(&mut work);

                let dest = &mut mips[(f * NUM_LEVELS + level) * STRIDE..][..STRIDE];
                dest[0] = work[FRAME_SIZE - 1];
                dest[1..=FRAME_SIZE].copy_from_slice(&work[..FRAME_SIZE]);
                dest[FRAME_SIZE + 1] = work[0];
                dest[FRAME_SIZE + 2] = work[1];
                dest[FRAME_SIZE + 3] = work[2];
            }
        }

        Table { name: name.to_string(), num_frames: n, raw, mips }
    }
}

/// The level to read at, for a phase increment in cycles per sample.
pub fn level_for_increment(increment: f64, sample_rate: f64) -> usize {
    let hz = increment.abs() * sample_rate;
    if hz <= 0.0 {
        return 0;
    }
    // Harmonics past Nyquist fold back down; let them only as far as they
    // land above 18 kHz.
    let limit = max(0.5 * sample_rate, sample_rate - 18000.0);
    let allowed = limit / hz;
    let mut level = 0;
    let mut harmonics = TOP_HARMONICS as f64;
    while level < NUM_LEVELS - 1 && harmonics > allowed {
        harmonics *= 0.5;
        level += 1;
    }
    level
}

//==============================================================================
// The factory tables.

fn morph_of(frame: usize, num_frames: usize) -> f32 {
    if num_frames > 1 { frame as f32 / (num_frames - 1) as f32 } else { 0.0 }
}

/// Harmonic amplitudes, as sines. amp(h, m) for h = 1..512, m 0..1 along the table.
fn additive(num_frames: usize, amp: impl Fn(i32, f32) -> f32) -> Vec<f32> {
    let fft = RealFft::new(FFT_ORDER);
    let mut spectrum = vec![0.0f32; 2 * FRAME_SIZE];
    let mut out = vec![0.0f32; num_frames * FRAME_SIZE];
    for f in 0..num_frames {
        let m = morph_of(f, num_frames);
        spectrum.fill(0.0);
        for h in 1..=TOP_HARMONICS as i32 {
            spectrum[(2 * h + 1) as usize] = -amp(h, m) * FRAME_SIZE as f32 * 0.5;
        }
        fft.inverse_real(&mut spectrum);
        out[f * FRAME_SIZE..(f + 1) * FRAME_SIZE].copy_from_slice(&spectrum[..FRAME_SIZE]);
    }
    out
}

/// A waveform drawn in time, fn(phase, m), sampled finely and cut to the
/// harmonics a table keeps, so hard edges come out band-limited.
fn shaped(num_frames: usize, f: impl Fn(f64, f32) -> f32) -> Vec<f32> {
    const BIG_ORDER: u32 = 13;
    const BIG_SIZE: usize = 1 << BIG_ORDER;
    let big = RealFft::new(BIG_ORDER);
    let small = RealFft::new(FFT_ORDER);
    let mut buffer = vec![0.0f32; 2 * BIG_SIZE];
    let mut spectrum = vec![0.0f32; 2 * FRAME_SIZE];
    let mut out = vec![0.0f32; num_frames * FRAME_SIZE];
    let scale = FRAME_SIZE as f32 / BIG_SIZE as f32;

    for fr in 0..num_frames {
        let m = morph_of(fr, num_frames);
        buffer.fill(0.0);
        for (i, b) in buffer.iter_mut().take(BIG_SIZE).enumerate() {
            *b = f(i as f64 / BIG_SIZE as f64, m);
        }
        big.forward_real(&mut buffer);
        spectrum.fill(0.0);
        for h in 1..=TOP_HARMONICS {
            spectrum[2 * h] = buffer[2 * h] * scale;
            spectrum[2 * h + 1] = buffer[2 * h + 1] * scale;
        }
        small.inverse_real(&mut spectrum);
        out[fr * FRAME_SIZE..(fr + 1) * FRAME_SIZE].copy_from_slice(&spectrum[..FRAME_SIZE]);
    }
    out
}

// Shapes, phase 0..1.
fn sine(p: f64) -> f64 {
    (TWO_PI * p).sin()
}
fn saw(p: f64) -> f64 {
    2.0 * (p - p.floor()) - 1.0
}
fn square(p: f64) -> f64 {
    if (p - p.floor()) < 0.5 { 1.0 } else { -1.0 }
}
fn triangle(p: f64) -> f64 {
    let p = p - p.floor();
    if p < 0.25 {
        4.0 * p
    } else if p < 0.75 {
        2.0 - 4.0 * p
    } else {
        4.0 * p - 4.0
    }
}
fn frac(p: f64) -> f64 {
    p - p.floor()
}
fn fold(x: f64) -> f64 {
    let t = frac((x + 1.0) * 0.25);
    1.0 - 4.0 * (t - 0.5).abs()
}
fn fade_in(x: f32) -> f32 {
    jlimit(0.0, 1.0, x)
}
fn gaussian(x: f32, width: f32) -> f32 {
    (-(x * x) / (2.0 * width * width)).exp()
}

/// A spectral envelope of formant peaks over harmonics of `base` Hz:
/// (hz, gain) pairs.
fn formants(h: i32, base: f32, peaks: &[(f32, f32)], width: f32) -> f32 {
    let hz = base * h as f32;
    let mut sum = 0.0f32;
    for &(f_hz, gain) in peaks {
        sum += gain * gaussian((hz / f_hz).log2(), width);
    }
    sum
}

/// Vowels as their first three formants.
#[derive(Clone, Copy)]
struct Vowel(f32, f32, f32);
const VOWEL_A: Vowel = Vowel(730.0, 1090.0, 2440.0);
const VOWEL_E: Vowel = Vowel(530.0, 1840.0, 2480.0);
const VOWEL_I: Vowel = Vowel(270.0, 2290.0, 3010.0);
const VOWEL_O: Vowel = Vowel(570.0, 840.0, 2410.0);
const VOWEL_U: Vowel = Vowel(300.0, 870.0, 2240.0);

fn mix_vowels(a: Vowel, b: Vowel, t: f32) -> Vowel {
    let lerp_log = |x: f32, y: f32| (x.log2() + (y.log2() - x.log2()) * t).exp2();
    Vowel(lerp_log(a.0, b.0), lerp_log(a.1, b.1), lerp_log(a.2, b.2))
}

fn vowel_path(path: &[Vowel], m: f32) -> Vowel {
    let count = path.len() as i32;
    let x = m * (count - 1) as f32;
    let i = jlimit(0, count - 2, x as i32);
    mix_vowels(path[i as usize], path[i as usize + 1], x - i as f32)
}

fn vowel_amp(h: i32, base: f32, v: Vowel, tilt: f32) -> f32 {
    powf(h as f32, -tilt) * (0.05 + formants(h, base, &[(v.0, 1.0), (v.1, 0.6), (v.2, 0.3)], 0.18))
}

/// A seeded random number in 0..1 for (seed, index).
fn hashed(seed: i32, index: i32) -> f32 {
    let mut x = (seed as u32).wrapping_mul(0x9E37_79B1) ^ (index as u32).wrapping_mul(0x85EB_CA77);
    x ^= x >> 15;
    x = x.wrapping_mul(0x2C1B_3C6D);
    x ^= x >> 12;
    x = x.wrapping_mul(0x297A_2D39);
    x ^= x >> 15;
    (x & 0xff_ffff) as f32 / 0xff_ffff as f32
}

/// Moves between `count` random spectra, smoothly. `weight` is the tilt,
/// h^-tilt, which the caller works out (see `powf` for why it matters how).
fn random_spectrum(seed: i32, h: i32, m: f32, count: i32, weight: f32, density: f32) -> f32 {
    let x = m * (count - 1) as f32;
    let i = jlimit(0, count - 2, x as i32);
    let t = x - i as f32;
    let at = |which: i32| {
        let r = hashed(seed + which * 7919, h);
        if r < density { hashed(seed + which * 104729, h * 3 + 1) } else { 0.0 }
    };
    weight * (at(i) * (1.0 - t) + at(i + 1) * t)
}

const DEFAULT_FRAMES: usize = 32;

type Make = fn() -> Vec<f32>;

/// (name, category, recipe), in carve-daw's order: a song refers to a table
/// by its index here.
#[rustfmt::skip]
const RECIPES: &[(&str, &str, Make)] = &[
    //================================================================== Basic
    ("Basic Shapes", "Basic", || shaped(DEFAULT_FRAMES, |p, m| {
        let x = f64::from(m) * 3.0;
        let s = jlimit(0, 2, x as i32);
        let t = x - f64::from(s);
        let shapes = [sine(p), triangle(p), saw(p + 0.5), square(p)];
        (shapes[s as usize] * (1.0 - t) + shapes[s as usize + 1] * t) as f32 })),
    ("Sine to Saw", "Basic", || additive(DEFAULT_FRAMES, |h, m| {
        if h == 1 { 1.0 } else { fade_in(m * 10.0 - (h as f32).log2()) / h as f32 } })),
    ("Saw to Square", "Basic", || additive(DEFAULT_FRAMES, |h, m| {
        (if h % 2 == 0 { 1.0 - m } else { 1.0 }) / h as f32 })),
    ("Pulse Width", "Basic", || shaped(DEFAULT_FRAMES, |p, m| {
        if p < 0.5 - 0.47 * f64::from(m) { 1.0 } else { -1.0 } })),
    ("Triangle to Saw", "Basic", || shaped(DEFAULT_FRAMES, |p, m| {
        let s = 0.5 + 0.495 * f64::from(m);
        (if p < s { 2.0 * p / s - 1.0 } else { 1.0 - 2.0 * (p - s) / (1.0 - s) }) as f32 })),
    ("Sine Octaves", "Basic", || additive(DEFAULT_FRAMES, |h, m| {
        let octave = (h as f32).log2().round() as i32;
        if (1 << octave) != h || octave > 5 { return 0.0; }
        if octave == 0 { 1.0 } else { fade_in(m * 6.0 - octave as f32 + 1.0) * powf(0.7, octave as f32) } })),
    ("Odd Harmonics", "Basic", || additive(DEFAULT_FRAMES, |h, m| {
        if h % 2 == 0 { 0.0 } else if h == 1 { 1.0 } else { fade_in(m * 10.0 - (h as f32).log2() + 1.0) / h as f32 } })),
    ("Even Harmonics", "Basic", || additive(DEFAULT_FRAMES, |h, m| {
        if h == 1 { 1.0 } else if h % 2 != 0 { 0.0 } else { fade_in(m * 10.0 - (h as f32).log2() + 1.0) / h as f32 } })),

    //================================================================== Analog
    ("Organ Drawbars", "Analog", || additive(DEFAULT_FRAMES, |h, m| {
        const BARS: [i32; 9] = [1, 2, 3, 4, 6, 8, 10, 12, 16];
        for (i, &b) in BARS.iter().enumerate() {
            if b == h {
                return if i == 0 { 1.0 } else { 0.8 * fade_in(m * 9.0 - i as f32 + 1.0) };
            }
        }
        0.0 })),
    ("Spectral Tilt", "Analog", || additive(DEFAULT_FRAMES, |h, m| {
        powf(h as f32, -(2.4 - 1.8 * m)) })),
    ("Resonant Low Pass", "Analog", || additive(DEFAULT_FRAMES, |h, m| {
        let c = (m * 7.5).exp2() + 1.0;
        let r = h as f32 / c;
        (1.0 / (1.0 + r * r * r * r) + 2.5 * gaussian(r.log2(), 0.12)) / h as f32 })),
    ("Resonant High Pass", "Analog", || additive(DEFAULT_FRAMES, |h, m| {
        let c = (m * 7.0).exp2() + 1.0;
        let r = h as f32 / c;
        (r * r * r * r / (1.0 + r * r * r * r) + 2.5 * gaussian(r.log2(), 0.12)) / h as f32 })),
    ("Resonant Square", "Analog", || additive(DEFAULT_FRAMES, |h, m| {
        if h % 2 == 0 { return 0.0; }
        let c = (m * 7.5).exp2() + 1.0;
        let r = h as f32 / c;
        (1.0 / (1.0 + r * r * r * r) + 3.0 * gaussian(r.log2(), 0.1)) / h as f32 })),
    ("Comb Sweep", "Analog", || additive(DEFAULT_FRAMES, |h, m| {
        let d = 0.02 + 0.3 * m;
        (0.5 + 0.5 * (F32_TWO_PI * h as f32 * d).cos()) / h as f32 })),

    //================================================================== FM & Sync
    ("Sync Saw", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        saw(frac(p * (1.0 + 7.0 * f64::from(m))) + 0.5) as f32 })),
    ("Sync Square", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        square(frac(p * (1.0 + 7.0 * f64::from(m)))) as f32 })),
    ("Sync Window", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        (sine(frac(p * (1.0 + 11.0 * f64::from(m)))) * (std::f64::consts::PI * p).sin()) as f32 })),
    ("FM 1:1", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        (TWO_PI * p + 6.0 * f64::from(m) * (TWO_PI * p).sin()).sin() as f32 })),
    ("FM 2:1", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        (TWO_PI * p + 5.0 * f64::from(m) * (2.0 * TWO_PI * p).sin()).sin() as f32 })),
    ("FM 1:2", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        (2.0 * TWO_PI * p + 5.0 * f64::from(m) * (TWO_PI * p).sin()).sin() as f32 })),
    ("FM 3:2", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        (2.0 * TWO_PI * p + 4.0 * f64::from(m) * (3.0 * TWO_PI * p).sin()).sin() as f32 })),
    ("FM 7:1", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        (TWO_PI * p + 2.5 * f64::from(m) * (7.0 * TWO_PI * p).sin()).sin() as f32 })),
    ("FM Growl", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        let m = f64::from(m);
        (TWO_PI * p + 4.0 * m * (TWO_PI * p + 1.5 * m * (3.0 * TWO_PI * p).sin()).sin()).sin() as f32 })),
    ("Feedback FM", "FM & Sync", || shaped(DEFAULT_FRAMES, |p, m| {
        // A sine fed back into its own phase: towards a saw.
        let (mut y, beta) = (0.0f64, 1.6 * f64::from(m));
        for _ in 0..6 {
            y = (TWO_PI * p + beta * y).sin();
        }
        y as f32 })),

    //================================================================== Drive
    ("Fold Sine", "Drive", || shaped(DEFAULT_FRAMES, |p, m| {
        fold(sine(p) * (1.0 + 7.0 * f64::from(m))) as f32 })),
    ("Fold Triangle", "Drive", || shaped(DEFAULT_FRAMES, |p, m| {
        fold(triangle(p) * (1.0 + 7.0 * f64::from(m))) as f32 })),
    ("Tanh Drive", "Drive", || shaped(DEFAULT_FRAMES, |p, m| {
        let g = 1.0 + 19.0 * f64::from(m);
        ((g * sine(p)).tanh() / g.tanh()) as f32 })),
    ("Chebyshev", "Drive", || shaped(DEFAULT_FRAMES, |p, m| {
        let x = f64::from(m) * 7.0;
        let n = jlimit(1, 7, x as i32 + 1);
        let t = x - f64::from(n - 1);
        let c = (TWO_PI * p).cos();
        ((f64::from(n) * c.acos()).cos() * (1.0 - t) + (f64::from(n + 1) * c.acos()).cos() * t) as f32 })),
    ("Bitcrush", "Drive", || shaped(DEFAULT_FRAMES, |p, m| {
        let steps = (6.0 - 5.0 * f64::from(m)).exp2();
        ((sine(p) * steps).round() / steps) as f32 })),
    ("Downsample", "Drive", || shaped(DEFAULT_FRAMES, |p, m| {
        let steps = (7.0 - 5.0 * f64::from(m)).exp2().round();
        sine((p * steps).floor() / steps) as f32 })),
    ("Rectify", "Drive", || shaped(DEFAULT_FRAMES, |p, m| {
        let s = sine(p);
        (if s >= 0.0 { s } else { s * (1.0 - 2.0 * f64::from(m)) }) as f32 })),
    ("Dirty Square", "Drive", || shaped(DEFAULT_FRAMES, |p, m| {
        let m = f64::from(m);
        (3.0 * (square(p) * 0.7 + 0.45 * m * sine(13.0 * p) + 0.3 * m * saw(5.0 * p))).tanh() as f32 })),

    //================================================================== Phase
    ("CZ Saw", "Phase", || shaped(DEFAULT_FRAMES, |p, m| {
        let d = 0.5 - 0.49 * f64::from(m);
        let q = if p < d { 0.5 * p / d } else { 0.5 + 0.5 * (p - d) / (1.0 - d) };
        -(TWO_PI * q).cos() as f32 })),
    ("CZ Pulse", "Phase", || shaped(DEFAULT_FRAMES, |p, m| {
        let d = 0.5 - 0.45 * f64::from(m);
        let q = if p < d { 0.0 } else if p < 0.5 { 0.5 * (p - d) / (0.5 - d) }
                else if p < 0.5 + d { 0.5 } else { 0.5 + 0.5 * (p - 0.5 - d) / (0.5 - d) };
        -(TWO_PI * q).cos() as f32 })),
    ("CZ Resonance", "Phase", || shaped(DEFAULT_FRAMES, |p, m| {
        ((1.0 - p) * (TWO_PI * p * (1.0 + 15.0 * f64::from(m))).cos() - (1.0 - p) * 0.0) as f32 })),
    ("Phase Bend", "Phase", || shaped(DEFAULT_FRAMES, |p, m| {
        sine(powf64(p, 1.0 + 3.0 * f64::from(m))) as f32 })),
    ("Mirror", "Phase", || shaped(DEFAULT_FRAMES, |p, m| {
        let q = if p < 0.5 { 2.0 * p } else { 2.0 - 2.0 * p };
        sine(q * (0.5 + 2.5 * f64::from(m))) as f32 })),
    ("Squeeze", "Phase", || shaped(DEFAULT_FRAMES, |p, m| {
        let w = 0.5 - 0.45 * f64::from(m);
        sine(if p < w { 0.5 * p / w } else { 0.5 + 0.5 * (p - w) / (1.0 - w) }) as f32 })),

    //================================================================== Vocal
    ("Vowels", "Vocal", || additive(DEFAULT_FRAMES, |h, m| {
        vowel_amp(h, 110.0, vowel_path(&[VOWEL_A, VOWEL_E, VOWEL_I, VOWEL_O, VOWEL_U], m), 0.6) })),
    ("Formant Sweep", "Vocal", || additive(DEFAULT_FRAMES, |h, m| {
        powf(h as f32, -0.5) * (0.04 + formants(h, 110.0, &[(200.0 * (m * 4.3).exp2(), 1.0)], 0.15)) })),
    ("Talk Bass", "Vocal", || additive(DEFAULT_FRAMES, |h, m| {
        vowel_amp(h, 55.0, vowel_path(&[VOWEL_O, VOWEL_A, VOWEL_E], m), 0.4) })),
    ("Growl", "Vocal", || additive(DEFAULT_FRAMES, |h, m| {
        vowel_amp(h, 65.0, vowel_path(&[VOWEL_U, VOWEL_O, VOWEL_A], m), 0.25) * (1.0 + 0.5 * hashed(3, h)) })),
    ("Choir", "Vocal", || additive(DEFAULT_FRAMES, |h, m| {
        vowel_amp(h, 220.0, vowel_path(&[VOWEL_O, VOWEL_A], m), 0.8) })),
    ("Yoy", "Vocal", || additive(DEFAULT_FRAMES, |h, m| {
        vowel_amp(h, 80.0, vowel_path(&[VOWEL_U, VOWEL_I, VOWEL_U], m), 0.35) })),
    ("Vocoder", "Vocal", || additive(DEFAULT_FRAMES, |h, m| {
        let step = jlimit(0, 7, (m * 8.0) as i32);
        let (f1, f2) = (250.0 + 600.0 * hashed(11, step), 900.0 + 1800.0 * hashed(12, step));
        powf(h as f32, -0.3) * (0.03 + formants(h, 110.0, &[(f1, 1.0), (f2, 0.7)], 0.12)) })),
    ("Throat", "Vocal", || additive(DEFAULT_FRAMES, |h, m| {
        powf(h as f32, -0.6) * (0.05 + formants(h, 60.0, &[(180.0 + 300.0 * m, 1.0), (600.0 + 500.0 * m, 0.7)], 0.2)) })),

    //================================================================== Digital
    ("Spectra A", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        // Not 1 / h: clang keeps randomSpectrum out of line, so this is a
        // powf call, an ulp from 1 / h at h = 255 and 510 on Apple's libm.
        random_spectrum(101, h, m, 5, powf(h as f32, -1.0), 0.8) })),
    ("Spectra B", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        random_spectrum(202, h, m, 4, powf(h as f32, -0.6), 0.25) })),
    ("Harmonic Sweep", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        let x = 1.0 + m * 31.0;
        max(0.0, 1.0 - (h as f32 - x).abs()) + if h == 1 { 0.3 } else { 0.0 } })),
    ("Partial Climb", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        if h <= 1 + (m * 63.0) as i32 { 1.0 / (h as f32).sqrt() } else { 0.0 } })),
    ("Bell", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        const PARTIALS: [(i32, f32); 9] = [(1, 1.0), (3, 0.6), (5, 0.45), (7, 0.3), (9, 0.35), (12, 0.2), (15, 0.18), (19, 0.12), (24, 0.1)];
        for &(ph, a) in &PARTIALS {
            if ph == h {
                return a * if h == 1 { 1.0 } else { powf(m * 0.9 + 0.1, (h as f32).log2() * 0.5) };
            }
        }
        0.0 })),
    ("Glass", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        if h == 1 { 1.0 } else if h % 4 == 1 { 0.6 * fade_in(m * 6.0 - (h as f32).log2() + 2.0) / (h as f32).sqrt() } else { 0.0 } })),
    ("Hollow", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        let skip = 3 + (m * 3.0) as i32;
        if h % skip == 0 { 0.0 } else { 1.0 / h as f32 } })),
    ("Digital Harsh", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        let centre = 10.0 + 60.0 * m;
        (if h == 1 { 0.8 } else { 0.0 }) + gaussian((h as f32 / centre).log2(), 0.25) * (0.4 + 0.6 * hashed(9, h)) })),
    ("Hiss", "Digital", || additive(DEFAULT_FRAMES, |h, m| {
        (if h == 1 { 0.5 } else { 0.0 }) + random_spectrum(303, h, m, 8, powf(h as f32, -(0.3 + 0.7 * (1.0 - m))), 1.0) })),
    ("Ring Mod", "Digital", || shaped(DEFAULT_FRAMES, |p, m| {
        let x = 2.0 + 14.0 * f64::from(m);
        let r = x as i32;
        let t = x - f64::from(r);
        (sine(p) * (sine(f64::from(r) * p) * (1.0 - t) + sine(f64::from(r + 1) * p) * t)) as f32 })),

    //================================================================== Instrument
    ("Pluck Decay", "Instrument", || additive(DEFAULT_FRAMES, |h, m| {
        (-m * (h - 1) as f32 * 0.35).exp() / h as f32 })),
    ("Brass", "Instrument", || additive(DEFAULT_FRAMES, |h, m| {
        (-(h as f32) / (1.0 + 30.0 * m)).exp() / (h as f32).sqrt() })),
    ("Strings", "Instrument", || additive(DEFAULT_FRAMES, |h, m| {
        (1.0 / h as f32) * (0.6 + formants(h, 220.0, &[(450.0, 0.5), (1100.0 + 1500.0 * m, 0.6), (3200.0, 0.4)], 0.3)) })),
    ("Flute", "Instrument", || additive(DEFAULT_FRAMES, |h, m| {
        const BASE: [f32; 4] = [1.0, 0.12, 0.08, 0.03];
        if h <= 4 { BASE[h as usize - 1] } else { 0.02 * m * hashed(17, h) / (h as f32).sqrt() } })),
    ("Clarinet", "Instrument", || additive(DEFAULT_FRAMES, |h, m| {
        let odd = if h % 2 == 1 { 1.0 } else { 0.08 };
        odd * powf(h as f32, -(1.6 - 0.9 * m)) * (1.0 + formants(h, 147.0, &[(1500.0, 0.8)], 0.18)) })),
    ("Electric Piano", "Instrument", || additive(DEFAULT_FRAMES, |h, m| {
        if h == 1 { 1.0 } else if h == 2 { 0.25 * (1.0 - m) } else if h == 3 { 0.08 }
        else if (7..=9).contains(&h) { 0.35 * (1.0 - m) * if h == 8 { 1.0 } else { 0.4 } } else { 0.0 } })),
    ("Clav", "Instrument", || additive(DEFAULT_FRAMES, |h, m| {
        let w = 0.08 + 0.25 * m;
        (F32_PI * h as f32 * w).sin() / h as f32 * (-(h as f32) / 60.0).exp() })),
    ("Stepped", "Instrument", || shaped(DEFAULT_FRAMES, |p, m| {
        let steps = 2.0 + (f64::from(m) * 14.0).round();
        (2.0 * (p * steps).floor() / (steps - 1.0) - 1.0) as f32 })),
];

pub fn num_factory_tables() -> usize {
    RECIPES.len()
}

pub fn factory_table_name(index: usize) -> Option<&'static str> {
    RECIPES.get(index).map(|r| r.0)
}

pub fn factory_table_category(index: usize) -> Option<&'static str> {
    RECIPES.get(index).map(|r| r.1)
}

pub fn factory_table_index(name: &str) -> Option<usize> {
    RECIPES.iter().position(|r| r.0 == name)
}

/// Built on first use and shared while anyone holds it, then let go: 64
/// tables of 32 frames are 2.6 MB each once laddered, and nobody plays them
/// all at once.
pub fn factory_table(index: usize) -> Option<Arc<Table>> {
    let (name, _, make) = RECIPES.get(index)?;
    static CACHE: OnceLock<Mutex<Vec<Weak<Table>>>> = OnceLock::new();
    let mut cache = CACHE.get_or_init(|| Mutex::new((0..RECIPES.len()).map(|_| Weak::new()).collect())).lock().unwrap();
    if let Some(t) = cache[index].upgrade() {
        return Some(t);
    }
    let t = Arc::new(Table::build(name, &make()));
    cache[index] = Arc::downgrade(&t);
    Some(t)
}

/// The sub oscillator's: sine, triangle, saw, square, one frame each.
pub fn basic_shapes() -> Arc<Table> {
    static TABLE: OnceLock<Arc<Table>> = OnceLock::new();
    TABLE
        .get_or_init(|| {
            let frames = shaped(4, |p, m| {
                // juce::roundToInt; m * 3 is never near a half here.
                let which = (m * 3.0).round() as i32;
                (match which {
                    0 => sine(p),
                    1 => triangle(p),
                    2 => saw(p + 0.5),
                    _ => square(p) * 0.8,
                }) as f32
            });
            Arc::new(Table::build("Basic", &frames))
        })
        .clone()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn factory_tables_have_names_and_frames() {
        assert_eq!(num_factory_tables(), 64);
        assert_eq!(factory_table_index("Sine to Saw"), Some(1));
        let t = factory_table(0).unwrap();
        assert_eq!(t.num_frames, 32);
        let peak = t.raw.iter().fold(0.0f32, |m, x| m.max(x.abs()));
        assert!((peak - 1.0).abs() < 1e-6);
        // The wrap samples around each copy.
        let mip = t.get(3, 2);
        assert_eq!(mip[0], mip[FRAME_SIZE]);
        assert_eq!(mip[FRAME_SIZE + 1], mip[1]);
    }

    #[test]
    fn levels_follow_pitch() {
        assert_eq!(level_for_increment(0.0, 44100.0), 0);
        // 26.1 kHz / 512 harmonics: 51 Hz is the highest pitch with all of them.
        assert_eq!(level_for_increment(50.0 / 44100.0, 44100.0), 0);
        assert_eq!(level_for_increment(55.0 / 44100.0, 44100.0), 1);
        assert!(level_for_increment(4000.0 / 44100.0, 44100.0) > level_for_increment(400.0 / 44100.0, 44100.0));
        assert_eq!(level_for_increment(0.5, 44100.0), NUM_LEVELS - 1);
    }
}
