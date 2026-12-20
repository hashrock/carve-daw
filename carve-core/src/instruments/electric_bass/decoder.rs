//! The Electric Bass's sound engine: carve-daw's src/plugins/BassDecoder.cpp,
//! ported line for line (itself a port of the web-bass prototype's
//! bass-decoder.js). A note is
//!
//!   harmonics   the string's partials, each with its own envelope (24 points
//!               in time, dB), plus a second, exactly harmonic comb -- the
//!               fret buzz -- with envelopes of its own;
//!   transient   the first few periods of the recording that the partials do
//!               not account for, kept as PCM.
//!
//! Fourteen pitches by four dynamics were analysed; every note in between is
//! interpolated from its neighbours (in dB, partial by partial), which is why
//! the kit is 400KB rather than a sample library.
//!
//! Real-time use: `Spec::reserve` and `Voice::reserve` once, off the audio
//! thread. After that `make_spec`, `Voice::start` and `Voice::render`
//! allocate nothing. The arithmetic is the C++'s, in the same order and the
//! same precision (the C++ is built without fused multiply-add).

use serde_json::Value;

use crate::effects::{jlimit, jmax, jmin};
use crate::libm::sin_cos_f64;

pub const MAX_STRING_PARTIALS: usize = 512;
pub const MAX_BUZZ_PARTIALS: usize = 512;

const SILENT_DB: f64 = -300.0;
const LN10_OVER_20: f64 = std::f64::consts::LN_10 / 20.0;
const PI: f64 = std::f64::consts::PI;
const TWO_PI: f64 = 2.0 * PI;

/// Math.round, as the prototype (and the C++) rounds.
#[inline]
fn js_round(x: f64) -> f64 {
    (x + 0.5).floor()
}

/// A run of RBJ peaking filters over the transient, an octave wide each.
/// Minimum phase, so nothing smears ahead of the attack.
fn apply_attack_eq(y: &mut [f32], gains: &[f64], fc: &[f64], q: f64, amount: f64, fs: f64) {
    for c in 0..gains.len().min(fc.len()) {
        let g = gains[c] * amount;
        if g.abs() < 0.05 || fc[c] >= 0.49 * fs {
            continue;
        }
        let a = 10.0f64.powf(g / 40.0);
        let w0 = TWO_PI * fc[c] / fs;
        // A sin and a cos of the same value: one sincos, as clang makes it.
        let (sin_w0, cw) = sin_cos_f64(w0);
        let al = sin_w0 / (2.0 * q);
        let a0 = 1.0 + al / a;
        let b0 = (1.0 + al * a) / a0;
        let b1 = -2.0 * cw / a0;
        let b2 = (1.0 - al * a) / a0;
        let a1 = -2.0 * cw / a0;
        let a2 = (1.0 - al / a) / a0;

        let (mut x1, mut x2, mut y1, mut y2) = (0.0f64, 0.0f64, 0.0f64, 0.0f64);
        for sample in y.iter_mut() {
            let x = *sample as f64;
            let o = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = o;
            *sample = o as f32;
        }
    }
}

/// One analysed note. The quantised rows are offsets into `Kit::data`.
#[derive(Debug, Clone, Default)]
pub struct Note {
    pub pitch_index: i32,
    pub layer_index: i32,
    pub ref_: i32,
    pub midi: f64,
    pub f0: f64,
    pub b: f64,
    pub top: f64,
    pub ta: f64,
    pub tscale: f64,
    pub fbr: f64,
    pub k: i32,
    pub kb: i32,
    pub hb0: i32,
    pub tpos: i32,
    env_q: usize,   // K x J, u8
    ph_q: usize,    // K, u8
    dev_q: usize,   // K, i8
    pitch_q: usize, // P, i8
    env_bq: Vec<u8>, // Kb x J (expanded from the stored rows)
    ph_bq: Vec<u8>,  // Kb
    pub teq: Vec<f64>,
}

/// The analysis: the header's numbers, the transients and every note.
#[derive(Debug, Default)]
pub struct Kit {
    pub fs: f64,
    pub t_end: f64,
    pub gamma: f64,
    pub env_step: f64,
    pub cent_step: f64,
    pub dev_div: f64,
    pub merge: f64,
    pub j: i32,
    pub p: i32,
    pub block: i32,
    pub teq_fc: Vec<f64>,
    pub teq_q: f64,
    pub midi: Vec<i32>,
    pub num_layers: i32,
    pub tstream: Vec<f32>,
    pub grid: Vec<f64>,
    pub pgrid: Vec<f64>,
    pub notes: Vec<Note>,
    /// [pitch index][layer index] -> an index into `notes`.
    pub at: Vec<Vec<usize>>,
    data: Vec<u8>,
    pub max_transient_samples: i32,
}

/// juce::var's `(double)` of a JSON value: a number as it is, a bool as 0/1,
/// anything else 0.
fn as_f64(v: &Value) -> f64 {
    match v {
        Value::Number(n) => n.as_f64().unwrap_or(0.0),
        Value::Bool(b) => f64::from(u8::from(*b)),
        _ => 0.0,
    }
}

/// juce::var's `(int)`: an integer as it is, a double truncated.
fn as_i32(v: &Value) -> i32 {
    match v {
        Value::Number(n) => match n.as_i64() {
            Some(i) => i as i32,
            None => n.as_f64().unwrap_or(0.0) as i32,
        },
        Value::Bool(b) => i32::from(*b),
        _ => 0,
    }
}

/// The header's `num (v, fallback)`: the fallback where the value is absent.
fn num(v: Option<&Value>, fallback: f64) -> f64 {
    match v {
        None | Some(Value::Null) => fallback,
        Some(v) => as_f64(v),
    }
}

fn field<'a>(v: &'a Value, key: &str) -> &'a Value {
    v.get(key).unwrap_or(&Value::Null)
}

