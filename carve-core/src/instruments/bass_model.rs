//! The Modelled Bass, carve-daw's physically modelled electric bass
//! (src/plugins/BassModel.cpp and BassModelKernel.cpp), ported line for line:
//! four strings as digital waveguides, one per polarisation (stiffness as an
//! allpass cascade, loss as a one-pole lowpass, the vertical one buzzing on
//! the frets past the stopped one), the right hand that plays them, the
//! fretting hand that picks string and fret and hammers, pulls off and slides,
//! the two magnetic pickups and the amp. Nothing is loaded: every string is
//! computed a sample at a time.
//!
//! It is played as a ported kernel (effects::PORTS, through ffi_effects and
//! carve-daw's kernels::RustPort), as Slate and the Piano are: the app keeps
//! the parameter table and hands the notes over as MIDI in `Context::midi`.
//! What the editor draws (each string's fret, the note held on it and its
//! shape) goes back through `meters`. The arithmetic is the C++'s, in the
//! same order and the same precision, so `carve-render --check-rust-ports`
//! finds the two equal to the bit (the C++ is compiled without fused
//! multiply-add). Where the C++ takes the sine and cosine of one value, clang
//! computes both with one sincos call; `libm::sin_cos_f64` makes the same call
//! here.

use crate::effects::{Context, KernelEffect, MidiMessage, jlimit, round_to_int};
use crate::libm::sin_cos_f64;

// The parameters, in BassModelKernel::Parameter's order.
pub const STYLE: usize = 0;
pub const PLUCK: usize = 1;
pub const PICKUP: usize = 2;
pub const HEIGHT: usize = 3;
pub const TONE: usize = 4;
pub const ACTION: usize = 5;
pub const SUSTAIN: usize = 6;
pub const BRIGHT: usize = 7;
pub const MUTE: usize = 8;
pub const SLIDE: usize = 9;
pub const FRETLESS: usize = 10;
pub const LEGATO: usize = 11;
pub const DRIVE: usize = 12;
pub const AMP: usize = 13;
pub const VOLUME: usize = 14;
pub const NUM_PARAMS: usize = 15;

pub const NUM_STRINGS: usize = 4;
pub const NUM_FRETS: i32 = 21;
pub const TUNING: [i32; NUM_STRINGS] = [28, 33, 38, 43]; // E1 A1 D2 G2
pub const SCALE_LENGTH: f64 = 0.864; // 34" [m]
pub const PICKUP_POSITIONS: [f64; 2] = [0.235, 0.115]; // neck, bridge
const SHAPE_POINTS: usize = 32;

/// What goes back to the editor after every block, as BassModelKernel's
/// publishMeters reads it: for each string its stopped fret, the note held
/// on it (-1 for none), then its shape at 32 points.
pub const METERS_PER_STRING: usize = 2 + SHAPE_POINTS;
pub const NUM_METERS: usize = NUM_STRINGS * METERS_PER_STRING;

const TAU: f64 = 6.283185307179586;
const PI: f64 = 3.141592653589793;
const OPEN_INHARMONICITY: [f64; NUM_STRINGS] = [1.3e-4, 1.0e-4, 0.75e-4, 0.55e-4]; // roundwound strings

// Notes this close together started as one chord, and are plucked.
const CHORD_WINDOW: f64 = 0.02;

/// std::min / std::max / std::clamp, as the C++ chooses (not f64::min,
/// which treats NaN and the signed zeros its own way).
fn cmin(a: f64, b: f64) -> f64 {
    if b < a { b } else { a }
}
fn cmax(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}
fn cclamp(v: f64, lo: f64, hi: f64) -> f64 {
    if v < lo { lo } else if hi < v { hi } else { v }
}
/// std::lround: halves away from zero.
fn lround(v: f64) -> i64 {
    v.round() as i64
}

fn differs(a: f64, b: f64) -> bool {
    (a - b).abs() > 1e-12
}

fn allpass_lag(a: f64, w: f64) -> f64 {
    let (s, c) = sin_cos_f64(w);
    w - 2.0 * (a * s).atan2(1.0 + a * c)
}
fn lowpass_lag(b: f64, w: f64) -> f64 {
    let (s, c) = sin_cos_f64(w);
    (b * s).atan2(1.0 - b * c)
}
fn lowpass_mag(b: f64, w: f64) -> f64 {
    (1.0 - b) / (1.0 + b * b - 2.0 * b * w.cos()).sqrt()
}

#[derive(Clone, Copy, Default)]
struct Coeffs {
    b0: f64,
    b1: f64,
    b2: f64,
    a1: f64,
    a2: f64,
}

fn normalise(b0: f64, b1: f64, b2: f64, a0: f64, a1: f64, a2: f64) -> Coeffs {
    Coeffs { b0: b0 / a0, b1: b1 / a0, b2: b2 / a0, a1: a1 / a0, a2: a2 / a0 }
}

// RBJ biquads.
fn lowpass(f: f64, q: f64, fs: f64) -> Coeffs {
    let w = TAU * cmin(f, 0.45 * fs) / fs;
    let (s, c) = sin_cos_f64(w);
    let al = s / (2.0 * q);
    normalise((1.0 - c) / 2.0, 1.0 - c, (1.0 - c) / 2.0, 1.0 + al, -2.0 * c, 1.0 - al)
}
fn highpass(f: f64, q: f64, fs: f64) -> Coeffs {
    let w = TAU * f / fs;
    let (s, c) = sin_cos_f64(w);
    let al = s / (2.0 * q);
    normalise((1.0 + c) / 2.0, -(1.0 + c), (1.0 + c) / 2.0, 1.0 + al, -2.0 * c, 1.0 - al)
}
fn peak(f: f64, q: f64, db: f64, fs: f64) -> Coeffs {
    let a = 10.0f64.powf(db / 40.0);
    let w = TAU * f / fs;
    let (s, c) = sin_cos_f64(w);
    let al = s / (2.0 * q);
    normalise(1.0 + al * a, -2.0 * c, 1.0 - al * a, 1.0 + al / a, -2.0 * c, 1.0 - al / a)
}

pub fn midi_to_hz(midi: f64) -> f64 {
    440.0 * 2.0f64.powf((midi - 69.0) / 12.0)
}

pub fn inharmonicity_of(string: usize, fret: i32) -> f64 {
    OPEN_INHARMONICITY[string] * 2.0f64.powf(2.0 * f64::from(fret) / 12.0) // inversely as the length squared
}

/// The allpass cascade that gives one stopped string its stretched partials.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Dispersion {
    pub stages: i32,
    pub a: f64,
}

