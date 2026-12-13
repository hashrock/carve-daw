//! An 808-style drum machine: a port of carve-daw's `DrumSynthKernel`
//! (src/plugins/DrumSynthKernel.{h,cpp}), meant to render the same samples.
//! The app plays it as a ported kernel (`KernelEffect`, through
//! kernels::Ported<DrumSynthKernel>); carve-core's own song renderer and the
//! web playground play the same voices as an `Instrument`.
//!
//! One voice per drum, the way the original had one circuit per drum, every
//! voice a one-shot. The hat is six square waves at the 808's own frequencies,
//! band-passed and high-passed; closed and open are the same voice with two
//! decay times, so the closed hat chokes the open one.
//!
//! Notes follow the General MIDI kit:
//!
//!   36 kick   37 rim   38/40 snare   39 clap   41/43 low tom   42/44 closed hat
//!   45/47 mid tom   46 open hat   48/50 high tom   56 cowbell
//!
//! Matching the C++ sample for sample is the point, so the arithmetic is
//! written in the C++'s order with its types: `f64` voices, `f32` settings
//! (they are `CachedValue<float>` there), and an `f32` level-to-gain. Rust
//! never fuses a multiply and an add; the C++ only matches it when built with
//! `-ffp-contract=off` (CMakeLists.txt's CARVE_PORTED_KERNEL_SOURCES).
//! `carve-render --check-rust-ports` plays both and compares them.

use serde::Deserialize;

use crate::effects::{Context, KernelEffect, round_to_int};
use crate::event::{Event, TimedEvent};
use crate::instrument::{Instrument, Update, render_split};

// ---------------------------------------------------------------------------
// Settings

/// Every knob, in the parameter's own units. Field order is the C++'s
/// parameter order.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Params {
    pub kick_tune: f32,
    pub kick_decay: f32,
    pub kick_sweep: f32,
    pub kick_drive: f32,
    pub kick_click: f32,
    pub snare_snappy: f32,
    pub snare_decay: f32,
    pub clap_decay: f32,
    pub closed_hat_decay: f32,
    pub open_hat_decay: f32,
    pub tom_decay: f32,
    pub kick_level: f32,
    pub rim_level: f32,
    pub snare_level: f32,
    pub clap_level: f32,
    pub closed_hat_level: f32,
    pub open_hat_level: f32,
    pub tom_level: f32,
    pub cowbell_level: f32,
}

impl Default for Params {
    fn default() -> Self {
        Params {
            kick_tune: 50.0,
            kick_decay: 0.5,
            kick_sweep: 0.5,
            kick_drive: 0.2,
            kick_click: 0.25,
            snare_snappy: 0.6,
            snare_decay: 0.05,
            clap_decay: 0.05,
            closed_hat_decay: 0.06,
            open_hat_decay: 0.5,
            tom_decay: 0.35,
            kick_level: 0.0,
            rim_level: 0.0,
            snare_level: 0.0,
            clap_level: 0.0,
            closed_hat_level: 0.0,
            open_hat_level: 0.0,
            tom_level: 0.0,
            cowbell_level: 0.0,
        }
    }
}