impl Kit {
    /// None if the bytes are not a BAS1 kit this reads.
    pub fn parse(bytes: &[u8]) -> Option<Kit> {
        let size = bytes.len();
        if size < 8 || &bytes[..4] != b"BAS1" {
            return None;
        }
        let hlen = u32::from_le_bytes([bytes[4], bytes[5], bytes[6], bytes[7]]) as usize;
        if 8 + hlen > size {
            return None;
        }

        let header: Value = serde_json::from_slice(&bytes[8..8 + hlen]).ok()?;
        if !header.is_object() {
            return None;
        }
        let base = 8 + hlen;
        let u8s = bytes;

        let mut kit = Kit {
            fs: num(header.get("fs"), 44100.0),
            t_end: num(header.get("tEnd"), 6.0),
            j: num(header.get("J"), 24.0) as i32,
            gamma: num(header.get("gamma"), 2.2),
            p: num(header.get("P"), 12.0) as i32,
            env_step: num(header.get("envStep"), 0.4),
            cent_step: num(header.get("centStep"), 0.5),
            block: num(header.get("block"), 64.0) as i32,
            dev_div: num(header.get("devDiv"), 256.0),
            merge: num(header.get("merge"), 0.12),
            teq_q: 1.41,
            num_layers: 4,
            ..Kit::default()
        };

        if let Some(teq) = header.get("teq").filter(|t| t.is_object()) {
            if let Some(fc) = teq.get("fc").and_then(Value::as_array) {
                kit.teq_fc.extend(fc.iter().map(as_f64));
            }
            kit.teq_q = num(teq.get("q"), 1.41);
        }
        if let Some(m) = header.get("midi").and_then(Value::as_array) {
            kit.midi.extend(m.iter().map(as_i32));
        }
        if let Some(layers) = header.get("layers").and_then(Value::as_array) {
            kit.num_layers = layers.len() as i32;
        }

        let (jj, pp) = (kit.j, kit.p);
        if kit.midi.is_empty() || kit.num_layers < 1 || jj < 2 || pp < 2 {
            return None;
        }

        // Transients: one int16 stream, little-endian.
        {
            let tpcm = field(&header, "tpcm");
            let off = as_i32(field(tpcm, "off")) as usize;
            let count = as_i32(field(tpcm, "n")) as usize;
            if base + off + count * 2 > size {
                return None;
            }
            kit.tstream = (0..count)
                .map(|i| {
                    let at = base + off + 2 * i;
                    i16::from_le_bytes([u8s[at], u8s[at + 1]]) as f32
                })
                .collect();
        }

        kit.grid = (0..jj).map(|j| kit.t_end * (j as f64 / (jj - 1) as f64).powf(kit.gamma)).collect();
        kit.pgrid = (0..pp).map(|j| kit.t_end * (j as f64 / (pp - 1) as f64).powf(2.5)).collect();

        // Which time points the buzz rows were stored at.
        let buzz_j: Vec<i32> = match header.get("buzzJ").and_then(Value::as_array) {
            Some(bj) => bj.iter().map(as_i32).collect(),
            None => (0..jj).collect(),
        };

        let notes = header.get("notes").and_then(Value::as_array)?;
        kit.notes = Vec::with_capacity(notes.len());

        for (i, v) in notes.iter().enumerate() {
            let mut n = Note {
                pitch_index: as_i32(field(v, "pi")),
                layer_index: as_i32(field(v, "li")),
                ref_: num(v.get("ref"), i as f64) as i32,
                midi: as_f64(field(v, "midi")),
                f0: as_f64(field(v, "f0")),
                b: as_f64(field(v, "B")),
                k: as_i32(field(v, "K")),
                top: as_f64(field(v, "top")),
                ta: as_f64(field(v, "ta")),
                tpos: as_i32(field(v, "tpos")),
                tscale: as_f64(field(v, "tscale")),
                kb: num(v.get("Kb"), 0.0) as i32,
                hb0: num(v.get("hb0"), 0.0) as i32,
                fbr: num(v.get("fbr"), 1.0),
                ..Note::default()
            };
            if n.fbr == 0.0 {
                n.fbr = 1.0;
            }
            n.k = jmin(n.k, MAX_STRING_PARTIALS as i32);

            let env = as_i32(field(v, "env")) as usize;
            let ph = as_i32(field(v, "ph")) as usize;
            let dev = as_i32(field(v, "dev")) as usize;
            let pitch = as_i32(field(v, "pitch")) as usize;
            let (k, j_us, p_us) = (n.k as usize, jj as usize, pp as usize);
            if base + env + k * j_us > size || base + ph + k > size || base + dev + k > size || base + pitch + p_us > size {
                return None;
            }
            n.env_q = base + env;
            n.ph_q = base + ph;
            n.dev_q = base + dev;
            n.pitch_q = base + pitch;

            if let Some(teq) = v.get("teq").and_then(Value::as_array) {
                n.teq.extend(teq.iter().map(as_f64));
            }

            // The buzz: only the rows that exist are stored, at the buzzJ time
            // points. Spread them back out to Kb rows of J points (dB-linear in
            // between, silent if either side is).
            n.kb = jmin(n.kb, MAX_BUZZ_PARTIALS as i32);
            n.env_bq = vec![0; n.kb.max(0) as usize * j_us];
            n.ph_bq = vec![0; n.kb.max(0) as usize];

            if n.kb > 0 {
                let bmask = as_i32(field(v, "bmask")) as usize;
                let env_b = as_i32(field(v, "envB")) as usize;
                let ph_b = as_i32(field(v, "phB")) as usize;
                let jb = buzz_j.len();
                let mut c = 0usize;

                for r in 0..n.kb as usize {
                    if base + bmask + (r >> 3) >= size {
                        return None;
                    }
                    if (u8s[base + bmask + (r >> 3)] >> (r & 7)) & 1 == 0 {
                        continue;
                    }
                    if base + env_b + (c + 1) * jb > size || base + ph_b + c >= size {
                        return None;
                    }
                    let src = base + env_b + c * jb;
                    let mut ii = 0usize;
                    for j in 0..jj {
                        while buzz_j[ii] < j {
                            ii += 1;
                        }
                        let val = if buzz_j[ii] == j {
                            u8s[src + ii] as i32
                        } else {
                            let a = u8s[src + ii - 1] as i32;
                            let b = u8s[src + ii] as i32;
                            if a > 0 && b > 0 {
                                js_round(
                                    a as f64
                                        + (b - a) as f64 * (j - buzz_j[ii - 1]) as f64
                                            / (buzz_j[ii] - buzz_j[ii - 1]) as f64,
                                ) as i32
                            } else {
                                0
                            }
                        };
                        n.env_bq[r * j_us + j as usize] = val as u8;
                    }
                    n.ph_bq[r] = u8s[base + ph_b + c];
                    c += 1;
                }
            }

            let ta_samples = (n.ta * kit.fs).round() as i64; // std::lround
            if n.tpos as i64 + ta_samples > kit.tstream.len() as i64 {
                return None;
            }
            kit.max_transient_samples = jmax(kit.max_transient_samples, ta_samples as i32 + 1);
            kit.notes.push(n);
        }

        let mut at = vec![vec![usize::MAX; kit.num_layers as usize]; kit.midi.len()];
        for (i, n) in kit.notes.iter().enumerate() {
            if (0..kit.midi.len() as i32).contains(&n.pitch_index) && (0..kit.num_layers).contains(&n.layer_index) {
                at[n.pitch_index as usize][n.layer_index as usize] = i;
            }
        }
        if at.iter().flatten().any(|&i| i == usize::MAX) {
            return None;
        }
        kit.at = at;
        kit.data = bytes.to_vec();
        Some(kit)
    }

