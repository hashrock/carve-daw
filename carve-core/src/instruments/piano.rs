//! The Modelled Piano, carve-daw's physically modelled acoustic piano
//! (src/plugins/PianoKernel.cpp keeps its parameter table):
//! a nonlinear felt hammer, the unison strings as digital waveguides
//! (stiffness as an allpass cascade, loss as a one-pole lowpass), the bridge
//! they all share, the soundboard (low modes plus a short FDN, the hammer's
//! knock), the open strings that ring along with the pedal down, and the room.
//! Nothing is loaded: every key is computed a sample at a time.
//!
//! It is played as a ported kernel (effects::PORTS, through ffi_effects and
//! carve-daw's kernels::RustPort), as Slate is: the app keeps the parameter
//! table and hands the notes over as MIDI in `Context::midi`. What the editor
//! reads (the keys held, the pedal, how many keys sound) goes back through
//! `meters`. The arithmetic keeps the order and the precision of the C++ it
//! was ported from: songs were made with that sound. Where the C++ took the
//! sine and cosine of one value, clang computed both with one sincos call;
//! `libm::sin_cos_f64` makes the same call here.
//!
//! Implementation comparison with Modartt/Pianoteq patent US7915515B2,
//! independent claims 1 and 24 (reviewed 2026-12-08):
//! https://patents.google.com/patent/US7915515B2/en#C1
//! Those claims describe presynthesis of each partial's frequency and
//! exponential-damping coefficients from string and soundboard physical
//! parameters, followed by realtime sound generation using those coefficients.
//! Here, design_dispersion/design_key design delay lengths and waveguide
//! filters; target partial frequencies are used to fit dispersion, not passed
//! to a per-partial oscillator bank. Voice's stepping and hammer evolve the
//! travelling waves and nonlinear hammer contact sample by sample.
//! `prepare` builds the soundboard's fixed resonators and short FDN separately
//! from the string design, without deriving joint string/soundboard modal
//! coefficients. In `process`, strings share a bridge junction, but the
//! soundboard output is not fed back into the strings; the Board knob scales
//! its output mix rather than recalculating the coupled system's modes.
//! These are architectural distinctions, not a legal non-infringement opinion:
//! waveguide filters also determine modal frequencies and damping implicitly.
//! Revisit this comparison if the synthesis architecture changes.

use std::sync::{Arc, Mutex};

use crate::effects::{Context, KernelEffect, MidiMessage, jlimit, round_to_int};
use crate::libm::sin_cos_f64;

// The parameters, in PianoKernel::Parameter's order.
pub const HARDNESS: usize = 0;
pub const KNOCK: usize = 1;
pub const DETUNE: usize = 2;
pub const SYMPATHETIC: usize = 3;
pub const BRIGHTNESS: usize = 4;
pub const BOARD: usize = 5;
pub const REVERB: usize = 6;
pub const VOLUME: usize = 7;
pub const PEDAL: usize = 8;
pub const NUM_PARAMS: usize = 9;

/// A0 to C8, as on the instrument.
pub const LOWEST_KEY: i32 = 21;
pub const HIGHEST_KEY: i32 = 108;
const MAX_STRINGS: usize = 3;
const MAX_ALLPASSES: usize = 24;
pub const MAX_VOICES: usize = 48;

/// What `meters` reports, in PianoKernel::publishMeters's order: how many
/// keys sound, whether the pedal is down, then the 128 keys held down as
/// eight numbers of 16 bits each (exact in an f32), lowest keys first.
pub const NUM_METERS: usize = 10;

const TAU: f64 = 6.283185307179586476925286766559;
const PI: f64 = TAU / 2.0;
const LN10: f64 = 2.302585092994045684017991454684;

// std::min and std::max, which keep the first argument on a tie (and on a
// NaN, unlike f64::min and f64::max).
#[inline]
fn cmin(a: f64, b: f64) -> f64 {
    if b < a { b } else { a }
}

#[inline]
fn cmax(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}

/// Piecewise-linear interpolation through (x, y) points, extrapolated at
/// both ends.
fn piecewise<const N: usize>(m: f64, pts: &[[f64; 2]; N]) -> f64 {
    let mut i = 0;
    while i < N - 2 && m > pts[i + 1][0] {
        i += 1;
    }
    let (m0, v0, m1, v1) = (pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1]);
    v0 + (v1 - v0) * (m - m0) / (m1 - m0)
}

/// A per-key random sequence (xorshift32), the web prototype's rnd(), so
/// each key gets the same unison tuning it does there.
struct Random {
    s: u32,
}

impl Random {
    fn new(seed: i32) -> Self {
        Random { s: (u64::from(seed as u32).wrapping_mul(2_654_435_761)) as u32 }
    }

    fn next(&mut self) -> f64 {
        self.s ^= self.s << 13;
        self.s ^= self.s >> 17;
        self.s ^= self.s << 5;
        f64::from(self.s) / 4294967296.0
    }
}

/// Phase lag [rad] of the first-order allpass (a + z^-1) / (1 + a z^-1).
fn ap_lag(a: f64, w: f64) -> f64 {
    let (s, c) = sin_cos_f64(w);
    w - 2.0 * (a * s).atan2(1.0 + a * c)
}

/// Phase lag and magnitude of the one-pole lowpass g(1-b) / (1 - b z^-1).
fn lp_lag(b: f64, w: f64) -> f64 {
    let (s, c) = sin_cos_f64(w);
    (b * s).atan2(1.0 - b * c)
}

fn lp_mag(b: f64, w: f64) -> f64 {
    (1.0 - b) / (1.0 + b * b - 2.0 * b * w.cos()).sqrt()
}

/// The key's fundamental, stretch-tuned (an approximation of the Railsback
/// curve), before any unison detune.
fn fundamental_of(midi: i32) -> f64 {
    let s = f64::from(midi - 69) / 39.0;
    let cents = 20.0 * s * s.abs();
    440.0 * 2.0f64.powf(f64::from(midi - 69) / 12.0 + cents / 1200.0)
}

struct Loss {
    sig_b: f64,
    b: f64,
    g1: f64,
}

/// The fast decay just after the strike Rp [dB/s] (energy into the bridge
/// plus the string's own losses) and the slow one after it, Rs (the string's
/// own losses alone).
fn loss_of(midi: i32, f1: f64, fs: f64) -> Loss {
    let rp = 3.0 * 2.0f64.powf(f64::from(midi - 36) / 16.0);
    let rs = 0.3 * rp;
    let sig_s = rs * LN10 / 20.0;
    let sig_b = (rp - rs) * LN10 / 20.0;

    // Higher partials die faster (sigma = sigma1 + b3 (f^2 - f1^2)), capped
    // so the gain below the fundamental (DC) never exceeds 1.
    let b3 = cmin(2e-7 * 2.0f64.powf(f64::from(midi - 60) / 20.0), 0.5 * sig_s / (f1 * f1));
    let q = 2.0 * b3 * fs * fs / (f1 * TAU * TAU);
    let b = ((2.0 * q + 1.0) - (4.0 * q + 1.0).sqrt()) / (2.0 * q);
    let w1 = TAU * f1 / fs;
    let g1 = (-sig_s / f1).exp() / lp_mag(b, w1) * (1.0 - b); // one round trip: exp(-sigma/f1) at f1
    Loss { sig_b, b, g1 }
}

fn strike_delay_of(midi: i32, f1: f64, fs: f64) -> i32 {
    // The strike point, as a fraction of the string.
    let alpha = if midi <= 60 { 0.122 } else { 0.122 - 0.037 * f64::from(midi - 60) / 48.0 };
    ((alpha * (fs / f1) / 2.0).round() as i32).max(1)
}