/// (JSON name, range, field). The ranges are the C++ parameters' ranges; a
/// value outside one is clipped, as `AutomatableParameter::setParameterValue`
/// clips it.
type Field = (&'static str, f32, f32, fn(&mut Params) -> &mut f32);

const LEVEL: (f32, f32) = (-24.0, 6.0);

const FIELDS: &[Field] = &[
    ("kickTune", 30.0, 90.0, |p| &mut p.kick_tune),
    ("kickDecay", 0.1, 2.0, |p| &mut p.kick_decay),
    ("kickSweep", 0.0, 1.0, |p| &mut p.kick_sweep),
    ("kickDrive", 0.0, 1.0, |p| &mut p.kick_drive),
    ("kickClick", 0.0, 1.0, |p| &mut p.kick_click),
    ("snareSnappy", 0.0, 1.0, |p| &mut p.snare_snappy),
    ("snareDecay", 0.05, 0.6, |p| &mut p.snare_decay),
    ("clapDecay", 0.05, 0.8, |p| &mut p.clap_decay),
    ("closedHatDecay", 0.02, 0.3, |p| &mut p.closed_hat_decay),
    ("openHatDecay", 0.1, 1.5, |p| &mut p.open_hat_decay),
    ("tomDecay", 0.1, 1.0, |p| &mut p.tom_decay),
    ("kickLevel", LEVEL.0, LEVEL.1, |p| &mut p.kick_level),
    ("rimLevel", LEVEL.0, LEVEL.1, |p| &mut p.rim_level),
    ("snareLevel", LEVEL.0, LEVEL.1, |p| &mut p.snare_level),
    ("clapLevel", LEVEL.0, LEVEL.1, |p| &mut p.clap_level),
    ("closedHatLevel", LEVEL.0, LEVEL.1, |p| &mut p.closed_hat_level),
    ("openHatLevel", LEVEL.0, LEVEL.1, |p| &mut p.open_hat_level),
    ("tomLevel", LEVEL.0, LEVEL.1, |p| &mut p.tom_level),
    ("cowbellLevel", LEVEL.0, LEVEL.1, |p| &mut p.cowbell_level),
];

/// The factory presets (carve-daw src/plugins/presets/DrumSynthPresets.cpp).
/// A preset is the settings it moves away from the default; loading one puts
/// everything else back to default, as `replaceSettings` does.
pub const PRESETS: &[(&str, &[(&str, f64)])] = &[
    ("808 Classic", &[("kickDecay", 0.8)]),
    ("Trap Boom", &[
        ("kickTune", 44.0), ("kickDecay", 1.6), ("kickSweep", 0.35), ("kickDrive", 0.35),
        ("kickClick", 0.15), ("kickLevel", 2.0),
        ("snareSnappy", 0.75), ("snareDecay", 0.18), ("clapDecay", 0.25),
        ("closedHatDecay", 0.035), ("closedHatLevel", -3.0), ("openHatDecay", 0.35),
    ]),
    ("Punchy House", &[
        ("kickTune", 54.0), ("kickDecay", 0.42), ("kickSweep", 0.6), ("kickDrive", 0.35),
        ("kickClick", 0.5), ("kickLevel", 1.0),
        ("clapDecay", 0.3), ("clapLevel", 1.0),
        ("closedHatDecay", 0.05), ("openHatDecay", 0.32),
    ]),
    ("Techno Rumble", &[
        ("kickTune", 47.0), ("kickDecay", 1.0), ("kickSweep", 0.55), ("kickDrive", 0.7),
        ("kickClick", 0.4), ("kickLevel", 1.0),
        ("closedHatDecay", 0.04), ("openHatDecay", 0.25), ("clapDecay", 0.35),
    ]),
    ("Hard Distorted", &[
        ("kickTune", 52.0), ("kickDecay", 0.7), ("kickSweep", 0.7), ("kickDrive", 1.0),
        ("kickClick", 0.8),
        ("snareSnappy", 0.9), ("snareDecay", 0.22), ("snareLevel", 2.0),
    ]),
    ("Lo-Fi Dusty", &[
        ("kickTune", 52.0), ("kickDecay", 0.5), ("kickDrive", 0.5), ("kickClick", 0.08),
        ("snareSnappy", 0.35), ("snareDecay", 0.15),
        ("closedHatDecay", 0.05), ("closedHatLevel", -8.0), ("openHatLevel", -8.0), ("rimLevel", -3.0),
    ]),
    ("Tight Funk", &[
        ("kickTune", 58.0), ("kickDecay", 0.3), ("kickClick", 0.6),
        ("snareSnappy", 0.85), ("snareDecay", 0.12), ("snareLevel", 2.0),
        ("closedHatDecay", 0.03), ("openHatDecay", 0.2), ("tomDecay", 0.25),
    ]),
    ("Big Room Clap", &[
        ("kickTune", 50.0), ("kickDecay", 0.6), ("kickDrive", 0.45), ("kickClick", 0.45),
        ("clapDecay", 0.55), ("clapLevel", 3.0),
        ("snareDecay", 0.3), ("openHatDecay", 0.6), ("tomDecay", 0.6),
    ]),
];

/// The parameters, as the app's table (`DrumSynthKernel::parameters`) and
/// a ported kernel's block have them: one per knob, in FIELDS order.
pub const NUM_PARAMS: usize = 19;

impl Params {
    /// The knobs from a block's parameters, as the C++ reads them: in the
    /// table's order, as they are (the host keeps them in range).
    pub fn from_slice(p: &[f32]) -> Params {
        let mut params = Params::default();
        for (field, value) in FIELDS.iter().zip(p) {
            *(field.3)(&mut params) = *value;
        }
        params
    }

    /// Sets one knob by its JSON name. The value goes through `f32` the way
    /// the C++ tree's double goes into a `CachedValue<float>`, then is
    /// clipped to the parameter's range.
    pub fn set(&mut self, name: &str, value: f64) -> Result<(), String> {
        let (_, lo, hi, field) = FIELDS.iter().find(|f| f.0 == name).ok_or_else(|| format!("drumSynth: unknown setting '{name}'"))?;
        *field(self) = jlimit(*lo, *hi, value as f32);
        Ok(())
    }

    pub fn preset(index: usize) -> Params {
        let mut p = Params::default();
        for &(name, value) in PRESETS[index].1 {
            p.set(name, value).expect("preset names a known setting");
        }
        p
    }
}

/// `{ "preset": <index or name>, ...any knob by name }`. Knobs given override
/// the preset's.
#[derive(Deserialize)]
#[serde(untagged)]
pub enum PresetRef {
    Index(usize),
    Name(String),
}

pub fn find_preset(r: &PresetRef) -> Result<usize, String> {
    match r {
        PresetRef::Index(i) if *i < PRESETS.len() => Ok(*i),
        PresetRef::Index(i) => Err(format!("drumSynth: no preset {i} (0..{})", PRESETS.len() - 1)),
        PresetRef::Name(n) => PRESETS.iter().position(|p| p.0 == n).ok_or_else(|| format!("drumSynth: no preset '{n}'")),
    }
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct Settings {
    preset: Option<PresetRef>,
    // Each Option<f64>: present overrides the preset, absent keeps it.
    kick_tune: Option<f64>,
    kick_decay: Option<f64>,
    kick_sweep: Option<f64>,
    kick_drive: Option<f64>,
    kick_click: Option<f64>,
    snare_snappy: Option<f64>,
    snare_decay: Option<f64>,
    clap_decay: Option<f64>,
    closed_hat_decay: Option<f64>,
    open_hat_decay: Option<f64>,
    tom_decay: Option<f64>,
    kick_level: Option<f64>,
    rim_level: Option<f64>,
    snare_level: Option<f64>,
    clap_level: Option<f64>,
    closed_hat_level: Option<f64>,
    open_hat_level: Option<f64>,
    tom_level: Option<f64>,
    cowbell_level: Option<f64>,
}

impl Settings {
    fn overrides(&self) -> [Option<f64>; 19] {
        [
            self.kick_tune, self.kick_decay, self.kick_sweep, self.kick_drive, self.kick_click,
            self.snare_snappy, self.snare_decay, self.clap_decay, self.closed_hat_decay,
            self.open_hat_decay, self.tom_decay, self.kick_level, self.rim_level, self.snare_level,
            self.clap_level, self.closed_hat_level, self.open_hat_level, self.tom_level,
            self.cowbell_level,
        ]
    }
}

pub fn params_from_json(spec: &serde_json::Value) -> Result<Params, String> {
    let s: Settings = super::settings_from_json(spec).map_err(|e| format!("drumSynth: {e}"))?;
    let mut p = match &s.preset {
        Some(r) => Params::preset(find_preset(r)?),
        None => Params::default(),
    };
    // `overrides` lists the fields in FIELDS order.
    for (value, field) in s.overrides().iter().zip(FIELDS) {
        if let Some(v) = value {
            p.set(field.0, *v)?;
        }
    }
    Ok(p)
}

pub fn from_json(spec: &serde_json::Value) -> Result<Box<dyn Instrument>, String> {
    Ok(Box::new(DrumSynth::new(params_from_json(spec)?)))
}

/// New knob values for a kit that is playing. Ringing drums keep going; the
/// next hit (and the level, read per block as in the C++) uses the new ones.
pub fn prepare_update(spec: &serde_json::Value, _sample_rate: f64) -> Result<Update, String> {
    Ok(Box::new(params_from_json(spec)?))
}

// ---------------------------------------------------------------------------
// The C++'s helpers, kept to its exact operations.

/// `juce::jlimit`: NaN passes through, as it does there.
fn jlimit(lo: f32, hi: f32, v: f32) -> f32 {
    if v < lo { lo } else if hi < v { hi } else { v }
}

/// `juce::jmin`/`jmax`, which are not `f64::min`/`max`: those treat NaN
/// differently, and the point here is to make the same choices.
fn jmin(a: f64, b: f64) -> f64 {
    if b < a { b } else { a }
}
fn jmax(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}

const TWO_PI: f64 = std::f64::consts::TAU;

// The six oscillators behind the 808's hat and cymbal, at the frequencies the
// service manual gives: not harmonically related, which is the whole point.
const HAT_FREQUENCIES: [f64; 6] = [205.3, 304.4, 369.6, 522.7, 540.0, 800.0];
// ...and the two behind the cowbell.
const COWBELL_FREQUENCIES: [f64; 2] = [587.0, 845.0];

fn sine(phase: f64) -> f64 {
    (phase * TWO_PI).sin()
}
fn square(phase: f64) -> f64 {
    if phase < 0.5 { 1.0 } else { -1.0 }
}

fn advance(phase: &mut f64, freq: f64, rate: f64) {
    *phase += freq / rate;
    if *phase >= 1.0 {
        *phase -= phase.floor();
    }
}

/// Per-sample multiplier for a decay that falls to 1/e in `seconds`.
fn decay_coefficient(seconds: f64, rate: f64) -> f64 {
    (-1.0 / (jmax(0.001, seconds) * rate)).exp()
}

fn soft_clip(x: f64, gain: f64) -> f64 {
    (x * gain).tanh() / jmax(1.0, gain).tanh()
}

/// `te::dbToGain`: single precision, `powf`, as tracktion has it.
fn db_to_gain(db: f32) -> f32 {
    10.0f32.powf(db * (1.0f32 / 20.0f32))
}

/// Zavalishin's trapezoidal state-variable filter: stable at any cutoff,
/// which the hat needs -- its band sits at 10kHz.
#[derive(Clone, Copy)]
struct Svf {
    k: f64,
    a1: f64,
    a2: f64,
    a3: f64,
    ic1: f64,
    ic2: f64,
}

impl Default for Svf {
    fn default() -> Self {
        Svf { k: 1.0, a1: 0.0, a2: 0.0, a3: 0.0, ic1: 0.0, ic2: 0.0 }
    }
}

impl Svf {
    fn set(&mut self, fc: f64, q: f64, rate: f64) {
        let g = (std::f64::consts::PI * jmin(fc, rate * 0.49) / rate).tan();
        self.k = 1.0 / q;
        self.a1 = 1.0 / (1.0 + g * (g + self.k));
        self.a2 = g * self.a1;
        self.a3 = g * self.a2;
    }

    fn reset(&mut self) {
        self.ic1 = 0.0;
        self.ic2 = 0.0;
    }

    /// (low, band, high) for one sample.
    fn process(&mut self, input: f64) -> (f64, f64, f64) {
        let v3 = input - self.ic2;
        let v1 = self.a1 * self.ic1 + self.a2 * v3;
        let v2 = self.ic2 + self.a2 * self.ic1 + self.a3 * v3;
        self.ic1 = 2.0 * v1 - self.ic1;
        self.ic2 = 2.0 * v2 - self.ic2;
        (v2, v1, input - self.k * v1 - v2)
    }
}

// ---------------------------------------------------------------------------
// The machine

/// The drums, in the C++ enum's order -- which is also the order the voices
/// render in, and so the order they draw from the shared noise generator.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Drum {
    Kick,
    Rim,
    Snare,
    Clap,
    ClosedHat,
    OpenHat,
    LowTom,
    MidTom,
    HighTom,
    Cowbell,
}

const NUM_DRUMS: usize = 10;

impl Drum {
    const ALL: [Drum; NUM_DRUMS] = [
        Drum::Kick, Drum::Rim, Drum::Snare, Drum::Clap, Drum::ClosedHat,
        Drum::OpenHat, Drum::LowTom, Drum::MidTom, Drum::HighTom, Drum::Cowbell,
    ];

    pub fn for_note(note: u8) -> Option<Drum> {
        Some(match note {
            36 => Drum::Kick,
            37 => Drum::Rim,
            38 | 40 => Drum::Snare,
            39 => Drum::Clap,
            41 | 43 => Drum::LowTom,
            42 | 44 => Drum::ClosedHat,
            45 | 47 => Drum::MidTom,
            46 => Drum::OpenHat,
            48 | 50 => Drum::HighTom,
            56 => Drum::Cowbell,
            _ => return None, // no drum on this key: silence, not a wrong drum
        })
    }
}

#[derive(Clone, Copy)]
struct Voice {
    drum: Drum,
    active: bool,
    t: f64, // seconds since the hit
    gain: f64,
    amp: f64,
    amp_coef: f64,
    pitch_env: f64,
    pitch_coef: f64,
    burst: f64, // a second, faster decay (noise, click)
    burst_coef: f64,
    decay_seconds: f64,
    base_freq: f64,
    sweep: f64,
    drive: f64,
    click: f64,
    snappy: f64,
    phase: [f64; 6],
    filter_a: Svf,
    filter_b: Svf,
}

impl Voice {
    fn new(drum: Drum) -> Voice {
        Voice {
            drum,
            active: false,
            t: 0.0,
            gain: 1.0,
            amp: 0.0,
            amp_coef: 0.0,
            pitch_env: 0.0,
            pitch_coef: 0.0,
            burst: 0.0,
            burst_coef: 0.0,
            decay_seconds: 0.3,
            base_freq: 50.0,
            sweep: 0.0,
            drive: 0.0,
            click: 0.25,
            snappy: 0.6,
            phase: [0.0; 6],
            filter_a: Svf::default(),
            filter_b: Svf::default(),
        }
    }
}

/// xorshift32, shared by every voice as in the C++: the order voices draw from
/// it is part of the sound.
struct Noise(u32);

impl Noise {
    fn next(&mut self) -> f64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 17;
        self.0 ^= self.0 << 5;
        f64::from(self.0) / 2147483648.0 - 1.0
    }
}

