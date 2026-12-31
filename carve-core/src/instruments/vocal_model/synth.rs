//! The physically modelled singing voice: lungs -> vocal folds -> throat,
//! mouth and nose, a step at a time. Ported line by line from
//! carve-daw's C++, itself a port of the web-voice prototype's voice-core.js:
//! the same arithmetic in the same order, doubles throughout, the same
//! xorshift noise.
//!
//! The folds are a two-mass model (Steinecke & Herzel 1995) in the air the
//! lungs push through them; the tract is a Kelly-Lochbaum tube of 44
//! sections with a nasal branch; hiss and bursts come from the turbulence of
//! air through a narrowing. Nothing here allocates after construction.

use crate::libm::sin_cos_f64;

pub const N: usize = 44;
pub const NN: usize = 32;
pub const NOSE_START: usize = 23;

// Places of articulation (VocalModel.h's Place).
pub const LAB: usize = 0;
pub const NUM_PLACES: usize = 10;
const LAT: usize = 8;

// Articulators (VocalModel.h's Param).
pub const PITCH: usize = 0;
pub const PS: usize = 1;
pub const ABD: usize = 2;
pub const VELUM: usize = 3;
pub const VIB: usize = 4;
pub const BREATH: usize = 5;
pub const G_LAB: usize = 6;
pub const C_LAB: usize = 16;
pub const AIR: usize = 26;
pub const GAIN: usize = 27;
/// The pitch drawn by hand, in semitones on top of PITCH (bend.rs).
pub const BEND: usize = 28;
pub const NUM_PARAMS: usize = 29;

// Vowels (VocalModel.h's Vowel).
const VI: usize = 1;
const VU: usize = 2;
const VO: usize = 4;
pub const VX: usize = 5;
const V_IY: usize = 6;
pub const NUM_VOWELS: usize = 19;

const MAX_VARIANTS: usize = 5;

const RHO: f64 = 1.14;
const C: f64 = 350.0;
const NU: f64 = 1.5e-5;
const PI: f64 = 3.141592653589793;
const TAU: f64 = 2.0 * PI;
const AREA: f64 = 0.7e-4;
const CTL: i32 = 32;

const PLACE_POS: [f64; NUM_PLACES] = [1.0, 0.915, 0.875, 0.83, 0.755, 0.64, 0.585, 0.925, 0.86, 0.64];

const NOISE_OF: [[f64; 3]; NUM_PLACES] = [
    [4.7, 1200.0, 6000.0],
    [2.85, 5150.0, 11000.0],
    [2.9, 3650.0, 8300.0],
    [6.5, 3100.0, 8900.0],
    [4.4, 1200.0, 4500.0],
    [6.75, 3600.0, 1000.0],
    [0.5, 700.0, 5000.0],
    [0.9, 1500.0, 9000.0],
    [0.0, 1000.0, 0.0],
    [3.0, 900.0, 4500.0],
];

const NOSE: [f64; 11] = [0.6, 1.4, 2.6, 3.6, 4.2, 4.0, 3.2, 2.4, 1.7, 1.2, 0.9];
const NOSE_LENGTH: usize = NOSE.len();

/// How an articulator goes from where it is to where it is sent: `s` of the
/// way through the time, gently off and gently there.
pub fn smooth(s: f64) -> f64 {
    s * s * (3.0 - 2.0 * s)
}

/// Equality without NaN's surprises: the same as == for anything but NaN.
#[inline]
fn same(a: f64, b: f64) -> bool {
    !(a < b) && !(a > b)
}

#[derive(Clone, Copy)]
struct ShapeParams {
    tx: f64,
    td: f64,
    tw: f64,
    ph: f64,
    mo: f64,
    lip: f64,
}

const fn sp(tx: f64, td: f64, tw: f64, ph: f64, mo: f64, lip: f64) -> ShapeParams {
    ShapeParams { tx, td, tw, ph, mo, lip }
}

const REST: ShapeParams = sp(0.6, 1.9, 0.25, 2.0, 2.2, 1.3);

#[derive(Clone, Copy)]
struct Variant {
    f1: f64,
    p: ShapeParams,
}

const fn v(f1: f64, p: ShapeParams) -> Variant {
    Variant { f1, p }
}

const NONE: Variant = v(0.0, sp(0.0, 0.0, 0.0, 0.0, 0.0, 0.0));

struct VowelPreset {
    counts: [usize; 5],
    vowels: [[Variant; MAX_VARIANTS]; 5],
}

pub const NUM_VOWEL_PRESETS: i32 = 2;

const PRESETS: [VowelPreset; 2] = [
    // original
    VowelPreset {
        counts: [1, 5, 4, 1, 3],
        vowels: [
            [v(678.0, sp(0.490, 0.670, 0.199, 1.565, 3.151, 2.569)), NONE, NONE, NONE, NONE],
            [
                v(241.0, sp(0.810, 0.670, 0.360, 2.764, 3.400, 0.880)),
                v(342.0, sp(0.790, 0.996, 0.360, 2.642, 3.275, 1.539)),
                v(441.0, sp(0.754, 1.285, 0.360, 2.485, 3.134, 2.422)),
                v(540.0, sp(0.706, 1.462, 0.352, 2.161, 3.180, 3.067)),
                v(586.0, sp(0.666, 1.574, 0.351, 2.227, 3.400, 3.400)),
            ],
            [
                v(283.0, sp(0.710, 3.385, 0.100, 3.000, 1.000, 0.700)),
                v(384.0, sp(0.773, 3.400, 0.164, 2.810, 1.097, 1.078)),
                v(479.0, sp(0.783, 3.400, 0.246, 2.342, 1.008, 1.268)),
                v(580.0, sp(0.790, 3.400, 0.268, 1.752, 1.000, 1.336)),
                NONE,
            ],
            [v(613.0, sp(0.615, 3.205, 0.335, 2.410, 2.640, 2.715)), NONE, NONE, NONE, NONE],
            [
                v(417.0, sp(0.495, 0.670, 0.220, 3.000, 2.675, 1.920)),
                v(518.0, sp(0.462, 0.854, 0.230, 2.914, 2.752, 2.081)),
                v(589.0, sp(0.446, 0.874, 0.248, 2.686, 2.918, 2.325)),
                NONE,
                NONE,
            ],
        ],
    },
    // standard
    VowelPreset {
        counts: [1, 4, 4, 2, 2],
        vowels: [
            [v(780.0, sp(0.314, 0.670, 0.210, 1.557, 3.117, 2.736)), NONE, NONE, NONE, NONE],
            [
                v(291.0, sp(0.768, 0.670, 0.231, 2.878, 1.882, 1.355)),
                v(389.0, sp(0.735, 0.828, 0.195, 2.456, 1.942, 1.942)),
                v(488.0, sp(0.703, 1.166, 0.259, 2.165, 2.260, 2.259)),
                v(585.0, sp(0.687, 1.331, 0.329, 1.731, 3.000, 2.999)),
                NONE,
            ],
            [
                v(330.0, sp(0.707, 0.794, 0.175, 2.615, 2.682, 0.763)),
                v(430.0, sp(0.661, 1.005, 0.158, 2.245, 2.839, 1.003)),
                v(530.0, sp(0.611, 1.104, 0.154, 1.863, 2.941, 1.242)),
                v(589.0, sp(0.583, 1.122, 0.154, 1.652, 2.995, 1.376)),
                NONE,
            ],
            [
                v(479.0, sp(0.687, 1.303, 0.209, 2.591, 2.706, 1.922)),
                v(579.0, sp(0.678, 1.684, 0.208, 2.229, 2.702, 2.284)),
                NONE,
                NONE,
                NONE,
            ],
            [
                v(499.0, sp(0.393, 0.670, 0.212, 2.693, 3.399, 1.095)),
                v(586.0, sp(0.383, 0.670, 0.245, 2.816, 3.400, 1.491)),
                NONE,
                NONE,
                NONE,
            ],
        ],
    },
];

