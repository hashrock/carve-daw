//! The acoustic kit's sound engine: src/plugins/CtdDecoder.h (the
//! web-acoustic-drum prototype's decoder) ported line for line, so a hit
//! renders the same samples as the C++ does (the C++ is compiled without
//! fused multiply-add). The order of every sum and product follows the C++,
//! which is why some expressions keep their parentheses as C++ would group
//! them.
//!
//! A hit is three parts put back together as it plays: the recording's
//! first few milliseconds as PCM (the transient), the drum's resonant modes
//! as decaying sines, and what is left as a time-varying spectral envelope
//! played through a random-phase inverse FFT (the noise). `HitVoice::reserve`
//! sizes everything once, off the audio thread; `start` and `render` then
//! allocate nothing.

use std::collections::BTreeMap;
use std::sync::OnceLock;

use carve_dsp::libm::sin_cos_f64;

const PI: f64 = std::f64::consts::PI;

// ---------------------------------------------------------------- the kit

#[derive(Debug, Clone, Default)]
pub struct Hit {
    /// Length, in samples at the kit's rate.
    pub n: i32,
    /// The transient's length, in seconds.
    pub ta: f64,
    /// The RMS of the first 100ms (for the velocity's gain).
    pub lvl: f64,
    /// The transient's int16 scale.
    pub scale: f64,
    /// Offsets into the binary body.
    pub pcm: usize,
    pub modes: usize,
    pub n_modes: i32,
    pub amp_top: f64,
    pub g: f64,
    pub tau: f64,
    pub noise: usize,
    pub noise_top: f64,
    pub reference: i32,
}

#[derive(Debug, Clone, Default)]
pub struct Instrument {
    pub id: String,
    pub name: String,
    pub choke: String,
    pub ta: f64,
    pub b: i32,
    pub j: i32,
    pub edges: Vec<i32>,
    /// [velocity layer][round robin].
    pub layers: Vec<Vec<Hit>>,
    /// The partial bank (the sustained partials of a cymbal or hat): their
    /// frequencies (Hz), prominence (dB), and per band the share of partials.
    pub partial_f: Vec<f64>,
    pub partial_r: Vec<f64>,
    pub partial_alpha: Vec<f64>,
}

/// A drum with no data of its own: another instrument, played with its
/// knobs moved (the toms the kit has no recordings of).
#[derive(Debug, Clone, Default)]
pub struct Alias {
    pub id: String,
    pub name: String,
    pub of: String,
    /// By key, sorted, as std::map holds them (and applies them).
    pub opts: BTreeMap<String, f64>,
}

#[derive(Debug, Clone)]
pub struct Kit {
    pub fs: i32,
    pub nfft: i32,
    pub hop: i32,
    pub tf: f64,
    pub d_min: f64,
    pub d_max: f64,
    pub amp_step: f64,
    pub noise_step: f64,
    pub instruments: Vec<Instrument>,
    pub aliases: Vec<Alias>,
    /// The whole file.
    pub data: &'static [u8],
    /// Where the binary body starts in it.
    pub base: usize,
}

struct Reader<'a> {
    p: &'a [u8],
}

impl Reader<'_> {
    fn take(&mut self, n: usize) -> Result<&[u8], String> {
        if self.p.len() < n {
            return Err("ctd: truncated header".into());
        }
        let (head, rest) = self.p.split_at(n);
        self.p = rest;
        Ok(head)
    }
    fn u8(&mut self) -> Result<u8, String> {
        Ok(self.take(1)?[0])
    }
    fn u16(&mut self) -> Result<u16, String> {
        let b = self.take(2)?;
        Ok(u16::from_le_bytes([b[0], b[1]]))
    }
    fn u32(&mut self) -> Result<u32, String> {
        let b = self.take(4)?;
        Ok(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
    }
    fn f32(&mut self) -> Result<f64, String> {
        let b = self.take(4)?;
        Ok(f64::from(f32::from_le_bytes([b[0], b[1], b[2], b[3]])))
    }
    fn str(&mut self) -> Result<String, String> {
        let n = usize::from(self.u8()?);
        Ok(String::from_utf8_lossy(self.take(n)?).into_owned())
    }
}

impl Kit {
    /// A CTD4 file (web/ctd-decoder.js's readBinaryHeader in the prototype).
    pub fn parse(bytes: &'static [u8]) -> Result<Kit, String> {
        if bytes.len() < 8 {
            return Err("ctd: not a CTD file".into());
        }
        if &bytes[..4] != b"CTD4" {
            return Err("ctd: not a CTD4 file".into());
        }
        let hlen = u32::from_le_bytes([bytes[4], bytes[5], bytes[6], bytes[7]]) as usize;
        if 8 + hlen > bytes.len() {
            return Err("ctd: truncated header".into());
        }
        let mut r = Reader {
            p: &bytes[8..8 + hlen],
        };
        let fs = r.u32()? as i32;
        let nfft = i32::from(r.u16()?);
        let hop = i32::from(r.u16()?);
        let tf = r.f32()?;
        let d_min = r.f32()?;
        let d_max = r.f32()?;
        let amp_step = r.f32()?;
        let noise_step = r.f32()?;
        let n_inst = r.u16()?;
        let n_alias = r.u16()?;
        let mut instruments = Vec::new();
        for _ in 0..n_inst {
            let mut inst = Instrument {
                id: r.str()?,
                name: r.str()?,
                choke: r.str()?,
                ..Default::default()
            };
            inst.ta = r.f32()?;
            inst.b = i32::from(r.u16()?);
            inst.j = i32::from(r.u16()?);
            for _ in 0..=inst.b {
                inst.edges.push(i32::from(r.u16()?));
            }
            let np = r.u16()?;
            for _ in 0..np {
                inst.partial_f.push(f64::from(r.u16()?) / 2.0);
                inst.partial_r.push(f64::from(r.u8()?) / 4.0);
            }
            if np > 0 {
                for _ in 0..inst.b {
                    inst.partial_alpha.push(f64::from(r.u8()?) / 255.0);
                }
            }
            let nl = r.u8()?;
            for _ in 0..nl {
                let mut layer = Vec::new();
                let nh = r.u8()?;
                for _ in 0..nh {
                    let n = r.u32()? as i32;
                    let ta = f64::from(r.u32()?) / f64::from(fs);
                    let lvl = r.f32()?;
                    let scale = r.f32()?;
                    let pcm = r.u32()? as usize;
                    let modes = r.u32()? as usize;
                    let n_modes = i32::from(r.u16()?);
                    let amp_top = r.f32()?;
                    let g = r.f32()?;
                    let tau = r.f32()?;
                    let noise = r.u32()? as usize;
                    let noise_top = r.f32()?;
                    let reference = i32::from(r.u16()?);
                    layer.push(Hit {
                        n,
                        ta,
                        lvl,
                        scale,
                        pcm,
                        modes,
                        n_modes,
                        amp_top,
                        g,
                        tau,
                        noise,
                        noise_top,
                        reference,
                    });
                }
                inst.layers.push(layer);
            }
            instruments.push(inst);
        }
        let mut aliases = Vec::new();
        for _ in 0..n_alias {
            let mut al = Alias {
                id: r.str()?,
                name: r.str()?,
                of: r.str()?,
                ..Default::default()
            };
            let no = r.u8()?;
            for _ in 0..no {
                let key = r.str()?;
                let v = r.f32()?;
                al.opts.insert(key, v);
            }
            aliases.push(al);
        }
        Ok(Kit {
            fs,
            nfft,
            hop,
            tf,
            d_min,
            d_max,
            amp_step,
            noise_step,
            instruments,
            aliases,
            data: bytes,
            base: 8 + hlen,
        })
    }