/// What a ported kernel reports after a block (`DrumSynthKernel::
/// publishMeters` reads them back in this order): each drum's hits in the
/// block, then whether a voice still rings each drum (1 or 0), in `Drum`'s
/// order.
pub const NUM_METERS: usize = 2 * NUM_DRUMS;

pub struct DrumSynth {
    params: Params,
    rate: f64,
    voices: [Voice; NUM_DRUMS],
    noise: Noise,
    hits: [u32; NUM_DRUMS], // this block's, for the meters
    meters: [f32; NUM_METERS],
}

impl Default for DrumSynth {
    fn default() -> Self {
        DrumSynth::new(Params::default())
    }
}

impl DrumSynth {
    pub fn new(params: Params) -> DrumSynth {
        DrumSynth {
            params,
            rate: 44100.0,
            voices: Drum::ALL.map(Voice::new),
            noise: Noise(0x9e3779b9),
            hits: [0; NUM_DRUMS],
            meters: [0.0; NUM_METERS],
        }
    }

    /// `DrumSynthKernel::publishActivity`, plus the hits the C++ counts into
    /// its Shared as they happen. The hats share a circuit, so the voice
    /// says which of the two it rings.
    fn publish(&mut self) {
        for (i, drum) in Drum::ALL.into_iter().enumerate() {
            let slot = if drum == Drum::OpenHat { Drum::ClosedHat } else { drum };
            let v = &self.voices[slot as usize];
            self.meters[i] = self.hits[i] as f32;
            self.meters[NUM_DRUMS + i] = if v.active && v.drum == drum { 1.0 } else { 0.0 };
        }
    }