/// The English vowels, the same for every preset (VocalModel.cpp's enVowels),
/// in Vowel order from vIY.
const EN_VOWELS: [(usize, &[Variant]); 13] = [
    (
        4,
        &[
            v(342.0, sp(0.736, 0.823, 0.239, 2.747, 1.815, 1.816)),
            v(439.0, sp(0.708, 0.993, 0.268, 2.198, 2.036, 2.036)),
            v(533.0, sp(0.681, 1.153, 0.288, 1.876, 2.496, 2.498)),
            v(585.0, sp(0.654, 1.157, 0.360, 1.714, 3.099, 3.090)),
        ],
    ),
    (
        3,
        &[
            v(428.0, sp(0.690, 1.068, 0.215, 2.543, 2.045, 1.695)),
            v(526.0, sp(0.689, 1.328, 0.206, 2.168, 2.134, 2.134)),
            v(587.0, sp(0.693, 1.466, 0.236, 1.866, 2.378, 2.378)),
        ],
    ),
    (
        2,
        &[
            v(476.0, sp(0.723, 1.369, 0.223, 2.623, 2.551, 2.181)),
            v(573.0, sp(0.695, 1.571, 0.247, 2.136, 2.653, 2.653)),
        ],
    ),
    (1, &[v(581.0, sp(0.619, 1.265, 0.289, 2.057, 2.916, 2.350))]),
    (1, &[v(588.0, sp(0.647, 1.477, 0.299, 2.086, 2.813, 2.528))]),
    (1, &[v(767.0, sp(0.289, 0.732, 0.203, 1.579, 3.108, 2.684))]),
    (1, &[v(650.0, sp(0.363, 0.670, 0.215, 2.387, 3.400, 1.833))]),
    (
        2,
        &[
            v(497.0, sp(0.371, 0.670, 0.192, 2.603, 3.208, 1.043)),
            v(588.0, sp(0.370, 0.670, 0.212, 2.748, 3.400, 1.556)),
        ],
    ),
    (
        2,
        &[
            v(469.0, sp(0.355, 0.890, 0.212, 2.401, 3.189, 0.901)),
            v(568.0, sp(0.340, 0.771, 0.216, 2.384, 3.098, 1.220)),
        ],
    ),
    (
        3,
        &[
            v(378.0, sp(0.351, 0.713, 0.197, 2.453, 3.380, 0.700)),
            v(477.0, sp(0.345, 0.670, 0.198, 2.470, 3.047, 0.903)),
            v(577.0, sp(0.349, 0.670, 0.194, 2.601, 3.111, 1.363)),
        ],
    ),
    (1, &[v(623.0, sp(0.359, 0.916, 0.203, 2.153, 2.954, 1.459))]),
    (
        2,
        &[
            v(499.0, sp(0.644, 1.207, 0.189, 2.350, 3.014, 1.577)),
            v(589.0, sp(0.610, 1.424, 0.186, 2.059, 3.040, 1.771)),
        ],
    ),
    (
        2,
        &[
            v(471.0, sp(0.684, 0.670, 0.167, 0.900, 2.733, 0.971)),
            v(566.0, sp(0.645, 0.845, 0.140, 0.900, 2.834, 1.190)),
        ],
    ),
];

fn build_shape(p: &ShapeParams) -> [f64; N] {
    let mut out = [0.0; N];
    for (i, o) in out.iter_mut().enumerate() {
        let x = i as f64 / (N - 1) as f64;
        let k = 1.0f64.min(0.0f64.max((x - 0.32) / 0.2));
        let sm = k * k * (3.0 - 2.0 * k);
        let mut d = p.ph + (p.mo - p.ph) * sm;
        let u = (x - p.tx).abs() / p.tw;
        if u < 1.0 {
            let h = 0.5 + 0.5 * (PI * u).cos();
            d -= (d - p.td) * h;
        }
        if i < 5 {
            d = 0.8;
        } else if i < 11 {
            let m = (i as i32 - 4) as f64 / 7.0;
            d = 0.8 + (d - 0.8) * m * m * (3.0 - 2.0 * m);
        }
        if i >= N - 2 {
            d = d.min(p.lip);
        } else if i >= N - 5 {
            let m = (i as i32 - (N as i32 - 6)) as f64 / 4.0;
            d = d.min(d + (p.lip - d) * m * m);
        }
        *o = d;
    }
    out
}

fn remap_pharynx(s: &mut [f64; N], r: f64) {
    if !(r > 0.0) || (r - 1.0).abs() < 1e-4 {
        return;
    }
    const L0: i32 = 5;
    const J: i32 = NOSE_START as i32;
    const M: i32 = N as i32 - 1;
    let ph = (J - L0) as f64 * r;
    let p = L0 as f64 + (M - L0) as f64 * ph / (ph + (M - J) as f64);
    let src = *s;
    for (i, out) in s.iter_mut().enumerate() {
        let fi = i as f64;
        let u = if i as i32 <= L0 {
            fi
        } else if fi <= p {
            L0 as f64 + (fi - L0 as f64) / (p - L0 as f64) * (J - L0) as f64
        } else {
            J as f64 + (fi - p) / (M as f64 - p) * (M - J) as f64
        };
        let k = (M - 1).min(u.floor() as i32);
        let t = u - k as f64;
        let k = k as usize;
        *out = src[k] + (src[k + 1] - src[k]) * t;
    }
}

fn to_log_area(d: &[f64; N]) -> [f64; N] {
    let mut out = [0.0; N];
    for i in 0..N {
        out[i] = (d[i] * d[i] * AREA).ln();
    }
    out
}

/// The synth's settings (VocalModel.h's Options; its defaults).
#[derive(Clone, Copy, Debug)]
pub struct Options {
    pub tract_length: f64,
    pub fold: f64,
    pub breath: f64,
    pub vibrato: f64,
    pub vibrato_rate: f64,
    pub drift: f64,
    pub volume: f64,
    pub seed: i32,
    pub brightness: f64,
    pub vowel_preset: i32,
    pub throat: f64,
    pub nasal: f64,
    pub press: f64,
    pub clarity: f64,
    pub body: f64,
    pub ring: f64,
    pub air: f64,
    pub register_mix: f64,
    pub twang: f64,
    pub resonance: f64,
    pub pharynx: f64,
    pub jitter: f64,
    pub shimmer: f64,
    pub vowel_nasal: [f64; 5],
}

impl Default for Options {
    fn default() -> Self {
        Options {
            tract_length: 0.120,
            fold: 0.72,
            breath: 1.5,
            vibrato: 1.0,
            vibrato_rate: 5.8,
            drift: 1.0,
            volume: 0.8,
            seed: 22222,
            brightness: 0.5,
            vowel_preset: 0,
            throat: 1.0,
            nasal: 0.0,
            press: 0.0,
            clarity: 1.0,
            body: 0.0,
            ring: 0.0,
            air: 0.0,
            register_mix: 0.0,
            twang: 0.0,
            resonance: 1.0,
            pharynx: 1.0,
            jitter: 0.0,
            shimmer: 0.0,
            vowel_nasal: [0.0, 0.0, 1.75, 1.85, 0.2],
        }
    }
}

/// Which setting `Synth::set_option` changes: VocalModel.h's Synth::Key, in
/// its order (the FFI passes the number).
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Key {
    TractLength,
    Fold,
    Breath,
    Vibrato,
    VibratoRate,
    Drift,
    Volume,
    Brightness,
    Throat,
    Nasal,
    Press,
    Clarity,
    Body,
    Ring,
    Air,
    RegisterMix,
    Twang,
    Resonance,
    Pharynx,
    Jitter,
    Shimmer,
}

impl Key {
    pub const ALL: [Key; 21] = [
        Key::TractLength,
        Key::Fold,
        Key::Breath,
        Key::Vibrato,
        Key::VibratoRate,
        Key::Drift,
        Key::Volume,
        Key::Brightness,
        Key::Throat,
        Key::Nasal,
        Key::Press,
        Key::Clarity,
        Key::Body,
        Key::Ring,
        Key::Air,
        Key::RegisterMix,
        Key::Twang,
        Key::Resonance,
        Key::Pharynx,
        Key::Jitter,
        Key::Shimmer,
    ];

    pub fn from_index(i: i32) -> Option<Key> {
        usize::try_from(i).ok().and_then(|i| Key::ALL.get(i).copied())
    }
}

/// What the singer tells the body to do, at a time (VocalModel.h's Event, the
/// same layout: the host hands its own over as they are).
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Event {
    pub t: f64,
    /// 0 ramp, 1 vowel, 2 close, 3 open.
    pub kind: u8,
    /// A Param for ramp, a Vowel for vowel, a Place for close and open.
    pub target: u8,
    /// ramp: the value; close: the area [m^2]; vowel: the midi note (0 = none).
    pub value: f64,
    pub duration: f64,
}

pub const KIND_RAMP: u8 = 0;
pub const KIND_VOWEL: u8 = 1;
pub const KIND_CLOSE: u8 = 2;
pub const KIND_OPEN: u8 = 3;

//==============================================================================
#[derive(Clone)]
struct Tract {
    a: [f64; N],
    r: [f64; N],
    l: [f64; N],
    j_r: [f64; N + 1],
    j_l: [f64; N + 1],
    k: [f64; N],
    k_t: [f64; N],
    dk: [f64; N],
    n_a: [f64; NN],
    n_r: [f64; NN],
    n_l: [f64; NN],
    nj_r: [f64; NN + 1],
    nj_l: [f64; NN + 1],
    nk: [f64; NN],