    pub fn find(&self, id: &str) -> Option<&Instrument> {
        self.instruments.iter().find(|i| i.id == id)
    }

    fn body(&self) -> &'static [u8] {
        &self.data[self.base..]
    }
}

// ---------------------------------------------------------------- DSP

/// mulberry32, the prototype's random numbers.
#[derive(Clone, Copy)]
pub struct Rng {
    a: u32,
}

impl Rng {
    pub fn new(seed: u32) -> Self {
        Rng { a: seed }
    }

    pub fn next_value(&mut self) -> f64 {
        self.a = self.a.wrapping_add(0x6d2b_79f5);
        let a = self.a;
        let mut t = (a ^ (a >> 15)).wrapping_mul(1 | a);
        t = (t.wrapping_add((t ^ (t >> 7)).wrapping_mul(61 | t))) ^ t;
        f64::from(t ^ (t >> 14)) / 4_294_967_296.0
    }
}

/// An in-place radix-2 inverse FFT, with the 1/N.
struct Ifft {
    n: usize,
    cos: Vec<f64>,
    sin: Vec<f64>,
    rev: Vec<u32>,
}

impl Ifft {
    fn new(n: usize) -> Self {
        let mut cos = vec![0.0; n / 2];
        let mut sin = vec![0.0; n / 2];
        for i in 0..n / 2 {
            // One sincos, as the optimiser makes of the C++'s sin and cos.
            let (s, c) = sin_cos_f64(2.0 * PI * i as f64 / n as f64);
            cos[i] = c;
            sin[i] = s;
        }
        let mut bits = 0;
        while (1usize << bits) < n {
            bits += 1;
        }
        let mut rev = vec![0u32; n];
        for (i, slot) in rev.iter_mut().enumerate() {
            let mut r = 0u32;
            for b in 0..bits {
                r |= (((i >> b) & 1) as u32) << (bits - 1 - b);
            }
            *slot = r;
        }
        Ifft { n, cos, sin, rev }
    }

    fn run(&self, re: &mut [f64], im: &mut [f64]) {
        let n = self.n;
        for i in 0..n {
            let j = self.rev[i] as usize;
            if j > i {
                re.swap(i, j);
                im.swap(i, j);
            }
        }
        let mut size = 2;
        while size <= n {
            let half = size >> 1;
            let step = n / size;
            let mut i = 0;
            while i < n {
                let mut k = 0;
                for j in 0..half {
                    let (wr, wi) = (self.cos[k], self.sin[k]);
                    let a = i + j;
                    let b = a + half;
                    let xr = re[b] * wr - im[b] * wi;
                    let xi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - xr;
                    im[b] = im[a] - xi;
                    re[a] += xr;
                    im[a] += xi;
                    k += step;
                }
                i += size;
            }
            size <<= 1;
        }
        let nf = n as f64;
        for i in 0..n {
            re[i] /= nf;
            im[i] /= nf;
        }
    }
}

/// The phase tables (the mid-quality noise and the partial bank).
const PH_N: usize = 4096;

fn ph_tables() -> &'static (Vec<f64>, Vec<f64>) {
    static T: OnceLock<(Vec<f64>, Vec<f64>)> = OnceLock::new();
    T.get_or_init(|| {
        let c = (0..PH_N)
            .map(|i| (2.0 * PI * i as f64 / PH_N as f64).cos())
            .collect();
        let s = (0..PH_N)
            .map(|i| (2.0 * PI * i as f64 / PH_N as f64).sin())
            .collect();
        (c, s)
    })
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Quality {
    /// Exact (exports).
    Full,
    /// Real-time playback: the glide hands over to resonators after six time
    /// constants, only the 24 strongest modes ring past the transient, the
    /// noise frames come half as often with table phases, geometric
    /// amplitudes and a real inverse FFT, and frames below -120dB are skipped
    /// (instruments with a partial bank keep their frame rate).
    Mid,
}

#[derive(Clone, Copy, Debug)]
pub struct RenderOptions {
    pub seed: u32,
    pub transient: bool,
    pub modes: bool,
    pub noise: bool,
    /// A random wobble on each mode's amplitude, in dB.
    pub jitter: f64,
    // Sound shaping, all at the recording's own by default.
    /// The tail's length, as a factor (only after the transient).
    pub decay: f64,
    /// Semitones; the length stays.
    pub tune: f64,
    /// The modes' level (dB).
    pub modes_gain: f64,
    /// The noise's level (dB).
    pub noise_gain: f64,
    /// The recorded transient's level (dB).
    pub attack: f64,
    /// Brightness, dB per octave about 1kHz.
    pub tilt: f64,
    pub quality: Quality,
}

impl Default for RenderOptions {
    fn default() -> Self {
        RenderOptions {
            seed: 1,
            transient: true,
            modes: true,
            noise: true,
            jitter: 0.0,
            decay: 1.0,
            tune: 0.0,
            modes_gain: 0.0,
            noise_gain: 0.0,
            attack: 0.0,
            tilt: 0.0,
            quality: Quality::Full,
        }
    }
}

/// An alias's knobs on top of the player's: tune and the dB ones add, decay
/// multiplies.
pub fn with_alias(al: &Alias, mut o: RenderOptions) -> RenderOptions {
    for (k, &v) in &al.opts {
        match k.as_str() {
            "tune" => o.tune += v,
            "decay" => o.decay *= v,
            "modesGain" => o.modes_gain += v,
            "noiseGain" => o.noise_gain += v,
            "attack" => o.attack += v,
            "tilt" => o.tilt += v,
            _ => {}
        }
    }
    o
}

/// `std::max` for doubles: `a < b ? b : a`.
#[inline]
fn smax(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}

/// `std::min` for doubles: `b < a ? b : a`.
#[inline]
fn smin(a: f64, b: f64) -> f64 {
    if b < a { b } else { a }
}

/// `std::lround`: halves away from zero.
#[inline]
fn lround(x: f64) -> i64 {
    x.round() as i64
}

// ---------------------------------------------------------------- streaming