    #[inline]
    fn env_q(&self, n: &Note, i: usize) -> i32 {
        self.data[n.env_q + i] as i32
    }

    #[inline]
    fn ph_q(&self, n: &Note, i: usize) -> i32 {
        self.data[n.ph_q + i] as i32
    }

    #[inline]
    fn dev_q(&self, n: &Note, i: usize) -> i32 {
        self.data[n.dev_q + i] as i8 as i32
    }

    #[inline]
    fn pitch_q(&self, n: &Note, i: usize) -> i32 {
        self.data[n.pitch_q + i] as i8 as i32
    }

    pub fn lowest_midi(&self) -> f64 {
        self.midi.first().map_or(0.0, |&m| m as f64)
    }

    pub fn highest_midi(&self) -> f64 {
        self.midi.last().map_or(0.0, |&m| m as f64)
    }
}

#[inline]
pub fn midi_hz(m: f64) -> f64 {
    440.0 * 2.0f64.powf((m - 69.0) / 12.0)
}

/// One note's worth of parameters, interpolated from the analysed notes
/// around it. Pitch is a (fractional) MIDI note; velocity 0..1 sweeps the
/// four layers.
#[derive(Debug, Clone, Default)]
pub struct Spec {
    pub midi: f64,
    pub f0: f64,
    pub b: f64,
    pub top: f64,
    pub fbr: f64,
    pub ratio: f64,
    pub trans_gain: f64,
    pub k: i32,
    pub hb0: i32,
    pub kb: i32,
    pub ln_env: Vec<f64>,
    pub dev: Vec<f64>,
    pub phase: Vec<f64>,
    pub pitch_cents: Vec<f64>,
    pub ln_env_b: Vec<f64>,
    pub phase_b: Vec<f64>,
    /// The note it is mostly made of: an index into `Kit::notes`.
    pub prim: usize,
}

impl Spec {
    pub fn reserve(&mut self, kit: &Kit) {
        let j = kit.j as usize;
        self.fbr = 1.0;
        self.ratio = 1.0;
        self.ln_env.resize(MAX_STRING_PARTIALS * j, 0.0);
        self.dev.resize(MAX_STRING_PARTIALS, 0.0);
        self.phase.resize(MAX_STRING_PARTIALS, 0.0);
        self.pitch_cents.resize(kit.p as usize, 0.0);
        self.ln_env_b.resize(MAX_BUZZ_PARTIALS * j, 0.0);
        self.phase_b.resize(MAX_BUZZ_PARTIALS, 0.0);
    }
}