/// Per-key radiation efficiency (how much of the key the soundboard turns
/// into sound): the prototype's correction, fitted to its level checks.
fn key_gain(midi: i32) -> f64 {
    const GAIN_DB: [[f64; 2]; 6] = [[21.0, 7.0], [36.0, 3.0], [48.0, 0.0], [91.0, 0.0], [96.0, 3.0], [108.0, 8.0]];
    10.0f64.powf(piecewise(f64::from(midi), &GAIN_DB) / 20.0)
}

pub fn inharmonicity(midi: i32) -> f64 {
    4e-4 * (0.0815 * f64::from(midi - 60)).exp() + 2.5e-4 * (-0.08 * f64::from(midi - 21)).exp()
}

/// The allpass cascade that gives one key its stretched partials.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Dispersion {
    pub stages: i32,
    pub a: f64,
    pub error: f64,
}

/// The allpass cascade (M stages, one coefficient) found by grid search so
/// that partial n lands at n f0 sqrt(1 + B n^2). The expensive half of a
/// key's design, which depends on nothing but the key and the sample rate.
pub fn design_dispersion(midi: i32, fs: f64) -> Dispersion {
    let f1 = fundamental_of(midi);
    let bb = inharmonicity(midi);
    let loss = loss_of(midi, f1, fs);
    let d1 = strike_delay_of(midi, f1, fs);
    let min_delay = f64::from(2 * d1) + 2.6;
    let max_m = if midi < 42 { 24 } else { 12 };

    let f0 = f1 / (1.0 + bb).sqrt();
    let w1 = TAU * f1 / fs;
    let fmax = cmin(0.42 * fs, cmax(cmax(3000.0, cmin(16.0 * f1, 8000.0)), 3.2 * f1));

    let mut ws = Vec::new();
    for n in 1..=40 {
        let n = f64::from(n);
        let f = n * f0 * (1.0 + bb * n * n).sqrt();
        if f > fmax {
            break;
        }
        ws.push(TAU * f / fs);
    }

    // An allpass's lag at each partial depends on its coefficient alone, not
    // on how many there are, so it is worked out once per coefficient on the
    // grid, and every cascade length below reuses it.
    const GRID_SIZE: i32 = 160;
    let np = ws.len();
    let mut lags = vec![0.0f64; (GRID_SIZE as usize + 1) * (np + 1)]; // [coefficient][w1, partials...]
    let mut lowpass_lags = vec![0.0f64; np];

    let grid_coefficient = |k: i32| -0.99 * f64::from(k) / f64::from(GRID_SIZE);

    for k in 0..=GRID_SIZE {
        let a = grid_coefficient(k);
        let row = &mut lags[k as usize * (np + 1)..(k as usize + 1) * (np + 1)];
        row[0] = ap_lag(a, w1);
        for j in 0..np {
            row[j + 1] = ap_lag(a, ws[j]);
        }
    }

    for j in 0..np {
        lowpass_lags[j] = lp_lag(loss.b, ws[j]);
    }

    let lowpass_lag1 = lp_lag(loss.b, w1);

    // The fit's error, in partial numbers; negative when the loop would be
    // shorter than the strike point allows.
    let eval_fit = |m: i32, grid_index: i32| -> f64 {
        let row = &lags[grid_index as usize * (np + 1)..];
        let mf = f64::from(m);
        let d = (TAU - mf * row[0] - lowpass_lag1) / w1;
        if d < min_delay {
            return -1.0;
        }
        let (mut e, mut sw) = (0.0, 0.0);
        for k in 1..np {
            let w = ws[k];
            let n = (k + 1) as f64;
            let err = (w * d + mf * row[k + 1] + lowpass_lags[k]) / TAU - n;
            let wt = 1.0 / (n * n);
            e += wt * err * err;
            sw += wt;
        }
        if sw > 0.0 { (e / sw).sqrt() } else { 0.0 }
    };

    let mut candidates = Vec::new();
    {
        let e = eval_fit(0, 0);
        candidates.push(Dispersion { stages: 0, a: 0.0, error: if e < 0.0 { 1e9 } else { e } });
    }

    if np < 2 {
        return candidates[0];
    }

    for m in [1, 2, 3, 4, 6, 8, 10, 12, 16, 20, 24] {
        if m > max_m {
            break;
        }
        let mut best = Dispersion { stages: m, a: 0.0, error: -1.0 };
        for k in 1..=GRID_SIZE {
            let err = eval_fit(m, k);
            if err >= 0.0 && (best.error < 0.0 || err < best.error) {
                best = Dispersion { stages: m, a: grid_coefficient(k), error: err };
            }
        }
        if best.error >= 0.0 {
            candidates.push(best);
        }
    }

    // The fewest stages whose error is small enough (within 1.5% of a
    // partial's spacing) or within 30% of the best.
    let mut min = 1e300;
    for c in &candidates {
        min = cmin(min, c.error);
    }
    for c in &candidates {
        if c.error <= cmax(0.02, 1.3 * min) {
            return *c;
        }
    }
    candidates[0]
}

#[derive(Clone, Copy, Debug, Default)]
struct StringDesign {
    delay_out: i32, // samples from the strike point back round to the bridge
    fractional_allpass: f64,
    hammer_weight: f64,
    gamma: f64, // coupling to the bridge
}

#[derive(Clone, Copy, Debug, Default)]
struct KeyDesign {
    midi: i32,
    f1: f64,
    period: f64,
    strike_delay: i32, // d1: samples from the agraffe to the strike point
    dispersion: Dispersion,
    lowpass: f64,
    loop_gain: f64,
    num_strings: usize,
    strings: [StringDesign; MAX_STRINGS],
    impedance: f64,
    hammer_mass: f64,
    felt: f64,
    felt_exponent: f64,
    damped_gain: f64, // loop gain with the damper down
    radiation: f64,   // how loud the soundboard makes this key
}