/// The dispersion filter (M first-order allpasses sharing one coefficient),
/// fitted so that partial n lands on n f0 sqrt(1 + B n^2): a grid search.
pub fn design_dispersion(f1: f64, inh: f64, fs: f64, b: f64) -> Dispersion {
    const MIN_DELAY: f64 = 16.0;
    const MAX_STAGES: i32 = 8;

    let f0 = f1 / (1.0 + inh).sqrt();
    let w1 = TAU * f1 / fs;
    let fmax = cmin(0.42 * fs, cmax(2500.0, 24.0 * f1));

    let mut ws = [0.0f64; 40];
    let mut num_w = 0usize;
    for n in 1..=40i32 {
        let nf = f64::from(n);
        let f = nf * f0 * (1.0 + inh * nf * nf).sqrt();
        if f > fmax {
            break;
        }
        ws[num_w] = TAU * f / fs;
        num_w += 1;
    }

    // RMS error of the partials' placement, or < 0 if the loop would be too short.
    let eval_fit = |m: i32, a: f64| -> f64 {
        let mf = f64::from(m);
        let d = (TAU - mf * allpass_lag(a, w1) - lowpass_lag(b, w1)) / w1;
        if d < MIN_DELAY {
            return -1.0;
        }
        let (mut e, mut sw) = (0.0f64, 0.0f64);
        for (k, &w) in ws.iter().enumerate().take(num_w).skip(1) {
            let n = (k + 1) as f64;
            let err = (w * d + mf * allpass_lag(a, w) + lowpass_lag(b, w)) / TAU - n;
            let wt = 1.0 / (n * n);
            e += wt * err * err;
            sw += wt;
        }
        if sw > 0.0 { (e / sw).sqrt() } else { 0.0 }
    };

    #[derive(Clone, Copy, Default)]
    struct Candidate {
        m: i32,
        a: f64,
        err: f64,
    }
    let mut candidates = [Candidate::default(); 8];
    let mut num_candidates = 0usize;

    {
        let e = eval_fit(0, 0.0);
        candidates[num_candidates] = Candidate { m: 0, a: 0.0, err: if e < 0.0 { 1e9 } else { e } };
        num_candidates += 1;
    }

    for m in [1, 2, 3, 4, 6, 8] {
        if m > MAX_STAGES {
            break;
        }
        let mut best = Candidate { m, a: 0.0, err: -1.0 };
        for k in 1..=120i32 {
            let a = -0.99 * f64::from(k) / 120.0;
            let err = eval_fit(m, a);
            if err >= 0.0 && (best.err < 0.0 || err < best.err) {
                best = Candidate { m, a, err };
            }
        }
        if best.err >= 0.0 {
            candidates[num_candidates] = best;
            num_candidates += 1;
        }
    }

    let mut min_err = 1e9f64;
    for c in &candidates[..num_candidates] {
        min_err = cmin(min_err, c.err);
    }

    // The fewest stages that come close to the best.
    for c in &candidates[..num_candidates] {
        if c.err <= cmax(0.02, 1.3 * min_err) {
            return Dispersion { stages: c.m, a: c.a };
        }
    }
    Dispersion::default()
}

/// What the C++ calls Options: the model's settings, from the parameters.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Options {
    pub style: i32,
    pub pluck: f64,
    pub pickup: f64,
    pub height: f64,
    pub tone: f64,
    pub action: f64,
    pub sustain: f64,
    pub bright: f64,
    pub mute: f64,
    pub slide: f64,
    pub fretless: bool,
    pub legato: i32,
    pub drive: f64,
    pub amp: f64,
    pub volume: f64,
}

impl Default for Options {
    fn default() -> Self {
        Options {
            style: 0,
            pluck: 0.2,
            pickup: 0.5,
            height: 0.5,
            tone: 0.7,
            action: 0.5,
            sustain: 1.0,
            bright: 0.5,
            mute: 0.0,
            slide: 0.09,
            fretless: false,
            legato: 1,
            drive: 0.2,
            amp: 0.4,
            volume: 0.8,
        }
    }
}