    fn kill_all(&mut self) {
        for v in &mut self.voices {
            v.active = false;
            v.filter_a.reset();
            v.filter_b.reset();
        }
    }

    fn trigger(&mut self, drum: Drum, velocity: f32) {
        let p = &self.params;
        let rate = self.rate;
        // Both hats are one circuit: hitting either restarts it, which is how
        // the closed hat chokes the open one.
        let slot = if drum == Drum::OpenHat { Drum::ClosedHat } else { drum };
        self.hits[drum as usize] = self.hits[drum as usize].wrapping_add(1);
        let v = &mut self.voices[slot as usize];

        v.drum = drum;
        v.active = true;
        v.t = 0.0;
        let level = match drum {
            Drum::Kick => p.kick_level,
            Drum::Rim => p.rim_level,
            Drum::Snare => p.snare_level,
            Drum::Clap => p.clap_level,
            Drum::ClosedHat => p.closed_hat_level,
            Drum::OpenHat => p.open_hat_level,
            Drum::Cowbell => p.cowbell_level,
            Drum::LowTom | Drum::MidTom | Drum::HighTom => p.tom_level,
        };
        // Velocity and the drum's own level, folded into one gain at the hit.
        // The level's gain is computed in f32 and only then widened, as
        // `te::dbToGain` returns a float.
        v.gain = (0.25 + 0.75 * f64::from(velocity)) * f64::from(db_to_gain(level));
        v.amp = 1.0;
        v.pitch_env = 1.0;
        v.burst = 1.0;

        // The oscillators keep running between hits (as the circuits do), so
        // only the pitched drums, whose attack depends on where the wave
        // starts, reset. The filters are not reset either: only a kill is.
        match drum {
            Drum::Kick => {
                v.base_freq = f64::from(p.kick_tune);
                v.sweep = f64::from(p.kick_sweep);
                v.drive = f64::from(p.kick_drive);
                v.click = f64::from(p.kick_click);
                v.decay_seconds = f64::from(p.kick_decay);
                v.amp_coef = decay_coefficient(v.decay_seconds, rate);
                v.pitch_coef = decay_coefficient(0.045, rate); // the drop-in
                v.burst_coef = decay_coefficient(0.004, rate); // the click
                v.filter_b.set(3000.0, 0.7, rate); // high-pass on the click's noise
                v.phase = [0.0; 6];
            }
            Drum::Snare => {
                v.snappy = f64::from(p.snare_snappy);
                v.decay_seconds = f64::from(p.snare_decay);
                v.amp_coef = decay_coefficient(v.decay_seconds, rate); // the noise
                v.burst_coef = decay_coefficient(v.decay_seconds * 0.55, rate); // the two-tone body, shorter
                v.pitch_coef = decay_coefficient(0.02, rate);
                v.filter_a.set(1200.0, 0.7, rate); // high-pass on the noise
                v.phase = [0.0; 6];
            }
            Drum::Clap => {
                v.burst = 0.0; // amp is the only envelope here; see the idle test in render_voice_sample
                v.decay_seconds = f64::from(p.clap_decay);
                v.amp_coef = decay_coefficient(v.decay_seconds, rate);
                v.filter_a.set(1100.0, 1.3, rate); // the band the clap lives in
            }
            Drum::ClosedHat | Drum::OpenHat => {
                v.burst = 0.0; // likewise
                v.decay_seconds = f64::from(if drum == Drum::OpenHat { p.open_hat_decay } else { p.closed_hat_decay });
                v.amp_coef = decay_coefficient(v.decay_seconds, rate);
                v.filter_a.set(10000.0, 1.5, rate); // band-pass: the sizzle
                v.filter_b.set(7500.0, 0.7, rate); // high-pass: and nothing below it
            }
            Drum::LowTom | Drum::MidTom | Drum::HighTom => {
                let (base, length) = match drum {
                    Drum::LowTom => (80.0, 1.0),
                    Drum::MidTom => (120.0, 0.85),
                    _ => (165.0, 0.7),
                };
                v.base_freq = base;
                v.decay_seconds = f64::from(p.tom_decay) * length;
                v.amp_coef = decay_coefficient(v.decay_seconds, rate);
                v.pitch_coef = decay_coefficient(0.06, rate);
                v.burst_coef = decay_coefficient(0.015, rate); // the 808 tom's puff of noise
                v.filter_a.set(2000.0, 0.7, rate);
                v.phase = [0.0; 6];
            }
            Drum::Rim => {
                v.base_freq = 480.0;
                v.decay_seconds = 0.05;
                v.amp_coef = decay_coefficient(v.decay_seconds, rate);
                v.pitch_coef = decay_coefficient(0.005, rate);
                v.burst_coef = decay_coefficient(0.006, rate);
                v.filter_a.set(3000.0, 0.7, rate);
                v.phase = [0.0; 6];
            }
            Drum::Cowbell => {
                v.decay_seconds = 0.32;
                v.amp_coef = decay_coefficient(v.decay_seconds, rate);
                v.burst_coef = decay_coefficient(0.02, rate); // the clank before the ring
                v.filter_a.set(2640.0, 1.0, rate);
            }
        }
    }