/// The whole design of a key, from its dispersion.
fn design_key(midi: i32, fs: f64, detune: f64, disp: &Dispersion) -> KeyDesign {
    let mut d = KeyDesign { midi, f1: fundamental_of(midi), ..KeyDesign::default() };
    d.period = fs / d.f1;

    let loss = loss_of(midi, d.f1, fs);
    d.lowpass = loss.b;
    d.loop_gain = loss.g1;
    d.dispersion = *disp;

    let ns: usize = if midi < 42 { 2 } else { 3 };
    d.num_strings = ns;
    let gamma = (loss.sig_b / (2.0 * ns as f64 * d.f1)).sqrt(); // coupling to the bridge
    d.strike_delay = strike_delay_of(midi, d.f1, fs);

    let mut r = Random::new(midi + 1);

    // Unison detune [cents]. Up high, once the detune in Hz outgrows the
    // bridge's coupling all that is heard is the beating, so it is capped in Hz.
    let spread = detune * (0.35 + 0.5 * r.next()) * cmin(1.0, 400.0 / d.f1);
    let mut dc = [0.0f64; MAX_STRINGS];

    if ns == 3 {
        dc[0] = -spread;
        dc[1] = 0.25 * spread * (r.next() - 0.5);
        dc[2] = spread;
    } else {
        dc[0] = -0.5 * spread;
        dc[1] = 0.5 * spread;
    }

    // The lowest keys have one string; the second stands in for its other
    // polarisation, struck softly and coupled weakly (so it dies slowly).
    let mono = midi < 30;
    let (hw, gm): ([f64; MAX_STRINGS], [f64; MAX_STRINGS]) = if mono {
        ([1.0, 0.3, 0.0], [1.0, 0.5, 0.0])
    } else if ns == 2 {
        ([1.04, 0.96, 0.0], [1.0, 1.0, 0.0])
    } else {
        let h1 = 0.93 + 0.1 * r.next();
        let h2 = 1.07 - 0.1 * r.next();
        ([1.0, h1, h2], [1.0, 1.0, 1.0])
    };

    for i in 0..ns {
        let fi = d.f1 * 2.0f64.powf(dc[i] / 1200.0);
        let w = TAU * fi / fs;
        let dd = (TAU - f64::from(disp.stages) * ap_lag(disp.a, w) - lp_lag(loss.b, w)) / w; // the pure delay it needs
        let ii = (dd - 0.5).floor() as i32;
        let phi = w * (dd - f64::from(ii)); // the fraction, as an allpass
        let t = ((w - phi) / 2.0).tan();
        let (sw, cw) = sin_cos_f64(w);

        let s = &mut d.strings[i];
        s.fractional_allpass = t / (sw - t * cw);
        s.delay_out = (ii - 2 * d.strike_delay - 1).max(1);
        s.hammer_weight = hw[i];
        s.gamma = gamma * gm[i];
    }

    const Z: [[f64; 2]; 3] = [[36.0, 3.72], [60.0, 2.06], [96.0, 1.97]];
    const MH: [[f64; 2]; 3] = [[36.0, 4.9e-3], [60.0, 2.97e-3], [96.0, 2.2e-3]];
    const LK: [[f64; 2]; 3] = [[36.0, 19.81], [60.0, 22.23], [96.0, 27.63]];
    const P: [[f64; 2]; 3] = [[36.0, 2.3], [60.0, 2.5], [96.0, 3.0]];

    let m = f64::from(midi);
    d.impedance = cmax(1.6, piecewise(m, &Z));
    d.hammer_mass = cmax(1.6e-3, piecewise(m, &MH));

    // Left at the interpolated values, the top keys' contact would outlast
    // their period and they would hardly sound, so the felt hardens there.
    d.felt = (piecewise(m, &LK) + f64::from(0.max(midi - 72)) * 0.06 + f64::from(0.max(midi - 84)) * 0.1).exp();
    d.felt_exponent = piecewise(m, &P);

    let damp_t60 = cmin(0.5, cmax(0.12, 0.12 + f64::from(60 - midi) * 0.011));
    d.damped_gain = if midi > 89 { 1.0 } else { (-6.91 / (damp_t60 * d.f1)).exp() }; // the top keys have no dampers
    d.radiation = key_gain(midi);
    d
}

/// Every key's dispersion at one sample rate, worked out once per process
/// and shared between instances (a few milliseconds the first time).
fn dispersion_table(sample_rate: f64) -> Arc<Vec<Dispersion>> {
    static TABLES: Mutex<Vec<(i64, Arc<Vec<Dispersion>>)>> = Mutex::new(Vec::new());
    let key = sample_rate.round() as i64;
    let mut tables = TABLES.lock().unwrap_or_else(|e| e.into_inner());
    if let Some((_, t)) = tables.iter().find(|(k, _)| *k == key) {
        return t.clone();
    }
    let mut made = vec![Dispersion::default(); 128];
    for m in LOWEST_KEY..=HIGHEST_KEY {
        made[m as usize] = design_dispersion(m, sample_rate);
    }
    let table = Arc::new(made);
    tables.push((key, table.clone()));
    table
}

/// The knobs. Every one but `detune` takes effect at once; a new detune
/// re-tunes the unison strings of the keys struck after it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Options {
    pub volume: f64,      // output
    pub hardness: f64,    // hammer felt stiffness, as a factor on K (brighter when harder)
    pub detune: f64,      // spread of the unison strings' tuning, as a factor
    pub board: f64,       // how much soundboard there is
    pub brightness: f64,  // treble lift (where the mic is, how far the lid is open)
    pub knock: f64,       // how much of the hammer's blow reaches the soundboard
    pub sympathetic: f64, // open strings ringing along while the pedal is down
    pub reverb: f64,      // the room
}

impl Default for Options {
    fn default() -> Self {
        Options { volume: 0.8, hardness: 1.0, detune: 1.0, board: 1.0, brightness: 0.6, knock: 1.0, sympathetic: 1.0, reverb: 0.18 }
    }
}

// ---------------------------------------------------------------------------
// One key: its unison strings and its hammer.
struct Voice {
    d: KeyDesign,
    revision: u32,
    t: f64,
    ns: usize,
    m: usize,
    a: f64,
    b: f64,
    g1: f64,
    g2: f64,

    // Every buffer at the size the lowest key needs, so a voice can play
    // any key.
    buf_l: [Vec<f64>; MAX_STRINGS],
    buf_o: [Vec<f64>; MAX_STRINGS],
    len_l: [usize; MAX_STRINGS],
    len_o: [usize; MAX_STRINGS],
    pos_l: [usize; MAX_STRINGS],
    pos_o: [usize; MAX_STRINGS],
    ap: [f64; MAX_STRINGS * MAX_ALLPASSES],
    lp: [f64; MAX_STRINGS],
    sf: [f64; MAX_STRINGS],
    vp: [f64; MAX_STRINGS],
    af: [f64; MAX_STRINGS],
    gam: [f64; MAX_STRINGS],
    hk: [f64; MAX_STRINGS],

    gd: f64,
    gd_t: f64,
    h_on: bool,
    touched: bool,
    yh: f64,
    vh: f64,
    ys: f64,
    k: f64,
    p: f64,
    c_h: f64,
    inv_mass: f64,
    inv_z2: f64,
    acc: f64,
    cnt: i32,
    level: f64,
    dead: bool,
    held: bool,
    age: i64,
    min_age: f64,
    f: f64, // the hammer's force now [N], for the knock
    pan_l: f64,
    pan_r: f64,
}

impl Voice {
    fn new(rate: f64) -> Self {
        let longest = (rate / 26.0).ceil() as usize + 64;
        Voice {
            d: KeyDesign::default(),
            revision: 0,
            t: 1.0 / 44100.0,
            ns: 0,
            m: 0,
            a: 0.0,
            b: 0.0,
            g1: 0.0,
            g2: 0.0,
            buf_l: std::array::from_fn(|_| vec![0.0; longest / 4]),
            buf_o: std::array::from_fn(|_| vec![0.0; longest]),
            len_l: [0; MAX_STRINGS],
            len_o: [0; MAX_STRINGS],
            pos_l: [0; MAX_STRINGS],
            pos_o: [0; MAX_STRINGS],
            ap: [0.0; MAX_STRINGS * MAX_ALLPASSES],
            lp: [0.0; MAX_STRINGS],
            sf: [0.0; MAX_STRINGS],
            vp: [0.0; MAX_STRINGS],
            af: [0.0; MAX_STRINGS],
            gam: [0.0; MAX_STRINGS],
            hk: [0.0; MAX_STRINGS],
            gd: 1.0,
            gd_t: 1.0,
            h_on: false,
            touched: false,
            yh: 0.0,
            vh: 0.0,
            ys: 0.0,
            k: 0.0,
            p: 2.5,
            c_h: 0.0,
            inv_mass: 0.0,
            inv_z2: 0.0,
            acc: 0.0,
            cnt: 0,
            level: 1.0,
            dead: false,
            held: false,
            age: 0,
            min_age: 0.0,
            f: 0.0,
            pan_l: 0.0,
            pan_r: 0.0,
        }
    }