    tl: f64,
    tr: f64,
    tn: f64,
    lip_lp: f64,
    nose_lp: f64,
    lip_a: f64,
    lip_g: f64,
    nose_al: f64,
    y_lip: f64,
    y_nose: f64,
    z0: f64,
    y_lip_mul: f64,
    lip_ad: f64,
    fade: f64,
    n_fade: f64,
    jc: i32,
    j_z1: f64,
    j_z2: f64,
    jq: f64,
    j_inv_a: f64,
    j_vs: f64,
    j_am: f64,
    j_mul_a: f64,
    j_mul_z1: f64,
    j_mul_z2: f64,
    j_ramp: f64,
    j_ramp_step: f64,
    fric_amp: f64,
    fric_pos: usize,
    j_w: f64,
    j_w_step: f64,
    nz_a: f64,
    nz1: f64,
    nz2: f64,
    nz_b: f64,
    nz3: f64,
    nz4: f64,
    rate: f64,
    wall_loss: f64,
    rad_scale: f64,
}

impl Tract {
    fn new() -> Tract {
        let mut t = Tract {
            a: [0.0; N],
            r: [0.0; N],
            l: [0.0; N],
            j_r: [0.0; N + 1],
            j_l: [0.0; N + 1],
            k: [0.0; N],
            k_t: [0.0; N],
            dk: [0.0; N],
            n_a: [0.0; NN],
            n_r: [0.0; NN],
            n_l: [0.0; NN],
            nj_r: [0.0; NN + 1],
            nj_l: [0.0; NN + 1],
            nk: [0.0; NN],
            tl: 1.0,
            tr: 1.0,
            tn: 0.0,
            lip_lp: 0.0,
            nose_lp: 0.0,
            lip_a: 0.5,
            lip_g: 0.995,
            nose_al: 0.5,
            y_lip: 0.0,
            y_nose: 0.0,
            z0: 1.0,
            y_lip_mul: 1.0,
            lip_ad: 0.0,
            fade: 0.9988,
            n_fade: 0.997,
            jc: -1,
            j_z1: 0.0,
            j_z2: 0.0,
            jq: 0.0,
            j_inv_a: 0.0,
            j_vs: 0.0,
            j_am: 1.0,
            j_mul_a: 1.0,
            j_mul_z1: 1.0,
            j_mul_z2: 1.0,
            j_ramp: 1.0,
            j_ramp_step: 1.0,
            fric_amp: 0.0,
            fric_pos: N - 1,
            j_w: 0.0,
            j_w_step: 0.0,
            nz_a: 0.1,
            nz1: 0.0,
            nz2: 0.0,
            nz_b: 1.0,
            nz3: 0.0,
            nz4: 0.0,
            rate: 1.0,
            wall_loss: 1.0,
            rad_scale: 1.0,
        };
        for i in 0..NN {
            let x = (i as f64 + 0.5) / NN as f64 * (NOSE_LENGTH - 1) as f64;
            let j = ((NOSE_LENGTH - 2) as i32).min(x.floor() as i32) as usize;
            let tt = x - j as f64;
            t.n_a[i] = ((NOSE[j] * 1e-4).ln() * (1.0 - tt) + (NOSE[j + 1] * 1e-4).ln() * tt).exp();
        }
        for i in 1..NN {
            t.nk[i] = (t.n_a[i - 1] - t.n_a[i]) / (t.n_a[i - 1] + t.n_a[i]);
        }
        t.y_nose = t.n_a[NN - 1] / (RHO * C);
        t
    }

    fn set_noise_cut(&mut self, hp: f64, lp: f64) {
        self.nz_a = 1.0 - (-TAU * hp / self.rate).exp();
        self.nz_b = if lp > 0.0 { 1.0 - (-TAU * lp / self.rate).exp() } else { 1.0 };
    }

    fn set_rate(&mut self, new_rate: f64) {
        self.rate = new_rate;
        self.fade = (-115.3 * self.wall_loss / self.rate).exp();
        self.n_fade = (-200.0 / self.rate).exp();
        let an = (self.n_a[NN - 1] / PI).sqrt();
        self.nose_al = 1.0 - (-TAU * (0.3 * self.rate).min(C / (TAU * an)) / self.rate).exp();
    }

    fn set_areas(&mut self, areas: &[f64; N], velum_area: f64, steps: i32) {
        self.a = *areas;
        for i in 1..N {
            self.k_t[i] = (areas[i - 1] - areas[i]) / (areas[i - 1] + areas[i]);
            self.dk[i] = if steps > 0 { (self.k_t[i] - self.k[i]) / steps as f64 } else { 0.0 };
        }
        if steps <= 0 {
            self.k = self.k_t;
        }
        self.z0 = RHO * C / areas[0];

        let al = (areas[N - 1] / PI).sqrt();
        let lip_at = 1.0 - (-TAU * (0.45 * self.rate).min(C / (TAU * al) * self.rad_scale) / self.rate).exp();
        let y_lip_t = areas[N - 1] / (RHO * C);
        if steps > 0 && self.y_lip > 0.0 {
            self.y_lip_mul = (y_lip_t / self.y_lip).powf(1.0 / steps as f64);
            self.lip_ad = (lip_at - self.lip_a) / steps as f64;
        } else {
            self.lip_a = lip_at;
            self.y_lip = y_lip_t;
            self.y_lip_mul = 1.0;
            self.lip_ad = 0.0;
        }

        let an = 1e-9f64.max(velum_area);
        const J: usize = NOSE_START;
        self.n_a[0] = an;
        self.nk[1] = (an - self.n_a[1]) / (an + self.n_a[1]);
        let sum = areas[J - 1] + areas[J] + an;
        self.tl = 2.0 * areas[J - 1] / sum;
        self.tr = 2.0 * areas[J] / sum;
        self.tn = if velum_area > 1e-8 { 2.0 * an / sum } else { 0.0 };
    }

    #[inline]
    fn step(&mut self, in_wave: f64, rnd: f64) -> f64 {
        const J: usize = NOSE_START;
        self.j_r[0] = self.l[0] + in_wave;
        for i in 1..N {
            self.k[i] += self.dk[i];
            let ki = self.k[i];
            let w = ki * (self.r[i - 1] - self.l[i]);
            self.j_r[i] = self.r[i - 1] + w;
            self.j_l[i] = self.l[i] + w;
        }

        if self.tn > 0.0 {
            let pj = self.tl * self.r[J - 1] + self.tr * self.l[J] + self.tn * self.n_l[0];
            self.j_r[J] = pj - self.l[J];
            self.j_l[J] = pj - self.r[J - 1];
            self.nj_r[0] = pj - self.n_l[0];
        } else {
            self.nj_r[0] = -self.n_l[0];
        }

        if self.jc > 0 {
            self.j_am *= self.j_mul_a;
            self.j_z1 *= self.j_mul_z1;
            self.j_z2 *= self.j_mul_z2;
            let below = 1.0f64.min((0.3e-4 - self.j_am) / 0.1e-4);
            let jet_share = if below <= 0.0 { 0.0 } else { below * below * (3.0 - 2.0 * below) };
            self.j_ramp = 1.0f64.min(self.j_ramp + self.j_ramp_step);
            self.j_w = 1.0f64.min(0.0f64.max(self.j_w + self.j_w_step));
            self.jq = RHO / (2.0 * self.j_am * self.j_am) * jet_share * self.j_ramp * self.j_w;
            self.j_inv_a = 1.0 / self.j_am;

            let jc = self.jc as usize;
            let rin = self.r[jc - 1];
            let lin = self.l[jc];
            let d = 2.0 * (rin - lin);
            let a_d = if d < 0.0 { -d } else { d };
            let zs = self.j_z1 + self.j_z2;
            let mut u = 2.0 * a_d / (zs + (zs * zs + 4.0 * self.jq * a_d).sqrt());
            self.j_vs += (u * self.j_inv_a - self.j_vs) * 0.01;
            if d < 0.0 {
                u = -u;
            }
            self.j_r[jc] = lin + self.j_z2 * u;
            self.j_l[jc] = rin - self.j_z1 * u;
        }

        self.y_lip *= self.y_lip_mul;
        self.lip_a += self.lip_ad;
        self.lip_lp += (self.r[N - 1] - self.lip_lp) * self.lip_a;
        let lp = self.lip_lp;
        self.j_l[N] = -self.lip_g * lp;
        let mut uo = (self.r[N - 1] - self.j_l[N]) * self.y_lip;

        for i in 0..N {
            self.r[i] = self.j_r[i] * self.fade;
            self.l[i] = self.j_l[i + 1] * self.fade;
        }

        if self.fric_amp > 0.0 {
            let mut f = rnd * self.fric_amp;
            self.nz1 += (f - self.nz1) * self.nz_a;
            f -= self.nz1;
            self.nz2 += (f - self.nz2) * self.nz_a;
            f -= self.nz2;
            self.nz3 += (f - self.nz3) * self.nz_b;
            f = self.nz3;
            self.nz4 += (f - self.nz4) * self.nz_b;
            f = self.nz4;
            self.r[self.fric_pos] += f;
            if self.fric_pos > 0 {
                self.l[self.fric_pos - 1] -= f;
            }
        }

        for i in 1..NN {
            let w = self.nk[i] * (self.n_r[i - 1] - self.n_l[i]);
            self.nj_r[i] = self.n_r[i - 1] + w;
            self.nj_l[i] = self.n_l[i] + w;
        }

        self.nose_lp += (self.n_r[NN - 1] - self.nose_lp) * self.nose_al;
        let nlp = self.nose_lp;
        self.nj_l[NN] = -0.95 * nlp;
        uo += (self.n_r[NN - 1] - self.nj_l[NN]) * self.y_nose;

        for i in 0..NN {
            self.n_r[i] = self.nj_r[i] * self.n_fade;
            self.n_l[i] = self.nj_l[i + 1] * self.n_fade;
        }

        uo
    }
}