/// One hit, rendered a block at a time.
pub struct HitVoice {
    mid: bool,
    fs: i32,
    n_fft: i32,
    hop: i32,
    base_hop: i32,
    nf: i32,
    na_s: i32,
    na: i32,
    n: i32,
    pos: i32,
    fo: i32,
    ratio: f64,
    tilt: f64,
    rnd: Rng,
    // Modes
    glide: bool,
    g: f64,
    tau: f64,
    nm: usize,
    nm_keep: usize,
    hand: i32,
    m_len: Vec<i32>,
    m_sw: Vec<i32>,
    iperm: Vec<i32>,
    order: Vec<usize>,
    m_r: Vec<f64>,
    m_r2: Vec<f64>,
    m_c1: Vec<f64>,
    m_c2: Vec<f64>,
    m_y1: Vec<f64>,
    m_y2: Vec<f64>,
    m_cw: Vec<f64>,
    m_w: Vec<f64>,
    m_ph: Vec<f64>,
    m_env: Vec<f64>,
    energy: Vec<f64>,
    perm: Vec<f64>,
    h_y1: Vec<f64>,
    h_y2: Vec<f64>,
    h_c1: Vec<f64>,
    h_c2: Vec<f64>,
    h_cw: Vec<f64>,
    h_on: Vec<u8>,
    tmp: [f64; HitVoice::BLOCK],
    tmp2: [f64; HitVoice::BLOCK],
    u: [f64; HitVoice::BLOCK],
    // Transient
    t_on: bool,
    t_m: i32,
    a_t: f64,
    t_pcm: usize,
    // Noise
    n_on: bool,
    b: i32,
    j_count: i32,
    nb: i32,
    mask: i32,
    start_s: i32,
    next_m: i32,
    m1: i32,
    j: i32,
    q: usize,
    noise_top: f64,
    noise_step: f64,
    g_n: f64,
    tg: Vec<f64>,
    centers: Vec<f64>,
    re: Vec<f64>,
    im: Vec<f64>,
    ring: Vec<f64>,
    win: Vec<f64>,
    tw_c: Vec<f64>,
    tw_s: Vec<f64>,
    rows: [Vec<f64>; 2],
    row_j: [i32; 2],
    fft: Option<Ifft>,
    fft_half: Option<Ifft>,
    // Mid-quality noise
    amp: Vec<f64>,
    amp_q: Vec<f64>,
    zr: Vec<f64>,
    zi: Vec<f64>,
    xt: Vec<f64>,
    amp_j: i32,
    amp_clamped: bool,
    // Partial bank
    n_parts: usize,
    band_of: Vec<i32>,
    p_k: Vec<i32>,
    p_band: Vec<i32>,
    nsc: Vec<f64>,
    p_inc: Vec<f64>,
    p_pos: Vec<f64>,
    p_share: Vec<f64>,
    p_sum_r: Vec<f64>,
    p_t: Vec<f64>,
    p_corr: Vec<f64>,
    p_alpha: &'static [f64],
    p_pw: f64,
    p_ca: f64,
    body: &'static [u8],
}

impl Default for HitVoice {
    fn default() -> Self {
        HitVoice {
            mid: false,
            fs: 48000,
            n_fft: 1024,
            hop: 256,
            base_hop: 256,
            nf: 0,
            na_s: 0,
            na: 0,
            n: 0,
            pos: 0,
            fo: 0,
            ratio: 1.0,
            tilt: 0.0,
            rnd: Rng::new(1),
            glide: false,
            g: 0.0,
            tau: 0.05,
            nm: 0,
            nm_keep: 0,
            hand: 0,
            m_len: Vec::new(),
            m_sw: Vec::new(),
            iperm: Vec::new(),
            order: Vec::new(),
            m_r: Vec::new(),
            m_r2: Vec::new(),
            m_c1: Vec::new(),
            m_c2: Vec::new(),
            m_y1: Vec::new(),
            m_y2: Vec::new(),
            m_cw: Vec::new(),
            m_w: Vec::new(),
            m_ph: Vec::new(),
            m_env: Vec::new(),
            energy: Vec::new(),
            perm: Vec::new(),
            h_y1: Vec::new(),
            h_y2: Vec::new(),
            h_c1: Vec::new(),
            h_c2: Vec::new(),
            h_cw: Vec::new(),
            h_on: Vec::new(),
            tmp: [0.0; HitVoice::BLOCK],
            tmp2: [0.0; HitVoice::BLOCK],
            u: [0.0; HitVoice::BLOCK],
            t_on: false,
            t_m: 0,
            a_t: 0.0,
            t_pcm: 0,
            n_on: false,
            b: 0,
            j_count: 0,
            nb: 0,
            mask: 0,
            start_s: 0,
            next_m: 0,
            m1: 0,
            j: 0,
            q: 0,
            noise_top: 0.0,
            noise_step: 0.0,
            g_n: 0.0,
            tg: Vec::new(),
            centers: Vec::new(),
            re: Vec::new(),
            im: Vec::new(),
            ring: Vec::new(),
            win: Vec::new(),
            tw_c: Vec::new(),
            tw_s: Vec::new(),
            rows: [Vec::new(), Vec::new()],
            row_j: [-1, -1],
            fft: None,
            fft_half: None,
            amp: Vec::new(),
            amp_q: Vec::new(),
            zr: Vec::new(),
            zi: Vec::new(),
            xt: Vec::new(),
            amp_j: -1,
            amp_clamped: true,
            n_parts: 0,
            band_of: Vec::new(),
            p_k: Vec::new(),
            p_band: Vec::new(),
            nsc: Vec::new(),
            p_inc: Vec::new(),
            p_pos: Vec::new(),
            p_share: Vec::new(),
            p_sum_r: Vec::new(),
            p_t: Vec::new(),
            p_corr: Vec::new(),
            p_alpha: &[],
            p_pw: 0.0,
            p_ca: 0.0,
            body: &[],
        }
    }
}

/// `v` cleared and refilled with `len` copies of `value`, within the
/// capacity `reserve` gave it.
#[inline]
fn assign<T: Clone>(v: &mut Vec<T>, len: usize, value: T) {
    v.clear();
    v.resize(len, value);
}

impl HitVoice {
    pub const BLOCK: usize = 256;
    pub const MID_MODES: usize = 24;

    /// Room for the largest mode count, FFT, transient and partial bank in
    /// the kit; afterwards `start` and `render` allocate nothing.
    pub fn reserve(&mut self, kit: &Kit) {
        let (mut k, mut j, mut b, mut p) = (0usize, 0usize, 0usize, 0usize);
        for inst in &kit.instruments {
            for l in &inst.layers {
                for h in l {
                    k = k.max(h.n_modes as usize);
                }
            }
            j = j.max(inst.j as usize);
            b = b.max(inst.b as usize);
            p = p.max(inst.partial_f.len());
        }
        let n = kit.nfft as usize;
        let nbs = n / 2;
        for v in [
            &mut self.m_r,
            &mut self.m_r2,
            &mut self.m_c1,
            &mut self.m_c2,
            &mut self.m_y1,
            &mut self.m_y2,
            &mut self.m_cw,
            &mut self.m_w,
            &mut self.m_ph,
            &mut self.m_env,
            &mut self.energy,
            &mut self.perm,
            &mut self.h_y1,
            &mut self.h_y2,
            &mut self.h_c1,
            &mut self.h_c2,
            &mut self.h_cw,
        ] {
            v.reserve(k);
        }
        self.m_len.reserve(k);
        self.m_sw.reserve(k);
        self.iperm.reserve(k);
        self.order.reserve(k);
        self.h_on.reserve(k);
        for r in &mut self.rows {
            r.reserve(nbs + 1);
        }
        self.re.reserve(n);
        self.im.reserve(n);
        self.ring.reserve(2 * n);
        self.xt.reserve(n);
        self.amp.reserve(nbs);
        self.amp_q.reserve(nbs);
        self.zr.reserve(nbs);
        self.zi.reserve(nbs);
        self.tg.reserve(j);
        self.centers.reserve(b);
        self.band_of.reserve(nbs + 1);
        self.nsc.reserve(nbs + 1);
        self.p_sum_r.reserve(b);
        self.p_t.reserve(b);
        for v in [
            &mut self.p_inc,
            &mut self.p_pos,
            &mut self.p_share,
            &mut self.p_corr,
        ] {
            v.reserve(p);
        }
        self.p_k.reserve(p);
        self.p_band.reserve(p);
        self.prepare_fft(n);
        ph_tables();
    }

