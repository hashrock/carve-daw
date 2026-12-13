//! An SF2 font as the player reads it: presets, each a list of regions with
//! every generator already summed and converted (seconds, gains), over one
//! buffer of samples as floats.
//!
//! The layout is TinySoundFont's (`struct tsf_preset`, `struct tsf_region`,
//! the float `fontSamples`), field for field, because the app reads its fonts
//! with TinySoundFont (carve-daw's plugins/SoundFontKernel.cpp) and hands the
//! player views into what it read: no second copy of a 100 MB General MIDI
//! font. The C++ checks the sizes against these (static_assert there).
//!
//! `parse` reads a font here, for the web playground, where there is no C++
//! to read one with: a port of TinySoundFont's `tsf_load` (SF2 only; no SF3,
//! which needs a Vorbis decoder, as carve-daw's build has none either). It
//! keeps every index in bounds, where the C reads past a broken file's
//! tables; on a well-formed file the two agree to the bit, which
//! `carve-render --check-rust-ports` checks against TinySoundFont.

use std::ffi::c_char;

pub const LOOP_NONE: i32 = 0;
pub const LOOP_CONTINUOUS: i32 = 1;
pub const LOOP_SUSTAIN: i32 = 2;

/// struct tsf_envelope: times in seconds (hold and decay stay in timecents
/// while a key scales them), sustain as a level.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Envelope {
    pub delay: f32,
    pub attack: f32,
    pub hold: f32,
    pub decay: f32,
    pub sustain: f32,
    pub release: f32,
    pub keynum_to_hold: f32,
    pub keynum_to_decay: f32,
}

/// struct tsf_region.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Region {
    pub loop_mode: i32,
    pub sample_rate: u32,
    pub lokey: u8,
    pub hikey: u8,
    pub lovel: u8,
    pub hivel: u8,
    pub group: u32,
    pub offset: u32,
    pub end: u32,
    pub loop_start: u32,
    pub loop_end: u32,
    pub transpose: i32,
    pub tune: i32,
    pub pitch_keycenter: i32,
    pub pitch_keytrack: i32,
    pub attenuation: f32,
    pub pan: f32,
    pub ampenv: Envelope,
    pub modenv: Envelope,
    pub initial_filter_q: i32,
    pub initial_filter_fc: i32,
    pub mod_env_to_pitch: i32,
    pub mod_env_to_filter_fc: i32,
    pub mod_lfo_to_filter_fc: i32,
    pub mod_lfo_to_volume: i32,
    pub delay_mod_lfo: f32,
    pub freq_mod_lfo: i32,
    pub mod_lfo_to_pitch: i32,
    pub delay_vib_lfo: f32,
    pub freq_vib_lfo: i32,
    pub vib_lfo_to_pitch: i32,
}

/// struct tsf_preset: its name, numbers and regions (borrowed: from the C's
/// allocation in the app, from a `Font` here).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Preset {
    pub name: [c_char; 20],
    pub preset: u16,
    pub bank: u16,
    pub regions: *const Region,
    pub region_num: i32,
}

/// What the player plays from: include/carve_effects.h's CarveFxFont. Every
/// pointer is the font owner's and must outlive the player's use of it (see
/// `SoundFont::set_font`).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct FontView {
    pub presets: *const Preset,
    pub preset_count: i32,
    pub samples: *const f32,
    pub sample_count: usize,
}

// SAFETY: a view only borrows what its owner keeps alive and never writes to
// it; handing it to the audio thread with its player is the point.
unsafe impl Send for FontView {}

impl FontView {
    pub fn presets(&self) -> &[Preset] {
        if self.presets.is_null() || self.preset_count <= 0 {
            &[]
        } else {
            // SAFETY: the owner keeps `preset_count` presets alive (above).
            unsafe { std::slice::from_raw_parts(self.presets, self.preset_count as usize) }
        }
    }

    pub fn samples(&self) -> &[f32] {
        if self.samples.is_null() {
            &[]
        } else {
            // SAFETY: as for the presets.
            unsafe { std::slice::from_raw_parts(self.samples, self.sample_count) }
        }
    }