#[derive(Clone, Copy)]
struct Shape {
    f1: f64,
    s: [f64; N],
}

const EMPTY_SHAPE: Shape = Shape { f1: 0.0, s: [0.0; N] };

/// Room for a long note bent all along (bend.rs) and what is sung around it.
pub const QUEUE_CAPACITY: usize = 4096;

/// One voice (VocalModel.h's Synth): mono, events queued at their times.
#[derive(Clone)]
pub struct Synth {
    fs: f64,
    o: Options,
    tract: Tract,

    shapes: [[Shape; MAX_VARIANTS]; NUM_VOWELS],
    shape_count: [usize; NUM_VOWELS],

    v_cur: [f64; N],
    v_a0: [f64; N],
    v_a1: [f64; N],
    v_t: f64,
    v_d: f64,
    vowel: usize,
    f1_margin: f64,
    has_last_vowel: bool,
    last_vowel: usize,
    last_vowel_midi: f64,

    a: [f64; N],
    cw: [f64; N],
    cq: [u8; N],
    th_w: [f64; N],
    nas_v: f64,
    bq: [[f64; 5]; 3],
    bz: [[f64; 4]; 3],
    bump: [[f64; N]; NUM_PLACES],

    cur: [f64; NUM_PARAMS],
    from: [f64; NUM_PARAMS],
    to: [f64; NUM_PARAMS],
    rt: [f64; NUM_PARAMS],
    rd: [f64; NUM_PARAMS],

    x1: f64,
    x2: f64,
    v1: f64,
    v2: f64,
    q: f64,
    corr: f64,
    pitch_fb: f64,
    jit_t: f64,
    jit_s: f64,
    shim_t: f64,
    shim_s: f64,
    xm: f64,
    x_prev: f64,
    cyc: f64,
    f_meas: f64,
    f_target: f64,
    voiced: i32,
    last_cyc_age: f64,
    ug: f64,
    ga: f64,
    any_c: bool,
    b_lim: f64,
    b_wait: f64,
    b_cut: bool,
    b_cap: [f64; NUM_VOWELS * 2],
    b_last: f64,
    b_err: f64,
    b_hold: f64,
    wide_gain: f64,
    fric_gain: f64,
    fric_re: f64,
    nz_hp: f64,
    nz_lp: f64,
    nz_lp2: f64,
    asp_a: f64,
    b_add: f64,
    b_noise: f64,
    bh: f64,
    bl1: f64,
    bl2: f64,
    am_pk: f64,
    b_hp_a: f64,
    b_lp_a: f64,
    vib_ph: f64,
    drift: f64,
    drift_t: f64,
    flutter: f64,
    wander: f64,
    w_target: f64,
    w_time: f64,
    seed: u32,

    events: [Event; QUEUE_CAPACITY],
    num_events: usize,
    frame: i64,
    step_count: i32,

    acc: f64,
    y: [f64; 4],
    lp_s: [f64; 4],
    u_prev: f64,
    t1: f64,
    t2: f64,
    presence: f64,
    t_a1: f64,
    t_a2: f64,
    pr_s: f64,
    pr_a: f64,
    hp0: f64,
    hp1: f64,
    env: f64,
    c_atk: f64,
    c_rel: f64,

    rate: f64,
    dt: f64,
    ratio: f64,
    tick: f64,
    m1b: f64,
    m2: f64,
    k1: f64,
    k2: f64,
    kcb: f64,
    r1: f64,
    r2: f64,
    d1b: f64,
    d2: f64,
    lg: f64,
    m1: f64,
    kc: f64,
    d1: f64,
    a_scale: f64,
    f_base: f64,
    qa: f64,
    out_gain: f64,
    center: f64,
    lp_c: [f64; 5],
    lp_c2: [f64; 5],

    c_m1: f64,
    c_m2: f64,
    c_k1: f64,
    c_k2: f64,
    c_kc: f64,
    c_r1: f64,
    c_r2: f64,
}

impl Synth {
    pub fn new(sample_rate: f64, options: &Options) -> Box<Synth> {
        let mut s = Box::new(Synth {
            fs: sample_rate,
            o: *options,
            tract: Tract::new(),
            shapes: [[EMPTY_SHAPE; MAX_VARIANTS]; NUM_VOWELS],
            shape_count: [0; NUM_VOWELS],
            v_cur: [0.0; N],
            v_a0: [0.0; N],
            v_a1: [0.0; N],
            v_t: 1.0,
            v_d: 1.0,
            vowel: VX,
            f1_margin: 1.3,
            has_last_vowel: false,
            last_vowel: VX,
            last_vowel_midi: 0.0,
            a: [0.0; N],
            cw: [0.0; N],
            cq: [0; N],
            th_w: [0.0; N],
            nas_v: 0.0,
            bq: [[0.0; 5]; 3],
            bz: [[0.0; 4]; 3],
            bump: [[0.0; N]; NUM_PLACES],
            cur: [0.0; NUM_PARAMS],
            from: [0.0; NUM_PARAMS],
            to: [0.0; NUM_PARAMS],
            rt: [0.0; NUM_PARAMS],
            rd: [0.0; NUM_PARAMS],
            x1: 0.0,
            x2: 0.0,
            v1: 0.0,
            v2: 0.0,
            q: 1.0,
            corr: 1.0,
            pitch_fb: 0.25,
            jit_t: 0.0,
            jit_s: 0.0,
            shim_t: 0.0,
            shim_s: 0.0,
            xm: 0.0,
            x_prev: 0.0,
            cyc: 0.0,
            f_meas: 0.0,
            f_target: 0.0,
            voiced: 0,
            last_cyc_age: 0.0,
            ug: 0.0,
            ga: 0.0,
            any_c: false,
            b_lim: 1.0,
            b_wait: 0.0,
            b_cut: false,
            b_cap: [0.0; NUM_VOWELS * 2],
            b_last: 0.0,
            b_err: 0.0,
            b_hold: 0.0,
            wide_gain: 1.5,
            fric_gain: 0.075,
            fric_re: 0.0,
            nz_hp: 0.0,
            nz_lp: 0.0,
            nz_lp2: 0.0,
            asp_a: 0.2,
            b_add: 1.2,
            b_noise: 0.006,
            bh: 0.0,
            bl1: 0.0,
            bl2: 0.0,
            am_pk: 0.0,
            b_hp_a: 0.0,
            b_lp_a: 0.0,
            vib_ph: 0.0,
            drift: 0.0,
            drift_t: 0.0,
            flutter: 2.5,
            wander: 0.0,
            w_target: 0.0,
            w_time: 0.0,
            seed: 22222,
            events: [Event::default(); QUEUE_CAPACITY],
            num_events: 0,
            frame: 0,
            step_count: 0,
            acc: 0.0,
            y: [0.0; 4],
            lp_s: [0.0; 4],
            u_prev: 0.0,
            t1: 0.0,
            t2: 0.0,
            presence: 0.0,
            t_a1: 0.0,
            t_a2: 0.0,
            pr_s: 0.0,
            pr_a: 0.0,
            hp0: 0.0,
            hp1: 0.0,
            env: 0.0,
            c_atk: 0.0,
            c_rel: 0.0,
            rate: 0.0,
            dt: 0.0,
            ratio: 0.0,
            tick: 0.0,
            m1b: 0.0,
            m2: 0.0,
            k1: 0.0,
            k2: 0.0,
            kcb: 0.0,
            r1: 0.0,
            r2: 0.0,
            d1b: 0.0,
            d2: 0.0,
            lg: 0.0,
            m1: 0.0,
            kc: 0.0,
            d1: 0.0,
            a_scale: 0.0,
            f_base: 0.0,
            qa: 1.5,
            out_gain: 0.0,
            center: 0.0,
            lp_c: [0.0; 5],
            lp_c2: [0.0; 5],
            c_m1: 0.0,
            c_m2: 0.0,
            c_k1: 0.0,
            c_k2: 0.0,
            c_kc: 0.0,
            c_r1: 0.0,
            c_r2: 0.0,
        });
        s.init();
        s
    }