pub fn make_spec(kit: &Kit, midi: f64, velocity: f64, tune: f64, s: &mut Spec) {
    let jj = kit.j as usize;
    let nl = kit.num_layers;
    let num_pitches = kit.midi.len();

    // Two analysed pitches either side...
    let (mut ia, mut ib) = (0usize, 0usize);
    let mut wp = 0.0f64;

    if midi >= kit.midi[num_pitches - 1] as f64 {
        ia = num_pitches - 1;
        ib = num_pitches - 1;
    } else if midi > kit.midi[0] as f64 {
        for i in 0..num_pitches - 1 {
            let (a, b) = (i, i + 1);
            if midi >= kit.midi[a] as f64 && midi <= kit.midi[b] as f64 {
                ia = a;
                ib = b;
                wp = (midi - kit.midi[a] as f64) / (kit.midi[b] - kit.midi[a]) as f64;
                break;
            }
        }
    }

    // ...and two dynamics.
    let lc = jlimit(0.0, 1.0, velocity) * (nl - 1) as f64;
    let la = jmin(nl - 1, lc.floor() as i32);
    let lb = jmin(nl - 1, la + 1);
    let wl = lc - la as f64;

    let mut corners = [(0usize, 0.0f64); 4];
    let mut num_corners = 0usize;

    for (pitch_at, w1) in [(ia, 1.0 - wp), (ib, wp)] {
        for (layer_at, w2) in [(la, 1.0 - wl), (lb, wl)] {
            let w = w1 * w2;
            if w <= 1e-9 {
                continue;
            }
            let note = kit.at[pitch_at][layer_at as usize];
            let mut merged = false;
            for corner in corners.iter_mut().take(num_corners) {
                if corner.0 == note {
                    corner.1 += w;
                    merged = true;
                    break;
                }
            }
            if !merged {
                corners[num_corners] = (note, w);
                num_corners += 1;
            }
        }
    }

    let mut prim = corners[0];
    for &c in corners.iter().take(num_corners) {
        if c.1 > prim.1 + 1e-9 {
            prim = c;
        }
    }
    let pn = &kit.notes[prim.0];

    let single = num_corners == 1;
    let (mut cents, mut b, mut top) = (0.0f64, 0.0f64, 0.0f64);
    for &(i, w) in corners.iter().take(num_corners) {
        let n = &kit.notes[i];
        cents += w * 1200.0 * (n.f0 / midi_hz(n.midi)).log2();
        b += w * n.b;
        top += w * n.top;
    }

    // Exactly the analysed note: its own measured f0, untouched.
    let f0 = if single && tune == 0.0 && midi == pn.midi {
        pn.f0
    } else {
        midi_hz(midi + tune) * 2.0f64.powf(cents / 1200.0)
    };

    let src_f = |n: &Note, h: f64| h * n.f0 * (1.0 + n.b * h * h).sqrt();
    let str_f = |h: f64| h * f0 * (1.0 + b * h * h).sqrt();

    let mut k = 0i32;
    for &(i, _) in corners.iter().take(num_corners) {
        k = jmax(k, kit.notes[i].k);
    }

    if !single {
        // No partials above anything the analysed notes have data for.
        let mut f_top = 0.0f64;
        for &(i, _) in corners.iter().take(num_corners) {
            let n = &kit.notes[i];
            f_top = jmax(f_top, src_f(n, n.k as f64));
        }
        k = 0;
        while k < 2000 && str_f((k + 1) as f64) <= f_top {
            k += 1;
        }
    }

    k = jmin(k, MAX_STRING_PARTIALS as i32);
    let ku = k as usize;

    s.ln_env[..ku * jj].fill(0.0);
    s.dev[..ku].fill(0.0);
    s.phase[..ku].fill(0.0);
    s.pitch_cents.fill(0.0);

    for &(i, w) in corners.iter().take(num_corners) {
        let n = &kit.notes[i];

        // Interpolating, a partial one note lacks counts as very quiet.
        let fill = if single { SILENT_DB } else { n.top - 95.0 };

        for kk in 0..ku {
            for j in 0..jj {
                let q = if (kk as i32) < n.k { kit.env_q(n, kk * jj + j) } else { 0 };
                s.ln_env[kk * jj + j] += w * if q > 0 { n.top - (255 - q) as f64 * kit.env_step } else { fill };
            }
            if (kk as i32) < n.k {
                s.dev[kk] += w * kit.dev_q(n, kk) as f64 / kit.dev_div;
            }
        }

        for j in 0..kit.p as usize {
            s.pitch_cents[j] += w * kit.pitch_q(n, j) as f64 * kit.cent_step;
        }
    }

    for v in &mut s.ln_env[..ku * jj] {
        *v *= LN10_OVER_20;
    }

    // The buzz: exact multiples of fb = f0 * fbr, from hb0 up.
    let mut fbr = 0.0f64;
    for &(i, w) in corners.iter().take(num_corners) {
        fbr += w * kit.notes[i].fbr;
    }

    let fb = f0 * fbr;
    let (mut hb0, mut kb) = (0i32, 0i32);

    if single {
        let n = pn;
        hb0 = n.hb0;
        kb = n.kb;
        for i in 0..(kb as usize * jj) {
            let q = n.env_bq[i] as i32;
            s.ln_env_b[i] = (if q > 0 { n.top - (255 - q) as f64 * kit.env_step } else { SILENT_DB }) * LN10_OVER_20;
        }
        for i in 0..kb as usize {
            s.phase_b[i] = n.ph_bq[i] as f64 / 256.0 * TWO_PI;
        }
    } else {
        // Read each neighbour's buzz at the same frequency. Nothing above or
        // below what any of them has.
        let (mut f_lo, mut f_hi) = (1e300f64, -1e300f64);
        let mut any = false;

        for &(i, _) in corners.iter().take(num_corners) {
            let n = &kit.notes[i];
            if n.kb <= 0 {
                continue;
            }
            any = true;
            f_lo = jmin(f_lo, n.hb0 as f64 * n.fbr * n.f0);
            f_hi = jmax(f_hi, (n.hb0 + n.kb - 1) as f64 * n.fbr * n.f0);
        }

        if any {
            hb0 = jmax(1, (f_lo / fb - 1e-9).ceil() as i32);
            kb = jlimit(0, MAX_BUZZ_PARTIALS as i32, (f_hi / fb + 1e-9).floor() as i32 - hb0 + 1);
            let kbu = kb as usize;

            s.ln_env_b[..kbu * jj].fill(0.0);

            for &(ci, w) in corners.iter().take(num_corners) {
                let n = &kit.notes[ci];
                let fill = n.top - 95.0;
                let fbs = n.fbr * n.f0;

                let val = |r: i32, j: usize| {
                    let q = if r >= 0 && r < n.kb { n.env_bq[r as usize * jj + j] as i32 } else { 0 };
                    if q > 0 { n.top - (255 - q) as f64 * kit.env_step } else { fill }
                };

                for i in 0..kbu {
                    let x = jmax(0.0, (hb0 + i as i32) as f64 * fb / fbs - n.hb0 as f64);
                    let r0 = x.floor() as i32;
                    let fr = x - r0 as f64;
                    for j in 0..jj {
                        s.ln_env_b[i * jj + j] += w * (val(r0, j) * (1.0 - fr) + val(r0 + 1, j) * fr);
                    }
                }
            }

            for v in &mut s.ln_env_b[..kbu * jj] {
                *v *= LN10_OVER_20;
            }

            // Silence buzz rows that land on a string partial: two that close beat.
            let merge = kit.merge * f0;
            let mut kk = 1i32;
            for i in 0..kbu {
                let f = (hb0 + i as i32) as f64 * fb;
                while kk < k && str_f((kk + 1) as f64) < f {
                    kk += 1;
                }
                let d = jmin((f - str_f(kk as f64)).abs(), (str_f((kk + 1) as f64) - f).abs());
                if d < merge {
                    for j in 0..jj {
                        s.ln_env_b[i * jj + j] = SILENT_DB * LN10_OVER_20;
                    }
                }
            }

            let pfb = pn.fbr * pn.f0;
            for i in 0..kbu {
                let r = js_round((hb0 + i as i32) as f64 * fb / pfb) as i32 - pn.hb0;
                s.phase_b[i] = if r >= 0 && r < pn.kb { pn.ph_bq[r as usize] as f64 / 256.0 * TWO_PI } else { 0.0 };
            }
        }
    }

    for kk in 0..jmin(k, pn.k) as usize {
        s.phase[kk] = kit.ph_q(pn, kk) as f64 / 256.0 * TWO_PI;
    }

    s.midi = midi;
    s.f0 = f0;
    s.b = b;
    s.k = k;
    s.top = top;
    s.fbr = fbr;
    s.hb0 = hb0;
    s.kb = kb;
    s.prim = prim.0;
    s.ratio = f0 / pn.f0;
    s.trans_gain = pn.tscale * 10.0f64.powf((top - pn.top) / 20.0);
}