    /// Renders into `out` mono, adding, voice after voice -- each voice runs
    /// its whole span before the next starts, as in the C++, so the noise
    /// generator is drawn from in the same order.
    fn render_span(&mut self, out: &mut [f32]) {
        // In C++ renderVoiceSample is a member that reaches the voice, the
        // noise and the rate through `this`. Here the borrows have to be split
        // up front: a voice borrowed mutably out of `self.voices` cannot
        // coexist with `&mut self` for the noise.
        let DrumSynth { voices, noise, rate, .. } = self;
        for v in voices.iter_mut() {
            if !v.active {
                continue;
            }
            for s in out.iter_mut() {
                if !v.active {
                    break;
                }
                *s += render_voice_sample(v, noise, *rate);
            }
        }
    }

    fn handle(&mut self, e: &Event) {
        match *e {
            // JUCE's isNoteOn() is false for velocity 0: that is a note-off.
            Event::NoteOn { note, velocity } if velocity > 0.0 => {
                if let Some(d) = Drum::for_note(note) {
                    self.trigger(d, velocity);
                }
            }
            // The C++ kills the voices when tracktion flags the block as
            // all-notes-off, before any of the block renders; here it is an
            // event at its own offset.
            Event::AllNotesOff => self.kill_all(),
            _ => {} // every drum is a one-shot: note-offs are ignored
        }
    }
}