    fn init(&mut self) {
        self.set_vowel_table(vowel_preset(self.o.vowel_preset));
        self.shapes[VX][0] = Shape { f1: 560.0, s: to_log_area(&build_shape(&REST)) };
        self.shape_count[VX] = 1;
        for (offset, (count, variants)) in EN_VOWELS.iter().enumerate() {
            let vowel = V_IY + offset;
            self.shape_count[vowel] = *count;
            for j in 0..*count {
                self.shapes[vowel][j] = Shape { f1: variants[j].f1, s: to_log_area(&build_shape(&variants[j].p)) };
            }
        }

        self.v_cur = self.shapes[VX][0].s;
        self.v_a0 = self.v_cur;
        self.v_a1 = self.v_cur;

        for i in 0..N {
            let x = i as f64 / (N - 1) as f64;
            self.th_w[i] = if x > 0.08 && x < 0.55 { (PI * (x - 0.08) / 0.47).sin() } else { 0.0 };
        }

        let hw = 0.06 * N as f64;
        for pl in 0..NUM_PLACES {
            let b = &mut self.bump[pl];
            if pl == LAB {
                b[N - 1] = 1.0;
                b[N - 2] = 0.7;
                b[N - 3] = 0.2;
                continue;
            }
            let ci = PLACE_POS[pl] * N as f64;
            let mut mx = 0.0;
            for (i, bi) in b.iter_mut().enumerate() {
                let d = (i as f64 + 0.5 - ci) / hw;
                if d > -1.0 && d < 1.0 {
                    *bi = 0.5 * (1.0 + (PI * d).cos());
                    if *bi > mx {
                        mx = *bi;
                    }
                }
            }
            for bi in b.iter_mut() {
                *bi /= mx;
            }
        }

        self.set(PITCH, 60.0);
        self.set(ABD, 0.05e-4);
        self.set(AIR, 1.0);
        self.set(GAIN, 1.0);

        self.seed = if self.o.seed != 0 { self.o.seed as u32 } else { 22222 };

        self.set_brightness(self.o.brightness);
        self.pr_s = 0.0;
        self.pr_a = 1.0 - (-TAU * 2200.0 / self.fs).exp();
        self.c_atk = 1.0 - (-1.0 / (0.0006 * self.fs)).exp();
        self.c_rel = 1.0 - (-1.0 / (0.15 * self.fs)).exp();
        self.set_body(self.o.tract_length, self.o.fold);
        self.set_tone();
        self.set(BREATH, 0.01e-4 * self.o.breath);
        self.control(true);
    }

    fn set_vowel_table(&mut self, preset: &VowelPreset) {
        for vw in 0..5 {
            self.shape_count[vw] = preset.counts[vw];
            for j in 0..preset.counts[vw] {
                let e = &preset.vowels[vw][j];
                self.shapes[vw][j] = Shape { f1: e.f1, s: to_log_area(&build_shape(&e.p)) };
            }
        }
        self.b_cap = [0.0; NUM_VOWELS * 2];
    }

    pub fn set_vowel_preset(&mut self, index: i32) {
        self.o.vowel_preset = index.clamp(0, NUM_VOWEL_PRESETS - 1);
        self.set_vowel_table(vowel_preset(self.o.vowel_preset));
    }

    pub fn options(&self) -> &Options {
        &self.o
    }

    fn set_tone(&mut self) {
        let fs = self.fs;
        let set_q = |q: &mut [f64; 5], b0: f64, b1: f64, b2: f64, a0: f64, a1: f64, a2: f64| {
            q[0] = b0 / a0;
            q[1] = b1 / a0;
            q[2] = b2 / a0;
            q[3] = a1 / a0;
            q[4] = a2 / a0;
        };
        {
            let g = 10.0f64.powf(self.o.body / 40.0);
            let w = TAU * 350.0 / fs;
            let (sn, cs) = sin_cos_f64(w);
            let al = sn / 2.0 * ((g + 1.0 / g) * (1.0 / 0.8 - 1.0) + 2.0).sqrt();
            let sq = 2.0 * g.sqrt() * al;
            set_q(
                &mut self.bq[0],
                g * ((g + 1.0) - (g - 1.0) * cs + sq),
                2.0 * g * ((g - 1.0) - (g + 1.0) * cs),
                g * ((g + 1.0) - (g - 1.0) * cs - sq),
                (g + 1.0) + (g - 1.0) * cs + sq,
                -2.0 * ((g - 1.0) + (g + 1.0) * cs),
                (g + 1.0) + (g - 1.0) * cs - sq,
            );
        }
        {
            let g = 10.0f64.powf(self.o.ring / 40.0);
            let w = TAU * 3000.0 / fs;
            let (sn, cs) = sin_cos_f64(w);
            let al = sn / (2.0 * 1.0);
            set_q(&mut self.bq[1], 1.0 + al * g, -2.0 * cs, 1.0 - al * g, 1.0 + al / g, -2.0 * cs, 1.0 - al / g);
        }
        {
            let g = 10.0f64.powf(self.o.air / 40.0);
            let w = TAU * 9000.0f64.min(0.4 * fs) / fs;
            let (sn, cs) = sin_cos_f64(w);
            let al = sn / 2.0 * ((g + 1.0 / g) * (1.0 / 0.7 - 1.0) + 2.0).sqrt();
            let sq = 2.0 * g.sqrt() * al;
            set_q(
                &mut self.bq[2],
                g * ((g + 1.0) + (g - 1.0) * cs + sq),
                -2.0 * g * ((g - 1.0) + (g + 1.0) * cs),
                g * ((g + 1.0) + (g - 1.0) * cs - sq),
                (g + 1.0) - (g - 1.0) * cs + sq,
                2.0 * ((g - 1.0) - (g + 1.0) * cs),
                (g + 1.0) - (g - 1.0) * cs - sq,
            );
        }
    }

    fn set_brightness(&mut self, b: f64) {
        let b2 = 2.0f64.min((-0.5f64).max(b));
        let hf1 = 3500.0 * b2.exp2();
        let hf2 = 4000.0 * 3.25f64.powf(b2);
        let presence = 0.0f64.max(0.4 + 0.25 * b2);
        let top = 0.45 * self.fs;
        self.o.brightness = b;
        self.presence = presence;
        self.t_a1 = 1.0 - (-TAU * top.min(hf1) / self.fs).exp();
        self.t_a2 = 1.0 - (-TAU * top.min(hf2) / self.fs).exp();
    }

    #[inline]
    fn rand(&mut self) -> f64 {
        let mut s = self.seed;
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        self.seed = s;
        s as f64 / 2147483648.0 - 1.0
    }

    fn set_body(&mut self, len: f64, s: f64) {
        self.o.tract_length = len;
        self.o.fold = s;
        self.rate = N as f64 * C / len;
        self.dt = 1.0 / self.rate;
        self.ratio = self.rate / self.fs;
        self.tick = CTL as f64 / self.rate;
        self.tract.wall_loss = 1.0 / 0.2f64.max(self.o.resonance);
        self.tract.rad_scale = self.o.resonance;
        self.tract.set_rate(self.rate);
        self.asp_a = 1.0 - (-TAU * 3500.0 / self.rate).exp();
        self.b_hp_a = 1.0 - (-TAU * 1500.0 / self.rate).exp();
        self.b_lp_a = 1.0 - (-TAU * 5000.0 / self.rate).exp();

        self.m1b = 0.125e-3 * s * s * s;
        self.m2 = 0.025e-3 * s * s * s;
        self.k1 = 80.0 * s;
        self.k2 = 8.0 * s;
        self.kcb = 25.0 * s;
        self.r1 = 0.02 * s * s;
        self.r2 = 0.02 * s * s;
        self.d1b = 0.25e-2 * s;
        self.d2 = 0.05e-2 * s;
        self.lg = 1.4e-2 * s;
        self.m1 = self.m1b;
        self.kc = self.kcb;
        self.d1 = self.d1b;
        self.a_scale = s * s;
        self.f_base = 135.0 / s;
        self.qa = 1.5;
        self.out_gain = 0.11 * s.powf(-1.3);
        self.center = 55.0 + 12.0 * (1.0 / s).log2();

        let fc = (0.45 * self.fs).min(16000.0);
        let w = TAU * fc / self.rate;
        let (sn, cs) = sin_cos_f64(w);
        let stage = |q: f64| -> [f64; 5] {
            let al = sn / (2.0 * q);
            let a0 = 1.0 + al;
            [(1.0 - cs) / 2.0 / a0, (1.0 - cs) / a0, (1.0 - cs) / 2.0 / a0, -2.0 * cs / a0, (1.0 - al) / a0]
        };
        self.lp_c = stage(0.5412);
        self.lp_c2 = stage(1.3066);
        self.b_cap = [0.0; NUM_VOWELS * 2];
    }