    fn set_up(&mut self, design: &KeyDesign, rev: u32, rate: f64) {
        self.d = *design;
        self.revision = rev;
        self.t = 1.0 / rate;
        self.ns = self.d.num_strings;
        self.m = self.d.dispersion.stages as usize;
        self.a = self.d.dispersion.a;
        self.b = self.d.lowpass;
        self.g1 = self.d.loop_gain;
        self.g2 = 0.0;

        for i in 0..self.ns {
            let s = self.d.strings[i];
            self.len_l[i] = self.buf_l[i].len().min((2 * self.d.strike_delay) as usize);
            self.len_o[i] = self.buf_o[i].len().min(s.delay_out as usize);
            self.buf_l[i][..self.len_l[i]].fill(0.0);
            self.buf_o[i][..self.len_o[i]].fill(0.0);
            self.pos_l[i] = 0;
            self.pos_o[i] = 0;
            self.af[i] = s.fractional_allpass;
            self.gam[i] = s.gamma;
            self.hk[i] = s.hammer_weight / (2.0 * self.d.impedance);
            self.g2 += s.gamma * s.gamma;
        }

        self.ap.fill(0.0);
        self.lp.fill(0.0);
        self.sf.fill(0.0);
        self.vp.fill(0.0);
        self.gd = 1.0;
        self.gd_t = 1.0;
        self.h_on = false;
        self.yh = 0.0;
        self.vh = 0.0;
        self.ys = 0.0;
        self.touched = false;
        self.k = self.d.felt;
        self.p = self.d.felt_exponent;
        self.inv_mass = 1.0 / self.d.hammer_mass;
        self.inv_z2 = 1.0 / (2.0 * self.d.impedance);
        self.c_h = self.t * self.t / self.d.hammer_mass + self.t / (2.0 * self.d.impedance);
        self.acc = 0.0;
        self.cnt = 0;
        self.level = 1.0;
        self.dead = false;
        self.held = false;
        self.age = 0;
        self.min_age = 0.2 * rate + 4.0 * self.d.period;
        self.f = 0.0;

        // Panned by where the key is (bass on the player's left).
        let th = (cmax(-1.0, cmin(1.0, f64::from(self.d.midi - 64) / 60.0)) * 0.5 + 0.5) * PI / 2.0;
        let (s, c) = sin_cos_f64(th);
        self.pan_l = c * 1.414 * self.d.radiation;
        self.pan_r = s * 1.414 * self.d.radiation;
    }

    /// A strike. A string still ringing can be struck again, as it is.
    fn strike(&mut self, v0: f64, hardness: f64) {
        self.k = self.d.felt * hardness;
        self.yh = 0.0;
        self.ys = 0.0;
        self.vh = v0;
        self.h_on = true;
        self.touched = false;
        self.gd_t = 1.0;
        self.gd = 1.0;
        self.held = true;
        self.dead = false;
        self.level = 1.0;
        self.age = 0;
    }

    fn release(&mut self) {
        self.held = false;
        self.gd_t = self.d.damped_gain;
    }

    fn step(&mut self, vhat_in: f64) -> f64 {
        if self.ns == 3 { self.step_with::<3>(vhat_in) } else { self.step_with::<2>(vhat_in) }
    }

    /// One sample. `vhat_in` is the bridge's velocity a sample ago
    /// (normalised); the return value is sum(gamma_i v_i+). PianoModel.cpp's
    /// stepWith explains the bridge's scattering; NS is the number of
    /// strings, fixed so their work is unrolled.
    #[inline]
    fn step_with<const NS: usize>(&mut self, vhat_in: f64) -> f64 {
        let mut vr = [0.0f64; NS];
        let mut vl = [0.0f64; NS];
        let mut x = [0.0f64; NS];
        let mut vfree = 0.0;

        for i in 0..NS {
            vr[i] = self.gam[i] * vhat_in - self.vp[i];
            vl[i] = -self.buf_l[i][self.pos_l[i]]; // the agraffe end is fixed (inverting)
            vfree += vr[i] + vl[i];
        }

        let mut force = 0.0;
        self.f = 0.0;

        if self.h_on {
            force = self.hammer(vfree / NS as f64);
        }

        if (self.gd - self.gd_t).abs() > 0.0 {
            self.gd += (self.gd_t - self.gd) * 0.002;
            if (self.gd - self.gd_t).abs() < 1e-7 {
                self.gd = self.gd_t;
            }
        }

        for i in 0..NS {
            let u = force * self.hk[i];

            let q = self.pos_l[i];
            self.buf_l[i][q] = vr[i] + u;
            self.pos_l[i] = if q + 1 == self.len_l[i] { 0 } else { q + 1 };

            let q = self.pos_o[i];
            x[i] = self.buf_o[i][q];
            self.buf_o[i][q] = vl[i] + u;
            self.pos_o[i] = if q + 1 == self.len_o[i] { 0 } else { q + 1 };
        }

        // The dispersion: M first-order allpasses, all strings at once.
        let a = self.a;
        for k in 0..self.m {
            let st = &mut self.ap[k * NS..k * NS + NS];
            for i in 0..NS {
                let y = a * x[i] + st[i];
                st[i] = x[i] - a * y;
                x[i] = y;
            }
        }

        let (mut s, mut sum_abs) = (0.0, 0.0);
        for i in 0..NS {
            self.lp[i] = self.g1 * x[i] + self.b * self.lp[i];
            let l = self.lp[i];
            let y = self.af[i] * l + self.sf[i];
            self.sf[i] = l - self.af[i] * y;
            let v = y * self.gd;

            self.vp[i] = v;
            s += self.gam[i] * v;
            sum_abs += v.abs();
        }

        self.acc += sum_abs;
        self.cnt += 1;
        if self.cnt == 512 {
            self.level = self.acc / (512.0 * NS as f64);
            self.acc = 0.0;
            self.cnt = 0;
            self.age += 512;

            if !self.h_on && !self.held && self.level < 3e-7 && self.age as f64 > self.min_age {
                self.dead = true;
            }
        }

        s
    }

    /// The hammer's contact with the string, solved implicitly for the
    /// felt's compression x: x + c K x^p = x0. Returns the force on the string.
    fn hammer(&mut self, vfree: f64) -> f64 {
        let mut force = 0.0;
        let t = self.t;
        let x0 = (self.yh + t * self.vh) - (self.ys + t * vfree);

        if x0 > 0.0 {
            let ck = self.c_h * self.k;
            let p = self.p;
            let mut x = x0;

            for _ in 0..8 {
                let xp = ((p - 1.0) * x.ln()).exp(); // x^(p-1)
                let f = x + ck * xp * x - x0;
                let nx = x - f / (1.0 + ck * p * xp);
                if (nx - x).abs() < 1e-12 {
                    x = nx;
                    break;
                }
                x = if nx > 0.0 { nx } else { x * 0.5 };
            }

            force = self.k * (p * x.ln()).exp();
            self.f = force;
            self.touched = true;
        } else if self.touched && self.vh < 0.0 {
            self.h_on = false; // bounced off
        }

        self.vh -= t * force * self.inv_mass;
        self.yh += t * self.vh;
        self.ys += t * (vfree + force * self.inv_z2);
        force
    }
}

// ---------------------------------------------------------------------------
// A feedback delay network (eight lines, a Householder matrix). Short, it is
// the soundboard's dense resonance; long, the room.
const FDN_N: usize = 8;

struct Fdn {
    buf: [Vec<f64>; FDN_N],
    pos: [usize; FDN_N],
    g: [f64; FDN_N],
    c: [f64; FDN_N],
    lp: [f64; FDN_N],
    sl: [f64; FDN_N],
    sr: [f64; FDN_N],
    inp: [f64; FDN_N],
    o: [f64; FDN_N],
    l: f64,
    r: f64,
}