/// A pitch move from `from` to `ratio` (frequency ratios) over `dur` seconds
/// from `at`, the finger travelling smoothly. Fretted, the pitch is the fret
/// under the finger: it climbs in semitone steps, each step a quick slur
/// rather than a jump. Unfretted it glides, as on a fretless.
#[derive(Debug, Clone, Copy)]
pub struct Bend {
    pub at: f64,
    pub dur: f64,
    pub from: f64,
    pub ratio: f64,
    pub fretted: bool,
}

impl Default for Bend {
    fn default() -> Self {
        Bend { at: 0.0, dur: 0.1, from: 1.0, ratio: 1.0, fretted: false }
    }
}

impl Bend {
    /// Where the finger is, u = 0..1 of the way, as semitones from `from`.
    pub fn semitones_at(u: f64, total: f64, fretted: bool) -> f64 {
        let u = jlimit(0.0, 1.0, u);
        let travelled = total * u * u * (3.0 - 2.0 * u);
        if !fretted {
            return travelled;
        }
        // The fret under the finger, counted from the one it left. Crossing a
        // fret wire takes the last few percent of the way to it.
        const SLUR: f64 = 0.15;
        let whole = travelled.floor();
        let part = travelled - whole;
        let x = jlimit(0.0, 1.0, (part - 0.5 + SLUR / 2.0) / SLUR);
        whole + x * x * (3.0 - 2.0 * x)
    }
}

pub const MAX_BENDS: usize = 4;

/// Everything at its default plays the analysed note as it was recorded.
#[derive(Debug, Clone, Copy)]
pub struct Options {
    pub harmonics: bool,
    pub transient: bool,
    pub decay: f64,
    pub bright: f64,
    pub body: f64,
    pub pick: f64,
    pub buzz: f64,
    pub mute: f64,
    pub attack: f64,
    pub attack_eq: f64,
    pub gain: f64,
    pub dur: f64,
    pub start: f64,
    pub bends: [Bend; MAX_BENDS],
    pub num_bends: usize,
}

impl Default for Options {
    fn default() -> Self {
        Options {
            harmonics: true,
            transient: true,
            decay: 1.0,
            bright: 0.0,
            body: 0.0,
            pick: 0.0,
            buzz: 0.0,
            mute: 0.0,
            attack: 0.0,
            attack_eq: 0.5,
            gain: 0.0,
            dur: 12.0,
            start: 0.0,
            bends: [Bend::default(); MAX_BENDS],
            num_bends: 0,
        }
    }
}

impl Options {
    pub fn add_bend(&mut self, b: Bend) {
        if self.num_bends == MAX_BENDS {
            // Drop the oldest: a later bend overrides it from its start anyway.
            self.bends.copy_within(1.., 0);
            self.num_bends -= 1;
        }
        self.bends[self.num_bends] = b;
        self.num_bends += 1;
        // By start, keeping equal ones in order (std::sort on so few never
        // swaps equals).
        self.bends[..self.num_bends].sort_by(|x, y| x.at.partial_cmp(&y.at).unwrap_or(std::cmp::Ordering::Equal));
    }
}

#[derive(Default)]
pub struct Voice {
    kit: Option<&'static Kit>,
    spec: Spec,
    opts: Options,
    fs: f64,
    decay: f64,
    ta: f64,
    step: f64,
    a_t: f64,
    u: f64,
    body_comp: f64,
    j: i32,
    block: i32,
    big: i32,
    ks: i32,
    kb: i32,
    k: i32,
    na_s: i32,
    na: i32,
    n: i32,
    fo: i32,
    j_e: i32,
    j_p: i32,
    pos: i32,
    blen: i32,
    rd: i32,
    out_pos: i32,

    fk: Vec<f64>,
    gk: Vec<f64>,
    mk: Vec<f64>,
    phi: Vec<f64>,
    ln_prev: Vec<f64>,
    ln_next: Vec<f64>,
    ln_env: Vec<f64>,
    r0: Vec<f64>,
    r1: Vec<f64>,
    c1: Vec<f64>,
    c2: Vec<f64>,
    blk: Vec<f64>,
    on: Vec<u8>,
    trans: Vec<f32>,
}

impl Voice {
    pub fn reserve(&mut self, k: &Kit) {
        self.fs = 44100.0;
        self.decay = 1.0;
        self.step = 1.0;
        self.j = 24;
        self.block = 64;
        self.big = 256;
        self.spec.reserve(k);
        let cap = MAX_STRING_PARTIALS + MAX_BUZZ_PARTIALS;
        for v in [&mut self.fk, &mut self.gk, &mut self.mk, &mut self.phi, &mut self.ln_prev, &mut self.ln_next] {
            v.resize(cap, 0.0);
        }
        for v in [&mut self.r0, &mut self.r1, &mut self.c1, &mut self.c2] {
            v.resize(cap + 4, 0.0);
        }
        self.on.resize(cap, 0);
        self.ln_env.resize(cap * k.j as usize, 0.0);
        self.blk.resize(k.block as usize * 4, 0.0);
        self.trans.resize(k.max_transient_samples as usize + 1, 0.0);
    }

    pub fn is_done(&self) -> bool {
        self.out_pos >= self.n
    }

    pub fn length(&self) -> i32 {
        self.n
    }

    /// Samples since the note began, including `start`.
    pub fn position(&self) -> i32 {
        self.out_pos
    }

    pub fn sample_rate(&self) -> f64 {
        self.fs
    }

    pub fn spec(&self) -> &Spec {
        &self.spec
    }

    pub fn options(&self) -> &Options {
        &self.opts
    }

    #[inline]
    fn model_time(&self, t: f64) -> f64 {
        if t <= self.ta || self.decay == 1.0 { t } else { self.ta + (t - self.ta) / self.decay }
    }