    pub fn set_option(&mut self, key: Key, value: f64) {
        match key {
            Key::TractLength => self.set_body(value, self.o.fold),
            Key::Fold => self.set_body(self.o.tract_length, value),
            Key::Brightness => self.set_brightness(value),
            Key::Body => {
                self.o.body = value;
                self.set_tone();
            }
            Key::Ring => {
                self.o.ring = value;
                self.set_tone();
            }
            Key::Air => {
                self.o.air = value;
                self.set_tone();
            }
            Key::RegisterMix => {
                self.o.register_mix = value;
                self.set_body(self.o.tract_length, self.o.fold);
            }
            Key::Resonance => {
                self.o.resonance = value;
                self.tract.wall_loss = 1.0 / 0.2f64.max(value);
                self.tract.rad_scale = value;
                self.tract.set_rate(self.rate);
            }
            Key::Clarity => {
                self.o.clarity = value;
                if self.has_last_vowel {
                    self.set_vowel(self.last_vowel, 0.08, self.last_vowel_midi);
                }
            }
            Key::Breath => {
                self.o.breath = value;
                self.ramp(BREATH, 0.01e-4 * value, 0.1);
            }
            Key::Vibrato => self.o.vibrato = value,
            Key::VibratoRate => self.o.vibrato_rate = value,
            Key::Drift => self.o.drift = value,
            Key::Volume => self.o.volume = value,
            Key::Throat => self.o.throat = value,
            Key::Nasal => self.o.nasal = value,
            Key::Press => self.o.press = value,
            Key::Twang => self.o.twang = value,
            Key::Pharynx => {
                self.o.pharynx = value;
                if self.has_last_vowel {
                    self.set_vowel(self.last_vowel, 0.08, self.last_vowel_midi);
                }
            }
            Key::Jitter => self.o.jitter = value,
            Key::Shimmer => self.o.shimmer = value,
        }
    }

    //==========================================================================
    pub fn set(&mut self, p: usize, v: f64) {
        self.cur[p] = v;
        self.from[p] = v;
        self.to[p] = v;
        self.rt[p] = 0.0;
        self.rd[p] = 0.0;
    }

    pub fn ramp(&mut self, p: usize, v: f64, d: f64) {
        if !(d > 0.0) {
            self.set(p, v);
            return;
        }
        self.from[p] = self.cur[p];
        self.to[p] = v;
        self.rt[p] = 0.0;
        self.rd[p] = d;
    }

    pub fn get(&self, p: usize) -> f64 {
        self.cur[p]
    }

    pub fn set_vowel(&mut self, vw: usize, d: f64, midi: f64) {
        let count = self.shape_count[vw];
        if count == 0 {
            return;
        }
        self.has_last_vowel = true;
        self.last_vowel = vw;
        self.last_vowel_midi = midi;
        self.vowel = vw;
        self.v_a0 = self.v_cur;
        self.v_t = 0.0;
        self.v_d = 1e-4f64.max(if !same(d, 0.0) && !d.is_nan() { d } else { 0.06 });

        let sc = 0.17 / self.o.tract_length;
        let need = if !same(midi, 0.0) { self.f1_margin * 440.0 * ((midi - 69.0) / 12.0).exp2() / sc } else { 0.0 };
        let vs = &self.shapes[vw];
        let out = &mut self.v_a1;

        if count == 1 || need <= vs[0].f1 {
            *out = vs[0].s;
        } else {
            let mut j = 0usize;
            while j + 2 < count && need > vs[j + 1].f1 {
                j += 1;
            }
            let t = 1.0f64.min(0.0f64.max((need - vs[j].f1) / (vs[j + 1].f1 - vs[j].f1)));
            let a = &vs[j].s;
            let b = &vs[j + 1].s;
            for i in 0..N {
                out[i] = a[i] + (b[i] - a[i]) * t;
            }
        }

        let cl = self.o.clarity;
        if vw != VX && !same(cl, 1.0) {
            let x = &self.shapes[VX][0].s;
            let lo = 0.12e-4f64.ln();
            let hi = 9e-4f64.ln();
            for i in 0..N {
                out[i] = hi.min(lo.max(x[i] + (out[i] - x[i]) * cl));
            }
        }

        remap_pharynx(out, self.o.pharynx);
    }

    pub fn constrict(&mut self, place: usize, area: f64, d: f64) {
        self.set(C_LAB + place, area);
        self.ramp(G_LAB + place, 1.0, d);
    }

    pub fn release(&mut self, place: usize, d: f64) {
        self.ramp(G_LAB + place, 0.0, d);
    }

    /// Queues events at their own times plus `offset`, in time order and
    /// after any already queued at the same time; what does not fit is dropped.
    pub fn schedule(&mut self, list: &[Event], offset: f64) {
        for e in list {
            if self.num_events >= QUEUE_CAPACITY {
                return;
            }
            let mut ev = *e;
            ev.t += offset;
            let mut i = self.num_events;
            while i > 0 && self.events[i - 1].t > ev.t {
                i -= 1;
            }
            self.events.copy_within(i..self.num_events, i + 1);
            self.events[i] = ev;
            self.num_events += 1;
        }
    }

    pub fn clear(&mut self) {
        self.num_events = 0;
    }

    pub fn silence(&mut self) {
        self.clear();
        self.ramp(PS, 0.0, 0.15);
        self.ramp(VIB, 0.0, 0.1);
        self.ramp(AIR, 1.0, 0.05);
        self.ramp(GAIN, 1.0, 0.3);
        self.ramp(VELUM, 0.0, 0.05);
        self.ramp(ABD, 0.05e-4, 0.05);
        for p in 0..NUM_PLACES {
            self.release(p, 0.05);
        }
    }

    fn apply(&mut self, ev: &Event) {
        let target = ev.target as usize;
        match ev.kind {
            KIND_RAMP if target < NUM_PARAMS => self.ramp(target, ev.value, ev.duration),
            KIND_VOWEL if target < NUM_VOWELS => self.set_vowel(target, ev.duration, ev.value),
            KIND_CLOSE if target < NUM_PLACES => self.constrict(target, ev.value, ev.duration),
            KIND_OPEN if target < NUM_PLACES => self.release(target, ev.duration),
            _ => {}
        }
    }

    pub fn time(&self) -> f64 {
        self.frame as f64 / self.fs
    }

    pub fn center(&self) -> f64 {
        self.center
    }

    pub fn is_voiced(&self) -> bool {
        self.voiced != 0
    }

    pub fn measured_hz(&self) -> f64 {
        self.f_meas
    }

    pub fn num_queued(&self) -> usize {
        self.num_events
    }