impl Fdn {
    fn new(rate: f64, delays_ms: [f64; FDN_N], t60: f64, t60hf: f64, seed: i32) -> Self {
        let mut rnd = Random::new(seed);
        let mut f = Fdn {
            buf: std::array::from_fn(|_| Vec::new()),
            pos: [0; FDN_N],
            g: [0.0; FDN_N],
            c: [0.0; FDN_N],
            lp: [0.0; FDN_N],
            sl: [0.0; FDN_N],
            sr: [0.0; FDN_N],
            inp: [0.0; FDN_N],
            o: [0.0; FDN_N],
            l: 0.0,
            r: 0.0,
        };
        for i in 0..FDN_N {
            let length = ((delays_ms[i] * rate / 1000.0).round() as i32).max(2);
            f.buf[i] = vec![0.0; length as usize];
            let g0 = 10.0f64.powf(-3.0 * f64::from(length) / (t60 * rate));
            let gh = 10.0f64.powf(-3.0 * f64::from(length) / (t60hf * rate));
            let coeff = cmin(0.95, cmax(0.0, 1.0 - gh / g0)); // the highs die faster, through a one-pole lowpass
            f.c[i] = coeff;
            f.g[i] = g0 * (1.0 - coeff);
            f.sl[i] = if rnd.next() < 0.5 { -1.0 } else { 1.0 };
            f.sr[i] = if rnd.next() < 0.5 { -1.0 } else { 1.0 };
            f.inp[i] = (if rnd.next() < 0.5 { -1.0 } else { 1.0 }) / (FDN_N as f64).sqrt();
        }
        f
    }

    fn clear(&mut self) {
        for b in self.buf.iter_mut() {
            b.fill(0.0);
        }
        self.lp.fill(0.0);
        self.pos.fill(0);
        self.l = 0.0;
        self.r = 0.0;
    }

    #[inline]
    fn tick(&mut self, x: f64) {
        let (mut sum, mut left, mut right) = (0.0, 0.0, 0.0);
        for i in 0..FDN_N {
            self.lp[i] = self.g[i] * self.buf[i][self.pos[i]] + self.c[i] * self.lp[i];
            let v = self.lp[i];
            self.o[i] = v;
            sum += v;
            left += v * self.sl[i];
            right += v * self.sr[i];
        }

        sum *= 2.0 / FDN_N as f64;

        for i in 0..FDN_N {
            let b = &mut self.buf[i];
            let mut p = self.pos[i];
            b[p] = self.o[i] - sum + x * self.inp[i] + 1e-25;
            p += 1;
            if p == b.len() {
                p = 0;
            }
            self.pos[i] = p;
        }

        self.l = left;
        self.r = right;
    }
}

// ---------------------------------------------------------------------------
// Two-pole resonators with a peak gain of 1: the soundboard's low modes.
const MODES_N: usize = 28;

#[derive(Clone, Copy, Default)]
struct Mode {
    f: f64,
    t60: f64,
    gl: f64,
    gr: f64,
}

struct Modes {
    c1: [f64; MODES_N],
    c2: [f64; MODES_N],
    b0: [f64; MODES_N],
    gl: [f64; MODES_N],
    gr: [f64; MODES_N],
    y1: [f64; MODES_N],
    y2: [f64; MODES_N],
    x1: f64,
    x2: f64,
    l: f64,
    r: f64,
}

impl Modes {
    fn new(rate: f64, list: &[Mode; MODES_N]) -> Self {
        let mut m = Modes {
            c1: [0.0; MODES_N],
            c2: [0.0; MODES_N],
            b0: [0.0; MODES_N],
            gl: [0.0; MODES_N],
            gr: [0.0; MODES_N],
            y1: [0.0; MODES_N],
            y2: [0.0; MODES_N],
            x1: 0.0,
            x2: 0.0,
            l: 0.0,
            r: 0.0,
        };
        for i in 0..MODES_N {
            let mode = list[i];
            let radius = (-6.91 / (mode.t60 * rate)).exp();
            m.c1[i] = 2.0 * radius * (TAU * mode.f / rate).cos();
            m.c2[i] = -radius * radius;
            m.b0[i] = (1.0 - radius * radius) / 2.0;
            m.gl[i] = mode.gl;
            m.gr[i] = mode.gr;
        }
        m
    }

    fn clear(&mut self) {
        self.y1.fill(0.0);
        self.y2.fill(0.0);
        self.x1 = 0.0;
        self.x2 = 0.0;
        self.l = 0.0;
        self.r = 0.0;
    }

    #[inline]
    fn tick(&mut self, x: f64) {
        let d = x - self.x2 + 1e-25;
        self.x2 = self.x1;
        self.x1 = x;
        let mut left = [0.0f64; 4];
        let mut right = [0.0f64; 4];

        // Four at a time, as the C++ (four running sums, added in pairs).
        for i in (0..MODES_N).step_by(4) {
            for j in 0..4 {
                let k = i + j;
                let y = self.b0[k] * d + self.c1[k] * self.y1[k] + self.c2[k] * self.y2[k];
                self.y2[k] = self.y1[k];
                self.y1[k] = y;
                left[j] += y * self.gl[k];
                right[j] += y * self.gr[k];
            }
        }

        self.l = (left[0] + left[1]) + (left[2] + left[3]);
        self.r = (right[0] + right[1]) + (right[2] + right[3]);
    }
}

// ---------------------------------------------------------------------------
// The open strings that ring along while the pedal is down: the fourteen
// lowest, each a delay-line loop, so they take up whole harmonic series
// rather than one frequency each.
struct SymString {
    buf: Vec<f64>,
    i: usize,
    z: f64,
    g_open: f64,
    g_shut: f64,
    l: f64,
    r: f64,
}

struct Sympathetic {
    strings: Vec<SymString>,
    l: f64,
    r: f64,
    alive: bool,
}

impl Sympathetic {
    fn new(rate: f64) -> Self {
        const KEYS: [i32; 14] = [28, 29, 31, 33, 34, 36, 38, 40, 41, 43, 45, 46, 48, 50];
        let mut strings = Vec::with_capacity(KEYS.len());
        for (k, &m) in KEYS.iter().enumerate() {
            let f = 440.0 * 2.0f64.powf(f64::from(m - 69) / 12.0);
            let len = ((rate / f - 0.5).round() as i64).max(1) as usize;
            let sign = if k & 1 != 0 { -1.0 } else { 1.0 };
            strings.push(SymString {
                buf: vec![0.0; len],
                i: 0,
                z: 0.0,
                g_open: 10.0f64.powf(-3.0 / (f * 5.0)),
                g_shut: 10.0f64.powf(-3.0 / (f * 0.25)),
                l: (if k % 3 == 0 { 1.0 } else { 0.4 }) * sign,
                r: (if k % 3 == 2 { 1.0 } else { 0.4 }) * sign,
            });
        }
        Sympathetic { strings, l: 0.0, r: 0.0, alive: false }
    }

    fn clear(&mut self) {
        for s in self.strings.iter_mut() {
            s.buf.fill(0.0);
            s.i = 0;
            s.z = 0.0;
        }
        self.l = 0.0;
        self.r = 0.0;
        self.alive = false;
    }

    /// `open`: how far the dampers are up, 0..1.
    #[inline]
    fn tick(&mut self, x: f64, open: f64) {
        let (mut left, mut right, mut energy) = (0.0, 0.0, 0.0);
        for s in self.strings.iter_mut() {
            let o = s.buf[s.i];
            let f = (o + s.z) * 0.5;
            s.z = o;
            s.buf[s.i] = x + f * (s.g_shut + (s.g_open - s.g_shut) * open) + 1e-24;
            s.i += 1;
            if s.i >= s.buf.len() {
                s.i = 0;
            }
            left += o * s.l;
            right += o * s.r;
            energy += o.abs();
        }
        self.l = left;
        self.r = right;
        self.alive = energy > 1e-9;
    }
}