    pub fn start(&mut self, kit: &Kit, inst: &'static Instrument, hit: &Hit, opts: &RenderOptions) {
        self.mid = opts.quality == Quality::Mid;
        self.fs = kit.fs;
        self.n_fft = kit.nfft;
        self.base_hop = kit.hop;
        // The mid quality has the noise frames half as often, but for an
        // instrument with a partial bank, whose partials' phases must join up.
        self.hop = if self.mid && inst.partial_f.is_empty() {
            kit.hop * 2
        } else {
            kit.hop
        };
        self.rnd = Rng::new(opts.seed);
        let decay = opts.decay;
        self.tilt = opts.tilt;
        self.ratio = if opts.tune != 0.0 {
            2.0f64.powf(opts.tune / 12.0)
        } else {
            1.0
        };
        let fs = self.fs;
        let fsf = f64::from(fs);
        self.nf = lround(kit.tf * fsf) as i32;
        self.na_s = lround(hit.ta * fsf) as i32;
        self.na = if self.ratio == 1.0 {
            self.na_s
        } else {
            (self.nf + 1).max((f64::from(self.na_s) / self.ratio).floor() as i32)
        };
        let na = self.na;
        let ta = if self.ratio == 1.0 {
            hit.ta
        } else {
            f64::from(na) / fsf
        };
        self.n = if decay == 1.0 && self.ratio == 1.0 {
            hit.n
        } else {
            (na + self.nf)
                .max((12 * fs).min(na + lround(f64::from(hit.n - self.na_s) * decay) as i32))
        };
        let n = self.n;
        self.pos = 0;
        let body = kit.body();
        self.body = body;
        let ratio = self.ratio;
        let mid = self.mid;

        // ---- Modes
        self.nm = 0;
        self.nm_keep = 0;
        self.glide = false;
        if opts.modes && hit.n_modes > 0 {
            let kk = hit.n_modes as usize;
            self.glide = hit.g != 0.0;
            self.g = hit.g;
            self.tau = hit.tau;
            for v in [
                &mut self.m_r,
                &mut self.m_r2,
                &mut self.m_c1,
                &mut self.m_c2,
                &mut self.m_y1,
                &mut self.m_y2,
                &mut self.m_cw,
                &mut self.m_w,
                &mut self.m_ph,
                &mut self.m_env,
                &mut self.energy,
            ] {
                assign(v, kk, 0.0);
            }
            assign(&mut self.m_len, kk, 0);
            assign(&mut self.m_sw, kk, 0);
            let ln_r = (kit.d_max / kit.d_min).ln();
            let mut k = 0usize;
            for m in 0..kk {
                let o = &body[hit.modes + m * 7..hit.modes + m * 7 + 7];
                let f0 = f64::from(f32::from_le_bytes([o[0], o[1], o[2], o[3]]));
                let f = f0 * ratio;
                let mut adb = hit.amp_top - f64::from(255 - i32::from(o[4])) * kit.amp_step;
                if opts.jitter != 0.0 {
                    adb += (self.rnd.next_value() * 2.0 - 1.0) * opts.jitter;
                }
                adb += opts.modes_gain + self.tilt_db(f0);
                let a = 10.0f64.powf(adb / 20.0);
                let d = kit.d_min * (ln_r * f64::from(o[5]) / 255.0).exp();
                let ph = f64::from(o[6]) / 256.0 * 2.0 * PI;
                if f >= fsf * 0.49 {
                    continue;
                }
                // Through the transient the recorded rate r, after it r2,
                // stretched by `decay`; cut once down by 100dB.
                let r = (-d / fsf).exp();
                let r2 = (-d / (decay * fsf)).exp();
                let len_a = ((0.0f64).max((a / 1e-5).ln()) / d * fsf).ceil() + 1.0;
                let len = if len_a <= f64::from(na) {
                    f64::from(n).min(len_a) as i32
                } else {
                    f64::from(n).min(
                        f64::from(na)
                            + ((0.0f64).max((a / 1e-5).ln() - d * f64::from(na) / fsf) / d
                                * decay
                                * fsf)
                                .ceil()
                            + 1.0,
                    ) as i32
                };
                self.m_len[k] = len;
                self.m_sw[k] = len.min(na);
                self.m_r[k] = r;
                self.m_r2[k] = r2;
                if mid {
                    self.energy[k] = a * a / (2.0 * d);
                }
                if self.glide {
                    self.m_w[k] = 2.0 * PI * f;
                    self.m_ph[k] = ph;
                    self.m_env[k] = a;
                } else {
                    // y[n] = 2r cos(w) y[n-1] - r^2 y[n-2]
                    let w = 2.0 * PI * f / fsf;
                    let cw = w.cos();
                    self.m_cw[k] = cw;
                    self.m_c1[k] = 2.0 * r * cw;
                    self.m_c2[k] = -r * r;
                    self.m_y1[k] = a / r * (ph - w).sin();
                    self.m_y2[k] = a / (r * r) * (ph - 2.0 * w).sin();
                }
                k += 1;
            }
            self.nm = k;
            self.nm_keep = k;
            if mid && k > Self::MID_MODES {
                self.keep_strong_modes(k);
            }
            if mid && self.glide {
                // Hand over to resonators once the pitch has settled (six
                // time constants; what is left of the glide is about 0.01rad).
                self.hand = 2.max((6.0 * self.tau * fsf).ceil() as i32);
                for v in [
                    &mut self.h_y1,
                    &mut self.h_y2,
                    &mut self.h_c1,
                    &mut self.h_c2,
                    &mut self.h_cw,
                ] {
                    assign(v, kk, 0.0);
                }
                assign(&mut self.h_on, kk, 0);
            }
        }

        // ---- Transient (the residual; resampled by the same ratio when tuned)
        self.t_on = opts.transient;
        if self.t_on {
            self.t_m = na.min(n);
            self.a_t = hit.scale * 10.0f64.powf(opts.attack / 20.0);
            self.t_pcm = hit.pcm;
        }

        // ---- Noise: envelope rows as they are needed, frames overlapped into a ring
        self.n_on = opts.noise;
        self.n_parts = 0;
        if self.n_on {
            self.b = inst.b;
            self.j_count = inst.j;
            self.nb = self.n_fft / 2;
            self.q = hit.noise;
            let jc = self.j_count as usize;
            assign(&mut self.tg, jc, 0.0);
            for jj in 0..jc {
                self.tg[jj] = ta
                    + (f64::from(n) / fsf - ta)
                        * (jj as f64 / f64::from(self.j_count - 1)).powf(2.5);
            }
            let bc = self.b as usize;
            assign(&mut self.centers, bc, 0.0);
            for b in 0..bc {
                self.centers[b] = f64::from(inst.edges[b] + inst.edges[b + 1] - 1) / 2.0;
            }
            self.noise_top = hit.noise_top;
            self.noise_step = kit.noise_step;
            self.g_n = opts.noise_gain;
            let nb = self.nb as usize;
            for r in &mut self.rows {
                assign(r, nb + 1, 0.0);
            }
            self.row_j = [-1, -1];
            let big_n = self.n_fft as usize;
            assign(&mut self.re, big_n, 0.0);
            assign(&mut self.im, big_n, 0.0);
            assign(&mut self.ring, 2 * big_n, 0.0);
            self.mask = 2 * self.n_fft - 1;
            self.prepare_fft(big_n);
            self.start_s = na - self.nf;
            self.next_m = (0.0f64)
                .max((f64::from(self.start_s - self.n_fft / 2) / f64::from(self.hop)).floor())
                as i32;
            self.m1 = (f64::from(n + self.n_fft / 2) / f64::from(self.hop)).ceil() as i32;
            self.j = 0;
            if !inst.partial_f.is_empty() {
                self.setup_partials(inst);
            }
            if mid {
                assign(&mut self.amp, nb, 0.0);
                assign(&mut self.amp_q, nb, 0.0);
                self.amp_j = -1;
                self.amp_clamped = true;
                assign(&mut self.zr, nb, 0.0);
                assign(&mut self.zi, nb, 0.0);
                assign(&mut self.xt, big_n, 0.0);
            }
        }
        self.fo = (lround(0.03 * fsf) as i32).min(n >> 2);
    }