    /// tsf_get_presetindex.
    pub fn preset_index(&self, bank: i32, preset: i32) -> i32 {
        self.presets()
            .iter()
            .position(|p| i32::from(p.preset) == preset && i32::from(p.bank) == bank)
            .map_or(-1, |i| i as i32)
    }
}

impl Preset {
    pub fn regions(&self) -> &[Region] {
        if self.regions.is_null() || self.region_num <= 0 {
            &[]
        } else {
            // SAFETY: the owner keeps them alive with the preset.
            unsafe { std::slice::from_raw_parts(self.regions, self.region_num as usize) }
        }
    }

    /// The name, up to its terminator.
    pub fn name(&self) -> String {
        let bytes: Vec<u8> = self.name.iter().take_while(|&&c| c != 0).map(|&c| c as u8).collect();
        String::from_utf8_lossy(&bytes).trim().to_string()
    }
}

/// A font this side owns: what `parse` reads.
pub struct Font {
    regions: Vec<Vec<Region>>,
    presets: Vec<Preset>,
    samples: Vec<f32>,
}

// SAFETY: the presets' pointers point into `regions`, which the font owns
// and never changes after it is made.
unsafe impl Send for Font {}
unsafe impl Sync for Font {}

impl Font {
    /// A font from its presets (bank, then program order, as `parse` sorts
    /// them) and samples.
    pub fn new(presets: Vec<PresetRead>, samples: Vec<f32>) -> Font {
        let mut regions = Vec::with_capacity(presets.len());
        let mut heads = Vec::with_capacity(presets.len());
        for (name, bank, preset, r) in presets {
            let mut n = [0 as c_char; 20];
            for (i, b) in name.bytes().take(19).enumerate() {
                n[i] = b as c_char;
            }
            heads.push((n, preset, bank));
            regions.push(r);
        }
        let presets = heads
            .into_iter()
            .zip(regions.iter())
            .map(|((name, preset, bank), r)| Preset { name, preset, bank, regions: r.as_ptr(), region_num: r.len() as i32 })
            .collect();
        Font { regions, presets, samples }
    }

    pub fn view(&self) -> FontView {
        FontView {
            presets: self.presets.as_ptr(),
            preset_count: self.presets.len() as i32,
            samples: self.samples.as_ptr(),
            sample_count: self.samples.len(),
        }
    }

    pub fn presets(&self) -> &[Preset] {
        &self.presets
    }

    pub fn samples(&self) -> &[f32] {
        &self.samples
    }

    pub fn regions(&self, preset: usize) -> &[Region] {
        &self.regions[preset]
    }
}

// ---------------------------------------------------------------------------
// Reading a file: tsf_load.

fn timecents_to_secs_f(timecents: f32) -> f32 {
    2.0f32.powf(timecents / 1200.0)
}

fn decibels_to_gain(db: f32) -> f32 {
    if db > -100.0 { 10.0f32.powf(db * 0.05) } else { 0.0 }
}

/// The file, read forward as TinySoundFont's stream reads it: a short read
/// leaves the rest as it was (zero here) and fails only when it read nothing.
struct Reader<'a> {
    data: &'a [u8],
    pos: usize,
}

impl Reader<'_> {
    fn read(&mut self, out: &mut [u8]) -> bool {
        if self.data.len() - self.pos < out.len() {
            let n = self.data.len() - self.pos;
            out[..n].copy_from_slice(&self.data[self.pos..]);
            self.pos = self.data.len();
            return n > 0;
        }
        out.copy_from_slice(&self.data[self.pos..self.pos + out.len()]);
        self.pos += out.len();
        true
    }

    fn skip(&mut self, count: u32) -> bool {
        let count = count as usize;
        if self.data.len() - self.pos < count {
            self.pos = self.data.len();
            return false;
        }
        self.pos += count;
        true
    }

    fn u8(&mut self) -> u8 {
        let mut b = [0u8; 1];
        self.read(&mut b);
        b[0]
    }

    fn u16(&mut self) -> u16 {
        let mut b = [0u8; 2];
        self.read(&mut b);
        u16::from_le_bytes(b)
    }

    fn u32(&mut self) -> u32 {
        let mut b = [0u8; 4];
        self.read(&mut b);
        u32::from_le_bytes(b)
    }
}