    /// The spec is copied: the voice owns what it plays.
    pub fn start(&mut self, k: &'static Kit, source: &Spec, sample_rate: f64, options: &Options) {
        self.kit = Some(k);
        self.fs = sample_rate;
        self.opts = *options;
        self.j = k.j;
        self.block = k.block;
        self.big = self.block * 4;
        let jj = self.j as usize;

        // Copy the spec (only the part in use).
        let spec = &mut self.spec;
        spec.midi = source.midi;
        spec.f0 = source.f0;
        spec.b = source.b;
        spec.top = source.top;
        spec.fbr = source.fbr;
        spec.ratio = source.ratio;
        spec.trans_gain = source.trans_gain;
        spec.k = source.k;
        spec.hb0 = source.hb0;
        spec.kb = source.kb;
        spec.prim = source.prim;
        let (sk, skb) = (source.k as usize, source.kb as usize);
        spec.ln_env[..sk * jj].copy_from_slice(&source.ln_env[..sk * jj]);
        spec.dev[..sk].copy_from_slice(&source.dev[..sk]);
        spec.phase[..sk].copy_from_slice(&source.phase[..sk]);
        spec.pitch_cents.copy_from_slice(&source.pitch_cents);
        spec.ln_env_b[..skb * jj].copy_from_slice(&source.ln_env_b[..skb * jj]);
        spec.phase_b[..skb].copy_from_slice(&source.phase_b[..skb]);

        self.ks = self.spec.k;
        let buzz_db = self.opts.buzz;
        self.kb = if buzz_db <= -60.0 { 0 } else { self.spec.kb };
        self.k = self.ks + self.kb;

        self.decay = self.opts.decay;
        let (bright, mute, pick, body) = (self.opts.bright, self.opts.mute, self.opts.pick, self.opts.body);
        let g_all = self.opts.gain * LN10_OVER_20;

        self.step = self.spec.ratio * k.fs / self.fs;
        if (self.step - 1.0).abs() < 1e-9 {
            self.step = 1.0;
        }

        let prim = &k.notes[self.spec.prim];
        self.na_s = js_round(prim.ta * k.fs) as i32;
        self.na = if self.step == 1.0 { self.na_s } else { (self.na_s as f64 / self.step).floor() as i32 };
        self.ta = self.na as f64 / self.fs;
        self.n = js_round((self.ta + (k.t_end - self.ta) * self.decay) * self.fs) as i32;
        if self.decay == 1.0 && self.step == 1.0 {
            self.n = js_round(k.t_end * self.fs) as i32;
        }
        self.n = jmin(self.n, js_round(self.opts.dur * self.fs) as i32);

        let tilt_db = |f: f64| {
            if bright != 0.0 { jlimit(-36.0, 36.0, bright * (jmax(f, 40.0) / 200.0).log2()) } else { 0.0 }
        };

        let fs = self.fs;
        for c in 0..self.k as usize {
            let buzz = c as i32 >= self.ks;
            let h = if buzz { self.spec.hb0 + (c as i32 - self.ks) } else { c as i32 + 1 };
            let hf = h as f64;

            self.fk[c] = if buzz {
                hf * self.spec.f0 * self.spec.fbr
            } else {
                hf * self.spec.f0 * (1.0 + self.spec.b * hf * hf).sqrt() + self.spec.dev[c] * self.spec.f0
            };
            self.on[c] = u8::from(self.fk[c] < 0.45 * fs && self.fk[c] > 0.0);

            let mut db = tilt_db(self.fk[c]) + if buzz { buzz_db } else { 0.0 };
            if pick > 0.0 && !buzz {
                db += 20.0 * jmax((PI * hf * pick).sin().abs(), 0.03).log10() + 3.0;
            }
            if mute > 0.0 && self.fk[c] > 0.0 {
                db -= mute * 4.0 * jmax(0.0, (self.fk[c] / 150.0).log2());
            }

            self.gk[c] = db * LN10_OVER_20 + g_all;
            self.mk[c] = mute * (6.0 + self.fk[c] / 40.0);
            self.phi[c] = if buzz { self.spec.phase_b[c - self.ks as usize] } else { self.spec.phase[c] };
        }

        let (ks, kb) = (self.ks as usize, self.kb as usize);
        self.ln_env[..ks * jj].copy_from_slice(&self.spec.ln_env[..ks * jj]);
        if kb > 0 {
            self.ln_env[ks * jj..(ks + kb) * jj].copy_from_slice(&self.spec.ln_env_b[..kb * jj]);
        }

        // Body: the lowest string partials up or down, and when up, everything
        // down to keep the level at 0.15s where it was.
        self.body_comp = 0.0;
        if body != 0.0 {
            let body_w = |h: i32| if h <= 2 { 1.0 } else { jmax(0.0, 1.0 - (h - 2) as f64 / 4.0) };

            let mut jr = 0usize;
            let tr = jmin(0.15, k.t_end);
            while (jr as i32) < self.j - 2 && k.grid[jr + 1] <= tr {
                jr += 1;
            }
            let fr = (tr - k.grid[jr]) / (k.grid[jr + 1] - k.grid[jr]);
            let (mut e0, mut e1) = (0.0f64, 0.0f64);

            for c in 0..self.k as usize {
                if self.on[c] == 0 {
                    continue;
                }
                let o = c * jj + jr;
                let l = self.ln_env[o] + (self.ln_env[o + 1] - self.ln_env[o]) * fr + self.gk[c];
                let b = if (c as i32) < self.ks { body * body_w(c as i32 + 1) * LN10_OVER_20 } else { 0.0 };
                e0 += (2.0 * l).exp();
                e1 += (2.0 * (l + b)).exp();
            }

            if body > 0.0 && e0 > 0.0 {
                self.body_comp = -0.5 * (e1 / e0).ln();
            }

            for c in 0..self.k as usize {
                self.gk[c] += (if (c as i32) < self.ks { body * body_w(c as i32 + 1) * LN10_OVER_20 } else { 0.0 })
                    + self.body_comp;
            }
        }

        self.j_e = 0;
        self.j_p = 0;
        self.u = 0.0;

        // The transient, evened out towards its neighbours' colour if asked.
        if self.opts.transient {
            let from = prim.tpos as usize;
            let na_s = self.na_s as usize;
            self.trans[..na_s].copy_from_slice(&k.tstream[from..from + na_s]);
            if self.opts.attack_eq > 0.0 && !prim.teq.is_empty() {
                apply_attack_eq(&mut self.trans[..na_s], &prim.teq, &k.teq_fc, k.teq_q, self.opts.attack_eq, k.fs);
            }
        }

        self.a_t = self.spec.trans_gain * 10.0f64.powf((self.opts.attack + self.opts.gain) / 20.0) * self.body_comp.exp();

        self.pos = 0;
        self.blen = self.block;
        self.fo = jmin(js_round(0.03 * self.fs) as i32, self.n >> 2);
        self.rd = 0;
        self.out_pos = 0;

        let start_s = jmax(0, jmin(self.n, js_round(self.opts.start * self.fs) as i32));

        if start_s > 0 {
            // Advance the shared phase in exactly the blocks a voice started at 0
            // would have used, then take the envelope from there.
            let mut bl = self.block_len(self.pos);
            while self.pos + bl <= start_s {
                if self.opts.harmonics {
                    let t = self.pos as f64 / self.fs;
                    self.u += bl as f64 * self.pitch_at(t) * self.bend_at(t) * TWO_PI / self.fs;
                }
                self.pos += bl;
                bl = self.block_len(self.pos);
            }
            let p0 = self.pos;
            if self.opts.harmonics {
                let t = self.pos as f64 / self.fs;
                self.env_at_prev(t);
            }
            self.gen_block();
            self.rd = start_s - p0;
            self.out_pos = start_s;
        } else {
            if self.opts.harmonics {
                self.env_at_prev(0.0);
            }
            self.blen = 0;
        }
    }