    pub fn length(&self) -> i32 {
        self.n
    }

    pub fn done(&self) -> bool {
        self.pos >= self.n
    }

    /// Writes (not adds) `out[..count]`; returns how many samples it wrote.
    pub fn render(&mut self, out: &mut [f32], count: usize) -> usize {
        let count = count as i32;
        let mut written = 0i32;
        while written < count && self.pos < self.n {
            let c = (Self::BLOCK as i32)
                .min(count - written)
                .min(self.n - self.pos);
            self.block(c as usize);
            for i in 0..c as usize {
                out[written as usize + i] = self.tmp[i] as f32;
            }
            written += c;
            self.pos += c;
        }
        written as usize
    }

    fn tilt_db(&self, f: f64) -> f64 {
        if self.tilt != 0.0 {
            smax(
                -30.0,
                smin(30.0, self.tilt * (smax(f, 20.0) / 1000.0).log2()),
            )
        } else {
            0.0
        }
    }

    fn prepare_fft(&mut self, n: usize) {
        if self.fft.as_ref().is_some_and(|f| f.n == n) {
            return;
        }
        self.fft = Some(Ifft::new(n));
        self.fft_half = Some(Ifft::new(n / 2));
        self.win = (0..n)
            .map(|i| 0.5 * (1.0 - (2.0 * PI * i as f64 / n as f64).cos()))
            .collect();
        self.tw_c = vec![0.0; n / 2];
        self.tw_s = vec![0.0; n / 2];
        for k in 0..n / 2 {
            let (s, c) = sin_cos_f64(2.0 * PI * k as f64 / n as f64);
            self.tw_c[k] = c;
            self.tw_s[k] = s;
        }
    }

    // Mid quality: only the MID_MODES with the most energy ring to the end;
    // the rest ring through the transient and fade out where it does (the
    // transient is the recording less every mode, so the attack needs them).
    fn keep_strong_modes(&mut self, k: usize) {
        assign(&mut self.order, k, 0);
        for i in 0..k {
            self.order[i] = i;
        }
        let energy = &self.energy;
        // By energy, falling (ties by number, as JS's stable sort leaves them).
        self.order.sort_unstable_by(|&a, &b| {
            use std::cmp::Ordering;
            let a_first = energy[a] > energy[b] || (energy[a] == energy[b] && a < b);
            let b_first = energy[b] > energy[a] || (energy[b] == energy[a] && b < a);
            if a_first {
                Ordering::Less
            } else if b_first {
                Ordering::Greater
            } else {
                Ordering::Equal
            }
        });
        self.order[..Self::MID_MODES].sort_unstable();
        self.order[Self::MID_MODES..].sort_unstable();
        let order = &self.order;
        let perm = &mut self.perm;
        let permute = |v: &mut Vec<f64>, perm: &mut Vec<f64>| {
            perm.clear();
            perm.extend_from_slice(&v[..k]);
            for i in 0..k {
                v[i] = perm[order[i]];
            }
        };
        let iperm = &mut self.iperm;
        let permute_i = |v: &mut Vec<i32>, iperm: &mut Vec<i32>| {
            iperm.clear();
            iperm.extend_from_slice(&v[..k]);
            for i in 0..k {
                v[i] = iperm[order[i]];
            }
        };
        permute_i(&mut self.m_len, iperm);
        permute_i(&mut self.m_sw, iperm);
        for v in [
            &mut self.m_r,
            &mut self.m_r2,
            &mut self.m_c1,
            &mut self.m_c2,
            &mut self.m_y1,
            &mut self.m_y2,
            &mut self.m_cw,
            &mut self.m_w,
            &mut self.m_ph,
            &mut self.m_env,
        ] {
            permute(v, perm);
        }
        for i in Self::MID_MODES..k {
            self.m_len[i] = self.m_len[i].min(self.na);
        }
        self.nm_keep = Self::MID_MODES;
    }

    // The dB per bin at time point jj (linear between band centres). Two rows
    // are kept; `other` is the one still needed. Returns the row's slot.
    fn row(&mut self, jj: i32, other: i32) -> usize {
        for s in 0..2 {
            if self.row_j[s] == jj {
                return s;
            }
        }
        let s = if self.row_j[0] == other { 1 } else { 0 };
        let nb = self.nb;
        let bb = self.b;
        let ratio = self.ratio;
        let body: &'static [u8] = self.body;
        let q = &body[self.q..];
        let fsf = f64::from(self.fs);
        let n_fft = f64::from(self.n_fft);
        let (noise_top, noise_step, g_n) = (self.noise_top, self.noise_step, self.g_n);
        let mut b = 0i32;
        for k in 1..nb {
            let ks = f64::from(k) / ratio; // tuned: read the frequency axis shifted
            if ks > f64::from(nb - 1) {
                self.rows[s][k as usize] = -300.0;
                continue;
            }
            while b < bb - 1 && self.centers[(b + 1) as usize] <= ks {
                b += 1;
            }
            let v0 = i32::from(q[(jj * bb + b) as usize]);
            let v1 = i32::from(q[(jj * bb + if b + 1 < bb { b + 1 } else { bb - 1 }) as usize]);
            let mut fr = if b < bb - 1 {
                (ks - self.centers[b as usize])
                    / (self.centers[(b + 1) as usize] - self.centers[b as usize])
            } else {
                0.0
            };
            fr = fr.clamp(0.0, 1.0);
            let v = f64::from(v0) + f64::from(v1 - v0) * fr;
            let value = if v0 == 0 && v1 == 0 {
                -300.0
            } else {
                noise_top - (255.0 - v) * noise_step + g_n + self.tilt_db(ks * fsf / n_fft)
            };
            self.rows[s][k as usize] = value;
        }
        self.row_j[s] = jj;
        s
    }

