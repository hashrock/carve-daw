//! The Wavetable synth's sound: oscillators (with warps and unison), sub and
//! noise, filter, envelopes, LFOs and the modulation matrix, voices with
//! polyphony / mono / legato / glide. Port of the second half of carve-daw's
//! src/kernels/wavetable/WavetableDsp.cpp (`Synth`).
//!
//! Kept to the C++'s float types and order of operations, so that with the
//! C++ compiled without FMA contraction the two render the same bits. Where
//! the C++ relies on `std::max` / `jlimit` semantics, util.rs has them.

use std::sync::Arc;

use serde::Deserialize;

use super::table::{FRAME_SIZE, Mip, Table, basic_shapes, level_for_increment};
use super::util::{F32_PI, F32_SQRT2, F32_TWO_PI, jlimit, max, min};

pub const MAX_UNISON: usize = 16;
pub const MAX_POLYPHONY: usize = 16;
pub const NUM_MOD_SLOTS: usize = 8;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Warp {
    #[default]
    Off,
    Sync,
    Bend,
    Pwm,
    Mirror,
    Fm,
    Feedback,
    Fold,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum FilterType {
    #[default]
    Off,
    Lp12,
    Lp24,
    Hp12,
    Hp24,
    Bp12,
    Notch,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum LfoShape {
    #[default]
    Sine,
    Triangle,
    SawUp,
    SawDown,
    Square,
    SampleHold,
    SmoothRandom,
}

// Modulation sources and destinations, as the C++ enums number them (a song
// stores the numbers).
pub mod src {
    pub const NONE: i32 = 0;
    pub const ENV2: usize = 1;
    pub const ENV3: usize = 2;
    pub const LFO1: usize = 3;
    pub const LFO2: usize = 4;
    pub const VELOCITY: usize = 5;
    pub const NOTE: usize = 6;
    pub const MOD_WHEEL: usize = 7;
    pub const RANDOM: usize = 8;
    pub const COUNT: usize = 9;
}

pub mod dst {
    pub const NONE: i32 = 0;
    pub const A_POSITION: usize = 1; // then warp, pitch, level, detune
    pub const B_POSITION: usize = 6; // the same five for B
    pub const SUB_LEVEL: usize = 11;
    pub const NOISE_LEVEL: usize = 12;
    pub const CUTOFF: usize = 13;
    pub const RESONANCE: usize = 14;
    pub const DRIVE: usize = 15;
    pub const LFO1_RATE: usize = 16;
    pub const LFO2_RATE: usize = 17;
    pub const PAN: usize = 18;
    pub const AMP: usize = 19;
    pub const COUNT: usize = 20;
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct OscSettings {
    pub on: bool,
    pub position: f32,
    pub semitones: f32,
    pub cents: f32,
    pub level: f32,
    pub pan: f32,
    pub voices: i32,
    pub detune: f32,
    pub blend: f32,
    pub width: f32,
    pub phase: f32,
    pub random_phase: f32,
    pub warp: Warp,
    pub warp_amount: f32,
}

impl Default for OscSettings {
    fn default() -> Self {
        OscSettings {
            on: true,
            position: 0.0,
            semitones: 0.0,
            cents: 0.0,
            level: 0.75,
            pan: 0.0,
            voices: 1,
            detune: 0.25,
            blend: 0.75,
            width: 1.0,
            phase: 0.0,
            random_phase: 1.0,
            warp: Warp::Off,
            warp_amount: 0.0,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct EnvSettings {
    pub attack: f32,
    pub decay: f32,
    pub sustain: f32,
    pub release: f32,
}

impl Default for EnvSettings {
    fn default() -> Self {
        EnvSettings { attack: 0.001, decay: 0.3, sustain: 1.0, release: 0.1 }
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct LfoSettings {
    pub shape: LfoShape,
    pub rate_hz: f32,
    pub retrigger: bool,
}

impl Default for LfoSettings {
    fn default() -> Self {
        LfoSettings { shape: LfoShape::Sine, rate_hz: 2.0, retrigger: true }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Default)]
pub struct ModSlot {
    pub source: i32,
    pub dest: i32,
    pub amount: f32,
}

/// `wt::Settings`, field for field, with its (DSP-side) defaults. The
/// plugin's defaults differ; settings.rs starts from those.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Settings {
    pub osc: [OscSettings; 2],
    pub sub_on: bool,
    pub sub_shape: i32,
    pub sub_octave: i32,
    pub sub_level: f32,
    pub noise_on: bool,
    pub noise_level: f32,
    pub noise_colour: f32,
    pub filter: FilterType,
    pub cutoff: f32,
    pub resonance: f32,
    pub drive: f32,
    pub key_track: f32,
    pub env_amount: f32,
    pub amp: EnvSettings,
    pub env2: EnvSettings,
    pub env3: EnvSettings,
    pub lfo: [LfoSettings; 2],
    pub mod_slots: [ModSlot; NUM_MOD_SLOTS],
    pub polyphony: i32,
    pub legato: bool,
    pub glide: f32,
    pub bend_range: f32,
    pub velocity: f32,
    pub volume: f32,
}

impl Default for Settings {
    fn default() -> Self {
        Settings {
            osc: [OscSettings::default(); 2],
            sub_on: false,
            sub_shape: 0,
            sub_octave: -1,
            sub_level: 0.6,
            noise_on: false,
            noise_level: 0.25,
            noise_colour: 0.5,
            filter: FilterType::Off,
            cutoff: 20000.0,
            resonance: 0.1,
            drive: 0.0,
            key_track: 0.0,
            env_amount: 0.0,
            amp: EnvSettings::default(),
            env2: EnvSettings::default(),
            env3: EnvSettings::default(),
            lfo: [LfoSettings::default(); 2],
            mod_slots: [ModSlot::default(); NUM_MOD_SLOTS],
            polyphony: 8,
            legato: false,
            glide: 0.0,
            bend_range: 2.0,
            velocity: 0.5,
            volume: 0.5,
        }
    }
}

//==============================================================================
// The voice's parts.

/// Samples between updates of the modulation, the filter coefficients and
/// the oscillators' table read settings.
const CONTROL_BLOCK: usize = 16;

#[derive(Clone, Copy)]
struct EnvCoefficients {
    attack: f32,
    decay: f32,
    release: f32,
    sustain: f32,
}

impl EnvCoefficients {
    fn new(s: &EnvSettings, sample_rate: f64) -> Self {
        // An exponential approach: the attack aims past 1 so it arrives on
        // time with a curve; decay and release cover 60 dB in their time.
        let coef = |seconds: f32, time_constants: f64| (1.0 - (-time_constants / (f64::from(seconds) * sample_rate)).exp()) as f32;
        EnvCoefficients {
            attack: coef(max(0.0005, s.attack), (1.3f64 / 0.3).ln()),
            decay: coef(max(0.001, s.decay), 6.9),
            release: coef(max(0.002, s.release), 6.9),
            sustain: jlimit(0.0, 1.0, s.sustain),
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Default)]
enum Stage {
    #[default]
    Idle,
    Attack,
    Decay,
    Sustain,
    Release,
}

#[derive(Clone, Copy, Default)]
struct Envelope {
    stage: Stage,
    level: f32,
}

impl Envelope {
    /// From wherever it is: no click on a retrigger.
    fn gate_on(&mut self) {
        self.stage = Stage::Attack;
    }

    fn gate_off(&mut self) {
        if self.stage != Stage::Idle {
            self.stage = Stage::Release;
        }
    }

    #[inline]
    fn next(&mut self, c: &EnvCoefficients) -> f32 {
        match self.stage {
            Stage::Attack => {
                self.level += (1.3 - self.level) * c.attack;
                if self.level >= 1.0 {
                    self.level = 1.0;
                    self.stage = Stage::Decay;
                }
            }
            Stage::Decay => {
                self.level += (c.sustain - self.level) * c.decay;
                if (self.level - c.sustain).abs() < 1.0e-4 {
                    self.stage = Stage::Sustain;
                }
            }
            Stage::Sustain => self.level += (c.sustain - self.level) * 0.002,
            Stage::Release => {
                self.level -= self.level * c.release;
                if self.level < 1.0e-5 {
                    self.level = 0.0;
                    self.stage = Stage::Idle;
                }
            }
            Stage::Idle => {}
        }
        self.level
    }

    fn skip(&mut self, c: &EnvCoefficients, n: usize) -> f32 {
        for _ in 0..n {
            self.next(c);
        }
        self.level
    }
}

#[derive(Clone, Copy, Default)]
struct Lfo {
    phase: f64,
    held: f32,
    previous: f32,
}

impl Lfo {
    fn value(&self, shape: LfoShape) -> f32 {
        let p = self.phase as f32;
        match shape {
            LfoShape::Sine => (F32_TWO_PI * p).sin(),
            LfoShape::Triangle => {
                if p < 0.25 {
                    4.0 * p
                } else if p < 0.75 {
                    2.0 - 4.0 * p
                } else {
                    4.0 * p - 4.0
                }
            }
            LfoShape::SawUp => 2.0 * p - 1.0,
            LfoShape::SawDown => 1.0 - 2.0 * p,
            LfoShape::Square => {
                if p < 0.5 {
                    1.0
                } else {
                    -1.0
                }
            }
            LfoShape::SampleHold => self.held,
            LfoShape::SmoothRandom => {
                let t = p * p * (3.0 - 2.0 * p);
                self.previous + (self.held - self.previous) * t
            }
        }
    }

    /// `rng` is the synth's: a new random value draws from the same stream
    /// as new voices do.
    fn advance(&mut self, increment: f64, rng: &mut u32) {
        self.phase += increment;
        if self.phase >= 1.0 {
            self.phase -= self.phase.floor();
            self.previous = self.held;
            *rng ^= *rng << 13;
            *rng ^= *rng >> 17;
            *rng ^= *rng << 5;
            self.held = (*rng & 0xffff) as f32 / 32767.5 - 1.0;
        }
    }
}

/// Zavalishin's / Simper's trapezoidal state-variable filter.
#[derive(Clone, Copy, Default)]
struct Svf {
    ic1: f32,
    ic2: f32,
}

/// (low, band, high)
impl Svf {
    #[inline]
    fn run(&mut self, v0: f32, c: &SvfCoefficients) -> (f32, f32, f32) {
        let v3 = v0 - self.ic2;
        let v1 = c.a1 * self.ic1 + c.a2 * v3;
        let v2 = self.ic2 + c.a2 * self.ic1 + c.a3 * v3;
        self.ic1 = 2.0 * v1 - self.ic1;
        self.ic2 = 2.0 * v2 - self.ic2;
        (v2, v1, v0 - c.k * v1 - v2)
    }
}

#[derive(Clone, Copy)]
struct SvfCoefficients {
    a1: f32,
    a2: f32,
    a3: f32,
    k: f32,
}

impl Default for SvfCoefficients {
    fn default() -> Self {
        SvfCoefficients { a1: 0.0, a2: 0.0, a3: 0.0, k: 2.0 }
    }
}

impl SvfCoefficients {
    fn set(&mut self, g: f32, damping: f32) {
        self.k = damping;
        self.a1 = 1.0 / (1.0 + g * (g + self.k));
        self.a2 = g * self.a1;
        self.a3 = g * self.a2;
    }
}

/// Cubic (Catmull-Rom style) read of a band-limited copy at `phase` 0..1.
#[inline]
fn read_cubic(t: &Mip, phase: f64) -> f32 {
    let x = phase * FRAME_SIZE as f64;
    // The phase is never negative; `as usize` saturates at 0 where the C++
    // would read before the table, so the min below also bounds the indices
    // and no check is left in the loop.
    let i = min(FRAME_SIZE - 1, x as usize);
    let f = (x - i as f64) as f32;
    // t[j] here is the C++'s t[j - 1].
    let (xm1, x0, x1, x2) = (t[i], t[i + 1], t[i + 2], t[i + 3]);
    let c = (x1 - xm1) * 0.5;
    let v = x0 - x1;
    let w = c + v;
    let a = w + v + (x2 - x0) * 0.5;
    let b = w + a;
    ((a * f - b) * f + c) * f + x0
}

#[inline]
fn wrap(p: f64) -> f64 {
    p - p.floor()
}

#[inline]
fn soft_clip(x: f32) -> f32 {
    let x = jlimit(-3.0, 3.0, x);
    x * (27.0 + x * x) / (27.0 + 9.0 * x * x)
}

#[inline]
fn triangle_fold(x: f32) -> f32 {
    let t = x * 0.25 + 0.25;
    1.0 - 4.0 * (t - t.floor() - 0.5).abs()
}

#[inline]
fn note_to_hz(note: f32) -> f32 {
    440.0 * ((note - 69.0) / 12.0).exp2()
}

//==============================================================================
#[derive(Clone, Copy)]
struct OscState {
    phase: [f64; MAX_UNISON],
    last: [f32; MAX_UNISON],
    last_mono: f32,
    // As the last control block left them; position < 0 means "none yet".
    position: f32,
    warp: f32,
    level: f32,
}

impl Default for OscState {
    fn default() -> Self {
        OscState { phase: [0.0; MAX_UNISON], last: [0.0; MAX_UNISON], last_mono: 0.0, position: -1.0, warp: 0.0, level: 0.0 }
    }
}

#[derive(Clone, Copy)]
struct Voice {
    active: bool,
    gate: bool,
    killing: bool,
    note: i32,
    velocity: f32,
    random: f32,
    order: u64,
    pitch: f32,
    target_pitch: f32,
    kill: f32,
    amp: Envelope,
    env2: Envelope,
    env3: Envelope,
    lfo: [Lfo; 2],
    osc: [OscState; 2],
    sub_phase: f64,
    noise_state: [u32; 2],
    noise_low: [f32; 2],
    svf: [[Svf; 2]; 2], // [stage][channel]
}

impl Default for Voice {
    fn default() -> Self {
        Voice {
            active: false,
            gate: false,
            killing: false,
            note: -1,
            velocity: 0.0,
            random: 0.0,
            order: 0,
            pitch: 60.0,
            target_pitch: 60.0,
            kill: 1.0,
            amp: Envelope::default(),
            env2: Envelope::default(),
            env3: Envelope::default(),
            lfo: [Lfo::default(); 2],
            osc: [OscState::default(); 2],
            sub_phase: 0.0,
            noise_state: [1, 2],
            noise_low: [0.0; 2],
            svf: [[Svf::default(); 2]; 2],
        }
    }
}

/// An oscillator's settings for one control block.
#[derive(Clone, Copy)]
struct OscBlock<'a> {
    table: Option<&'a Table>,
    level: usize,
    voices: usize,
    pos0: f32,
    pos1: f32,
    warp0: f32,
    warp1: f32,
    gain0: f32,
    gain1: f32,
    increment: [f64; MAX_UNISON],
    gain_l: [f32; MAX_UNISON],
    gain_r: [f32; MAX_UNISON],
}

impl Default for OscBlock<'_> {
    fn default() -> Self {
        OscBlock {
            table: None,
            level: 0,
            voices: 1,
            pos0: 0.0,
            pos1: 0.0,
            warp0: 0.0,
            warp1: 0.0,
            gain0: 0.0,
            gain1: 0.0,
            increment: [0.0; MAX_UNISON],
            gain_l: [0.0; MAX_UNISON],
            gain_r: [0.0; MAX_UNISON],
        }
    }
}

/// What a voice reads from the synth while it renders: everything but the
/// voices and the random state, which it writes.
struct Shared<'a> {
    settings: &'a Settings,
    tables: [Option<&'a Table>; 2],
    basic_shapes: Option<&'a Table>,
    sample_rate: f64,
    pitch_bend: f32,
    mod_wheel: f32,
}

//==============================================================================
/// One audio thread drives it. The tables are owned (shared with other
/// synths playing the same one), fixed at construction: carve-core has no
/// editor swapping them while playing, so no `TableExchange`.
pub struct Synth {
    sample_rate: f64,
    settings: Settings,
    tables: [Option<Arc<Table>>; 2],
    basic_shapes: Option<Arc<Table>>,

    voices: Vec<Voice>,
    /// In the order pressed: what mono goes back to. Kept with many voices
    /// too, for a turn of Polyphony with keys down.
    held_notes: Vec<i32>,
    note_counter: u64,
    random_state: u32,
    last_pitch: f32,
    pitch_bend: f32,
    mod_wheel: f32,
    free_lfo_phase: [f64; 2],

    voice_count: usize,
    live_position: [f32; 2],
}

impl Default for Synth {
    fn default() -> Self {
        Self::new()
    }
}

impl Synth {
    pub fn new() -> Self {
        Synth {
            sample_rate: 44100.0,
            settings: Settings::default(),
            tables: [None, None],
            basic_shapes: None,
            voices: vec![Voice::default(); MAX_POLYPHONY + 8],
            held_notes: Vec::with_capacity(128),
            note_counter: 0,
            random_state: 0x9e37_79b9,
            last_pitch: -1.0,
            pitch_bend: 0.0,
            mod_wheel: 0.0,
            free_lfo_phase: [0.0; 2],
            voice_count: 0,
            live_position: [-1.0; 2],
        }
    }

    pub fn prepare(&mut self, sample_rate: f64) {
        self.sample_rate = if sample_rate > 0.0 { sample_rate } else { 44100.0 };
        self.basic_shapes = Some(basic_shapes());
        self.all_notes_off();
    }

    pub fn set_tables(&mut self, a: Option<Arc<Table>>, b: Option<Arc<Table>>) {
        self.tables = [a, b];
    }

    /// Like `set_tables`, but hands the ones it had back instead of dropping
    /// them, for a caller that must choose where they are let go of (the C
    /// interface, whose tables the host owns: ffi_wavetable.rs).
    pub fn replace_tables(&mut self, a: Option<Arc<Table>>, b: Option<Arc<Table>>) -> [Option<Arc<Table>>; 2] {
        std::mem::replace(&mut self.tables, [a, b])
    }

    pub fn set_settings(&mut self, s: &Settings) {
        let turned_mono = s.polyphony <= 1 && self.settings.polyphony > 1;
        self.settings = *s;
        if turned_mono {
            self.keep_newest();
        }
    }

    /// Polyphony turned down to one with notes held: the newest is the one
    /// voice from here on, and the rest are let go, or each key let go would
    /// send another voice to the same note.
    fn keep_newest(&mut self) {
        let mut newest: Option<usize> = None;
        for (i, v) in self.voices.iter().enumerate() {
            if v.active && v.gate && !v.killing && newest.is_none_or(|n| v.order > self.voices[n].order) {
                newest = Some(i);
            }
        }
        let Some(newest) = newest else { return };
        for (i, v) in self.voices.iter_mut().enumerate() {
            if i != newest && v.active && v.gate {
                v.gate = false;
                v.amp.gate_off();
                v.env2.gate_off();
                v.env3.gate_off();
            }
        }
        // Newer than a note already fading: the next key takes this one over.
        self.note_counter += 1;
        self.voices[newest].order = self.note_counter;
    }

    pub fn set_pitch_bend(&mut self, minus_one_to_one: f32) {
        self.pitch_bend = minus_one_to_one;
    }

    pub fn set_mod_wheel(&mut self, zero_to_one: f32) {
        self.mod_wheel = zero_to_one;
    }

    pub fn voice_count(&self) -> usize {
        self.voice_count
    }

    /// Where the newest sounding note reads each table, after modulation;
    /// -1 with nothing sounding.
    pub fn live_position(&self, osc: usize) -> f32 {
        self.live_position[osc & 1]
    }

    pub fn all_notes_off(&mut self) {
        for v in self.voices.iter_mut() {
            v.active = false;
            v.gate = false;
            v.killing = false;
            v.amp = Envelope::default();
            v.env2 = Envelope::default();
            v.env3 = Envelope::default();
        }
        self.held_notes.clear();
        self.last_pitch = -1.0;
        self.voice_count = 0;
        self.live_position = [-1.0; 2];
    }

    fn next_random(&mut self) -> f32 {
        let r = &mut self.random_state;
        *r ^= *r << 13;
        *r ^= *r >> 17;
        *r ^= *r << 5;
        (*r & 0xff_ffff) as f32 / 0xff_ffff as f32
    }

    fn start_voice(&mut self, note: i32, velocity: f32) -> usize {
        let mut chosen = self.voices.iter().position(|v| !v.active);

        // Every slot busy: the quietest way out is a voice already fading.
        if chosen.is_none() {
            for (i, v) in self.voices.iter().enumerate() {
                if v.killing && chosen.is_none_or(|c| v.order < self.voices[c].order) {
                    chosen = Some(i);
                }
            }
            if chosen.is_none() {
                for (i, v) in self.voices.iter().enumerate() {
                    if chosen.is_none_or(|c| v.order < self.voices[c].order) {
                        chosen = Some(i);
                    }
                }
            }
        }
        let vi = chosen.expect("there are always voices");

        // The random draws come first, in the C++'s order: voice, LFOs, then
        // osc A's sixteen unison phases and osc B's.
        let random = self.next_random() * 2.0 - 1.0;
        let mut lfo_random = [0.0f32; 2];
        for r in lfo_random.iter_mut() {
            *r = self.next_random() * 2.0 - 1.0;
        }
        let mut phase_random = [[0.0f32; MAX_UNISON]; 2];
        for o in phase_random.iter_mut() {
            for r in o.iter_mut() {
                *r = self.next_random();
            }
        }

        self.note_counter += 1;
        let order = self.note_counter;
        let s = &self.settings;
        let pitch = if s.glide > 0.0 && self.last_pitch >= 0.0 { self.last_pitch } else { note as f32 };
        let free_lfo_phase = self.free_lfo_phase;
        let v = &mut self.voices[vi];

        v.active = true;
        v.gate = true;
        v.killing = false;
        v.kill = 1.0;
        v.note = note;
        v.velocity = velocity;
        v.random = random;
        v.order = order;
        v.target_pitch = note as f32;
        v.pitch = pitch;

        v.amp = Envelope::default();
        v.env2 = Envelope::default();
        v.env3 = Envelope::default();
        v.amp.gate_on();
        v.env2.gate_on();
        v.env3.gate_on();

        for i in 0..2 {
            let lfo = &mut v.lfo[i];
            lfo.phase = if s.lfo[i].retrigger { 0.0 } else { free_lfo_phase[i] };
            lfo.previous = lfo_random[i];
            lfo.held = lfo_random[i];
        }

        for o in 0..2 {
            let osc = &mut v.osc[o];
            let os = &s.osc[o];
            for u in 0..MAX_UNISON {
                osc.phase[u] = wrap(f64::from(os.phase) + f64::from(os.random_phase) * f64::from(phase_random[o][u]));
                osc.last[u] = 0.0;
            }
            osc.last_mono = 0.0;
            osc.position = -1.0;
        }

        v.sub_phase = 0.0;
        v.noise_state[0] = 0x12345u32.wrapping_add((v.order as u32).wrapping_mul(7919));
        v.noise_state[1] = 0x6789u32.wrapping_add((v.order as u32).wrapping_mul(104729));
        v.noise_low = [0.0; 2];
        v.svf = [[Svf::default(); 2]; 2];

        self.last_pitch = note as f32;
        vi
    }

    pub fn note_on(&mut self, note: i32, velocity: f32) {
        let velocity = jlimit(0.0, 1.0, velocity);
        let s = self.settings;

        self.held_notes.retain(|&n| n != note);
        // At most 128 distinct notes: never grows past its capacity.
        self.held_notes.push(note);

        if s.polyphony <= 1 {
            let mut current: Option<usize> = None;
            for (i, v) in self.voices.iter().enumerate() {
                if v.active && !v.killing && current.is_none_or(|c| v.order > self.voices[c].order) {
                    current = Some(i);
                }
            }

            if let Some(c) = current {
                let v = &mut self.voices[c];
                let slide = s.legato && v.gate;
                v.note = note;
                v.target_pitch = note as f32;

                if s.glide <= 0.0 {
                    v.pitch = note as f32;
                }

                if !slide {
                    v.velocity = velocity;
                    v.amp.gate_on();
                    v.env2.gate_on();
                    v.env3.gate_on();
                    for i in 0..2 {
                        if s.lfo[i].retrigger {
                            v.lfo[i].phase = 0.0;
                        }
                    }
                }

                v.gate = true;
                self.last_pitch = note as f32;
                return;
            }

            self.start_voice(note, velocity);
            return;
        }

        // Over the polyphony: the oldest note fades out quickly to make room,
        // a released one before a held one.
        let mut sounding = 0;
        let mut oldest_released: Option<usize> = None;
        let mut oldest: Option<usize> = None;

        for (i, v) in self.voices.iter().enumerate() {
            if !v.active || v.killing {
                continue;
            }
            sounding += 1;
            if !v.gate && oldest_released.is_none_or(|c| v.order < self.voices[c].order) {
                oldest_released = Some(i);
            }
            if oldest.is_none_or(|c| v.order < self.voices[c].order) {
                oldest = Some(i);
            }
        }

        if sounding >= jlimit(1, MAX_POLYPHONY as i32, s.polyphony)
            && let Some(victim) = oldest_released.or(oldest)
        {
            self.voices[victim].killing = true;
        }

        self.start_voice(note, velocity);
    }

    pub fn note_off(&mut self, note: i32) {
        let s = self.settings;

        self.held_notes.retain(|&n| n != note);

        if s.polyphony <= 1 {
            let back = self.held_notes.last().copied();

            for v in self.voices.iter_mut() {
                if !v.active || !v.gate || v.killing || v.note != note {
                    continue;
                }
                if let Some(held) = back {
                    // Back to the note still held, sliding there.
                    v.note = held;
                    v.target_pitch = v.note as f32;
                    if s.glide <= 0.0 {
                        v.pitch = v.target_pitch;
                    }
                    self.last_pitch = v.target_pitch;
                } else {
                    v.gate = false;
                    v.amp.gate_off();
                    v.env2.gate_off();
                    v.env3.gate_off();
                }
            }
            return;
        }

        for v in self.voices.iter_mut() {
            if v.active && v.gate && v.note == note {
                v.gate = false;
                v.amp.gate_off();
                v.env2.gate_off();
                v.env3.gate_off();
            }
        }
    }

    /// Adds to both outputs.
    pub fn process(&mut self, left: &mut [f32], right: &mut [f32]) {
        let n = left.len();
        if n == 0 {
            return;
        }

        let shared = Shared {
            settings: &self.settings,
            tables: [self.tables[0].as_deref(), self.tables[1].as_deref()],
            basic_shapes: self.basic_shapes.as_deref(),
            sample_rate: self.sample_rate,
            pitch_bend: self.pitch_bend,
            mod_wheel: self.mod_wheel,
        };
        for v in self.voices.iter_mut() {
            if v.active {
                render_voice(&shared, &mut self.random_state, v, left, right);
            }
        }

        let mut count = 0;
        let mut newest: Option<&Voice> = None;
        for v in self.voices.iter() {
            if v.active {
                count += 1;
                if !v.killing && newest.is_none_or(|w| v.order > w.order) {
                    newest = Some(v);
                }
            }
        }
        self.voice_count = count;
        for o in 0..2 {
            self.live_position[o] = newest.map_or(-1.0, |v| v.osc[o].position);
        }

        for i in 0..2 {
            self.free_lfo_phase[i] = wrap(self.free_lfo_phase[i] + f64::from(self.settings.lfo[i].rate_hz) * n as f64 / self.sample_rate);
        }
    }
}

/// `Synth::renderVoice`. A free function so the voice can be borrowed
/// mutably while the settings and tables are read.
fn render_voice(sh: &Shared, random_state: &mut u32, v: &mut Voice, left: &mut [f32], right: &mut [f32]) {
    let s = sh.settings;
    let num_samples = left.len();
    let sample_rate = sh.sample_rate;
    let sr = sample_rate as f32;

    let amp_c = EnvCoefficients::new(&s.amp, sample_rate);
    let env2_c = EnvCoefficients::new(&s.env2, sample_rate);
    let env3_c = EnvCoefficients::new(&s.env3, sample_rate);

    let velocity_gain = 1.0 - s.velocity * (1.0 - v.velocity.powf(1.3));
    let kill_step = 1.0 / (0.004 * sr);

    let mut start = 0;
    while start < num_samples && v.active {
        let len = min(CONTROL_BLOCK, num_samples - start);
        let inv_len = 1.0 / len as f32;

        // Glide, a little each block.
        if (v.pitch - v.target_pitch).abs() > 0.0 {
            if s.glide <= 0.0 {
                v.pitch = v.target_pitch;
            } else {
                let coef = 1.0 - (-(len as f32) / (s.glide * 0.25 * sr)).exp();
                v.pitch += (v.target_pitch - v.pitch) * coef;
                if (v.target_pitch - v.pitch).abs() < 0.001 {
                    v.pitch = v.target_pitch;
                }
            }
        }

        // The modulation sources, and the matrix.
        let mut source = [0.0f32; src::COUNT];
        source[src::ENV2] = v.env2.level;
        source[src::ENV3] = v.env3.level;
        source[src::LFO1] = v.lfo[0].value(s.lfo[0].shape);
        source[src::LFO2] = v.lfo[1].value(s.lfo[1].shape);
        source[src::VELOCITY] = v.velocity;
        source[src::NOTE] = (v.note as f32 - 60.0) / 48.0;
        source[src::MOD_WHEEL] = sh.mod_wheel;
        source[src::RANDOM] = v.random;

        let mut m = [0.0f32; dst::COUNT];
        for slot in &s.mod_slots {
            if slot.source > src::NONE && slot.source < src::COUNT as i32 && slot.dest > dst::NONE && slot.dest < dst::COUNT as i32 {
                m[slot.dest as usize] += source[slot.source as usize] * slot.amount;
            }
        }

        v.env2.skip(&env2_c, len);
        v.env3.skip(&env3_c, len);

        for i in 0..2 {
            let rate = s.lfo[i].rate_hz * (4.0 * m[if i == 0 { dst::LFO1_RATE } else { dst::LFO2_RATE }]).exp2();
            v.lfo[i].advance(f64::from(rate) * len as f64 / sample_rate, random_state);
        }

        // The oscillators' settings for this block.
        let mut blocks = [OscBlock::default(); 2];
        let bend = sh.pitch_bend * s.bend_range;

        for o in 0..2 {
            let os = &s.osc[o];
            let b = &mut blocks[o];
            let state = &mut v.osc[o];
            let table = match sh.tables[o] {
                Some(t) if os.on && t.num_frames > 0 => t,
                _ => continue,
            };

            let base = if o == 0 { dst::A_POSITION } else { dst::B_POSITION };
            let position = jlimit(0.0, 1.0, os.position + m[base]);
            let warp_amount = jlimit(0.0, 1.0, os.warp_amount + m[base + 1]);
            let pitch = v.pitch + bend + os.semitones + os.cents * 0.01 + 24.0 * m[base + 2];
            let gain = jlimit(0.0, 1.5, os.level + m[base + 3]);
            let detune = jlimit(0.0, 1.0, os.detune + m[base + 4]);

            b.table = Some(table);
            b.voices = jlimit(1, MAX_UNISON as i32, os.voices) as usize;
            b.pos0 = if state.position < 0.0 { position } else { state.position };
            b.pos1 = position;
            b.warp0 = if state.position < 0.0 { warp_amount } else { state.warp };
            b.warp1 = warp_amount;
            b.gain0 = if state.position < 0.0 { gain } else { state.level };
            b.gain1 = gain;
            state.position = position;
            state.warp = warp_amount;
            state.level = gain;

            let base_increment = f64::from(note_to_hz(pitch)) / sample_rate;
            let spread = 1.2 * detune * detune; // semitones each way at the edges
            let pan = os.pan + m[dst::PAN];

            // Unison: detune evenly spread; pans dealt out from the edges
            // inwards, so neighbouring pitches land on opposite sides.
            let mut sum_squares = 0.0f32;
            let mut weight = [0.0f32; MAX_UNISON];
            let nv = b.voices;
            let spread_of = |u: usize| if nv == 1 { 0.0 } else { -1.0 + 2.0 * u as f32 / (nv - 1) as f32 };

            for u in 0..nv {
                let t = spread_of(u);
                weight[u] = 1.0 - (1.0 - os.blend) * t.abs().sqrt();
                sum_squares += weight[u] * weight[u];
                b.increment[u] = base_increment * f64::from((spread * t / 12.0).exp2());
            }

            let norm = 1.0 / max(1.0e-6, sum_squares).sqrt();

            for u in 0..nv {
                let j = if u % 2 == 0 { u / 2 } else { nv - 1 - u / 2 };
                let t = spread_of(j);
                let p = jlimit(-1.0, 1.0, pan + t * os.width);
                let (sin, cos) = crate::libm::sin_cos_f32((p + 1.0) * F32_PI * 0.25);
                b.gain_l[u] = cos * F32_SQRT2 * weight[u] * norm;
                b.gain_r[u] = sin * F32_SQRT2 * weight[u] * norm;
            }

            let mut top_increment = base_increment * f64::from((spread / 12.0).exp2());
            match os.warp {
                Warp::Sync => top_increment *= 1.0 + 7.0 * f64::from(max(b.warp0, b.warp1)),
                Warp::Mirror => top_increment *= 2.0,
                Warp::Pwm => top_increment *= 1.0 / (1.0 - 0.96 * f64::from(max(b.warp0, b.warp1))),
                _ => {}
            }
            b.level = level_for_increment(top_increment, sample_rate);
        }

        // Sub and noise.
        let sub_gain = jlimit(0.0, 1.5, s.sub_level + m[dst::SUB_LEVEL]);
        let sub_increment = f64::from(note_to_hz(v.pitch + bend + 12.0 * s.sub_octave as f32)) / sample_rate;
        let sub_table: Option<&Mip> = match sh.basic_shapes {
            Some(t) if s.sub_on => Some(t.get(jlimit(0, 3, s.sub_shape) as usize, level_for_increment(sub_increment, sample_rate))),
            _ => None,
        };

        let noise_on = s.noise_on;
        let noise_gain = jlimit(0.0, 1.5, s.noise_level + m[dst::NOISE_LEVEL]);
        let noise_coef = 1.0 - (-F32_TWO_PI * 700.0 / sr).exp();

        // The filter.
        let filter_on = s.filter != FilterType::Off;
        let mut first = SvfCoefficients::default();
        let mut second = SvfCoefficients::default();
        let (mut drive, mut drive_norm) = (0.0f32, 1.0f32);

        if filter_on {
            let octaves = s.key_track * (v.note as f32 - 60.0) / 12.0 + s.env_amount * v.env2.level * 8.0 + m[dst::CUTOFF] * 8.0;
            let cutoff = jlimit(16.0, 0.45 * sr, s.cutoff * octaves.exp2());
            let g = (F32_PI * cutoff / sr).tan();
            let res = jlimit(0.0, 1.0, s.resonance + m[dst::RESONANCE]);
            let four_pole = matches!(s.filter, FilterType::Lp24 | FilterType::Hp24);

            second.set(g, max(0.04, 2.0 - 1.96 * res));
            first.set(g, if four_pole { 1.414 } else { second.k });

            drive = jlimit(0.0, 1.0, s.drive + m[dst::DRIVE]);
            if drive > 0.0 {
                drive = 1.0 + 9.0 * drive;
                drive_norm = 1.0 / soft_clip(min(drive, 3.0));
            }
        }

        let amp_mod = max(0.0, 1.0 + m[dst::AMP]);

        for i in 0..len {
            let t = (i + 1) as f32 * inv_len;
            let (mut l, mut r) = (0.0f32, 0.0f32);

            for o in 0..2 {
                let b = &blocks[o];
                let Some(table) = b.table else { continue };
                let os = &s.osc[o];
                let other = v.osc[1 - o].last_mono;
                let state = &mut v.osc[o];
                let pos = b.pos0 + (b.pos1 - b.pos0) * t;
                let wa = b.warp0 + (b.warp1 - b.warp0) * t;
                let gain = b.gain0 + (b.gain1 - b.gain0) * t;

                let frame_pos = pos * (table.num_frames - 1) as f32;
                let f0 = min(frame_pos as usize, table.num_frames - 1);
                let f1 = min(f0 + 1, table.num_frames - 1);
                let ff = frame_pos - f0 as f32;
                let t0 = table.get(f0, b.level);
                let t1 = table.get(f1, b.level);

                let (mut osc_l, mut osc_r, mut mono) = (0.0f32, 0.0f32, 0.0f32);

                for u in 0..b.voices {
                    let ph = state.phase[u];
                    let mut rp = ph;
                    let mut window_gain = 1.0f32;

                    match os.warp {
                        Warp::Off | Warp::Fold => {}
                        Warp::Sync => {
                            rp = wrap(ph * (1.0 + 7.0 * f64::from(wa)));
                            window_gain = 1.0 - min(1.0, wa * 4.0) * (1.0 - (F32_PI * ph as f32).sin());
                        }
                        Warp::Bend => {
                            let e = 1.0 / (1.0 + 8.0 * f64::from(wa));
                            rp = ph / (ph + (1.0 - ph) * e);
                        }
                        Warp::Pwm => {
                            let w = 0.5 - 0.48 * f64::from(wa);
                            rp = if ph < w { ph * 0.5 / w } else { 0.5 + (ph - w) * 0.5 / (1.0 - w) };
                        }
                        Warp::Mirror => {
                            let mm = if ph < 0.5 { 2.0 * ph } else { 2.0 - 2.0 * ph };
                            rp = wrap(ph + (mm - ph) * f64::from(wa));
                        }
                        Warp::Fm => rp = wrap(ph + 2.0 * f64::from(wa) * f64::from(other)),
                        Warp::Feedback => rp = wrap(ph + 0.6 * f64::from(wa) * f64::from(state.last[u])),
                    }

                    let a = read_cubic(t0, rp);
                    let mut x = if f1 == f0 { a } else { a + ff * (read_cubic(t1, rp) - a) };

                    if os.warp == Warp::Fold {
                        x = triangle_fold(x * (1.0 + 6.0 * wa));
                    }

                    x *= window_gain;
                    state.last[u] = x;
                    mono += x;
                    osc_l += x * b.gain_l[u];
                    osc_r += x * b.gain_r[u];

                    let next = ph + b.increment[u];
                    state.phase[u] = if next >= 1.0 { next - 1.0 } else { next };
                }

                state.last_mono = mono / b.voices as f32;
                l += osc_l * gain;
                r += osc_r * gain;
            }

            if let Some(sub) = sub_table {
                let x = read_cubic(sub, v.sub_phase) * sub_gain;
                l += x;
                r += x;
                v.sub_phase += sub_increment;
                if v.sub_phase >= 1.0 {
                    v.sub_phase -= 1.0;
                }
            }

            if noise_on {
                for ch in 0..2 {
                    let st = &mut v.noise_state[ch];
                    *st ^= *st << 13;
                    *st ^= *st >> 17;
                    *st ^= *st << 5;
                    let white = (*st as i32) as f32 * (1.0 / 2147483648.0);
                    let low = &mut v.noise_low[ch];
                    *low += (white - *low) * noise_coef;
                    let c = s.noise_colour;
                    let coloured = if c < 0.5 { *low * 2.0 + (white - *low * 2.0) * (c * 2.0) } else { white - *low * (c - 0.5) * 2.0 };
                    *(if ch == 0 { &mut l } else { &mut r }) += coloured * noise_gain * 0.5;
                }
            }

            if filter_on {
                let mut io = [l, r];
                for (ch, sample) in io.iter_mut().enumerate() {
                    let mut x = *sample;
                    if drive > 0.0 {
                        x = soft_clip(x * drive) * drive_norm;
                    }
                    let (low, band, high) = v.svf[0][ch].run(x, &first);
                    x = match s.filter {
                        FilterType::Lp12 => low,
                        FilterType::Hp12 => high,
                        FilterType::Bp12 => band * first.k,
                        FilterType::Notch => low + high,
                        FilterType::Lp24 => v.svf[1][ch].run(low, &second).0,
                        FilterType::Hp24 => v.svf[1][ch].run(high, &second).2,
                        FilterType::Off => x,
                    };
                    *sample = x;
                }
                l = io[0];
                r = io[1];
            }

            let mut g = v.amp.next(&amp_c) * velocity_gain * amp_mod;

            if v.killing {
                v.kill -= kill_step;
                if v.kill <= 0.0 {
                    v.kill = 0.0;
                    v.active = false;
                }
                g *= v.kill;
            }

            left[start + i] += l * g;
            right[start + i] += r * g;
        }

        if v.amp.stage == Stage::Idle {
            v.active = false;
        }
        start += CONTROL_BLOCK;
    }

    if !v.active {
        v.gate = false;
        v.killing = false;
    }
}