#[derive(Clone, Copy, Default)]
struct Chunk {
    id: [u8; 4],
    size: u32,
}

impl Chunk {
    fn is(&self, id: &[u8; 4]) -> bool {
        &self.id == id
    }
}

/// tsf_riffchunk_read.
fn read_chunk(parent: Option<&mut Chunk>, chunk: &mut Chunk, r: &mut Reader) -> bool {
    if let Some(p) = &parent
        && 8 > p.size
    {
        return false;
    }
    if !r.read(&mut chunk.id) || chunk.id[0] <= b' ' || chunk.id[0] >= b'z' {
        return false;
    }
    let mut size = [0u8; 4];
    if !r.read(&mut size) {
        return false;
    }
    chunk.size = u32::from_le_bytes(size);
    let has_parent = parent.is_some();
    if let Some(p) = parent {
        if 8u64 + u64::from(chunk.size) > u64::from(p.size) {
            return false;
        }
        p.size -= 8 + chunk.size;
    }
    let is_riff = chunk.is(b"RIFF");
    let is_list = chunk.is(b"LIST");
    if is_riff && has_parent {
        return false;
    }
    if !is_riff && !is_list {
        return true;
    }
    if !r.read(&mut chunk.id) || chunk.id[0] <= b' ' || chunk.id[0] >= b'z' {
        return false;
    }
    chunk.size = chunk.size.wrapping_sub(4);
    true
}

#[derive(Clone, Copy, Default)]
struct Phdr {
    name: [u8; 20],
    preset: u16,
    bank: u16,
    bag: u16,
}
#[derive(Clone, Copy, Default)]
struct Bag {
    gen_ndx: u16,
}
#[derive(Clone, Copy, Default)]
struct Gen {
    oper: u16,
    amount: u16,
}
impl Gen {
    fn lo(&self) -> u8 {
        (self.amount & 0xff) as u8
    }
    fn hi(&self) -> u8 {
        (self.amount >> 8) as u8
    }
    fn short(&self) -> i16 {
        self.amount as i16
    }
}
#[derive(Clone, Copy, Default)]
struct Inst {
    bag: u16,
}
#[derive(Clone, Copy, Default)]
struct Shdr {
    start: u32,
    end: u32,
    start_loop: u32,
    end_loop: u32,
    sample_rate: u32,
    original_pitch: u8,
    pitch_correction: i8,
}

#[derive(Default)]
struct Hydra {
    phdrs: Vec<Phdr>,
    pbags: Vec<Bag>,
    pgens: Vec<Gen>,
    insts: Vec<Inst>,
    ibags: Vec<Bag>,
    igens: Vec<Gen>,
    shdrs: Vec<Shdr>,
    has_pmod: bool,
    has_imod: bool,
}

fn read_list<T>(r: &mut Reader, size: u32, record: u32, mut one: impl FnMut(&mut Reader) -> T) -> Vec<T> {
    let num = size / record;
    (0..num).map(|_| one(r)).collect()
}

/// tsf_region_clear.
fn region_clear(for_relative: bool) -> Region {
    let mut i = Region { hikey: 127, hivel: 127, pitch_keycenter: 60, ..Region::default() };
    if for_relative {
        return i;
    }
    i.pitch_keytrack = 100;
    i.pitch_keycenter = -1;
    for env in [&mut i.ampenv, &mut i.modenv] {
        env.delay = -12000.0;
        env.attack = -12000.0;
        env.hold = -12000.0;
        env.decay = -12000.0;
        env.release = -12000.0;
    }
    i.initial_filter_fc = 13500;
    i.delay_mod_lfo = -12000.0;
    i.delay_vib_lfo = -12000.0;
    i
}