impl Options {
    /// BassModelKernel::optionsFrom.
    pub fn from_params(p: &[f32]) -> Options {
        if p.len() < NUM_PARAMS {
            return Options::default();
        }
        Options {
            style: round_to_int(f64::from(p[STYLE])),
            pluck: f64::from(p[PLUCK]),
            pickup: f64::from(p[PICKUP]),
            height: f64::from(p[HEIGHT]),
            tone: f64::from(p[TONE]),
            action: f64::from(p[ACTION]),
            sustain: f64::from(p[SUSTAIN]),
            bright: f64::from(p[BRIGHT]),
            mute: f64::from(p[MUTE]),
            slide: f64::from(p[SLIDE]),
            fretless: p[FRETLESS] >= 0.5,
            legato: round_to_int(f64::from(p[LEGATO])),
            drive: f64::from(p[DRIVE]),
            amp: f64::from(p[AMP]),
            volume: f64::from(p[VOLUME]),
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Style {
    Finger,
    Pick,
    Thumb,
    Pop,
    SlapAndPop,
}

impl Style {
    fn from_index(i: i32) -> Style {
        match i {
            1 => Style::Pick,
            2 => Style::Thumb,
            3 => Style::Pop,
            4 => Style::SlapAndPop,
            _ => Style::Finger,
        }
    }
}

const LEGATO_RETRIGGER: i32 = 0;
const LEGATO_HAMMER: i32 = 1;
const LEGATO_SLIDE: i32 = 2;

/// The loop's loss for one string and fret: T60 of the fundamental (longer
/// on the lower strings) and at 2 kHz (how new the strings are), both
/// shortened by the palm mute. Returns g and b of g (1 - b) / (1 - b z^-1).
fn design_loss(si: usize, fret: i32, f1: f64, fs: f64, o: &Options) -> (f64, f64) {
    let w1 = TAU * f1 / fs;
    let t0 = (7.0 + 5.5 * (1.0 - si as f64 / 3.0)) * 2.0f64.powf(f64::from(-fret) / 24.0) * o.sustain * (1.0 - 0.93 * o.mute);
    let th = (0.17 + 0.77 * o.bright) * o.sustain * (1.0 - 0.95 * o.mute);
    let per0 = 10.0f64.powf(-3.0 / (cmax(0.01, t0) * f1));
    let per_h = 10.0f64.powf(-3.0 / (cmax(0.02, th) * f1));
    let wh = TAU * cmin(2000.0, 0.4 * fs) / fs;

    let (mut lo, mut hi) = (0.0f64, 0.999f64);
    for _ in 0..40 {
        let b = 0.5 * (lo + hi);
        if lowpass_mag(b, wh) / lowpass_mag(b, w1) > per_h / per0 {
            lo = b;
        } else {
            hi = b;
        }
    }
    let b = 0.5 * (lo + hi);
    (cmin(0.99999, per0 / lowpass_mag(b, w1)), b)
}

/// One string at one fret: the loop's loss (g, b), its dispersion, and the
/// one-way delay of each rail in samples.
#[derive(Clone, Copy, Debug, Default)]
pub struct FretDesign {
    pub f1: f64,
    pub g: f64,
    pub b: f64,
    pub a: f64,
    pub rail: f64,
    pub stages: i32,
}

pub fn design_fret(si: usize, fret: i32, fs: f64, o: &Options, d: &Dispersion) -> FretDesign {
    let f1 = midi_to_hz(f64::from(TUNING[si] + fret));
    let w1 = TAU * f1 / fs;
    let (g, b) = design_loss(si, fret, f1, fs, o);
    // One-way delay: half the period, less the filters' phase lag at f0.
    let rail = (fs / f1 - (f64::from(d.stages) * allpass_lag(d.a, w1) + lowpass_lag(b, w1)) / w1) / 2.0;
    FretDesign { f1, g, b, a: d.a, rail, stages: d.stages }
}

// ---------------------------------------------------------------------------
/// One polarisation: two delay lines, bridge to fret and back.
#[derive(Default)]
struct Pol {
    a: Vec<f64>,
    b: Vec<f64>,
    lp: f64,
    apx: [f64; 8],
    apy: [f64; 8],
}

impl Pol {
    fn clear(&mut self) {
        self.a.fill(0.0);
        self.b.fill(0.0);
        self.lp = 0.0;
        self.apx = [0.0; 8];
        self.apy = [0.0; 8];
    }
}

/// A strike in progress: a velocity pulse (thumb, hammer-on, a fret crossed).
#[derive(Clone, Copy, Default)]
struct Strike {
    on: bool,
    x: f64,
    n: i32,
    len: i32,
    amp: f64,
    hor: f64,
}

/// A fretted slide in progress: the frets still to cross.
#[derive(Clone, Copy, Default)]
struct Steps {
    on: bool,
    n: i32,
    k: i32,
    vel: f64,
}

/// One string: the vertical (towards the frets) and horizontal vibrations;
/// the displacement x samples from the bridge is A[p - x] + B[p - M + x].
struct Str {
    si: usize,
    fs: f64,
    p: i64,
    mask: i64,
    v: Pol,
    h: Pol,

    fret: i32,
    d: FretDesign,
    m: f64,
    mt: f64,
    m0: f64,
    mrate: f64,
    gt: f64,
    steps: Steps,
    strike: Strike,

    held: i32,
    damp: f64,
    damp_t: f64,
    energy: f64,
    quiet: i32,

    pre: [f64; 2],
    prev_phi: [f64; 2],
    last_s: [f64; 2],
}

fn dispersion_for(dispersions: &[Dispersion], string: usize, fret: i32) -> Dispersion {
    dispersions[string * (NUM_FRETS as usize + 1) + fret.clamp(0, NUM_FRETS) as usize]
}

impl Str {
    fn new(si: usize, fs: f64, o: &Options, dispersions: &[Dispersion]) -> Str {
        let mut size: i64 = 1;
        while size < (fs / midi_to_hz(f64::from(TUNING[si])) / 2.0 + 64.0) as i64 {
            size <<= 1;
        }
        let mut s = Str {
            si,
            fs,
            p: 0,
            mask: size - 1,
            v: Pol { a: vec![0.0; size as usize], b: vec![0.0; size as usize], ..Pol::default() },
            h: Pol { a: vec![0.0; size as usize], b: vec![0.0; size as usize], ..Pol::default() },
            fret: -1,
            d: FretDesign::default(),
            m: -1.0,
            mt: 0.0,
            m0: 0.0,
            mrate: 1.0,
            gt: 1.0,
            steps: Steps::default(),
            strike: Strike::default(),
            held: -1,
            damp: 0.0,
            damp_t: 0.0,
            energy: 0.0,
            quiet: 0,
            pre: [0.0; 2],
            prev_phi: [0.0; 2],
            last_s: [0.0; 2],
        };
        s.set_fret(0, 0.0, 0.0, o, dispersions);
        s.m = s.mt;
        s
    }

    #[inline]
    fn at(&self, i: i64) -> usize {
        (i & self.mask) as usize
    }

    /// glide: seconds the length takes to change. With a velocity, a fretted
    /// slide: the pitch moves a semitone per fret crossed, and each crossing
    /// sounds a little.
    fn set_fret(&mut self, new_fret: i32, glide: f64, vel: f64, o: &Options, dispersions: &[Dispersion]) {
        let from = self.fret;
        self.fret = new_fret;
        self.d = design_fret(self.si, self.fret, self.fs, o, &dispersion_for(dispersions, self.si, self.fret));
        self.mt = self.d.rail;
        self.mrate = if glide > 0.0 { 1.0 / (glide * self.fs) } else { 1.0 };
        self.m0 = if self.m < 0.0 { self.mt } else { self.m };
        self.gt = 0.0;
        self.steps = Steps::default();
        if vel > 0.0 && from >= 0 && (self.fret - from).abs() > 1 {
            self.steps = Steps { on: true, n: (self.fret - from).abs(), k: 0, vel };
        }
    }

    /// The loss after an option change, keeping the length where it is.
    fn redesign(&mut self, o: &Options, dispersions: &[Dispersion]) {
        self.d = design_fret(self.si, self.fret, self.fs, o, &dispersion_for(dispersions, self.si, self.fret));
        let moving = self.steps.on || differs(self.m, self.mt);
        self.mt = self.d.rail;
        if !moving {
            self.m = self.mt;
        }
    }

    #[inline]
    fn read(&self, buf: &[f64], pos: f64) -> f64 {
        let fl = pos.floor();
        let i = fl as i64;
        let f = pos - fl;
        let a = buf[self.at(i)];
        a + (buf[self.at(i + 1)] - a) * f
    }

    #[inline]
    fn y(&self, pol: &Pol, x: f64) -> f64 {
        self.read(&pol.a, self.p as f64 - x) + self.read(&pol.b, self.p as f64 - self.m + x)
    }

    /// Adds a resting shape, shape(x / M), half to each direction.
    fn add_shape(&mut self, vertical: bool, amp: f64, shape: &dyn Fn(f64) -> f64) {
        let n = self.m.floor() as i32;
        let rm = lround(self.m);
        let (p, m, mask) = (self.p, self.m, self.mask);
        let pol = if vertical { &mut self.v } else { &mut self.h };
        for x in 1..n {
            let s = 0.5 * amp * shape(f64::from(x) / m);
            pol.a[((p - i64::from(x)) & mask) as usize] += s;
            pol.b[((p - rm + i64::from(x)) & mask) as usize] += s;
        }
    }

    fn pickup_x(&self, k: usize) -> f64 {
        cmin(0.49, PICKUP_POSITIONS[k] / 2.0f64.powf(f64::from(-self.fret) / 12.0)) * self.m
    }

    /// The pickups take mostly the vertical vibration, a little of the horizontal.
    fn pickup_s(&self, k: usize) -> f64 {
        let xp = self.pickup_x(k);
        self.y(&self.v, xp) + 0.1 * self.y(&self.h, xp) - self.pre[k]
    }

    /// Finger and pick pull the string and let go (a resting displacement);
    /// the thumb strikes it (displacement plus a velocity pulse); a pop pulls
    /// it up and lets it slap down.
    fn pluck(&mut self, vel: f64, style: Style, pluck_frac: f64, rand: f64) {
        let l = SCALE_LENGTH * 2.0f64.powf(f64::from(-self.fret) / 12.0);
        let mut q = cclamp(pluck_frac * SCALE_LENGTH / l, 0.03, 0.48);
        if style == Style::Thumb {
            q = cmin(0.48, 0.27 * SCALE_LENGTH / l); // over the end of the fingerboard
        }

        // Touching it stops what was ringing (the pickups are eased, below).
        self.v.clear();
        self.h.clear();

        // The pulled shape: a triangle, its apex rounded over the finger's
        // (or pick's, or thumb's) width.
        let w = cmin(
            0.9 * cmin(q, 1.0 - q),
            if style == Style::Pick {
                0.012
            } else if style == Style::Thumb {
                0.08
            } else {
                0.05
            },
        );
        let tri = move |x: f64| if x < q { x / q } else { (1.0 - x) / (1.0 - q) };
        let rounded = move |x: f64| {
            if (x - q).abs() >= w {
                return tri(x);
            }
            let u = (x - (q - w)) / (2.0 * w);
            let y0 = tri(q - w);
            let y2 = tri(q + w);
            (1.0 - u) * (1.0 - u) * y0 + 2.0 * u * (1.0 - u) + u * u * y2
        };

        let sgn = if rand < 0.5 { -1.0 } else { 1.0 };
        self.strike = Strike::default();

        if style == Style::Finger || style == Style::Pick {
            // A finger pushes the string towards the body as it pulls: a good
            // part vertical. A pick more so.
            let pick = style == Style::Pick;
            let a = vel * if pick { 0.85 } else { 1.0 };
            let vert = if pick { 0.7 } else { 0.6 };
            let hor = if pick { 0.6 } else { 0.8 };
            self.add_shape(true, -a * vert, &rounded);
            self.add_shape(false, a * hor * sgn, &rounded);
        } else if style == Style::Pop {
            self.add_shape(true, vel * 1.4, &rounded);
            self.add_shape(false, vel * 0.3 * sgn, &rounded);
        } else {
            // The thumb's weight pushes the string down (the fat
            // fundamental), and the moment it lands is a short velocity pulse
            // (the attack, the string hitting the frets).
            self.add_shape(true, -vel * 0.75, &rounded);
            self.add_shape(false, vel * 0.15 * sgn, &rounded);
            self.strike = Strike {
                on: true,
                x: q * self.m,
                n: 0,
                len: 8i32.max(lround(0.0008 * self.fs) as i32),
                amp: -vel * 4.0,
                hor: vel * 0.3 * sgn,
            };
        }

        // As if the finger had moved the string there gradually: what the
        // pickups jumped by is taken off and eased back in, from what they
        // last read.
        for k in 0..2 {
            let xp = self.pickup_x(k);
            self.pre[k] = self.y(&self.v, xp) + 0.1 * self.y(&self.h, xp) - self.last_s[k];
        }

        self.damp = 0.0;
        self.damp_t = 0.0;
        self.quiet = 0;
        self.energy = 1.0;
    }

    /// A hammer-on striking the fret, or a pull-off plucking with the finger
    /// that leaves.
    fn tap(&mut self, vel: f64, x: f64, down: bool) {
        self.strike = Strike {
            on: true,
            x,
            n: 0,
            len: 8i32.max(lround(0.0015 * self.fs) as i32),
            amp: (if down { -1.0 } else { 0.6 }) * vel * 0.5,
            hor: vel * 0.1,
        };
        self.quiet = 0;
        self.energy = 1.0;
        self.damp = 0.0;
        self.damp_t = 0.0;
    }

    fn silent(&self) -> bool {
        self.quiet > (self.fs * 0.2) as i32
    }

    /// One sample; the two pickups' outputs into out.
    fn step(&mut self, out: &mut [f64; 2], o: &Options) {
        let fs = self.fs;

        // The stopped length moving: a slide, a hammer-on, a pull-off.
        if self.steps.on {
            // Fretted: the pitch steps by semitones (each step eased over
            // 1.5 ms), and the string is struck a little at every fret crossed.
            self.gt = cmin(1.0, self.gt + self.mrate);
            let s = self.gt * self.gt * (3.0 - 2.0 * self.gt);
            let k = self.steps.n.min(lround(s * f64::from(self.steps.n) + 0.3) as i32);
            if k != self.steps.k {
                self.steps.k = k;
                self.strike = Strike {
                    on: true,
                    x: self.m * 0.97,
                    n: 0,
                    len: 8i32.max(lround(0.0005 * fs) as i32),
                    amp: -0.12 * self.steps.vel,
                    hor: 0.03 * self.steps.vel,
                };
            }
            let target = self.m0 * (self.mt / self.m0).powf(f64::from(k) / f64::from(self.steps.n));
            self.m += (target - self.m) * (1.0 - (-1.0 / (0.0015 * fs)).exp());
            if self.gt >= 1.0 && k == self.steps.n && (self.m - self.mt).abs() < 1e-3 {
                self.m = self.mt;
                self.steps = Steps::default();
            }
        } else if differs(self.m, self.mt) {
            self.gt = cmin(1.0, self.gt + self.mrate);
            let s = self.gt * self.gt * (3.0 - 2.0 * self.gt);
            self.m = self.m0 * (self.mt / self.m0).powf(s); // even in pitch
            if self.gt >= 1.0 {
                self.m = self.mt;
            }
        }

        // A note let go: the fretting finger stays on the string as it lifts,
        // and the loop loses more.
        if self.damp_t > self.damp {
            self.damp = cmin(self.damp_t, self.damp + 1.0 / (0.012 * fs));
        }

        let gd = self.d.g * (1.0 - 0.3 * self.damp);
        let bd = self.d.b + (1.0 - self.d.b) * 0.6 * self.damp;
        let mut bridge = [0.0f64; 2];
        let (p, m, mask) = (self.p, self.m, self.mask);
        let pi = (p & mask) as usize;
        let (stages, da) = (self.d.stages, self.d.a);

        for (k, vertical) in [true, false].into_iter().enumerate() {
            let a_out = {
                let pol = if vertical { &self.v } else { &self.h };
                self.read(&pol.a, p as f64 - m)
            };
            let b_out = {
                let pol = if vertical { &self.v } else { &self.h };
                self.read(&pol.b, p as f64 - m)
            };
            let pol = if vertical { &mut self.v } else { &mut self.h };
            pol.b[pi] = -a_out; // the fret (or nut): a rigid reflection
            let mut x = -b_out; // the bridge: loss, then dispersion
            pol.lp = gd * (1.0 - bd) * x + bd * pol.lp;
            x = pol.lp;
            for j in 0..stages.max(0) as usize {
                let yy = da * x + pol.apx[j] - da * pol.apy[j];
                pol.apx[j] = x;
                pol.apy[j] = yy;
                x = yy;
            }
            bridge[k] = x;
        }

        // The saddle holds the string at a slight angle, so the two
        // vibrations pass a little into each other.
        const C: f64 = 0.0005;
        self.v.a[pi] = bridge[0] + C * bridge[1];
        self.h.a[pi] = bridge[1] - C * bridge[0];

        // A strike in progress (a velocity pulse).
        if self.strike.on {
            let t = f64::from(self.strike.n) / f64::from(self.strike.len);
            let s = (PI * t).sin() * PI / (2.0 * f64::from(self.strike.len));
            let xi = lround(cclamp(self.strike.x, 1.0, m - 1.0));
            let rm = lround(m);
            let ia = ((p - xi) & mask) as usize;
            let ib = ((p - rm + xi) & mask) as usize;
            self.v.a[ia] += 0.5 * self.strike.amp * s;
            self.v.b[ib] += 0.5 * self.strike.amp * s;
            self.h.a[ia] += 0.5 * self.strike.hor * s;
            self.h.b[ib] += 0.5 * self.strike.hor * s;
            self.strike.n += 1;
            if self.strike.n >= self.strike.len {
                self.strike = Strike::default();
            }
        }

        // The buzz: at the three frets past the stopped one, the vertical
        // vibration is pushed back where it would go below the fret.
        let hh = 0.35 + 2.6 * o.action;
        let rm = lround(m);
        let mut j = 1;
        while j <= 3 && self.fret + j <= NUM_FRETS {
            let r = 2.0f64.powf(f64::from(-j) / 12.0);
            let x = m * r;
            let gap = hh * (1.0 - r);
            let xr = lround(x);
            let ia = ((p - xr) & mask) as usize;
            let ib = ((p - rm + xr) & mask) as usize;
            let yy = self.v.a[ia] + self.v.b[ib];
            if yy < -gap {
                let push = 0.5 * (-gap - yy);
                self.v.a[ia] += push;
                self.v.b[ib] += push;
            }
            j += 1;
        }

        // The pickups: flux ~ 1/(D - s)^2, the output its rate of change.
        let dd = 1.2 + 6.0 * (1.0 - o.height);
        let pd = (-1.0 / (0.03 * fs)).exp();
        let dscale = fs / 2000.0; // the derivative is x1 at 2 kHz
        for kk in 0..2 {
            let mut s = self.pickup_s(kk);
            self.last_s[kk] = s;
            self.pre[kk] *= pd;
            s = cmin(s, 0.85 * dd);
            let phi = (1.0 / ((dd - s) * (dd - s)) - 1.0 / (dd * dd)) * dd * dd * dd / 2.0; // ~s while small
            out[kk] = (phi - self.prev_phi[kk]) * dscale;
            self.prev_phi[kk] = phi;
        }

        // A string not sounding stops being computed (judged by what reaches the bridge).
        let e = self.v.a[pi].abs() + self.h.a[pi].abs();
        self.energy = cmax(e, self.energy * 0.9998);
        if self.energy < 1e-6 && !self.strike.on && self.pre[0].abs() < 1e-6 {
            self.quiet += 1;
        } else {
            self.quiet = 0;
        }

        self.p += 1;
    }
}

// ---------------------------------------------------------------------------
#[derive(Clone, Copy)]
struct Biquad {
    c: Coeffs,
    x1: f64,
    x2: f64,
    y1: f64,
    y2: f64,
}

impl Default for Biquad {
    fn default() -> Self {
        Biquad { c: Coeffs { b0: 1.0, b1: 0.0, b2: 0.0, a1: 0.0, a2: 0.0 }, x1: 0.0, x2: 0.0, y1: 0.0, y2: 0.0 }
    }
}

impl Biquad {
    #[inline]
    fn run(&mut self, x: f64) -> f64 {
        let c = &self.c;
        let yy = c.b0 * x + c.b1 * self.x1 + c.b2 * self.x2 - c.a1 * self.y1 - c.a2 * self.y2;
        self.x2 = self.x1;
        self.x1 = x;
        self.y2 = self.y1;
        self.y1 = yy;
        yy
    }
}

/// Which string and fret a note would go to (-1 string when out of reach).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Place {
    pub string: i32,
    pub fret: i32,
}

/// The C++'s Bass: four strings, the hands, the pickups and the amp.
pub struct Model {
    prepared: bool,
    fs: f64,
    options: Options,
    seed_state: u32,
    dispersions: Vec<Dispersion>,
    strings: Vec<Str>,
    held: [(i32, i32); 8],
    num_held: usize,
    tone_filter: Biquad,
    cab: [Biquad; 3],
    dc_x: f64,
    dc_y: f64,
    /// Where the hand is (the last stopped fret).
    pub last_fret: i32,
}

impl Default for Model {
    fn default() -> Self {
        Model {
            prepared: false,
            fs: 48000.0,
            options: Options::default(),
            seed_state: 12345,
            dispersions: Vec::new(),
            strings: Vec::new(),
            held: [(0, 0); 8],
            num_held: 0,
            tone_filter: Biquad::default(),
            cab: [Biquad::default(); 3],
            dc_x: 0.0,
            dc_y: 0.0,
            last_fret: 5,
        }
    }
}

impl Model {
    fn rand(&mut self) -> f64 {
        self.seed_state ^= self.seed_state << 13;
        self.seed_state ^= self.seed_state >> 17;
        self.seed_state ^= self.seed_state << 5;
        f64::from(self.seed_state) / 4294967296.0
    }

    /// Allocates, and fits every string and fret's dispersion. Not realtime.
    pub fn prepare(&mut self, sample_rate: f64, seed: u32) {
        self.seed_state = if seed != 0 { seed } else { 1 };

        #[allow(clippy::float_cmp)] // exactly: any other rate needs the tables again
        let rate_changed = sample_rate != self.fs;

        if !self.prepared || rate_changed {
            self.fs = sample_rate;
            self.dispersions = vec![Dispersion::default(); NUM_STRINGS * (NUM_FRETS as usize + 1)];
            // The fit depends on the loss filter only through its small phase
            // lag; the default options' is close enough for every setting.
            let reference = Options::default();
            for si in 0..NUM_STRINGS {
                for f in 0..=NUM_FRETS {
                    let f1 = midi_to_hz(f64::from(TUNING[si] + f));
                    let b = design_loss(si, f, f1, self.fs, &reference).1;
                    self.dispersions[si * (NUM_FRETS as usize + 1) + f as usize] =
                        design_dispersion(f1, inharmonicity_of(si, f), self.fs, b);
                }
            }
        }

        self.prepared = true;
        let (fs, options) = (self.fs, self.options);
        self.strings = (0..NUM_STRINGS).map(|si| Str::new(si, fs, &options, &self.dispersions)).collect();

        self.num_held = 0;
        self.last_fret = 5;
        self.tone_filter = Biquad::default();
        self.cab = [Biquad::default(); 3];
        self.dc_x = 0.0;
        self.dc_y = 0.0;
        self.set_tone();
        self.set_cab();
    }

    pub fn options(&self) -> &Options {
        &self.options
    }

    pub fn set_options(&mut self, o: &Options) {
        let loss = differs(o.sustain, self.options.sustain)
            || differs(o.bright, self.options.bright)
            || differs(o.mute, self.options.mute);
        let tone = differs(o.tone, self.options.tone);
        self.options = *o;
        if !self.prepared {
            return;
        }
        if loss {
            let (options, dispersions) = (self.options, &self.dispersions);
            for s in &mut self.strings {
                s.redesign(&options, dispersions);
            }
        }
        if tone {
            self.set_tone();
        }
    }

    /// The pickups' resonance and the tone knob: a resonant second-order lowpass.
    fn set_tone(&mut self) {
        self.tone_filter.c =
            lowpass(900.0 * 5.5f64.powf(self.options.tone), 0.9 + 1.2 * self.options.tone, self.fs);
    }

    /// The cabinet: a 33 Hz highpass, a bump at 110 Hz, a 4 kHz lowpass.
    fn set_cab(&mut self) {
        let cs = [highpass(33.0, 0.7, self.fs), peak(110.0, 1.0, 4.0, self.fs), lowpass(4000.0, 0.8, self.fs)];
        for (f, c) in self.cab.iter_mut().zip(cs) {
            f.c = c;
        }
    }

    fn held_string(&self, midi: i32) -> i32 {
        for &(m, s) in &self.held[..self.num_held] {
            if m == midi {
                return s;
            }
        }
        -1
    }

    fn drop_held(&mut self, midi: i32) {
        for i in 0..self.num_held {
            if self.held[i].0 == midi {
                for j in i..self.num_held - 1 {
                    self.held[j] = self.held[j + 1];
                }
                self.num_held -= 1;
                return;
            }
        }
    }

    /// Where to play a note: near where the hand is (the last stopped fret),
    /// avoiding the strings still held.
    pub fn place(&self, midi: i32) -> Place {
        let mut best = Place { string: -1, fret: 0 };
        let mut best_cost = 1e9f64;
        for si in 0..NUM_STRINGS {
            let f = midi - TUNING[si];
            if !(0..=NUM_FRETS).contains(&f) {
                continue;
            }
            let busy = self.held[..self.num_held].iter().any(|h| h.1 == si as i32);
            let cost = f64::from((f - self.last_fret).abs())
                + if busy { 6.0 } else { 0.0 }
                + if f == 0 { 1.5 } else { 0.0 };
            if cost < best_cost {
                best_cost = cost;
                best = Place { string: si as i32, fret: f };
            }
        }
        best
    }

    /// velocity 0..1. legato: if a held note's string can reach this one,
    /// move that string's finger instead of plucking (up a hammer-on, down a
    /// pull-off); slide: slide there.
    pub fn note_on(&mut self, midi: i32, vel: f64, legato: bool, slide: bool) {
        if !self.prepared {
            return;
        }

        // The same note again while it is still held: let that go first.
        self.note_off(midi);

        let mut target = self.place(midi);
        if target.string < 0 {
            return;
        }

        // A note held on a string that can reach this one: carry on along it.
        if legato || slide {
            for &(hm, si) in &self.held[..self.num_held] {
                let f = midi - TUNING[si as usize];
                if (0..=NUM_FRETS).contains(&f) && hm != midi {
                    target = Place { string: si, fret: f };
                    break;
                }
            }
        }

        let options = self.options;
        let ti = target.string as usize;
        let sounding = !self.strings[ti].silent() && self.strings[ti].held >= 0;

        if (legato || slide) && sounding {
            let up = target.fret > self.strings[ti].fret;
            let glide = if slide { options.slide } else { 0.004 };
            let fret_vel = if slide && !options.fretless { vel } else { 0.0 };
            let s = &mut self.strings[ti];
            s.set_fret(target.fret, glide, fret_vel, &options, &self.dispersions);
            if !slide {
                if up {
                    let mt = s.mt;
                    s.tap(vel, mt, true); // hammer-on: strikes the fret
                } else {
                    let x = s.mt * 0.95;
                    s.tap(vel * 0.7, x, false); // pull-off: the leaving finger plucks
                }
            }
        } else {
            {
                let s = &mut self.strings[ti];
                s.set_fret(target.fret, 0.0, 0.0, &options, &self.dispersions);
                s.m = s.mt;
            }
            let mut style = Style::from_index(options.style.clamp(0, 4));
            if style == Style::SlapAndPop {
                style = if target.string < 2 { Style::Thumb } else { Style::Pop };
            }
            let r = self.rand();
            self.strings[ti].pluck(vel, style, options.pluck, r);
        }

        let previous = self.strings[ti].held;
        if previous >= 0 {
            self.drop_held(previous);
        }
        self.drop_held(midi);
        self.strings[ti].held = midi;

        if self.num_held < self.held.len() {
            self.held[self.num_held] = (midi, target.string);
            self.num_held += 1;
        }

        if target.fret > 0 {
            self.last_fret = target.fret;
        }
    }

    pub fn note_off(&mut self, midi: i32) {
        let si = self.held_string(midi);
        if si < 0 {
            return;
        }
        self.drop_held(midi);
        let s = &mut self.strings[si as usize];
        if s.held == midi {
            s.held = -1;
            s.damp_t = 1.0;
        }
    }

    /// Lifts every finger (the strings die away in a fraction of a second).
    pub fn all_notes_off(&mut self) {
        while self.num_held > 0 {
            let m = self.held[0].0;
            self.note_off(m);
        }
    }

    /// Writes the samples (mono) over out.
    pub fn process(&mut self, out: &mut [f32]) {
        if !self.prepared {
            out.fill(0.0);
            return;
        }

        let o = self.options;
        let blend = o.pickup;
        let drive = 1.0 + 10.0 * o.drive;
        let amp = o.amp;
        let gain = 0.9 * o.volume;
        let drive_norm = drive.tanh();
        let mut pk = [0.0f64; 2];

        for y in out.iter_mut() {
            let (mut neck, mut bridge) = (0.0f64, 0.0f64);
            for s in &mut self.strings {
                if s.silent() && s.held < 0 {
                    s.p += 1;
                    continue;
                }
                s.step(&mut pk, &o);
                neck += pk[0];
                bridge += pk[1];
            }

            // The two pickups mixed (the bridge one thinner and quieter, so lifted).
            let mut x = ((1.0 - blend) * neck + blend * 1.6 * bridge) * 2.2;
            x = self.tone_filter.run(x);
            self.dc_y = 0.9995 * self.dc_y + x - self.dc_x;
            self.dc_x = x;
            x = self.dc_y;

            // The amp: drive, then the cabinet.
            let mut a = (drive * x).tanh() / drive_norm;
            for f in &mut self.cab {
                a = f.run(a);
            }

            let yy = ((1.0 - amp) * x + amp * a * 0.8) * gain;
            *y = cclamp(yy, -1.0, 1.0) as f32;
        }
    }

    /// For the editor: a string's stopped fret, the note held on it (-1 for
    /// none) and its displacement from the bridge to the fret, at 32 points.
    fn view(&self, string: usize, meters: &mut [f32]) {
        meters.fill(0.0);
        meters[1] = -1.0;
        if !self.prepared || string >= self.strings.len() {
            return;
        }
        let s = &self.strings[string];
        meters[0] = s.fret as f32;
        meters[1] = s.held as f32;
        if !s.silent() {
            for k in 0..SHAPE_POINTS {
                let x = (k as f64 + 0.5) / 32.0 * s.m;
                meters[2 + k] = (s.y(&s.v, x) + 0.3 * s.y(&s.h, x)) as f32;
            }
        }
    }

    pub fn sounding_count(&self) -> usize {
        if !self.prepared {
            return 0;
        }
        self.strings.iter().filter(|s| !s.silent()).count()
    }
}

// ---------------------------------------------------------------------------
/// BassModelKernel: the model and the keys held. One note per string; a note
/// that starts while another is held is joined to it as the Legato setting
/// says, and letting the later one go goes back to the earlier (a trill).
pub struct BassModel {
    model: Model,
    sample_rate: f64,
    keys: [(i32, f32, i64); 16],
    num_keys: usize,
    sample_position: i64,
    meters: [f32; NUM_METERS],
}

impl Default for BassModel {
    fn default() -> Self {
        BassModel {
            model: Model::default(),
            sample_rate: 44100.0,
            keys: [(0, 0.0, 0); 16],
            num_keys: 0,
            sample_position: 0,
            meters: [0.0; NUM_METERS],
        }
    }
}

impl BassModel {
    /// A key down: plucked, or, while another is held, joined to it as the
    /// Legato setting says.
    fn start_note(&mut self, note: i32, velocity: f32) {
        let mode = self.model.options().legato;
        let join = self.num_keys > 0
            && mode != LEGATO_RETRIGGER
            && (self.sample_position - self.keys[self.num_keys - 1].2) as f64 > CHORD_WINDOW * self.sample_rate;

        self.model.note_on(note, f64::from(velocity), join && mode == LEGATO_HAMMER, join && mode == LEGATO_SLIDE);

        if let Some(i) = self.keys[..self.num_keys].iter().position(|k| k.0 == note) {
            self.keys.copy_within(i + 1..self.num_keys, i);
            self.num_keys -= 1;
        }
        if self.num_keys == self.keys.len() {
            self.keys.copy_within(1.., 0);
            self.num_keys -= 1;
        }
        self.keys[self.num_keys] = (note, velocity, self.sample_position);
        self.num_keys += 1;
    }

    /// A key up. The last one let go while an earlier one is still held goes
    /// back to that one (pulled off or slid back), as a trill does.
    fn end_note(&mut self, note: i32) {
        let Some(index) = self.keys[..self.num_keys].iter().rposition(|k| k.0 == note) else {
            self.model.note_off(note);
            return;
        };

        let was_last = index == self.num_keys - 1;
        let velocity = self.keys[index].1;
        self.keys.copy_within(index + 1..self.num_keys, index);
        self.num_keys -= 1;

        let mode = self.model.options().legato;
        if was_last && self.num_keys > 0 && mode != LEGATO_RETRIGGER {
            let back = self.keys[self.num_keys - 1].0;
            self.model.note_on(back, f64::from(velocity) * 0.7, mode == LEGATO_HAMMER, mode == LEGATO_SLIDE);
        }
        self.model.note_off(note);
    }

    fn all_off(&mut self) {
        self.model.all_notes_off();
        self.num_keys = 0;
    }

    /// One message, decoded as juce::MidiMessage's predicates decode it, in
    /// the order BassModelKernel::process asks them.
    fn handle(&mut self, m: &MidiMessage) {
        let [d0, d1, d2] = [m.data[0], m.data[1], m.data[2]];
        let kind = d0 & 0xf0;
        if kind == 0x90 && d2 != 0 {
            // juce::MidiMessage::getFloatVelocity, a float.
            let velocity = f32::from(d2) * (1.0f32 / 127.0);
            self.start_note(i32::from(d1), velocity);
        } else if kind == 0x80 || (kind == 0x90 && d2 == 0) {
            self.end_note(i32::from(d1));
        } else if kind == 0xb0 && (d1 == 123 || d1 == 120) {
            self.all_off();
        }
    }

    fn render_to(&mut self, out: &mut [f32], from: usize, to: usize) {
        if to > from {
            self.model.process(&mut out[from..to]);
            self.sample_position += (to - from) as i64;
        }
    }

    fn publish(&mut self) {
        for si in 0..NUM_STRINGS {
            let at = si * METERS_PER_STRING;
            let (model, meters) = (&self.model, &mut self.meters);
            model.view(si, &mut meters[at..at + METERS_PER_STRING]);
        }
    }

    /// For tests: how many strings sound.
    pub fn sounding_count(&self) -> usize {
        self.model.sounding_count()
    }
}

impl KernelEffect for BassModel {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        // The strings are built for the options they start with; the host
        // hands those over with the first block, so the defaults here.
        self.model.prepare(sample_rate, 12345);
        self.num_keys = 0;
        self.sample_position = 0;
        self.publish();
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        if channels.is_empty() {
            return;
        }
        let num_samples = channels[0].len();

        if ctx.all_notes_off {
            self.all_off();
        }

        self.model.set_options(&Options::from_params(p));

        let mut pos = 0usize;
        for message in ctx.midi {
            let at = jlimit(0, num_samples as i32, round_to_int(message.time * self.sample_rate)) as usize;
            if at > pos {
                self.render_to(channels[0], pos, at);
                pos = at;
            }
            self.handle(message);
        }
        self.render_to(channels[0], pos, num_samples);

        // Mono: the same on both sides.
        let (first, rest) = channels.split_at_mut(1);
        for (i, c) in rest.iter_mut().enumerate() {
            if i == 0 {
                c.copy_from_slice(first[0]);
            } else {
                c.fill(0.0);
            }
        }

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
        p[STYLE] = o.style as f32;
        p[PLUCK] = o.pluck as f32;
        p[PICKUP] = o.pickup as f32;
        p[HEIGHT] = o.height as f32;
        p[TONE] = o.tone as f32;
        p[ACTION] = o.action as f32;
        p[SUSTAIN] = o.sustain as f32;
        p[BRIGHT] = o.bright as f32;
        p[MUTE] = o.mute as f32;
        p[SLIDE] = o.slide as f32;
        p[FRETLESS] = 0.0;
        p[LEGATO] = o.legato as f32;
        p[DRIVE] = o.drive as f32;
        p[AMP] = o.amp as f32;
        p[VOLUME] = o.volume as f32;
        p
    }

    fn play(bass: &mut BassModel, p: &[f32], midi: &[MidiMessage], n: usize) -> (Vec<f32>, Vec<f32>) {
        let (mut l, mut r) = (vec![0.0; n], vec![0.0; n]);
        let ctx = Context { midi, ..Context::IDLE };
        bass.process_with(&mut [&mut l, &mut r], p, &ctx);
        (l, r)
    }

    #[test]
    fn a_note_sounds_on_both_sides_and_shows_its_string() {
        let p = defaults();
        let mut bass = BassModel::default();
        bass.prepare(48000.0, 4096);
        let (l, r) = play(&mut bass, &p, &[MidiMessage::short(0.0, [0x90, 40, 100])], 4096);
        assert!(l.iter().any(|x| x.abs() > 0.01));
        assert_eq!(l, r);
        // E2 (40): fret 12 on the E string, or fret 7 on the A string, near
        // where the hand starts (fret 5): the A string.
        let held: Vec<f32> = (0..NUM_STRINGS).map(|s| bass.meters()[s * METERS_PER_STRING + 1]).collect();
        assert_eq!(held, vec![-1.0, 40.0, -1.0, -1.0]);
        assert_eq!(bass.meters()[METERS_PER_STRING], 7.0);
    }

    #[test]
    fn it_falls_silent_after_the_note_ends() {
        let p = defaults();
        let mut bass = BassModel::default();
        bass.prepare(44100.0, 4096);
        play(&mut bass, &p, &[MidiMessage::short(0.0, [0x90, 33, 90]), MidiMessage::short(0.05, [0x80, 33, 0])], 4096);
        for _ in 0..100 {
            play(&mut bass, &p, &[], 4096);
        }
        assert_eq!(bass.sounding_count(), 0);
    }

    #[test]
    fn the_same_notes_render_the_same() {
        let p = defaults();
        let notes = [MidiMessage::short(0.0, [0x90, 36, 90]), MidiMessage::short(0.03, [0x90, 38, 70])];
        let mut a = BassModel::default();
        let mut b = BassModel::default();
        a.prepare(44100.0, 2048);
        b.prepare(44100.0, 2048);
        assert_eq!(play(&mut a, &p, &notes, 2048), play(&mut b, &p, &notes, 2048));
    }

    #[test]
    fn a_hammer_on_stays_on_the_held_string() {
        let p = defaults(); // Legato: hammer-on
        let mut bass = BassModel::default();
        bass.prepare(48000.0, 4096);
        play(&mut bass, &p, &[MidiMessage::short(0.0, [0x90, 36, 100])], 4096);
        let string_of = |b: &BassModel, note: f32| {
            (0..NUM_STRINGS).find(|&s| b.meters()[s * METERS_PER_STRING + 1] == note)
        };
        let first = string_of(&bass, 36.0).unwrap();
        play(&mut bass, &p, &[MidiMessage::short(0.0, [0x90, 38, 100])], 4096);
        assert_eq!(string_of(&bass, 38.0), Some(first));
    }

    #[test]
    fn dispersion_is_found_for_every_string_and_fret() {
        for si in 0..NUM_STRINGS {
            for f in [0, 5, 12, NUM_FRETS] {
                let f1 = midi_to_hz(f64::from(TUNING[si] + f));
                let d = design_dispersion(f1, inharmonicity_of(si, f), 48000.0, 0.1);
                assert!((0..=8).contains(&d.stages), "string {si} fret {f}: {d:?}");
            }
        }
    }

    const MODES: [i32; 3] = [LEGATO_RETRIGGER, LEGATO_HAMMER, LEGATO_SLIDE];

    fn turned(bass: &mut BassModel, mode: i32, midi: &[MidiMessage], samples: usize) {
        let mut p = defaults();
        p[LEGATO] = mode as f32;
        play(bass, &p, midi, samples);
    }

    /// The Legato setting turned and turned back with keys held, the keys let go in
    /// every order on either side of each turn: none is left sounding.
    #[test]
    fn no_turn_of_legato_leaves_a_note_held() {
        let orders = [[0, 1, 2], [0, 2, 1], [1, 0, 2], [1, 2, 0], [2, 0, 1], [2, 1, 0]];
        let mut hung = Vec::new();
        let mut bass = BassModel::default();
        bass.prepare(12000.0, 4096); // a low rate, for speed
        // Far apart (a string each), and near (one string).
        for keys in [[33u8, 45, 55], [45, 47, 49], [40, 40, 42]] {
            for from in MODES {
                for to in MODES {
                    for back in MODES {
                        for order in orders {
                            for (first, second) in [(0, 0), (0, 1), (0, 2), (1, 2), (1, 3)] {
                                let offs: Vec<_> = order.iter().map(|&i| [0x80, keys[i], 0]).collect();
                                let mut step = |mode, events: &[[u8; 3]], samples| {
                                    let midi: Vec<_> = events.iter().map(|m| MidiMessage::short(0.0, *m)).collect();
                                    turned(&mut bass, mode, &midi, samples);
                                };
                                step(from, &[[0xb0, 120, 0]], 16);
                                for key in keys {
                                    step(from, &[[0x90, key, 100]], 300);
                                }
                                step(from, &offs[..first], 16);
                                step(to, &offs[first..second], 16);
                                step(back, &offs[second..], 16);
                                step(back, &[], 750);
                                if (0..NUM_STRINGS).any(|s| bass.meters()[s * METERS_PER_STRING + 1] >= 0.0) {
                                    hung.push((keys, from, to, back, order, first, second));
                                }
                            }
                        }
                    }
                }
            }
        }
        assert!(hung.is_empty(), "{} hung, {:?}", hung.len(), &hung[..hung.len().min(6)]);
    }
}