fn render_voice_sample(v: &mut Voice, noise: &mut Noise, rate: f64) -> f32 {
    let out;

    match v.drum {
        Drum::Kick => {
            // A sine that starts up to five times too high and drops to pitch
            // in about 50ms, plus a click (a pulse and a tick of high-passed
            // noise), pushed into a soft clip by Drive.
            let freq = v.base_freq * (1.0 + 5.0 * v.sweep * v.pitch_env);
            advance(&mut v.phase[0], freq, rate);
            let (_, _, high) = v.filter_b.process(noise.next());
            let click = v.click * v.burst * (1.2 + 2.0 * high);
            let body = sine(v.phase[0]) * v.amp + click;
            out = soft_clip(body, 1.0 + 8.0 * v.drive) * 1.4; // the loudest drum in the kit
            v.amp *= v.amp_coef;
            v.pitch_env *= v.pitch_coef;
            v.burst *= v.burst_coef;
        }
        Drum::Snare => {
            // Two bridged-T tones for the shell, high-passed noise for the
            // wires. Snappy is how much of the noise gets in.
            let bend = 1.0 + 0.6 * v.pitch_env;
            advance(&mut v.phase[0], 180.0 * bend, rate);
            advance(&mut v.phase[1], 330.0 * bend, rate);
            let body = (sine(v.phase[0]) + 0.7 * sine(v.phase[1])) * v.burst * 0.55;
            let (_, _, high) = v.filter_a.process(noise.next());
            out = body + high * v.amp * v.snappy * 0.9;
            v.amp *= v.amp_coef;
            v.burst *= v.burst_coef;
            v.pitch_env *= v.pitch_coef;
        }
        Drum::Clap => {
            // Band-passed noise under three quick bursts 10ms apart, then a
            // tail: the stepped envelope is what reads as several hands.
            let env = if v.t < 0.03 {
                (-(v.t % 0.01) / 0.0035).exp() // `%` on f64 is C's fmod
            } else {
                v.amp *= v.amp_coef;
                v.amp * 0.9
            };
            let (_, band, _) = v.filter_a.process(noise.next());
            out = band * env * 2.5;
        }
        Drum::ClosedHat | Drum::OpenHat => {
            // Six squares summed, band-passed at 10kHz, high-passed at 7.5kHz,
            // and a plain decay. Nothing else: this is the circuit.
            let mut sum = 0.0;
            for (phase, freq) in v.phase.iter_mut().zip(HAT_FREQUENCIES) {
                advance(phase, freq, rate);
                sum += square(*phase);
            }
            let (_, band, _) = v.filter_a.process(sum / 6.0);
            let (_, _, high) = v.filter_b.process(band);
            out = high * v.amp * 3.6;
            v.amp *= v.amp_coef;
        }
        Drum::LowTom | Drum::MidTom | Drum::HighTom => {
            // A sine with a gentler pitch drop than the kick, and the puff of
            // high-passed noise the 808 toms open with.
            advance(&mut v.phase[0], v.base_freq * (1.0 + 1.0 * v.pitch_env), rate);
            let (_, _, high) = v.filter_a.process(noise.next());
            out = sine(v.phase[0]) * v.amp * 0.85 + high * v.burst * 0.25;
            v.amp *= v.amp_coef;
            v.pitch_env *= v.pitch_coef;
            v.burst *= v.burst_coef;
        }
        Drum::Rim => {
            // A very short, hard-clipped tone with a tick of noise on top.
            advance(&mut v.phase[0], v.base_freq * (1.0 + 0.8 * v.pitch_env), rate);
            let (_, _, high) = v.filter_a.process(noise.next());
            out = soft_clip(sine(v.phase[0]) * v.amp, 4.0) * 0.7 + high * v.burst * 0.6;
            v.amp *= v.amp_coef;
            v.pitch_env *= v.pitch_coef;
            v.burst *= v.burst_coef;
        }
        Drum::Cowbell => {
            // Two squares a fifth-and-a-bit apart, band-passed for the clank,
            // with a bit of the raw pair kept so the pitch stays audible.
            let mut sum = 0.0;
            for (phase, freq) in v.phase.iter_mut().zip(COWBELL_FREQUENCIES) {
                advance(phase, freq, rate);
                sum += square(*phase);
            }
            sum *= 0.5;
            let (_, band, _) = v.filter_a.process(sum);
            let env = 0.6 * v.burst + 0.4 * v.amp;
            out = (band * 0.8 + sum * 0.25) * env * 1.5;
            v.amp *= v.amp_coef;
            v.burst *= v.burst_coef;
        }
    }

    v.t += 1.0 / rate;

    // Every envelope decays for good, so the voice is over once the slowest is
    // below hearing. The clap's stepped start keeps amp at 1 for its first
    // 30ms, which is why it needs burst at 0 rather than a test on t.
    if v.amp < 1.0e-4 && v.burst < 1.0e-4 {
        v.active = false;
    }

    (out * v.gain) as f32
}