// What a generator is to a region: tsf_region_operator's genMetas.
#[derive(Clone, Copy)]
enum G {
    None,
    Float(fn(&mut Region) -> &mut f32, Limit),
    Int(fn(&mut Region) -> &mut i32, Limit),
    UintAdd(fn(&mut Region) -> &mut u32),
    UintAdd15(fn(&mut Region) -> &mut u32),
    KeyRange,
    VelRange,
    LoopMode,
    Group,
    KeyCenter,
}

#[derive(Clone, Copy, PartialEq)]
enum Limit {
    None,
    I12k,
    Fc,
    Q,
    I960,
    I16k4500,
    F12k5k,
    F12k8k,
    F1200,
    Pan,
    Attn,
    Max1000,
    Max1440,
}

const GEN_MAX: u16 = 59;

fn gen_meta(oper: u16) -> G {
    use G::*;
    use Limit as L;
    match oper {
        0 => UintAdd(|r| &mut r.offset),
        1 => UintAdd(|r| &mut r.end),
        2 => UintAdd(|r| &mut r.loop_start),
        3 => UintAdd(|r| &mut r.loop_end),
        4 => UintAdd15(|r| &mut r.offset),
        5 => Int(|r| &mut r.mod_lfo_to_pitch, L::I12k),
        6 => Int(|r| &mut r.vib_lfo_to_pitch, L::I12k),
        7 => Int(|r| &mut r.mod_env_to_pitch, L::I12k),
        8 => Int(|r| &mut r.initial_filter_fc, L::Fc),
        9 => Int(|r| &mut r.initial_filter_q, L::Q),
        10 => Int(|r| &mut r.mod_lfo_to_filter_fc, L::I12k),
        11 => Int(|r| &mut r.mod_env_to_filter_fc, L::I12k),
        12 => UintAdd15(|r| &mut r.end),
        13 => Int(|r| &mut r.mod_lfo_to_volume, L::I960),
        17 => Float(|r| &mut r.pan, L::Pan),
        21 => Float(|r| &mut r.delay_mod_lfo, L::F12k5k),
        22 => Int(|r| &mut r.freq_mod_lfo, L::I16k4500),
        23 => Float(|r| &mut r.delay_vib_lfo, L::F12k5k),
        24 => Int(|r| &mut r.freq_vib_lfo, L::I16k4500),
        25 => Float(|r| &mut r.modenv.delay, L::F12k5k),
        26 => Float(|r| &mut r.modenv.attack, L::F12k8k),
        27 => Float(|r| &mut r.modenv.hold, L::F12k5k),
        28 => Float(|r| &mut r.modenv.decay, L::F12k8k),
        29 => Float(|r| &mut r.modenv.sustain, L::Max1000),
        30 => Float(|r| &mut r.modenv.release, L::F12k8k),
        31 => Float(|r| &mut r.modenv.keynum_to_hold, L::F1200),
        32 => Float(|r| &mut r.modenv.keynum_to_decay, L::F1200),
        33 => Float(|r| &mut r.ampenv.delay, L::F12k5k),
        34 => Float(|r| &mut r.ampenv.attack, L::F12k8k),
        35 => Float(|r| &mut r.ampenv.hold, L::F12k5k),
        36 => Float(|r| &mut r.ampenv.decay, L::F12k8k),
        37 => Float(|r| &mut r.ampenv.sustain, L::Max1440),
        38 => Float(|r| &mut r.ampenv.release, L::F12k8k),
        39 => Float(|r| &mut r.ampenv.keynum_to_hold, L::F1200),
        40 => Float(|r| &mut r.ampenv.keynum_to_decay, L::F1200),
        43 => KeyRange,
        44 => VelRange,
        45 => UintAdd15(|r| &mut r.loop_start),
        48 => Float(|r| &mut r.attenuation, L::Attn),
        50 => UintAdd15(|r| &mut r.loop_end),
        51 => Int(|r| &mut r.transpose, L::None),
        52 => Int(|r| &mut r.tune, L::None),
        54 => LoopMode,
        56 => Int(|r| &mut r.pitch_keytrack, L::None),
        57 => Group,
        58 => KeyCenter,
        _ => None,
    }
}

