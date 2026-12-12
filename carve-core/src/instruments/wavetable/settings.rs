//! A song's Wavetable settings, as JSON. The shape follows `wt::Settings`
//! (osc A and B, sub, noise, filter, three envelopes, two LFOs, the matrix,
//! voicing); the defaults are the plugin's (WavetableParams.cpp's parameter
//! defaults and `Choices`), so `{ "type": "wavetable" }` sounds like a fresh
//! Wavetable in carve-daw. The same conversions `makeSettings` makes are
//! applied: semitones rounded, counts and choices clamped.
//!
//! ```json
//! { "type": "wavetable",
//!   "oscA": { "table": "FM Growl", "position": 0.3, "voices": 5, "warp": "bend", "warpAmount": 0.4 },
//!   "oscB": { "on": true, "table": 9, "semitones": -12 },
//!   "filter": "lp24", "cutoff": 800, "envAmount": 0.4,
//!   "mod": [ { "source": "lfo1", "dest": "aPosition", "amount": 0.3 } ],
//!   "polyphony": 1, "legato": true, "glide": 0.08 }
//! ```
//!
//! Not here: imported tables (`framesFromAudio` and the gzipped frames a song
//! keeps), and tempo-synced LFO rates (an instrument is not told the tempo).

use serde::Deserialize;

use super::synth::{self, EnvSettings, FilterType, LfoSettings, LfoShape, ModSlot, NUM_MOD_SLOTS, OscSettings, Settings, Warp};
use super::table;

/// A factory table, by index (as a song stores it) or by name.
#[derive(Deserialize, Clone, Debug)]
#[serde(untagged)]
pub enum TableRef {
    Index(usize),
    Name(String),
}

impl TableRef {
    pub fn resolve(&self) -> Result<usize, String> {
        match self {
            TableRef::Index(i) if *i < table::num_factory_tables() => Ok(*i),
            TableRef::Index(i) => Err(format!("no factory table {i} (there are {})", table::num_factory_tables())),
            TableRef::Name(n) => table::factory_table_index(n).ok_or_else(|| format!("no factory table named '{n}'")),
        }
    }
}

#[derive(Deserialize, Default)]
#[serde(rename_all = "camelCase", deny_unknown_fields, default)]
pub struct OscJson {
    /// Default: A on, B off.
    pub on: Option<bool>,
    /// Default: A "Basic Shapes" (0), B "Sine to Saw" (1).
    pub table: Option<TableRef>,
    /// Default: A 2/3, B 0.
    pub position: Option<f32>,
    pub semitones: Option<f32>,
    pub cents: Option<f32>,
    pub level: Option<f32>,
    pub pan: Option<f32>,
    pub voices: Option<i32>,
    pub detune: Option<f32>,
    pub blend: Option<f32>,
    pub width: Option<f32>,
    pub phase: Option<f32>,
    pub random_phase: Option<f32>,
    pub warp: Option<Warp>,
    pub warp_amount: Option<f32>,
}

#[derive(Deserialize, Clone, Copy)]
#[serde(rename_all = "camelCase", deny_unknown_fields, default)]
pub struct EnvJson {
    pub attack: f32,
    pub decay: f32,
    pub sustain: f32,
    pub release: f32,
}

impl Default for EnvJson {
    fn default() -> Self {
        // Env 2 and 3's parameter defaults; the amp envelope has its own.
        EnvJson { attack: 0.001, decay: 0.6, sustain: 0.0, release: 0.3 }
    }
}

fn amp_default() -> EnvJson {
    EnvJson { attack: 0.001, decay: 0.5, sustain: 1.0, release: 0.05 }
}

#[derive(Deserialize, Clone, Copy)]
#[serde(rename_all = "camelCase", deny_unknown_fields, default)]
pub struct LfoJson {
    pub shape: LfoShape,
    pub rate_hz: Option<f32>,
    pub retrigger: bool,
}

impl Default for LfoJson {
    fn default() -> Self {
        LfoJson { shape: LfoShape::Sine, rate_hz: None, retrigger: true }
    }
}