    fn env_into(&mut self, t: f64, into_next: bool) {
        let kit = self.kit.expect("started");
        let tm = self.model_time(t);
        while self.j_e < self.j - 2 && kit.grid[self.j_e as usize + 1] <= tm {
            self.j_e += 1;
        }
        let je = self.j_e as usize;
        let fr = jlimit(0.0, 1.0, (tm - kit.grid[je]) / (kit.grid[je + 1] - kit.grid[je]));
        let jj = self.j as usize;
        let dst = if into_next { &mut self.ln_next } else { &mut self.ln_prev };
        for (c, d) in dst.iter_mut().enumerate().take(self.k as usize) {
            let o = c * jj + je;
            *d = self.ln_env[o] + (self.ln_env[o + 1] - self.ln_env[o]) * fr + self.gk[c] - self.mk[c] * t;
        }
    }

    fn env_at_prev(&mut self, t: f64) {
        self.env_into(t, false);
    }

    fn pitch_at(&mut self, t: f64) -> f64 {
        let kit = self.kit.expect("started");
        let tm = self.model_time(t);
        while self.j_p < kit.p - 2 && kit.pgrid[self.j_p as usize + 1] <= tm {
            self.j_p += 1;
        }
        let jp = self.j_p as usize;
        let fr = jlimit(0.0, 1.0, (tm - kit.pgrid[jp]) / (kit.pgrid[jp + 1] - kit.pgrid[jp]));
        let pc = &self.spec.pitch_cents;
        2.0f64.powf((pc[jp] + (pc[jp + 1] - pc[jp]) * fr) / 1200.0)
    }

    pub fn bend_at(&self, t: f64) -> f64 {
        let mut r = 1.0;
        for b in &self.opts.bends[..self.opts.num_bends] {
            if t <= b.at {
                break;
            }
            if t >= b.at + b.dur {
                r = b.ratio;
                continue;
            }
            let u = (t - b.at) / b.dur;
            let a = 12.0 * b.from.log2();
            let z = 12.0 * b.ratio.log2();
            r = 2.0f64.powf((a + Bend::semitones_at(u, z - a, b.fretted)) / 12.0);
        }
        r
    }

    fn block_len(&self, p: i32) -> i32 {
        if p < self.na + self.block {
            return self.block;
        }
        let t0 = p as f64 / self.fs;
        let t1 = (p + self.big) as f64 / self.fs;
        for b in &self.opts.bends[..self.opts.num_bends] {
            if b.at < t1 + self.block as f64 / self.fs && b.at + b.dur > t0 {
                return self.block;
            }
        }
        self.big
    }

    fn gen_block(&mut self) {
        let bl = self.block_len(self.pos);
        self.blen = bl;
        let blu = bl as usize;
        self.blk[..blu].fill(0.0);
        let t0 = self.pos as f64 / self.fs;

        if self.opts.harmonics {
            let pf = self.pitch_at(t0) * self.bend_at(t0) * TWO_PI / self.fs;
            self.env_into((self.pos + bl) as f64 / self.fs, true);

            // y[n] = 2 r cos(w) y[n-1] - r^2 y[n-2], the level ln-linear across
            // the block.
            let mut q = 0usize;
            let (mut s0, mut s1) = (0.0f64, 0.0f64);

            for i in 0..self.k as usize {
                let w = self.fk[i] * pf;
                let (l0, l1) = (self.ln_prev[i], self.ln_next[i]);
                if self.on[i] == 0 || w >= 0.9 * PI || (l0 <= -18.0 && l1 <= -18.0) {
                    continue;
                }
                let ph = (self.phi[i] + self.fk[i] * self.u) % TWO_PI;
                let a0 = l0.exp();
                let r = ((l1 - l0) / bl as f64).exp();
                let y0 = a0 * ph.cos();
                let y1 = a0 * r * (ph + w).cos();
                self.r0[q] = y0;
                self.r1[q] = y1;
                self.c1[q] = 2.0 * r * w.cos();
                self.c2[q] = -r * r;
                q += 1;
                s0 += y0;
                s1 += y1;
            }

            self.blk[0] += s0;
            self.blk[1] += s1;

            while q & 3 != 0 {
                self.r0[q] = 0.0;
                self.r1[q] = 0.0;
                self.c1[q] = 0.0;
                self.c2[q] = 0.0;
                q += 1;
            }

            let mut g = 0usize;
            while g < q {
                let (mut a0, mut a1, mut b0, mut b1) = (self.r0[g], self.r1[g], self.r0[g + 1], self.r1[g + 1]);
                let (mut c0, mut cc1, mut d0, mut d1) = (self.r0[g + 2], self.r1[g + 2], self.r0[g + 3], self.r1[g + 3]);
                let (ka, la, kb, lb) = (self.c1[g], self.c2[g], self.c1[g + 1], self.c2[g + 1]);
                let (kc, lc, kd, ld) = (self.c1[g + 2], self.c2[g + 2], self.c1[g + 3], self.c2[g + 3]);
                for s in 2..blu {
                    let ya = ka * a1 + la * a0;
                    let yb = kb * b1 + lb * b0;
                    let yc = kc * cc1 + lc * c0;
                    let yd = kd * d1 + ld * d0;
                    self.blk[s] += (ya + yb) + (yc + yd);
                    a0 = a1;
                    a1 = ya;
                    b0 = b1;
                    b1 = yb;
                    c0 = cc1;
                    cc1 = yc;
                    d0 = d1;
                    d1 = yd;
                }
                g += 4;
            }

            self.u += bl as f64 * pf;
            let k = self.k as usize;
            self.ln_prev[..k].copy_from_slice(&self.ln_next[..k]);
        }

        if self.opts.transient && self.pos < self.na {
            let m = jmin(bl, self.na - self.pos) as usize;
            let pos = self.pos;
            if self.step == 1.0 {
                for s in 0..m {
                    self.blk[s] += self.trans[pos as usize + s] as f64 * self.a_t;
                }
            } else {
                // Re-read at the same ratio as the pitch moved (cubic Hermite).
                let na_s = self.na_s;
                let trans = &self.trans;
                let sample = |i: i32| if i >= 0 && i < na_s { trans[i as usize] as f64 } else { 0.0 };
                for s in 0..m {
                    let x = (pos + s as i32) as f64 * self.step;
                    let i0 = x.floor() as i32;
                    let f = x - i0 as f64;
                    let (y0, y1, y2, y3) = (sample(i0 - 1), sample(i0), sample(i0 + 1), sample(i0 + 2));
                    let c1 = 0.5 * (y2 - y0);
                    let c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3;
                    let c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
                    self.blk[s] += (((c3 * f + c2) * f + c1) * f + y1) * self.a_t;
                }
            }
        }

        if self.pos + bl > self.n - self.fo {
            for s in 0..blu {
                let d = self.n - 1 - (self.pos + s as i32);
                if d < self.fo {
                    self.blk[s] *= if d < 0 { 0.0 } else { 0.5 * (1.0 - (PI * d as f64 / self.fo as f64).cos()) };
                }
            }
        }

        self.pos += bl;
    }