    // The partial bank: the "partial share" of the noise envelope played as
    // sines at the instrument's own partials, written into the same inverse
    // FFT frames as the noise, their phases joined from frame to frame.
    fn setup_partials(&mut self, inst: &'static Instrument) {
        let nb = self.nb;
        let bb = self.b;
        let ratio = self.ratio;
        assign(&mut self.band_of, (nb + 1) as usize, -1);
        assign(&mut self.nsc, (nb + 1) as usize, 1.0);
        for k in 1..nb {
            let ks = f64::from(k) / ratio;
            let mut b = 0i32;
            while b < bb - 1 && f64::from(inst.edges[(b + 1) as usize]) <= ks {
                b += 1;
            }
            if ks >= f64::from(inst.edges[0]) && ks < f64::from(inst.edges[bb as usize]) {
                self.band_of[k as usize] = b;
                self.nsc[k as usize] = (1.0 - inst.partial_alpha[b as usize]).sqrt();
            }
        }
        self.p_k.clear();
        self.p_inc.clear();
        self.p_pos.clear();
        self.p_share.clear();
        self.p_band.clear();
        self.p_corr.clear();
        assign(&mut self.p_sum_r, bb as usize, 0.0);
        assign(&mut self.p_t, bb as usize, 0.0);
        self.p_alpha = &inst.partial_alpha;
        let fsf = f64::from(self.fs);
        let n = f64::from(self.n_fft);
        let hop = f64::from(self.hop);
        for i in 0..inst.partial_f.len() {
            let f = inst.partial_f[i] * ratio;
            let k = lround(f / fsf * n) as i32;
            if k < 1 || k >= nb || self.band_of[k as usize] < 0 {
                continue;
            }
            let r = 10.0f64.powf(inst.partial_r[i] / 10.0);
            // What a partial off the bin's centre by δ loses (about -5.7·δ² dB), put back.
            let dlt = f / fsf * n - f64::from(k);
            self.p_corr.push(10.0f64.powf(5.7 * dlt * dlt / 10.0));
            self.p_k.push(k);
            self.p_inc.push(f / fsf * hop * PH_N as f64);
            self.p_pos.push(self.rnd.next_value() * PH_N as f64);
            self.p_share.push(r);
            let band = self.band_of[k as usize];
            self.p_band.push(band);
            self.p_sum_r[band as usize] += r;
        }
        self.n_parts = self.p_k.len();
        for i in 0..self.n_parts {
            self.p_share[i] =
                self.p_share[i] / self.p_sum_r[self.p_band[i] as usize] * self.p_corr[i];
        }
        // Power: a noise bin of amplitude a adds (2/N^2)·a^2·Σw^2; a sine of
        // amplitude A is A·N/(2·Σw) in a frame.
        self.p_pw = (2.0 / (n * n)) * (3.0 * n / (8.0 * hop));
        self.p_ca = n / (2.0 * (n / (2.0 * hop)));
    }

    // Adds the partials to the frame's spectrum (k = 1..nb-1); `full` writes
    // the conjugate half (N-k) too.
    fn add_partials(&mut self, full: bool) {
        let (c_tab, s_tab) = ph_tables();
        let n = self.n_fft as usize;
        let ph_n = PH_N as f64;
        for qq in 0..self.n_parts {
            let b = self.p_band[qq] as usize;
            let a = (2.0 * self.p_alpha[b] * self.p_t[b] * self.p_pw * self.p_share[qq]).sqrt();
            let mut ps = self.p_pos[qq] + self.p_inc[qq];
            ps -= (ps / ph_n).floor() * ph_n;
            self.p_pos[qq] = ps;
            let ix = ps as i32 as usize;
            let k = self.p_k[qq] as usize;
            let c = a * self.p_ca;
            let xr = c * c_tab[ix];
            let xi = c * s_tab[ix];
            self.re[k] += xr;
            self.im[k] += xi;
            if full {
                self.re[n - k] += xr;
                self.im[n - k] -= xi;
            }
        }
    }

    fn noise_k() -> f64 {
        10.0f64.ln() / 20.0
    }

    // One noise frame (a random-phase inverse FFT, windowed) onto the ring.
    fn frame(&mut self, m: i32) {
        let kk = Self::noise_k();
        let tc = f64::from(m) * f64::from(self.hop) / f64::from(self.fs);
        while self.j < self.j_count - 2 && self.tg[(self.j + 1) as usize] < tc {
            self.j += 1;
        }
        let j = self.j as usize;
        let mut fr = (tc - self.tg[j]) / (self.tg[j + 1] - self.tg[j]);
        fr = fr.clamp(0.0, 1.0);
        let s0 = self.row(self.j, self.j + 1);
        let s1 = self.row(self.j + 1, self.j);
        let nb = self.nb as usize;
        let n = self.n_fft as usize;
        self.re[0] = 0.0;
        self.im[0] = 0.0;
        self.re[nb] = 0.0;
        self.im[nb] = 0.0;
        if self.n_parts > 0 {
            // With a partial bank the noise is what the partials' share leaves;
            // count each band's power as it was first.
            self.p_t.fill(0.0);
            for k in 1..nb {
                let (r0, r1) = (self.rows[s0][k], self.rows[s1][k]);
                let a0 = (kk * (r0 + (r1 - r0) * fr)).exp() / 0.75;
                let b = self.band_of[k];
                if b >= 0 {
                    self.p_t[b as usize] += a0 * a0;
                }
                let a = a0 * self.nsc[k];
                let (sin_th, cos_th) = sin_cos_f64(2.0 * PI * self.rnd.next_value());
                let xr = a * cos_th;
                let xi = a * sin_th;
                self.re[k] = xr;
                self.im[k] = xi;
                self.re[n - k] = xr;
                self.im[n - k] = -xi;
            }
            self.add_partials(true);
        } else {
            for k in 1..nb {
                let (r0, r1) = (self.rows[s0][k], self.rows[s1][k]);
                let a = (kk * (r0 + (r1 - r0) * fr)).exp() / 0.75;
                let (sin_th, cos_th) = sin_cos_f64(2.0 * PI * self.rnd.next_value());
                let xr = a * cos_th;
                let xi = a * sin_th;
                self.re[k] = xr;
                self.im[k] = xi;
                self.re[n - k] = xr;
                self.im[n - k] = -xi;
            }
        }
        if let Some(fft) = &self.fft {
            fft.run(&mut self.re, &mut self.im);
        }
        self.overlap(m, false);
    }