/// tsf_region_operator with an amount: one generator onto a region.
fn region_set(region: &mut Region, g: &Gen) {
    if g.oper >= GEN_MAX {
        return;
    }
    match gen_meta(g.oper) {
        G::Float(f, _) => *f(region) = f32::from(g.short()),
        G::Int(f, _) => *f(region) = i32::from(g.short()),
        G::UintAdd(f) => {
            let v = f(region);
            *v = v.wrapping_add(i32::from(g.short()) as u32);
        }
        G::UintAdd15(f) => {
            let v = f(region);
            *v = v.wrapping_add((i32::from(g.short()) << 15) as u32);
        }
        G::KeyRange => {
            region.lokey = g.lo();
            region.hikey = g.hi();
        }
        G::VelRange => {
            region.lovel = g.lo();
            region.hivel = g.hi();
        }
        G::LoopMode => {
            region.loop_mode = match g.amount & 3 {
                3 => LOOP_SUSTAIN,
                1 => LOOP_CONTINUOUS,
                _ => LOOP_NONE,
            }
        }
        G::Group => region.group = u32::from(g.amount),
        G::KeyCenter => region.pitch_keycenter = i32::from(g.short()),
        G::None => {}
    }
}

/// tsf_region_operator without one: the preset's region summed into the
/// zone's, and the results clamped.
fn region_merge(region: &mut Region, merge: &Region) {
    for oper in 0..GEN_MAX {
        match gen_meta(oper) {
            G::Float(f, limit) => {
                let add = *f(&mut merge.clone());
                let v = f(region);
                *v += add;
                let (factor, min, max) = match limit {
                    Limit::F12k5k => (1.0f32, -12000.0f32, 5000.0f32),
                    Limit::F12k8k => (1.0, -12000.0, 8000.0),
                    Limit::F1200 => (1.0, -1200.0, 1200.0),
                    Limit::Pan => (0.001, -0.5, 0.5),
                    Limit::Attn => (0.01, 0.0, 14.4),
                    Limit::Max1000 => (1.0, 0.0, 1000.0),
                    Limit::Max1440 => (1.0, 0.0, 1440.0),
                    _ => continue,
                };
                *v *= factor;
                if *v < min {
                    *v = min;
                } else if *v > max {
                    *v = max;
                }
            }
            G::Int(f, limit) => {
                let add = *f(&mut merge.clone());
                let v = f(region);
                *v = v.wrapping_add(add);
                let (min, max) = match limit {
                    Limit::I12k => (-12000, 12000),
                    Limit::Fc => (1500, 13500),
                    Limit::Q => (0, 960),
                    Limit::I960 => (-960, 960),
                    Limit::I16k4500 => (-16000, 4500),
                    _ => continue,
                };
                if *v < min {
                    *v = min;
                } else if *v > max {
                    *v = max;
                }
            }
            G::UintAdd(f) => {
                let add = *f(&mut merge.clone());
                let v = f(region);
                *v = v.wrapping_add(add);
            }
            _ => {}
        }
    }
}

/// tsf_region_envtosecs.
fn env_to_secs(p: &mut Envelope, sustain_is_gain: bool) {
    let secs = |v: f32| if v < -11950.0 { 0.0 } else { timecents_to_secs_f(v) };
    p.delay = secs(p.delay);
    p.attack = secs(p.attack);
    p.release = secs(p.release);
    if p.keynum_to_hold == 0.0 {
        p.hold = secs(p.hold);
    }
    if p.keynum_to_decay == 0.0 {
        p.decay = secs(p.decay);
    }
    if p.sustain < 0.0 {
        p.sustain = 0.0;
    } else if sustain_is_gain {
        p.sustain = decibels_to_gain(-p.sustain / 10.0);
    } else {
        p.sustain = 1.0 - (p.sustain / 1000.0);
    }
}

/// `items[from..to]`, held inside the list (the C trusts the file here).
fn range<T>(items: &[T], from: usize, to: usize) -> &[T] {
    let to = to.min(items.len());
    &items[from.min(to)..to]
}

/// A preset as read: its name, bank, program and regions.
pub type PresetRead = (String, u16, u16, Vec<Region>);