// ---------------------------------------------------------------------------
/// The model: PianoModel.h's Piano. Realtime-safe once prepared: `prepare`
/// allocates every voice and buffer, and nothing after it allocates or locks.
pub struct Model {
    prepared: bool,
    fs: f64,
    options: Options,
    designed_detune: f64,

    dispersions: Arc<Vec<Dispersion>>,
    designs: Box<[KeyDesign; 128]>,
    design_revision: [u32; 128],
    revision: u32,

    voices: Vec<Voice>,
    active: [usize; MAX_VOICES], // indices into `voices`
    num_active: usize,
    by_key: [Option<usize>; 128],

    modes: Option<Box<Modes>>,
    board: Option<Box<Fdn>>,
    room: Option<Box<Fdn>>,
    sym: Option<Box<Sympathetic>>,

    vhat: f64,
    coupling_sum: f64,
    sustain: bool,
    knock_lp: f64,
    sym_gain: f64,
    hp1: f64,
    hp2: f64,
    hpc: f64,
    rl: f64,
    rr: f64,
    rc: f64,
    pre_delay: Vec<f64>,
    pre_delay_pos: usize,
    asleep: bool,
    quiet_samples: i32,
}

impl Default for Model {
    fn default() -> Self {
        Model {
            prepared: false,
            fs: 44100.0,
            options: Options::default(),
            designed_detune: -1.0,
            dispersions: Arc::new(Vec::new()),
            designs: Box::new([KeyDesign::default(); 128]),
            design_revision: [0; 128],
            revision: 1,
            voices: Vec::new(),
            active: [0; MAX_VOICES],
            num_active: 0,
            by_key: [None; 128],
            modes: None,
            board: None,
            room: None,
            sym: None,
            vhat: 0.0,
            coupling_sum: 0.0,
            sustain: false,
            knock_lp: 0.0,
            sym_gain: 0.0,
            hp1: 0.0,
            hp2: 0.0,
            hpc: 0.0,
            rl: 0.0,
            rr: 0.0,
            rc: 0.0,
            pre_delay: Vec::new(),
            pre_delay_pos: 0,
            asleep: true,
            quiet_samples: 0,
        }
    }
}

impl Model {
    /// Allocates everything. Not realtime.
    pub fn prepare(&mut self, sample_rate: f64) {
        if self.prepared && (sample_rate - self.fs).abs() < 1.0e-6 {
            self.all_notes_off();
            return;
        }

        self.fs = sample_rate;
        let fs = self.fs;
        self.dispersions = dispersion_table(fs);
        self.designed_detune = -1.0;
        self.revision = self.revision.wrapping_add(1);

        self.voices.clear();
        for _ in 0..MAX_VOICES {
            self.voices.push(Voice::new(fs));
        }

        self.hpc = (-TAU * 1500.0 / fs).exp();
        self.rc = (-TAU * 70.0 / fs).exp(); // the soundboard radiates little of the lowest notes (a 70Hz high-pass)

        let mut r = Random::new(7);
        let mut low = [Mode::default(); MODES_N];
        for (k, mode) in low.iter_mut().enumerate() {
            // The soundboard's low modes, 55Hz to about 700Hz.
            let f = 55.0 * (700.0f64 / 55.0).powf((k as f64 + 0.8 * (r.next() - 0.5)) / 27.0);
            let pan = 0.5 + 0.7 * (r.next() - 0.5);
            let sg = if r.next() < 0.5 { -1.0 } else { 1.0 };
            let (s, c) = sin_cos_f64(pan * PI / 2.0);
            *mode = Mode { f, t60: cmin(0.6, cmax(0.12, 0.55 * (f / 80.0).powf(-0.5))), gl: sg * c, gr: sg * s };
        }

        self.modes = Some(Box::new(Modes::new(fs, &low)));
        self.board = Some(Box::new(Fdn::new(fs, [2.03, 2.71, 3.37, 4.19, 5.33, 6.47, 7.93, 9.61], 0.3, 0.09, 11)));
        self.room = Some(Box::new(Fdn::new(fs, [29.3, 37.1, 41.9, 47.3, 53.9, 61.7, 71.3, 79.9], 1.7, 0.6, 23)));
        self.sym = Some(Box::new(Sympathetic::new(fs)));
        // The room's first reflections come back 14ms late.
        self.pre_delay = vec![0.0; (0.014 * fs).round() as usize];

        self.prepared = true;
        self.all_notes_off();
        let options = self.options;
        self.set_options(&options);
    }

    /// Realtime, once prepared.
    pub fn set_options(&mut self, o: &Options) {
        self.options = *o;

        if self.prepared && (self.options.detune - self.designed_detune).abs() > 0.0 {
            // Cheap: the dispersion is already designed, so this is a few
            // dozen operations a key.
            self.designed_detune = self.options.detune;
            self.revision = self.revision.wrapping_add(1);
            for m in LOWEST_KEY..=HIGHEST_KEY {
                let i = m as usize;
                self.designs[i] = design_key(m, self.fs, self.designed_detune, &self.dispersions[i]);
                self.design_revision[i] = self.revision;
            }
        }
    }

    fn recompute_coupling(&mut self) {
        self.coupling_sum = 0.0;
        for i in 0..self.num_active {
            self.coupling_sum += self.voices[self.active[i]].g2;
        }
    }

    fn drop_voice(&mut self, v: usize) {
        for i in 0..self.num_active {
            if self.active[i] == v {
                self.active.copy_within(i + 1..self.num_active, i);
                self.num_active -= 1;
                break;
            }
        }
        let key = self.voices[v].d.midi as usize;
        if self.by_key[key] == Some(v) {
            self.by_key[key] = None;
        }
        self.recompute_coupling();
    }

    fn steal(&mut self) {
        let mut best = None;
        let mut score = 1e300;
        for i in 0..self.num_active {
            let v = &self.voices[self.active[i]];
            let s = v.level * if v.held { 100.0 } else { 1.0 };
            if s < score {
                score = s;
                best = Some(self.active[i]);
            }
        }
        if let Some(b) = best {
            self.drop_voice(b);
        }
    }

    fn start_voice(&mut self, midi: i32) -> Option<usize> {
        if self.num_active >= MAX_VOICES {
            self.steal();
        }

        // A voice nobody is using.
        let free = (0..self.voices.len()).find(|&v| !self.active[..self.num_active].contains(&v))?;

        let key = midi as usize;
        let design = self.designs[key];
        let fs = self.fs;
        self.voices[free].set_up(&design, self.design_revision[key], fs);
        self.by_key[key] = Some(free);
        self.active[self.num_active] = free;
        self.num_active += 1;
        self.coupling_sum += self.voices[free].g2;
        Some(free)
    }

    /// `velocity` 0..1.
    pub fn note_on(&mut self, midi: i32, velocity: f64) {
        if !self.prepared || !(LOWEST_KEY..=HIGHEST_KEY).contains(&midi) {
            return;
        }

        let v = cmin(1.0, cmax(0.02, velocity));
        let v0 = 0.25 + 4.75 * v * v; // hammer speed [m/s]

        let key = midi as usize;
        let mut voice = self.by_key[key];

        if voice.is_none_or(|v| self.voices[v].revision != self.design_revision[key]) {
            if let Some(v) = voice {
                self.drop_voice(v);
            }
            voice = self.start_voice(midi);
        }

        if let Some(v) = voice {
            let hardness = self.options.hardness;
            self.voices[v].strike(v0, hardness);
            self.asleep = false;
            self.quiet_samples = 0;
        }
    }