    /// The frame just made (re, or xt for the mid quality), windowed, onto
    /// the ring.
    fn overlap(&mut self, m: i32, mid: bool) {
        let n = self.n_fft;
        let s0 = m * self.hop - n / 2;
        let i0 = if s0 < 0 { -s0 } else { 0 };
        let i1 = if n < self.n - s0 { n } else { self.n - s0 };
        let src = if mid { &self.xt } else { &self.re };
        for i in i0..i1 {
            self.ring[((s0 + i) & self.mask) as usize] += src[i as usize] * self.win[i as usize];
        }
    }

    // The inverse FFT of a real signal: from the Hermitian spectrum
    // X[0..N/2], the N real samples, with one complex inverse FFT of N/2.
    fn irfft(&mut self) {
        let h = (self.n_fft / 2) as usize;
        for k in 0..h {
            let (ar, ai) = (self.re[k], self.im[k]);
            let (br, bi) = (self.re[h - k], -self.im[h - k]); // b = conj(X[N/2-k])
            let (er, ei) = ((ar + br) / 2.0, (ai + bi) / 2.0); // the even samples' spectrum
            let (dr, di) = ((ar - br) / 2.0, (ai - bi) / 2.0);
            let orr = dr * self.tw_c[k] - di * self.tw_s[k]; // the odd: d × e^{+2πik/N}
            let oi = dr * self.tw_s[k] + di * self.tw_c[k];
            self.zr[k] = er - oi;
            self.zi[k] = ei + orr;
        }
        if let Some(fft) = &self.fft_half {
            fft.run(&mut self.zr, &mut self.zi);
        }
        for m in 0..h {
            self.xt[2 * m] = self.zr[m];
            self.xt[2 * m + 1] = self.zi[m];
        }
    }

    // A mid-quality noise frame: between time points the amplitudes change
    // geometrically, so until the segment changes one multiply updates them.
    fn frame_mid(&mut self, m: i32) {
        let kk = Self::noise_k();
        let tc = f64::from(m) * f64::from(self.hop) / f64::from(self.fs);
        while self.j < self.j_count - 2 && self.tg[(self.j + 1) as usize] < tc {
            self.j += 1;
        }
        let j = self.j as usize;
        let span = self.tg[j + 1] - self.tg[j];
        let fr_raw = (tc - self.tg[j]) / span;
        let clamped = fr_raw < 0.0 || fr_raw > 1.0;
        let nb = self.nb as usize;
        if self.j != self.amp_j || clamped || self.amp_clamped {
            let fr = smin(1.0, smax(0.0, fr_raw));
            let dfr = f64::from(self.hop) / f64::from(self.fs) / span;
            let s0 = self.row(self.j, self.j + 1);
            let s1 = self.row(self.j + 1, self.j);
            // Frames twice as far apart: √2 as loud.
            let gg = (if self.hop == 2 * self.base_hop {
                2.0f64.sqrt()
            } else {
                1.0
            }) / 0.75;
            for k in 1..nb {
                let (r0, r1) = (self.rows[s0][k], self.rows[s1][k]);
                self.amp[k] = (kk * (r0 + (r1 - r0) * fr)).exp() * gg;
                self.amp_q[k] = if clamped {
                    1.0
                } else {
                    (kk * (r1 - r0) * dfr).exp()
                };
            }
            self.amp_j = self.j;
            self.amp_clamped = clamped;
        } else {
            for k in 1..nb {
                self.amp[k] *= self.amp_q[k];
            }
        }
        let mut pw = 0.0;
        for k in 1..nb {
            pw += self.amp[k] * self.amp[k];
        }
        let n = f64::from(self.n_fft);
        if 2.0 * pw / (n * n) < 1e-12 {
            return; // below -120dB: skipped, and no random numbers drawn
        }
        let (c_tab, s_tab) = ph_tables();
        let ph_n = PH_N as f64;
        self.re[0] = 0.0;
        self.im[0] = 0.0;
        self.re[nb] = 0.0;
        self.im[nb] = 0.0;
        if self.n_parts > 0 {
            self.p_t.fill(0.0);
            for k in 1..nb {
                let a0 = self.amp[k];
                let b = self.band_of[k];
                if b >= 0 {
                    self.p_t[b as usize] += a0 * a0;
                }
                let a = a0 * self.nsc[k];
                let ix = (self.rnd.next_value() * ph_n) as i32 as usize;
                self.re[k] = a * c_tab[ix];
                self.im[k] = a * s_tab[ix];
            }
            self.add_partials(false);
        } else {
            for k in 1..nb {
                let a = self.amp[k];
                let ix = (self.rnd.next_value() * ph_n) as i32 as usize;
                self.re[k] = a * c_tab[ix];
                self.im[k] = a * s_tab[ix];
            }
        }
        self.irfft();
        self.overlap(m, true);
    }

    // The mid quality's glide: sines up to sample `hand`, resonators after
    // (taking over the last two samples as their state).
    fn glide_mid(&mut self, c: usize, p0: i32) {
        let fsf = f64::from(self.fs);
        let ci = c as i32;
        let i_hand = ci.min(0.max(self.hand - p0));
        for i in 0..i_hand {
            let t = f64::from(p0 + i) / fsf;
            self.u[i as usize] = t + self.g * self.tau * (1.0 - (-t / self.tau).exp());
        }
        for k in 0..self.nm {
            let end = ci.min(self.m_len[k] - p0);
            if end <= 0 {
                continue;
            }
            // A mode cut part way goes into its own sum, to be faded.
            let to_cut = k >= self.nm_keep;
            let (w, ph, r, r2) = (self.m_w[k], self.m_ph[k], self.m_r[k], self.m_r2[k]);
            let sw = self.m_sw[k];
            let mut i = 0i32;
            let i_h = end.min(i_hand);
            if i_h > 0 {
                let mut env = self.m_env[k];
                while i < i_h {
                    let y = env * (w * self.u[i as usize] + ph).sin();
                    if to_cut {
                        self.tmp2[i as usize] += y;
                    } else {
                        self.tmp[i as usize] += y;
                    }
                    let s = p0 + i;
                    if s == self.hand - 2 {
                        self.h_y2[k] = y;
                    } else if s == self.hand - 1 {
                        self.h_y1[k] = y;
                    }
                    env *= if s < sw { r } else { r2 };
                    i += 1;
                }
                self.m_env[k] = env;
            }
            if i >= end {
                continue;
            }
            if self.h_on[k] == 0 {
                // A resonator at the frequency at the hand-over (what is left
                // of the glide included).
                let wh = w * (1.0 + self.g * (-f64::from(self.hand) / fsf / self.tau).exp()) / fsf;
                let rr = if self.hand < sw { r } else { r2 };
                let cw = wh.cos();
                self.h_cw[k] = cw;
                self.h_c1[k] = 2.0 * rr * cw;
                self.h_c2[k] = -rr * rr;
                self.h_on[k] = 1;
            }
            let (mut c1, mut c2, mut y1, mut y2) =
                (self.h_c1[k], self.h_c2[k], self.h_y1[k], self.h_y2[k]);
            let swl = sw - p0;
            while i < end {
                if i == swl && sw >= self.hand {
                    y2 *= r / r2;
                    c1 = 2.0 * r2 * self.h_cw[k];
                    c2 = -r2 * r2;
                }
                let y = c1 * y1 + c2 * y2;
                if to_cut {
                    self.tmp2[i as usize] += y;
                } else {
                    self.tmp[i as usize] += y;
                }
                y2 = y1;
                y1 = y;
                i += 1;
            }
            self.h_c1[k] = c1;
            self.h_c2[k] = c2;
            self.h_y1[k] = y1;
            self.h_y2[k] = y2;
        }
    }