/// tsf_load_presets.
fn load_presets(h: &Hydra, font_sample_count: u32) -> Vec<PresetRead> {
    const GEN_INSTRUMENT: u16 = 41;
    const GEN_SAMPLE_ID: u16 = 53;

    let preset_num = h.phdrs.len().saturating_sub(1);
    let mut out: Vec<Option<PresetRead>> = vec![None; preset_num];
    let bag_end = |bags: &[Bag], i: usize| bags.get(i + 1).map_or(0, |b| usize::from(b.gen_ndx));
    let inst_bags = |inst: usize| -> (usize, usize) {
        let from = usize::from(h.insts[inst].bag);
        let to = h.insts.get(inst + 1).map_or(from, |n| usize::from(n.bag));
        (from, to)
    };

    for p in 0..preset_num {
        let phdr = &h.phdrs[p];
        // Its place in bank, then program order (the file's order among
        // equals).
        let sorted = h.phdrs[..preset_num]
            .iter()
            .enumerate()
            .filter(|&(o, other)| {
                o != p
                    && (other.bank < phdr.bank
                        || (other.bank == phdr.bank && (other.preset < phdr.preset || (other.preset == phdr.preset && o < p))))
            })
            .count();

        let mut name = phdr.name;
        name[19] = 0;
        let name: String = String::from_utf8_lossy(&name[..name.iter().position(|&c| c == 0).unwrap_or(20)]).into_owned();

        let bags_from = usize::from(phdr.bag);
        let bags_to = usize::from(h.phdrs[p + 1].bag);
        let mut regions = Vec::new();
        let mut global = region_clear(true);

        for pbag in bags_from..bags_to.min(h.pbags.len()) {
            let mut preset_region = global;
            let mut had_instrument = false;
            let gens = range(&h.pgens, usize::from(h.pbags[pbag].gen_ndx), bag_end(&h.pbags, pbag));
            for pgen in gens {
                if pgen.oper == GEN_INSTRUMENT {
                    let which = usize::from(pgen.amount);
                    if which >= h.insts.len() {
                        continue;
                    }
                    let mut inst_region = region_clear(false);
                    let (ib_from, ib_to) = inst_bags(which);
                    for ibag in ib_from..ib_to.min(h.ibags.len()) {
                        let mut zone = inst_region;
                        let mut had_sample = false;
                        let igens = range(&h.igens, usize::from(h.ibags[ibag].gen_ndx), bag_end(&h.ibags, ibag));
                        for igen in igens {
                            if igen.oper == GEN_SAMPLE_ID {
                                if zone.hikey < preset_region.lokey || zone.lokey > preset_region.hikey {
                                    continue;
                                }
                                if zone.hivel < preset_region.lovel || zone.lovel > preset_region.hivel {
                                    continue;
                                }
                                if preset_region.lokey > zone.lokey {
                                    zone.lokey = preset_region.lokey;
                                }
                                if preset_region.hikey < zone.hikey {
                                    zone.hikey = preset_region.hikey;
                                }
                                if preset_region.lovel > zone.lovel {
                                    zone.lovel = preset_region.lovel;
                                }
                                if preset_region.hivel < zone.hivel {
                                    zone.hivel = preset_region.hivel;
                                }

                                // Into the zone itself, as the C sums: a
                                // second sample in one zone sums again.
                                region_merge(&mut zone, &preset_region);
                                env_to_secs(&mut zone.ampenv, true);
                                env_to_secs(&mut zone.modenv, false);
                                zone.delay_mod_lfo =
                                    if zone.delay_mod_lfo < -11950.0 { 0.0 } else { timecents_to_secs_f(zone.delay_mod_lfo) };
                                zone.delay_vib_lfo =
                                    if zone.delay_vib_lfo < -11950.0 { 0.0 } else { timecents_to_secs_f(zone.delay_vib_lfo) };

                                let Some(s) = h.shdrs.get(usize::from(igen.amount)) else { continue };
                                zone.offset = zone.offset.wrapping_add(s.start);
                                zone.end = zone.end.wrapping_add(s.end);
                                zone.loop_start = zone.loop_start.wrapping_add(s.start_loop);
                                zone.loop_end = zone.loop_end.wrapping_add(s.end_loop);
                                if s.end_loop > 0 {
                                    zone.loop_end = zone.loop_end.wrapping_sub(1);
                                }
                                if zone.loop_end > font_sample_count {
                                    zone.loop_end = font_sample_count;
                                }
                                if zone.pitch_keycenter == -1 {
                                    zone.pitch_keycenter = i32::from(s.original_pitch);
                                }
                                zone.tune = zone.tune.wrapping_add(i32::from(s.pitch_correction));
                                zone.sample_rate = s.sample_rate;
                                if zone.end != 0 && zone.end < font_sample_count {
                                    zone.end += 1;
                                } else {
                                    zone.end = font_sample_count;
                                }
                                regions.push(zone);
                                had_sample = true;
                            } else {
                                region_set(&mut zone, igen);
                            }
                        }
                        if ibag == ib_from && !had_sample {
                            inst_region = zone;
                        }
                    }
                    had_instrument = true;
                } else {
                    region_set(&mut preset_region, pgen);
                }
            }
            if pbag == bags_from && !had_instrument {
                global = preset_region;
            }
        }

        if sorted < preset_num {
            out[sorted] = Some((name, phdr.bank, phdr.preset, regions));
        }
    }

    out.into_iter().flatten().collect()
}