/// juce::MidiMessage::isNoteOn: a note-on of velocity 0 is not one.
fn is_note_on(data: &[u8]) -> bool {
    data[0] & 0xf0 == 0x90 && data[2] != 0
}

/// juce::MidiMessage::getFloatVelocity, a float.
fn float_velocity(data: &[u8]) -> f32 {
    f32::from(data[2]) * (1.0f32 / 127.0)
}

/// As the app plays it: `DrumSynthKernel::prepare` and `process`, line for
/// line. The knobs come in every block; a hit reads them when it lands.
impl KernelEffect for DrumSynth {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        // The C++ only takes the rate: what rings keeps ringing.
        self.rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        if channels.is_empty() || p.len() < NUM_PARAMS {
            return;
        }
        let n = channels[0].len();
        for c in channels.iter_mut() {
            c.fill(0.0);
        }
        self.params = Params::from_slice(p);
        self.hits = [0; NUM_DRUMS];

        if ctx.all_notes_off {
            self.kill_all();
        }

        // Mono into the first channel, hit by hit: the stretch up to each
        // note-on, then the trigger, so a hit lands on its own sample.
        let mut pos = 0;
        for m in ctx.midi {
            if !is_note_on(&m.data) {
                continue;
            }
            let at = crate::effects::jlimit(0, n as i32, round_to_int(m.time * self.rate)) as usize;
            if at > pos {
                self.render_span(&mut channels[0][pos..at]);
                pos = at;
            }
            if let Some(drum) = Drum::for_note(m.data[1]) {
                self.trigger(drum, float_velocity(&m.data));
            }
        }
        if pos < n {
            self.render_span(&mut channels[0][pos..n]);
        }

        // The same signal on both sides; the track's pan is where stereo
        // comes in.
        if channels.len() > 1 {
            let (first, rest) = channels.split_at_mut(1);
            rest[0].copy_from_slice(first[0]);
        }

        self.publish();
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }
}

impl Instrument for DrumSynth {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        // te::Plugin::initialise -> killAll.
        self.rate = sample_rate;
        self.kill_all();
    }

    fn render(&mut self, events: &[TimedEvent], left: &mut [f32], right: &mut [f32]) {
        // Mono into the left channel, hit by hit, then the same on the right:
        // the track's pan is where stereo comes in.
        left.fill(0.0);
        render_split(self, events, left, right, |s, e| s.handle(e), |s, l, _| s.render_span(l));
        right.copy_from_slice(left);
    }

    fn apply_update(&mut self, update: &mut Update) -> bool {
        let Some(new) = update.downcast_mut::<Params>() else { return false };
        std::mem::swap(&mut self.params, new);
        true
    }
}