    pub fn note_off(&mut self, midi: i32) {
        if !(0..=127).contains(&midi) {
            return;
        }
        if let Some(v) = self.by_key[midi as usize] {
            self.voices[v].held = false;
            if !self.sustain {
                self.voices[v].release();
            }
        }
    }

    pub fn set_pedal(&mut self, down: bool) {
        self.sustain = down;
        if !down {
            for i in 0..self.num_active {
                let v = self.active[i];
                if !self.voices[v].held {
                    self.voices[v].release();
                }
            }
        }
    }

    /// Silences at once.
    pub fn all_notes_off(&mut self) {
        self.num_active = 0;
        self.by_key = [None; 128];
        self.coupling_sum = 0.0;
        self.vhat = 0.0;
        self.sustain = false;
        self.sym_gain = 0.0;
        self.knock_lp = 0.0;

        if self.prepared {
            if let Some(m) = self.modes.as_mut() {
                m.clear();
            }
            if let Some(b) = self.board.as_mut() {
                b.clear();
            }
            if let Some(r) = self.room.as_mut() {
                r.clear();
            }
            if let Some(s) = self.sym.as_mut() {
                s.clear();
            }
            self.pre_delay.fill(0.0);
        }

        self.pre_delay_pos = 0;
        self.hp1 = 0.0;
        self.hp2 = 0.0;
        self.rl = 0.0;
        self.rr = 0.0;
        self.asleep = true; // all silent, so nothing to compute until a key is struck
        self.quiet_samples = 0;
    }

    pub fn voice_count(&self) -> usize {
        self.num_active
    }

    /// True while nothing is sounding at all (not even the room), when
    /// `process` does nothing.
    pub fn is_silent(&self) -> bool {
        self.asleep
    }

    /// Adds `left.len()` samples to left and right (equally long).
    pub fn process(&mut self, left: &mut [f32], right: &mut [f32]) {
        // Nothing is sounding, the room included: skip it all. A piano left
        // on a track that is not playing costs nothing.
        if !self.prepared || self.asleep {
            return;
        }
        let (Some(modes), Some(board), Some(room), Some(sym)) =
            (self.modes.as_mut(), self.board.as_mut(), self.room.as_mut(), self.sym.as_mut())
        else {
            return;
        };

        let n = left.len().min(right.len());
        let o = self.options;
        let vol = o.volume * 1.5;
        let bd = o.board;
        let rv = o.reverb;
        let sy = o.sympathetic * 0.012;
        let br = o.brightness * 2.0;
        let kn = o.knock * 3e-3;
        let sym_t = if self.sustain { 1.0 } else { 0.0 };
        let pd_len = self.pre_delay.len();
        let mut last_heard: i32 = -1; // the last sample above -120dB

        // Output protection: only the loud parts are rounded off.
        let soft = |v: f64| {
            let av = v.abs();
            if av > 0.7 { (0.7 + 0.3 * ((av - 0.7) / 0.3).tanh()).copysign(v) } else { v }
        };

        for s in 0..n {
            let (mut sum, mut ol, mut or, mut knock) = (0.0, 0.0, 0.0, 0.0);
            let vh = self.vhat;

            for k in 0..self.num_active {
                let nt = &mut self.voices[self.active[k]];
                let c = nt.step(vh);
                sum += c;
                ol += c * nt.pan_l;
                or += c * nt.pan_r;
                knock += nt.f * nt.d.radiation;
            }

            let norm = 2.0 / (1.0 + self.coupling_sum);
            self.vhat = sum * norm;
            let xl = ol * norm;
            let xr = or * norm;
            let x = (xl + xr) * 0.5;

            // The knock: the force of the hammer on the string, through the
            // bridge into the soundboard.
            self.knock_lp += (knock * kn - self.knock_lp) * 0.25;

            // Open strings ringing along.
            self.sym_gain += (sym_t - self.sym_gain) * 0.0006;
            let (mut sy_l, mut sy_r) = (0.0, 0.0);
            if self.sym_gain > 1e-4 || sym.alive {
                sym.tick(x * self.sym_gain, self.sym_gain);
                sy_l = sym.l * sy;
                sy_r = sym.r * sy;
            }

            // Soundboard: the direct sound, the low modes, the dense resonance.
            let xb = x + self.knock_lp + (sy_l + sy_r) * 0.5;
            modes.tick(xb);
            board.tick(xb);
            let mut l = xl * 0.75 + sy_l * 0.5 + bd * (0.55 * modes.l + 0.5 * board.l);
            let mut r = xr * 0.75 + sy_r * 0.5 + bd * (0.55 * modes.r + 0.5 * board.r);

            // Brightness: a lift from 1.5kHz up.
            self.hp1 += (l - self.hp1) * (1.0 - self.hpc);
            l += br * (l - self.hp1);
            self.hp2 += (r - self.hp2) * (1.0 - self.hpc);
            r += br * (r - self.hp2);
            self.rl += (l - self.rl) * (1.0 - self.rc);
            l -= self.rl;
            self.rr += (r - self.rr) * (1.0 - self.rc);
            r -= self.rr;

            // The room, 14ms behind.
            let delayed = self.pre_delay[self.pre_delay_pos];
            self.pre_delay[self.pre_delay_pos] = (l + r) * 0.5;
            self.pre_delay_pos += 1;
            if self.pre_delay_pos >= pd_len {
                self.pre_delay_pos = 0;
            }
            room.tick(delayed);
            l = (l + rv * room.l) * vol;
            r = (r + rv * room.r) * vol;

            if l.abs() >= 1e-6 || r.abs() >= 1e-6 {
                last_heard = s as i32;
            }

            left[s] += soft(l) as f32;
            right[s] += soft(r) as f32;
        }

        let sym_alive = sym.alive;

        let mut i = self.num_active;
        while i > 0 {
            i -= 1;
            let v = self.active[i];
            if self.voices[v].dead {
                self.drop_voice(v);
            }
        }

        // Once every voice is gone and the room has rung down to -120dB for
        // a quarter of a second, sleep. What is left of the tail is far below
        // hearing, and picks up from where it was when a key wakes it.
        let n = n as i32;
        if self.num_active > 0 || sym_alive {
            self.quiet_samples = 0;
        } else {
            self.quiet_samples = if last_heard < 0 { self.quiet_samples + n } else { n - 1 - last_heard };
        }

        if self.quiet_samples >= (0.25 * self.fs) as i32 {
            self.asleep = true;
        }
    }
}

// ---------------------------------------------------------------------------
/// PianoKernel: the model, the keys and the pedal. The sustain pedal is down
/// while the Pedal switch (a parameter) is on, or while a CC64 says so.
pub struct Piano {
    model: Model,
    sample_rate: f64,
    midi_pedal: bool,
    pedal_down: bool,
    keys_down: [u64; 2],
    meters: [f32; NUM_METERS],
}

impl Default for Piano {
    fn default() -> Self {
        Piano { model: Model::default(), sample_rate: 44100.0, midi_pedal: false, pedal_down: false, keys_down: [0; 2], meters: [0.0; NUM_METERS] }
    }
}

impl Piano {
    fn all_off(&mut self) {
        self.model.all_notes_off();
        self.keys_down = [0; 2];
        self.pedal_down = false;
        self.midi_pedal = false;
    }

    /// The pedal is down if either the switch or the keyboard says so.
    fn update_pedal(&mut self, p: &[f32]) {
        let down = self.midi_pedal || p[PEDAL] >= 0.5;
        if down != self.pedal_down {
            self.model.set_pedal(down);
            self.pedal_down = down;
        }
    }