    fn block(&mut self, c: usize) {
        let p0 = self.pos;
        let ci = c as i32;
        let fsf = f64::from(self.fs);
        let (na, nf, n) = (self.na, self.nf, self.n);
        self.tmp[..c].fill(0.0);
        let cut_on = self.nm_keep < self.nm && p0 < na;
        if cut_on {
            self.tmp2[..c].fill(0.0);
        }
        // ---- Modes (summed per sample in the order a whole-hit render would)
        if self.nm > 0 {
            if self.glide && self.mid {
                self.glide_mid(c, p0);
            } else if self.glide {
                for i in 0..ci {
                    let t = f64::from(p0 + i) / fsf;
                    self.u[i as usize] = t + self.g * self.tau * (1.0 - (-t / self.tau).exp());
                }
                for k in 0..self.nm {
                    let end = ci.min(self.m_len[k] - p0);
                    if end <= 0 {
                        continue;
                    }
                    let (w, ph, r, r2) = (self.m_w[k], self.m_ph[k], self.m_r[k], self.m_r2[k]);
                    let mut env = self.m_env[k];
                    let i_sw = end.min(0.max(self.m_sw[k] - p0));
                    for i in 0..i_sw {
                        self.tmp[i as usize] += env * (w * self.u[i as usize] + ph).sin();
                        env *= r;
                    }
                    for i in i_sw..end {
                        self.tmp[i as usize] += env * (w * self.u[i as usize] + ph).sin();
                        env *= r2;
                    }
                    self.m_env[k] = env;
                }
            } else {
                for k in 0..self.nm {
                    let end = ci.min(self.m_len[k] - p0);
                    if end <= 0 {
                        continue;
                    }
                    let (mut c1, mut c2, mut y1, mut y2) =
                        (self.m_c1[k], self.m_c2[k], self.m_y1[k], self.m_y2[k]);
                    let sw = self.m_sw[k] - p0;
                    let i_sw = end.min(0.max(sw));
                    // A mode the mid quality cuts part way goes into its own sum, to be faded.
                    let dst = if k < self.nm_keep {
                        &mut self.tmp
                    } else {
                        &mut self.tmp2
                    };
                    for i in 0..i_sw {
                        let y = c1 * y1 + c2 * y2;
                        dst[i as usize] += y;
                        y2 = y1;
                        y1 = y;
                    }
                    if sw >= 0 && sw < end {
                        // The rate switched with the envelope kept continuous.
                        let r2 = self.m_r2[k];
                        y2 *= self.m_r[k] / r2;
                        c1 = 2.0 * r2 * self.m_cw[k];
                        c2 = -r2 * r2;
                    }
                    for i in i_sw..end {
                        let y = c1 * y1 + c2 * y2;
                        dst[i as usize] += y;
                        y2 = y1;
                        y1 = y;
                    }
                    self.m_c1[k] = c1;
                    self.m_c2[k] = c2;
                    self.m_y1[k] = y1;
                    self.m_y2[k] = y2;
                }
            }
        }
        if cut_on {
            let end = ci.min(na - p0);
            let i_f = end.min(0.max(na - nf - p0));
            for i in 0..i_f {
                self.tmp[i as usize] += self.tmp2[i as usize];
            }
            for i in i_f..end {
                self.tmp[i as usize] += self.tmp2[i as usize]
                    * (0.5 * PI * f64::from(p0 + i - (na - nf)) / f64::from(nf)).cos();
            }
        }
        // ---- Transient
        if self.t_on && p0 < self.t_m {
            let end = ci.min(self.t_m - p0);
            let body: &'static [u8] = self.body;
            let pcm = &body[self.t_pcm..];
            let na_s = self.na_s;
            let sample = |i: i32| {
                f64::from(i16::from_le_bytes([
                    pcm[2 * i as usize],
                    pcm[2 * i as usize + 1],
                ]))
            };
            for i in 0..end {
                let s = p0 + i;
                let v = if self.ratio == 1.0 {
                    sample(s)
                } else {
                    let ps = f64::from(s) * self.ratio;
                    let i0 = ps.floor() as i32;
                    let fr = ps - f64::from(i0);
                    if i0 + 1 < na_s {
                        sample(i0) * (1.0 - fr) + sample(i0 + 1) * fr
                    } else if i0 < na_s {
                        sample(i0) * (1.0 - fr)
                    } else {
                        0.0
                    }
                };
                let mut gg = self.a_t;
                if s >= na - nf {
                    gg *= (0.5 * PI * f64::from(s - (na - nf)) / f64::from(nf)).cos();
                }
                self.tmp[i as usize] += v * gg;
            }
        }
        // ---- Noise
        if self.n_on {
            // Every frame that starts by the block's last sample first (the
            // ring is 2N, so writing ahead cannot overflow it).
            let last = p0 + ci - 1;
            let half = self.n_fft / 2;
            while self.next_m <= self.m1 && self.next_m * self.hop - half <= last {
                let m = self.next_m;
                self.next_m += 1;
                if self.mid {
                    self.frame_mid(m);
                } else {
                    self.frame(m);
                }
            }
            let i_s = ci.min(0.max(self.start_s - p0));
            let i_a = ci.min(i_s.max(na - p0));
            let mask = self.mask;
            for i in 0..i_s {
                self.ring[((p0 + i) & mask) as usize] = 0.0;
            }
            for i in i_s..i_a {
                let s = p0 + i;
                let at = (s & mask) as usize;
                self.tmp[i as usize] +=
                    self.ring[at] * (0.5 * PI * f64::from(s - self.start_s) / f64::from(nf)).sin();
                self.ring[at] = 0.0;
            }
            for i in i_a..ci {
                let at = ((p0 + i) & mask) as usize;
                self.tmp[i as usize] += self.ring[at];
                self.ring[at] = 0.0;
            }
        }
        // ---- The fade at the end
        let fo = self.fo;
        for i in 0.max(n - fo - p0)..ci {
            self.tmp[i as usize] *=
                0.5 * (1.0 - (PI * f64::from(n - 1 - (p0 + i)) / f64::from(fo)).cos());
        }
    }
}

/// One whole hit (for checks; playing uses HitVoice).
pub fn render_hit(
    kit: &Kit,
    inst: &'static Instrument,
    hit: &Hit,
    opts: &RenderOptions,
) -> Vec<f32> {
    let mut v = HitVoice::default();
    v.reserve(kit);
    v.start(kit, inst, hit, opts);
    let mut out = vec![0.0f32; v.length().max(0) as usize];
    let len = out.len();
    v.render(&mut out, len);
    out
}