const SOURCE_NAMES: [&str; synth::src::COUNT] = ["none", "env2", "env3", "lfo1", "lfo2", "velocity", "note", "modWheel", "random"];
const DEST_NAMES: [&str; synth::dst::COUNT] = [
    "none", "aPosition", "aWarp", "aPitch", "aLevel", "aDetune", "bPosition", "bWarp", "bPitch", "bLevel", "bDetune", "subLevel", "noiseLevel", "cutoff",
    "resonance", "drive", "lfo1Rate", "lfo2Rate", "pan", "amp",
];

#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct ModJson {
    pub source: String,
    pub dest: String,
    #[serde(default)]
    pub amount: f32,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields, default)]
pub struct WavetableJson {
    pub osc_a: OscJson,
    pub osc_b: OscJson,
    pub sub_on: bool,
    /// 0 sine, 1 triangle, 2 saw, 3 square
    pub sub_shape: i32,
    /// -2..0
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
    #[serde(default = "amp_default")]
    pub amp: EnvJson,
    pub env2: EnvJson,
    pub env3: EnvJson,
    pub lfo1: LfoJson,
    pub lfo2: LfoJson,
    pub r#mod: Vec<ModJson>,
    /// 1 is mono.
    pub polyphony: i32,
    pub legato: bool,
    pub glide: f32,
    pub bend_range: i32,
    pub velocity: f32,
    pub volume: f32,
}

impl Default for WavetableJson {
    fn default() -> Self {
        WavetableJson {
            osc_a: OscJson::default(),
            osc_b: OscJson::default(),
            sub_on: false,
            sub_shape: 0,
            sub_octave: -1,
            sub_level: 0.6,
            noise_on: false,
            noise_level: 0.25,
            noise_colour: 0.5,
            filter: FilterType::Off,
            cutoff: 2000.0,
            resonance: 0.1,
            drive: 0.0,
            key_track: 0.0,
            env_amount: 0.0,
            amp: amp_default(),
            env2: EnvJson::default(),
            env3: EnvJson::default(),
            lfo1: LfoJson::default(),
            lfo2: LfoJson::default(),
            r#mod: Vec::new(),
            polyphony: 8,
            legato: false,
            glide: 0.0,
            bend_range: 2,
            velocity: 0.5,
            volume: 0.5,
        }
    }
}

/// The synth's settings and the factory table each osc plays.
pub struct Resolved {
    pub settings: Settings,
    pub tables: [usize; 2],
}

fn osc_settings(j: &OscJson, osc: usize) -> Result<(OscSettings, usize), String> {
    let d = OscSettings::default();
    let table = match &j.table {
        Some(t) => t.resolve()?,
        None => osc, // defaultTableA = 0, defaultTableB = 1
    };
    let s = OscSettings {
        on: j.on.unwrap_or(osc == 0),
        position: j.position.unwrap_or(if osc == 0 { 2.0 / 3.0 } else { 0.0 }),
        semitones: j.semitones.unwrap_or(0.0).round(),
        cents: j.cents.unwrap_or(0.0),
        level: j.level.unwrap_or(0.75),
        pan: j.pan.unwrap_or(0.0),
        voices: j.voices.unwrap_or(1).clamp(1, synth::MAX_UNISON as i32),
        detune: j.detune.unwrap_or(0.25),
        blend: j.blend.unwrap_or(0.75),
        width: j.width.unwrap_or(1.0),
        phase: j.phase.unwrap_or(0.0),
        random_phase: j.random_phase.unwrap_or(1.0),
        warp: j.warp.unwrap_or(d.warp),
        warp_amount: j.warp_amount.unwrap_or(0.0),
    };
    Ok((s, table))
}

fn env(j: &EnvJson) -> EnvSettings {
    EnvSettings { attack: j.attack, decay: j.decay, sustain: j.sustain, release: j.release }
}

fn lookup(names: &[&str], what: &str, name: &str) -> Result<i32, String> {
    names.iter().position(|n| *n == name).map(|i| i as i32).ok_or_else(|| format!("unknown mod {what} '{name}' (known: {})", names.join(", ")))
}