    fn set_key(&mut self, note: i32, down: bool) {
        if !(0..128).contains(&note) {
            return;
        }
        let bit = 1u64 << (note & 63);
        let word = &mut self.keys_down[(note >> 6) as usize];
        if down {
            *word |= bit;
        } else {
            *word &= !bit;
        }
    }

    /// One message, decoded as juce::MidiMessage's predicates decode it, in
    /// the order PianoKernel::process asks them.
    fn handle(&mut self, m: &MidiMessage, p: &[f32]) {
        let [d0, d1, d2] = [m.data[0], m.data[1], m.data[2]];
        let kind = d0 & 0xf0;
        if kind == 0x90 && d2 != 0 {
            // juce::MidiMessage::getFloatVelocity, a float.
            let velocity = f32::from(d2) * (1.0f32 / 127.0);
            self.model.note_on(i32::from(d1), f64::from(velocity));
            self.set_key(i32::from(d1), true);
        } else if kind == 0x80 || (kind == 0x90 && d2 == 0) {
            self.model.note_off(i32::from(d1));
            self.set_key(i32::from(d1), false);
        } else if kind == 0xb0 && d1 == 0x40 {
            self.midi_pedal = d2 >= 64;
            self.update_pedal(p);
        } else if kind == 0xb0 && (d1 == 123 || d1 == 120) {
            self.all_off();
            self.update_pedal(p);
        }
    }

    fn render_to(&mut self, channels: &mut [&mut [f32]], from: usize, to: usize) {
        if to <= from {
            return;
        }
        if channels.len() > 1 {
            let (l, r) = channels.split_at_mut(1);
            self.model.process(&mut l[0][from..to], &mut r[0][from..to]);
        } else {
            // Rare enough (a mono track) that a stack buffer in pieces will
            // do. Mono out gets the two sides summed and halved.
            let mut from = from;
            let (mut l, mut r) = ([0.0f32; 256], [0.0f32; 256]);
            while from < to {
                let n = (to - from).min(256);
                l[..n].fill(0.0);
                r[..n].fill(0.0);
                self.model.process(&mut l[..n], &mut r[..n]);
                for i in 0..n {
                    channels[0][from + i] = 0.5 * (l[i] + r[i]);
                }
                from += n;
            }
        }
    }

    fn publish(&mut self) {
        self.meters[0] = self.model.voice_count() as f32;
        self.meters[1] = if self.pedal_down { 1.0 } else { 0.0 };
        for (w, word) in self.keys_down.iter().enumerate() {
            for j in 0..4 {
                self.meters[2 + w * 4 + j] = ((word >> (16 * j)) & 0xffff) as f32;
            }
        }
    }
}

impl KernelEffect for Piano {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        self.model.prepare(sample_rate);
        self.all_off();
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        if channels.is_empty() || p.len() < NUM_PARAMS {
            return;
        }
        let num_samples = channels[0].len();
        for c in channels.iter_mut() {
            c.fill(0.0);
        }

        if ctx.all_notes_off {
            self.all_off();
        }

        let options = Options {
            hardness: 4.0f64.powf(f64::from(p[HARDNESS])),
            knock: f64::from(p[KNOCK]),
            detune: f64::from(p[DETUNE]),
            sympathetic: f64::from(p[SYMPATHETIC]),
            brightness: f64::from(p[BRIGHTNESS]),
            board: f64::from(p[BOARD]),
            reverb: f64::from(p[REVERB]),
            volume: f64::from(p[VOLUME]),
        };
        self.model.set_options(&options);

        self.update_pedal(p);

        let mut pos = 0usize;
        for message in ctx.midi {
            let at = jlimit(0, num_samples as i32, round_to_int(message.time * self.sample_rate)) as usize;
            if at > pos {
                self.render_to(channels, pos, at);
                pos = at;
            }
            self.handle(message, p);
        }
        self.render_to(channels, pos, num_samples);
        self.publish();
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn defaults() -> Vec<f32> {
        let o = Options::default();
        let mut p = vec![0.0f32; NUM_PARAMS];
        p[HARDNESS] = 0.0;
        p[KNOCK] = o.knock as f32;
        p[DETUNE] = o.detune as f32;
        p[SYMPATHETIC] = o.sympathetic as f32;
        p[BRIGHTNESS] = o.brightness as f32;
        p[BOARD] = o.board as f32;
        p[REVERB] = o.reverb as f32;
        p[VOLUME] = o.volume as f32;
        p
    }

    fn play(piano: &mut Piano, p: &[f32], midi: &[MidiMessage], n: usize) -> (Vec<f32>, Vec<f32>) {
        let (mut l, mut r) = (vec![0.0; n], vec![0.0; n]);
        let ctx = Context { midi, ..Context::IDLE };
        piano.process_with(&mut [&mut l, &mut r], p, &ctx);
        (l, r)
    }

    #[test]
    fn a_key_sounds_and_lights() {
        let p = defaults();
        let mut piano = Piano::default();
        piano.prepare(48000.0, 4096);
        let (l, r) = play(&mut piano, &p, &[MidiMessage::short(0.0, [0x90, 60, 100])], 4096);
        assert!(l.iter().chain(&r).any(|x| x.abs() > 0.01));
        assert_eq!(piano.meters()[0], 1.0);
        // Key 60 is bit 60 of the low word: the fourth 16 bits, bit 12.
        assert_eq!(piano.meters()[2 + 3], f32::from(1u16 << 12));
    }

    #[test]
    fn it_falls_silent_and_sleeps() {
        let p = defaults();
        let mut piano = Piano::default();
        piano.prepare(44100.0, 4096);
        play(&mut piano, &p, &[MidiMessage::short(0.0, [0x90, 72, 90]), MidiMessage::short(0.01, [0x80, 72, 0])], 4096);
        for _ in 0..200 {
            play(&mut piano, &p, &[], 4096);
        }
        assert!(piano.model.is_silent());
        let (l, r) = play(&mut piano, &p, &[], 1024);
        assert!(l.iter().chain(&r).all(|x| *x == 0.0));
    }

    #[test]
    fn the_same_notes_render_the_same() {
        let p = defaults();
        let notes = [MidiMessage::short(0.0, [0x90, 40, 90]), MidiMessage::short(0.002, [0x90, 64, 70])];
        let mut a = Piano::default();
        let mut b = Piano::default();
        a.prepare(44100.0, 2048);
        b.prepare(44100.0, 2048);
        assert_eq!(play(&mut a, &p, &notes, 2048), play(&mut b, &p, &notes, 2048));
    }

    #[test]
    fn the_pedal_holds_a_released_key() {
        let p = defaults();
        let level = |pedal: f32| {
            let mut q = p.clone();
            q[PEDAL] = pedal;
            let mut piano = Piano::default();
            piano.prepare(44100.0, 4096);
            play(&mut piano, &q, &[MidiMessage::short(0.0, [0x90, 48, 100]), MidiMessage::short(0.05, [0x80, 48, 0])], 4096);
            let mut energy = 0.0f64;
            for _ in 0..20 {
                let (l, _) = play(&mut piano, &q, &[], 4096);
                energy += l.iter().map(|x| f64::from(*x).powi(2)).sum::<f64>();
            }
            energy
        };
        assert!(level(1.0) > 4.0 * level(0.0));
    }

    #[test]
    fn dispersion_fits_the_stretched_partials() {
        for m in [21, 33, 60, 84, 108] {
            let d = design_dispersion(m, 48000.0);
            assert!(d.error < 0.1, "key {m}: {d:?}");
        }
    }
}