    //==========================================================================
    fn control(&mut self, init: bool) {
        let now = self.time();
        {
            let mut applied = 0usize;
            while applied < self.num_events && self.events[applied].t <= now {
                let ev = self.events[applied];
                self.apply(&ev);
                applied += 1;
            }
            if applied > 0 {
                self.events.copy_within(applied..self.num_events, 0);
                self.num_events -= applied;
            }
        }

        for p in 0..NUM_PARAMS {
            if self.rt[p] < self.rd[p] {
                self.rt[p] += self.tick;
                let mut s = self.rt[p] / self.rd[p];
                if s > 1.0 {
                    s = 1.0;
                }
                // A drawn curve comes as many short moves: straight, or each
                // would stop at its end.
                if p != BEND {
                    s = smooth(s);
                }
                self.cur[p] = self.from[p] + (self.to[p] - self.from[p]) * s;
            }
        }

        if self.v_t < self.v_d {
            self.v_t += self.tick;
            let mut s = self.v_t / self.v_d;
            if s > 1.0 {
                s = 1.0;
            }
            s = s * s * (3.0 - 2.0 * s);
            for i in 0..N {
                self.v_cur[i] = self.v_a0[i] + (self.v_a1[i] - self.v_a0[i]) * s;
            }
        }

        let th = self.o.throat;
        let tw = 1.0 - 0.65 * 1.0f64.min(0.0f64.max(self.o.twang));

        for i in 0..N {
            self.a[i] = self.v_cur[i].exp()
                * if same(th, 1.0) || same(self.th_w[i], 0.0) { 1.0 } else { th.powf(self.th_w[i]) };
        }

        if !same(tw, 1.0) {
            for i in 1..7 {
                self.a[i] *= tw.powf(if i < 5 { 1.0 } else { (7 - i) as f64 / 3.0 });
            }
        }

        let mut any_constriction = false;
        self.cw = [0.0; N];

        for q in 0..NUM_PLACES {
            let g = self.cur[G_LAB + q];
            if g <= 0.0 {
                continue;
            }
            if q != LAT {
                any_constriction = true;
            }
            let c = self.cur[C_LAB + q];
            let b = &self.bump[q];
            for i in 0..N {
                if b[i] * g > self.cw[i] {
                    self.cw[i] = b[i] * g;
                    self.cq[i] = q as u8;
                }
            }
            for i in 0..N {
                if b[i] > 0.0 {
                    let s = b[i] * g;
                    self.a[i] = self.a[i] * (1.0 - s) + c * s;
                }
            }
        }

        self.any_c = any_constriction;

        for i in 0..N {
            if self.a[i] < 1e-9 {
                self.a[i] = 1e-9;
            }
        }

        let vn = if self.vowel < 5 {
            self.o.vowel_nasal[self.vowel]
        } else if self.vowel == VX {
            1.0
        } else {
            0.2
        };
        let target = if self.any_c || self.voiced == 0 { 0.0 } else { self.o.nasal * vn * 0.25e-4 };
        let k = if init {
            1.0
        } else if self.voiced != 0 && !self.any_c {
            0.002
        } else {
            0.15
        };
        self.nas_v += (target - self.nas_v) * k;
        let areas = self.a;
        self.tract.set_areas(&areas, self.cur[VELUM].max(self.nas_v), if init { 0 } else { CTL });

        if init {
            return;
        }

        let mut im: i32 = -1;
        let mut am = 1.0;
        for i in 5..N {
            if self.cw[i] > 0.0 && (im < 0 || self.a[i] < am) {
                am = self.a[i];
                im = i as i32;
            }
        }

        let mut amp = 0.0;

        if im >= 0 && am < 0.3e-4 {
            let imu = im as usize;
            let mut fc = 1.0f64.min(self.cw[imu] / 0.5);
            fc = fc * fc * (3.0 - 2.0 * fc);
            let jc = if imu < N - 1 { imu + 1 } else { imu };

            if jc == NOSE_START && self.tract.tn > 0.0 {
                self.tract.jc = -1;
            } else {
                let z1 = RHO * C / self.a[jc - 1];
                let z2 = RHO * C / self.a[jc];
                if self.tract.jc != jc as i32 {
                    if self.tract.jc < 0 {
                        self.tract.j_vs = 0.0;
                    }
                    self.tract.j_ramp = 0.0;
                    self.tract.j_ramp_step = 1.0 / (0.0015 * self.rate);
                    self.tract.jc = jc as i32;
                    self.tract.j_am = am;
                    self.tract.j_z1 = z1;
                    self.tract.j_z2 = z2;
                    self.tract.j_mul_a = 1.0;
                    self.tract.j_mul_z1 = 1.0;
                    self.tract.j_mul_z2 = 1.0;
                    self.tract.j_w = fc;
                    self.tract.j_w_step = 0.0;
                } else {
                    self.tract.j_mul_a = (am / self.tract.j_am).powf(1.0 / CTL as f64);
                    self.tract.j_mul_z1 = (z1 / self.tract.j_z1).powf(1.0 / CTL as f64);
                    self.tract.j_mul_z2 = (z2 / self.tract.j_z2).powf(1.0 / CTL as f64);
                    self.tract.j_w_step = (fc - self.tract.j_w) / CTL as f64;
                }
            }

            let v = self.tract.j_vs.min(60.0);
            let d = (4.0 * am / PI).sqrt();
            let re = v * d / NU;
            self.fric_re = re;

            if re > 1700.0 && self.cw[imu] > 0.25 {
                let nz = &NOISE_OF[self.cq[imu] as usize];
                amp = self.fric_gain * nz[0] * RHO * v * v * (1.0 - 1700.0 * 1700.0 / (re * re)) * 1.0f64.min(am / 0.05e-4)
                    * 1.0f64.min((self.cw[imu] - 0.25) * 4.0);
                self.tract.set_noise_cut(nz[1], nz[2]);
            }

            self.tract.fric_pos = (N - 1).min(imu + 1);
        } else {
            self.fric_re = 0.0;
            self.tract.jc = -1;
        }

        self.tract.fric_amp += (amp - self.tract.fric_amp) * 0.15;

        let br = self.cur[BREATH];
        let ck = br * self.a_scale;

        if (br - self.b_last).abs() > 0.002e-4 {
            self.b_last = br;
            self.b_cap = [0.0; NUM_VOWELS * 2];
        }

        if ck > 0.02e-4 {
            let floor_value = 0.01e-4 / ck;
            let narrow = self.vowel == VI || self.vowel == VU || self.vowel == VO;
            let high = self.f_target > 2.6 * self.f_base;
            let vw = self.vowel * 2 + if high { 1 } else { 0 };
            let want = self.cur[PS] > 500.0 && self.cur[ABD] < 0.08e-4 && !self.any_c;
            let ce = if self.voiced != 0 { 300.0f64.min((1200.0 * (self.f_meas / self.f_target).log2()).abs()) } else { 0.0 };
            self.b_err += (ce - self.b_err) * self.tick / 0.03;

            if self.voiced == 0 || self.rt[PITCH] < self.rd[PITCH] || self.rt[BEND] < self.rd[BEND] {
                self.b_hold = 0.09;
            } else if self.b_hold > 0.0 {
                self.b_hold -= self.tick;
            }

            let strain = want && self.voiced != 0 && self.b_hold <= 0.0 && self.b_err > 60.0;
            let mut capv = if !same(self.b_cap[vw], 0.0) {
                self.b_cap[vw]
            } else if narrow {
                1.0f64.min((if high { 0.015e-4 } else { 0.03e-4 }) / ck)
            } else {
                1.0
            };

            if (want && self.voiced == 0) || strain {
                self.b_wait += self.tick;
                if self.b_wait > (if strain { 0.05 } else { 0.04 }) {
                    self.b_lim = floor_value.max(self.b_lim - self.tick / 0.06);
                    self.b_cut = true;
                }
            } else {
                self.b_wait = 0.0;
                if self.voiced != 0 && self.b_cut {
                    self.b_cut = false;
                    capv = floor_value.max(self.b_lim * 0.8);
                    self.b_cap[vw] = capv;
                }
            }

            if !self.b_cut {
                self.b_lim = if self.b_lim < capv {
                    capv.min(self.b_lim + self.tick / 0.5)
                } else {
                    capv.max(self.b_lim - self.tick / 0.03)
                };
            }
        } else {
            self.b_lim = 1.0;
            self.b_cut = false;
            self.b_wait = 0.0;
        }

        self.vib_ph += TAU * self.o.vibrato_rate * (1.0 + 0.04 * (self.vib_ph * 0.13).sin()) * self.tick;
        if self.vib_ph > 2e4 {
            self.vib_ph -= TAU * 1000.0;
        }

        let r = self.rand();
        self.drift_t += (r - self.drift_t) * 0.004;
        self.drift += (self.drift_t - self.drift) * 0.02;

        self.w_time -= self.tick;
        if self.w_time <= 0.0 {
            self.w_target = self.rand();
            self.w_time = 0.3 + 0.25 * (self.rand() + 1.0);
        }

        self.wander += (self.w_target - self.wander) * self.tick / 0.25;

        let cents = self.cur[VIB] * self.o.vibrato * self.vib_ph.sin()
            + self.o.drift * (10.0 * self.wander + self.flutter * 40.0 * self.drift);
        let pitch = self.cur[PITCH] + self.cur[BEND];
        self.f_target = 440.0 * ((pitch + cents / 100.0 - 69.0) / 12.0).exp2();
        let ft = self.f_target;

        self.jit_s += (self.jit_t - self.jit_s) * 1.0f64.min(self.tick / 0.0006);
        self.shim_s += (self.shim_t - self.shim_s) * 1.0f64.min(self.tick / 0.0006);

        let rk = 1.0f64.min(0.0f64.max((pitch - 60.0) / 7.0));
        let r = 0.8 * 1.0f64.min(0.0f64.max(self.o.register_mix)) * rk * rk * (3.0 - 2.0 * rk);
        self.m1 = self.m1b * (1.0 - 0.45 * r);
        self.kc = self.kcb * (1.0 + 1.5 * r);
        self.d1 = self.d1b * (1.0 - 0.5 * r);

        self.q = ft * (1.0 + self.jit_s) / self.f_base * self.corr;
        let q = self.q;

        let qm = q.powf(self.qa);
        let qk = q * q / qm;
        let qr = q / qm;
        self.c_m1 = self.dt * qm / self.m1;
        self.c_m2 = self.dt * qm / self.m2;
        let pk = 1.0 + 0.6 * self.o.press;
        self.c_k1 = self.k1 * qk;
        self.c_k2 = self.k2 * qk;
        self.c_kc = self.kc * qk * 0.3f64.max(pk);
        self.c_r1 = self.r1 * qr;
        self.c_r2 = self.r2 * qr;

        self.last_cyc_age += self.tick;
        if self.last_cyc_age > 0.03 {
            self.voiced = 0;
        }
    }