    /// Overwrites out[0..count); returns how many samples were written (fewer
    /// only at the end).
    pub fn render(&mut self, out: &mut [f32]) -> usize {
        let count = out.len() as i32;
        let m = jmax(0, jmin(count, self.n - self.out_pos));
        let mut i = 0i32;
        while i < m {
            if self.rd == self.blen {
                self.gen_block();
                self.rd = 0;
            }
            let c = jmin(self.blen - self.rd, m - i);
            for jx in 0..c {
                out[(i + jx) as usize] = self.blk[(self.rd + jx) as usize] as f32;
            }
            self.rd += c;
            i += c;
        }
        self.out_pos += m;
        m as usize
    }

    /// The partials' RMS level at time t (seconds since the note began).
    pub fn level_at(&self, t: f64) -> f64 {
        let Some(kit) = self.kit else {
            return 0.0;
        };
        let tm = self.model_time(t);
        let mut j = 0usize;
        while (j as i32) < self.j - 2 && kit.grid[j + 1] <= tm {
            j += 1;
        }
        let fr = jlimit(0.0, 1.0, (tm - kit.grid[j]) / (kit.grid[j + 1] - kit.grid[j]));
        let jj = self.j as usize;
        let mut e = 0.0f64;
        for c in 0..self.k as usize {
            if self.on[c] == 0 {
                continue;
            }
            let o = c * jj + j;
            let l = self.ln_env[o] + (self.ln_env[o + 1] - self.ln_env[o]) * fr + self.gk[c] - self.mk[c] * t;
            e += 0.5 * (2.0 * l).exp();
        }
        e.sqrt()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn kit() -> Kit {
        Kit::parse(super::super::KIT_BYTES).expect("the kit parses")
    }

    #[test]
    fn the_kit_parses() {
        let k = kit();
        assert_eq!(k.midi.len(), 14);
        assert_eq!(k.num_layers, 4);
        assert_eq!(k.notes.len(), 56);
        assert!(k.max_transient_samples > 0);
    }

    /// Every number literal in the header parses (correctly rounded, as
    /// juce::JSON's strtod gives the C++) to a value serde_json read.
    #[test]
    fn the_header_numbers_round_as_strtod_does() {
        let bytes = super::super::KIT_BYTES;
        let hlen = u32::from_le_bytes([bytes[4], bytes[5], bytes[6], bytes[7]]) as usize;
        let text = std::str::from_utf8(&bytes[8..8 + hlen]).unwrap();
        let header: Value = serde_json::from_str(text).unwrap();
        fn walk(v: &Value, out: &mut std::collections::HashSet<u64>) {
            match v {
                Value::Number(n) => {
                    out.insert(n.as_f64().unwrap().to_bits());
                }
                Value::Array(a) => a.iter().for_each(|x| walk(x, out)),
                Value::Object(o) => o.values().for_each(|x| walk(x, out)),
                _ => {}
            }
        }
        let mut ours = std::collections::HashSet::new();
        walk(&header, &mut ours);

        let mut token = String::new();
        let mut count = 0usize;
        for ch in text.chars().chain(std::iter::once(' ')) {
            if ch.is_ascii_digit() || matches!(ch, '-' | '+' | '.' | 'e' | 'E') {
                token.push(ch);
            } else if !token.is_empty() {
                if let Ok(x) = token.parse::<f64>() {
                    assert!(ours.contains(&x.to_bits()), "{token} parsed differently");
                    count += 1;
                }
                token.clear();
            }
        }
        assert!(count > 1000);
    }

    #[test]
    fn a_note_sounds_and_ends() {
        let k: &'static Kit = Box::leak(Box::new(kit()));
        let mut spec = Spec::default();
        spec.reserve(k);
        make_spec(k, 40.0, 0.7, 0.0, &mut spec);
        let mut v = Voice::default();
        v.reserve(k);
        v.start(k, &spec, 48000.0, &Options::default());
        let mut out = vec![0.0f32; 1024];
        let mut peak = 0.0f32;
        let mut total = 0usize;
        loop {
            let n = v.render(&mut out);
            total += n;
            peak = out[..n].iter().fold(peak, |p, x| p.max(x.abs()));
            if n < out.len() {
                break;
            }
        }
        assert!(peak > 0.01, "peak {peak}");
        assert_eq!(total as i32, v.length());
    }
}