/// tsf_load: a font from an SF2 file's bytes, or None where TinySoundFont
/// would give none (not an SF2, tables or samples missing). Allocates; off the
/// audio thread.
pub fn parse(data: &[u8]) -> Option<Font> {
    let mut r = Reader { data, pos: 0 };
    let mut head = Chunk::default();
    if !read_chunk(None, &mut head, &mut r) || !head.is(b"sfbk") {
        return None;
    }

    let mut h = Hydra::default();
    let (mut has_phdr, mut has_pbag, mut has_pgen, mut has_inst, mut has_ibag, mut has_igen, mut has_shdr) =
        (false, false, false, false, false, false, false);
    let mut samples: Option<Vec<f32>> = None;
    let mut list = Chunk::default();

    while read_chunk(Some(&mut head), &mut list, &mut r) {
        let mut chunk = Chunk::default();
        if list.is(b"pdta") {
            while read_chunk(Some(&mut list), &mut chunk, &mut r) {
                let s = chunk.size;
                if chunk.is(b"phdr") && s % 38 == 0 {
                    h.phdrs = read_list(&mut r, s, 38, |r| {
                        let mut name = [0u8; 20];
                        r.read(&mut name);
                        let preset = r.u16();
                        let bank = r.u16();
                        let bag = r.u16();
                        r.u32();
                        r.u32();
                        r.u32();
                        Phdr { name, preset, bank, bag }
                    });
                    has_phdr = true;
                } else if chunk.is(b"pbag") && s % 4 == 0 {
                    h.pbags = read_list(&mut r, s, 4, |r| {
                        let gen_ndx = r.u16();
                        r.u16();
                        Bag { gen_ndx }
                    });
                    has_pbag = true;
                } else if chunk.is(b"pmod") && s % 10 == 0 {
                    read_list(&mut r, s, 10, |r| r.skip(10));
                    h.has_pmod = true;
                } else if chunk.is(b"pgen") && s % 4 == 0 {
                    h.pgens = read_list(&mut r, s, 4, |r| Gen { oper: r.u16(), amount: r.u16() });
                    has_pgen = true;
                } else if chunk.is(b"inst") && s % 22 == 0 {
                    h.insts = read_list(&mut r, s, 22, |r| {
                        r.skip(20);
                        Inst { bag: r.u16() }
                    });
                    has_inst = true;
                } else if chunk.is(b"ibag") && s % 4 == 0 {
                    h.ibags = read_list(&mut r, s, 4, |r| {
                        let gen_ndx = r.u16();
                        r.u16();
                        Bag { gen_ndx }
                    });
                    has_ibag = true;
                } else if chunk.is(b"imod") && s % 10 == 0 {
                    read_list(&mut r, s, 10, |r| r.skip(10));
                    h.has_imod = true;
                } else if chunk.is(b"igen") && s % 4 == 0 {
                    h.igens = read_list(&mut r, s, 4, |r| Gen { oper: r.u16(), amount: r.u16() });
                    has_igen = true;
                } else if chunk.is(b"shdr") && s % 46 == 0 {
                    h.shdrs = read_list(&mut r, s, 46, |r| {
                        r.skip(20);
                        let start = r.u32();
                        let end = r.u32();
                        let start_loop = r.u32();
                        let end_loop = r.u32();
                        let sample_rate = r.u32();
                        let original_pitch = r.u8();
                        let pitch_correction = r.u8() as i8;
                        r.u16();
                        r.u16();
                        Shdr { start, end, start_loop, end_loop, sample_rate, original_pitch, pitch_correction }
                    });
                    has_shdr = true;
                } else {
                    r.skip(chunk.size);
                }
            }
        } else if list.is(b"sdta") {
            while read_chunk(Some(&mut list), &mut chunk, &mut r) {
                if chunk.is(b"smpl") && samples.is_none() && chunk.size >= 2 {
                    // tsf_load_samples: shorts to floats, over 32767.
                    let count = (chunk.size / 2) as usize;
                    let mut bytes = vec![0u8; chunk.size as usize];
                    if !r.read(&mut bytes) {
                        return None;
                    }
                    samples = Some(
                        (0..count)
                            .map(|i| (f64::from(i16::from_le_bytes([bytes[2 * i], bytes[2 * i + 1]])) / 32767.0) as f32)
                            .collect(),
                    );
                } else {
                    r.skip(chunk.size);
                }
            }
        } else {
            r.skip(list.size);
        }
    }

    // Every table there, if empty (TinySoundFont's check is that it
    // allocated each one, which an empty one passes too).
    let complete = has_phdr && has_pbag && h.has_pmod && has_pgen && has_inst && has_ibag && h.has_imod && has_igen && has_shdr;
    let samples = samples?;
    if !complete {
        return None;
    }
    let presets = load_presets(&h, samples.len() as u32);
    Some(Font::new(presets, samples))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::instruments::soundfont::write_sf2;

    #[test]
    fn lies_as_tinysoundfont_lays_it_out() {
        // carve-daw's SoundFontKernel.cpp asserts the same of tsf_region and
        // tsf_preset.
        assert_eq!(std::mem::size_of::<Region>(), 168);
        assert_eq!(std::mem::offset_of!(Region, ampenv), 56);
        assert_eq!(std::mem::offset_of!(Region, initial_filter_q), 120);
        assert_eq!(std::mem::offset_of!(Preset, regions), 24);
        assert_eq!(std::mem::offset_of!(Preset, region_num), 24 + std::mem::size_of::<usize>());
    }

    #[test]
    fn reads_a_written_font() {
        let samples: Vec<i16> = (0..1000).map(|i| ((i as f32 * 0.1).sin() * 20000.0) as i16).collect();
        let bytes = write_sf2(
            &[("Sine", 0, 0, vec![vec![(43, 0x7f00), (54, 1), (53, 0)]]), ("Kit", 128, 0, vec![vec![(53, 0)]])],
            &samples,
            &[(0, 900, 100, 800, 44100, 60, 0)],
        );
        let font = parse(&bytes).expect("parses");
        assert_eq!(font.presets().len(), 2);
        assert_eq!(font.presets()[0].name(), "Sine");
        assert_eq!(font.presets()[1].bank, 128);
        let r = &font.regions(0)[0];
        assert_eq!((r.lokey, r.hikey), (0, 127));
        assert_eq!(r.loop_mode, LOOP_CONTINUOUS);
        assert_eq!((r.offset, r.end, r.loop_start, r.loop_end), (0, 901, 100, 799));
        assert_eq!(r.pitch_keycenter, 60);
        assert_eq!(font.samples().len(), 1000 + 46);
        assert!(parse(&bytes[..200]).is_none());
        assert!(parse(b"RIFF").is_none());
    }
}