pub fn resolve(j: &WavetableJson) -> Result<Resolved, String> {
    let (a, ta) = osc_settings(&j.osc_a, 0)?;
    let (b, tb) = osc_settings(&j.osc_b, 1)?;

    if j.r#mod.len() > NUM_MOD_SLOTS {
        return Err(format!("{} mod slots; the matrix has {NUM_MOD_SLOTS}", j.r#mod.len()));
    }
    let mut mod_slots = [ModSlot::default(); NUM_MOD_SLOTS];
    for (slot, m) in mod_slots.iter_mut().zip(&j.r#mod) {
        *slot = ModSlot { source: lookup(&SOURCE_NAMES, "source", &m.source)?, dest: lookup(&DEST_NAMES, "dest", &m.dest)?, amount: m.amount };
    }

    let lfo = |l: &LfoJson, default_rate: f32| LfoSettings { shape: l.shape, rate_hz: l.rate_hz.unwrap_or(default_rate), retrigger: l.retrigger };

    let settings = Settings {
        osc: [a, b],
        sub_on: j.sub_on,
        sub_shape: j.sub_shape.clamp(0, 3),
        sub_octave: j.sub_octave.clamp(-2, 0),
        sub_level: j.sub_level,
        noise_on: j.noise_on,
        noise_level: j.noise_level,
        noise_colour: j.noise_colour,
        filter: j.filter,
        cutoff: j.cutoff,
        resonance: j.resonance,
        drive: j.drive,
        key_track: j.key_track,
        env_amount: j.env_amount,
        amp: env(&j.amp),
        env2: env(&j.env2),
        env3: env(&j.env3),
        lfo: [lfo(&j.lfo1, 2.0), lfo(&j.lfo2, 0.5)],
        mod_slots,
        polyphony: j.polyphony.clamp(1, synth::MAX_POLYPHONY as i32),
        legato: j.legato,
        glide: j.glide,
        bend_range: j.bend_range.clamp(0, 24) as f32,
        velocity: j.velocity,
        volume: j.volume,
    };
    Ok(Resolved { settings, tables: [ta, tb] })
}

pub fn from_spec(spec: &serde_json::Value) -> Result<Resolved, String> {
    resolve(&crate::instruments::settings_from_json(spec)?)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults_are_the_plugins() {
        let r = from_spec(&serde_json::json!({ "type": "wavetable" })).unwrap();
        let s = r.settings;
        assert_eq!(r.tables, [0, 1]);
        assert!(s.osc[0].on && !s.osc[1].on);
        assert_eq!(s.osc[0].position, 2.0 / 3.0);
        assert_eq!(s.cutoff, 2000.0);
        assert_eq!(s.amp.decay, 0.5);
        assert_eq!(s.env2.sustain, 0.0);
        assert_eq!(s.lfo[1].rate_hz, 0.5);
        assert_eq!(s.polyphony, 8);
    }

    #[test]
    fn names_and_errors() {
        let r = from_spec(&serde_json::json!({
            "type": "wavetable",
            "oscA": { "table": "FM Growl", "warp": "bend", "semitones": 6.6 },
            "oscB": { "on": true, "table": 9 },
            "filter": "lp24",
            "lfo1": { "shape": "smoothRandom" },
            "mod": [ { "source": "modWheel", "dest": "cutoff", "amount": 0.5 } ]
        }))
        .unwrap();
        assert_eq!(r.tables, [table::factory_table_index("FM Growl").unwrap(), 9]);
        assert_eq!(r.settings.osc[0].warp, Warp::Bend);
        assert_eq!(r.settings.osc[0].semitones, 7.0);
        assert_eq!(r.settings.filter, FilterType::Lp24);
        assert_eq!(r.settings.mod_slots[0], ModSlot { source: 7, dest: 13, amount: 0.5 });

        assert!(from_spec(&serde_json::json!({ "type": "wavetable", "oscA": { "table": "Nope" } })).is_err());
        assert!(from_spec(&serde_json::json!({ "type": "wavetable", "cutof": 1 })).is_err());
        assert!(from_spec(&serde_json::json!({ "type": "wavetable", "mod": [ { "source": "lfo3", "dest": "amp" } ] })).is_err());
    }
}