    /// Writes `out.len()` samples (mono, overwriting).
    pub fn process(&mut self, out: &mut [f32]) {
        let c = self.lp_c;
        let ld1 = self.lg * self.d1;
        let ld2 = self.lg * self.d2;
        let two_l = 2.0 * self.lg;
        let dtl = self.dt;
        let rt0 = self.rate;
        let mut xx1 = self.x1;
        let mut xx2 = self.x2;
        let mut vv1 = self.v1;
        let mut vv2 = self.v2;

        for o in out.iter_mut() {
            self.acc += self.ratio;

            while self.acc >= 1.0 {
                self.acc -= 1.0;

                if self.step_count == 0 {
                    // control() reads the masses' positions through
                    // nothing but its own state, so the locals stay as
                    // they are across it (as in the C++).
                    self.control(false);
                }
                self.step_count += 1;
                if self.step_count >= CTL {
                    self.step_count = 0;
                }

                let pr = self.o.press;
                let ab = self.cur[ABD];
                let psv = self.cur[PS] * (1.0 + 0.18 * pr) * (1.0 + self.shim_s);
                let chink = self.cur[BREATH] * self.a_scale * self.b_lim * (if pr > 0.0 { 1.0 - 0.85 * pr } else { 1.0 - 2.0 * pr });
                let a0 = if ab < 0.1e-4 {
                    (ab - pr * (if pr > 0.0 { 0.035e-4 } else { 0.05e-4 })) * self.a_scale - self.b_add * chink
                } else {
                    ab * self.a_scale
                };

                let a1 = a0 + two_l * xx1;
                let a2 = a0 + two_l * xx2;
                let amin = if a1 < a2 { a1 } else { a2 };
                let af = (if amin > 0.0 { amin } else { 0.0 }) + chink;
                let l0 = self.tract.l[0];
                let z0 = self.tract.z0;
                let d = psv - 2.0 * l0;
                let a_d = if d < 0.0 { -d } else { d };
                let mut u = 0.0;

                if af > 1e-10 {
                    let qq = RHO / (2.0 * af * af);
                    u = 2.0 * a_d / (z0 + (z0 * z0 + 4.0 * qq * a_d).sqrt());
                    if d < 0.0 {
                        u = -u;
                    }
                }

                let psup = 2.0 * l0 + z0 * u;
                let d_p = psv - psup;
                let mut p1 = 0.0;
                let mut p2 = 0.0;

                if a1 > 0.0 {
                    if amin > 0.0 {
                        let r = amin / a1;
                        p1 = psv - d_p * r * r;
                    } else {
                        p1 = psv;
                    }
                }
                if a2 > 0.0 {
                    p2 = psup;
                }

                let mut f1 = ld1 * p1 - self.c_k1 * xx1 - self.c_r1 * vv1 - self.c_kc * (xx1 - xx2);
                let mut f2 = ld2 * p2 - self.c_k2 * xx2 - self.c_r2 * vv2 - self.c_kc * (xx2 - xx1);

                if a1 < 0.0 {
                    f1 -= 3.0 * self.c_k1 * (a1 / two_l);
                }
                if a2 < 0.0 {
                    f2 -= 3.0 * self.c_k2 * (a2 / two_l);
                }

                vv1 += self.c_m1 * f1;
                xx1 += dtl * vv1;
                vv2 += self.c_m2 * f2;
                xx2 += dtl * vv2;

                self.xm += (xx1 - self.xm) * 0.0004;
                let xc = xx1 - self.xm;
                self.cyc += 1.0;

                if xc > 0.0 && self.x_prev <= 0.0 {
                    let t = self.cyc - xc / (xc - self.x_prev);
                    self.cyc = xc / (xc - self.x_prev);
                    let fm = rt0 / t;
                    let ftv = self.f_target;

                    if fm > ftv * 0.6 && fm < ftv * 1.6 && psv > 100.0 {
                        self.f_meas = fm;
                        self.voiced = 1;
                        self.last_cyc_age = 0.0;

                        let ga = self.rand();
                        let gb = self.rand();
                        let gc = self.rand();
                        self.jit_t = 0.02 * self.o.jitter * ((ga + gb + gc) / 1.73);
                        let sa = self.rand();
                        let sb = self.rand();
                        let sc = self.rand();
                        self.shim_t = 0.03 * self.o.shimmer * ((sa + sb + sc) / 1.73);

                        if (!self.any_c || self.cur[VELUM] > 0.3e-4) && self.cur[ABD] < 0.08e-4 {
                            let cr = self.corr * (self.pitch_fb * (ftv / fm).ln()).exp();
                            self.corr = if cr < 0.5 {
                                0.5
                            } else if cr > 2.5 {
                                2.5
                            } else {
                                cr
                            };
                        }
                    }
                }

                self.x_prev = xc;

                let w = self.rand();
                self.nz_hp += (w - self.nz_hp) * 0.05;
                self.nz_lp += (w - self.nz_hp - self.nz_lp) * self.asp_a;
                self.nz_lp2 += (self.nz_lp - self.nz_lp2) * self.asp_a;
                let nz = self.nz_lp2 * 9.0;
                let jet = if d_p < 0.0 { -d_p } else { d_p };
                let asp_gain = 0.012 * (0.5 + 0.5 * self.o.breath);
                let wide = if self.cur[ABD] > 0.36e-4 {
                    1.0 + self.wide_gain * (self.cur[ABD] - 0.36e-4) / 0.1e-4
                } else {
                    1.0
                };
                let bs = asp_gain / 0.012;
                let airv = 1.0 + (self.cur[AIR] - 1.0) / (bs * bs * bs);
                let mut pn = nz * asp_gain * wide * airv * jet * (if af < 0.3e-4 { af / 0.1e-4 } else { 3.0 }).sqrt();

                if chink > 0.0 {
                    let w2 = self.rand();
                    self.bh += (w2 - self.bh) * self.b_hp_a;
                    self.bl1 += (w2 - self.bh - self.bl1) * self.b_lp_a;
                    self.bl2 += (self.bl1 - self.bl2) * self.b_lp_a;
                    let om = if amin > 0.0 { amin } else { 0.0 };
                    self.am_pk = if om > self.am_pk { om } else { self.am_pk * 0.9997 };
                    let md = 0.3 + 0.7 * (if self.am_pk > 1e-12 { om / self.am_pk } else { 0.0 });
                    pn += self.bl2 * self.b_noise * jet * (chink / 0.01e-4).sqrt() * md * airv;
                }

                let rnd = self.rand();
                let uo = self.tract.step(z0 * u + pn, rnd);
                let vv = (uo - self.u_prev) * rt0;
                self.u_prev = uo;
                self.ug = u;
                self.ga = af;
                let lo = c[0] * vv + self.lp_s[0];
                self.lp_s[0] = c[1] * vv - c[3] * lo + self.lp_s[1];
                self.lp_s[1] = c[2] * vv - c[4] * lo;
                let e = self.lp_c2;
                let lo2 = e[0] * lo + self.lp_s[2];
                self.lp_s[2] = e[1] * lo - e[3] * lo2 + self.lp_s[3];
                self.lp_s[3] = e[2] * lo - e[4] * lo2;
                self.y[0] = self.y[1];
                self.y[1] = self.y[2];
                self.y[2] = self.y[3];
                self.y[3] = lo2;
            }

            let f = self.acc;
            let ya = self.y[0];
            let yb = self.y[1];
            let yc = self.y[2];
            let yd = self.y[3];
            let mut smp = (yb + 0.5 * f * (yc - ya + f * (2.0 * ya - 5.0 * yb + 4.0 * yc - yd + f * (3.0 * (yb - yc) + yd - ya))))
                * self.out_gain;

            self.t1 += (smp - self.t1) * self.t_a1;
            self.t2 += (self.t1 - self.t2) * self.t_a2;
            smp = self.t2 * 1.5;
            self.pr_s += (smp - self.pr_s) * self.pr_a;
            smp += self.presence * (smp - self.pr_s);

            for k in 0..3 {
                let q = self.bq[k];
                let z = &mut self.bz[k];
                let yy = q[0] * smp + q[1] * z[0] + q[2] * z[1] - q[3] * z[2] - q[4] * z[3];
                z[1] = z[0];
                z[0] = smp;
                z[3] = z[2];
                z[2] = yy;
                smp = yy;
            }

            let h = smp - self.hp0 + 0.997 * self.hp1;
            self.hp0 = smp;
            self.hp1 = h;
            smp = h;

            let ab = if smp < 0.0 { -smp } else { smp };
            self.env += (ab - self.env) * (if ab > self.env { self.c_atk } else { self.c_rel });

            if self.env > 0.06 {
                smp *= (0.06 / self.env).powf(0.55);
            }

            smp *= 1.55 * self.o.volume / 0.8 * self.cur[GAIN];
            let ao = if smp < 0.0 { -smp } else { smp };

            if ao > 0.7 {
                smp = (if smp < 0.0 { -1.0 } else { 1.0 }) * (0.7 + 0.3 * ((ao - 0.7) / 0.3).tanh());
            }

            *o = smp as f32;
            self.frame += 1;
        }

        self.x1 = xx1;
        self.x2 = xx2;
        self.v1 = vv1;
        self.v2 = vv2;
    }
}

fn vowel_preset(index: i32) -> &'static VowelPreset {
    &PRESETS[index.clamp(0, NUM_VOWEL_PRESETS - 1) as usize]
}
