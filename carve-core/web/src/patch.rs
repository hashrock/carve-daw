//! A patch as the app keeps it -- the PLUGIN element's properties, the same
//! map a .carvepreset holds -- turned into what carve-core's generators play.
//!
//! The defaults for what a patch leaves out come from www/generators.json,
//! which `carve-render --dump-web-generators` writes from the app's own
//! parameter tables, so nothing here repeats a range or a default by hand.

use std::sync::OnceLock;

use carve_core::instruments::wavetable::synth::{
    self, EnvSettings, FilterType, LfoSettings, LfoShape, ModSlot, NUM_MOD_SLOTS, OscSettings,
    Settings, Warp,
};
use carve_core::instruments::acoustic_drums;
use carve_core::instruments::wavetable::table;
use serde_json::{Map, Value};

/// The app's generator types this crate plays, and carve-core's name for each.
pub const TYPES: &[(&str, Kind)] = &[
    ("carveWavetable", Kind::Wavetable),
    ("carveDrumSynth", Kind::DrumSynth),
    ("carveGabberKick", Kind::GabberKick),
    ("carveSlate", Kind::Port),
    ("carveElectricBass", Kind::Port),
    ("carvePiano", Kind::Port),
    ("carveBassModel", Kind::Port),
    ("carveAcousticDrums", Kind::Port),
    ("carveSampler", Kind::Port),
    ("carveSoundFont", Kind::Port),
    ("carveBreak", Kind::Port),
    ("carveVocalModel", Kind::Vocal),
];

/// The ported types that play a sample: the page has no song to take files
/// from, so the player starts on a built-in one and the page can hand it a
/// file of its own (lib.rs `Player::set_sample`).
pub const SAMPLE_PLAYERS: &[&str] = &["carveSampler"];

/// The ported types that play an SF2 font: likewise, the player starts on a
/// tiny built-in one (soundfont::built_in) and the page can hand it a file
/// (lib.rs `Player::set_font`).
pub const FONT_PLAYERS: &[&str] = &["carveSoundFont"];

/// The ported types that play a loop cut into slices: likewise, the player
/// starts on a breakbeat made in Rust (break_slicer::built_in_loop) and the
/// page can hand it a file and its cuts (lib.rs `Player::set_loop`).
pub const LOOP_PLAYERS: &[&str] = &["carveBreak"];

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Wavetable,
    DrumSynth,
    GabberKick,
    /// A ported kernel (carve_core::effects::PORTS) fed MIDI, with the
    /// app's parameter table as its patch (`port_params`) and its switches
    /// that are not parameters beside it (`port_inputs`).
    Port,
    /// The Modelled Voice: carve-core's voice with the app's parameter table
    /// as its patch, singing phrases the app planned (lib.rs `Voice::Vocal`).
    Vocal,
}

pub fn kind_of(app_type: &str) -> Result<Kind, String> {
    TYPES
        .iter()
        .find(|t| t.0 == app_type)
        .map(|t| t.1)
        .ok_or_else(|| {
            format!(
                "no generator '{app_type}' (known: {})",
                TYPES.iter().map(|t| t.0).collect::<Vec<_>>().join(", ")
            )
        })
}

fn generators() -> &'static Value {
    static G: OnceLock<Value> = OnceLock::new();
    G.get_or_init(|| {
        serde_json::from_str(include_str!("../www/generators.json"))
            .expect("www/generators.json is JSON")
    })
}

/// The app's description of one type: params, choices, presets.
pub fn generator(app_type: &str) -> Option<&'static Value> {
    generators()["generators"]
        .as_array()?
        .iter()
        .find(|g| g["type"] == app_type)
}

/// A property's default: a parameter's or a choice's.
fn default_of(app_type: &str, property: &str) -> Option<f64> {
    let g = generator(app_type)?;
    ["params", "choices"]
        .iter()
        .filter_map(|list| g[list].as_array())
        .flatten()
        .find(|p| p["property"] == property)
        .and_then(|p| p["default"].as_f64())
}

/// A property as a number, the way a `juce::var` reads as one: a bool is
/// 0 or 1, a numeric string its number.
fn number(v: &Value) -> Option<f64> {
    match v {
        Value::Number(n) => n.as_f64(),
        Value::Bool(b) => Some(f64::from(u8::from(*b))),
        Value::String(s) => s.trim().parse().ok(),
        _ => None,
    }
}

struct Props<'a> {
    app_type: &'a str,
    map: &'a Map<String, Value>,
}

impl Props<'_> {
    fn get(&self, property: &str) -> f64 {
        self.map
            .get(property)
            .and_then(number)
            .or_else(|| default_of(self.app_type, property))
            .unwrap_or(0.0)
    }

    /// A parameter: the tree's double through the plugin's float.
    fn value(&self, property: &str) -> f32 {
        self.get(property) as f32
    }

    /// A choice: `(int) var`, which truncates.
    fn int(&self, property: &str) -> i32 {
        self.get(property) as i32
    }

    fn flag(&self, property: &str) -> bool {
        self.get(property) != 0.0
    }
}

fn as_object(props: &Value) -> Result<&Map<String, Value>, String> {
    props
        .as_object()
        .ok_or_else(|| "a patch is a JSON object of the plugin's properties".to_string())
}

// ---------------------------------------------------------------------------
// Wavetable: WavetableParams.cpp's `readParamValues`, `readChoices` and
// `makeSettings`, from the same properties.

fn warp(i: i32) -> Warp {
    [
        Warp::Off,
        Warp::Sync,
        Warp::Bend,
        Warp::Pwm,
        Warp::Mirror,
        Warp::Fm,
        Warp::Feedback,
        Warp::Fold,
    ][i.clamp(0, 7) as usize]
}

fn filter(i: i32) -> FilterType {
    [
        FilterType::Off,
        FilterType::Lp12,
        FilterType::Lp24,
        FilterType::Hp12,
        FilterType::Hp24,
        FilterType::Bp12,
        FilterType::Notch,
    ][i.clamp(0, 6) as usize]
}

fn lfo_shape(i: i32) -> LfoShape {
    [
        LfoShape::Sine,
        LfoShape::Triangle,
        LfoShape::SawUp,
        LfoShape::SawDown,
        LfoShape::Square,
        LfoShape::SampleHold,
        LfoShape::SmoothRandom,
    ][i.clamp(0, 6) as usize]
}

/// `getLfoSyncBeats`: 0 is free running.
fn lfo_sync_beats(i: i32) -> f64 {
    const BEATS: [f64; 14] = [
        0.0,
        16.0,
        8.0,
        4.0,
        2.0,
        1.0,
        0.5,
        0.25,
        0.125,
        2.0 / 3.0,
        1.0 / 3.0,
        1.0 / 6.0,
        1.5,
        0.75,
    ];
    usize::try_from(i)
        .ok()
        .and_then(|i| BEATS.get(i))
        .copied()
        .unwrap_or(0.0)
}

pub struct WavetablePatch {
    pub settings: Settings,
    /// The factory table each osc plays.
    pub tables: [usize; 2],
}

pub fn wavetable(props: &Value, bpm: f64) -> Result<WavetablePatch, String> {
    let p = Props {
        app_type: "carveWavetable",
        map: as_object(props)?,
    };
    let num_tables = table::num_factory_tables() as i32;

    let osc = |o: &str| OscSettings {
        on: p.flag(&format!("{o}On")),
        position: p.value(&format!("{o}Pos")),
        semitones: p.value(&format!("{o}Semi")).round(),
        cents: p.value(&format!("{o}Fine")),
        level: p.value(&format!("{o}Level")),
        pan: p.value(&format!("{o}Pan")),
        voices: p
            .int(&format!("{o}Voices"))
            .clamp(1, synth::MAX_UNISON as i32),
        detune: p.value(&format!("{o}Detune")),
        blend: p.value(&format!("{o}Blend")),
        width: p.value(&format!("{o}Width")),
        phase: p.value(&format!("{o}Phase")),
        random_phase: p.value(&format!("{o}Rand")),
        warp: warp(p.int(&format!("{o}Warp"))),
        warp_amount: p.value(&format!("{o}WarpAmt")),
    };

    let env = |e: &str| EnvSettings {
        attack: p.value(&format!("{e}A")),
        decay: p.value(&format!("{e}D")),
        sustain: p.value(&format!("{e}S")),
        release: p.value(&format!("{e}R")),
    };

    let lfo = |n: u32| {
        let beats = lfo_sync_beats(p.int(&format!("lfo{n}Sync")));
        LfoSettings {
            shape: lfo_shape(p.int(&format!("lfo{n}Shape"))),
            retrigger: p.flag(&format!("lfo{n}Retrig")),
            rate_hz: if beats > 0.0 {
                (bpm / 60.0 / beats) as f32
            } else {
                p.value(&format!("lfo{n}Rate"))
            },
        }
    };

    let mut mod_slots = [ModSlot::default(); NUM_MOD_SLOTS];
    for (i, slot) in mod_slots.iter_mut().enumerate() {
        let n = i + 1;
        *slot = ModSlot {
            source: p
                .int(&format!("m{n}Src"))
                .clamp(0, synth::src::COUNT as i32 - 1),
            dest: p
                .int(&format!("m{n}Dst"))
                .clamp(0, synth::dst::COUNT as i32 - 1),
            amount: p.value(&format!("m{n}Amt")),
        };
    }

    let settings = Settings {
        osc: [osc("a"), osc("b")],
        sub_on: p.flag("subOn"),
        sub_shape: p.int("subShape").clamp(0, 3),
        sub_octave: p.int("subOctave").clamp(-2, 0),
        sub_level: p.value("subLevel"),
        noise_on: p.flag("noiseOn"),
        noise_level: p.value("noiseLevel"),
        noise_colour: p.value("noiseColour"),
        filter: filter(p.int("filterType")),
        cutoff: p.value("cutoff"),
        resonance: p.value("resonance"),
        drive: p.value("drive"),
        key_track: p.value("keyTrack"),
        env_amount: p.value("filterEnv"),
        amp: env("amp"),
        env2: env("env2"),
        env3: env("env3"),
        lfo: [lfo(1), lfo(2)],
        mod_slots,
        polyphony: p.int("polyphony").clamp(1, synth::MAX_POLYPHONY as i32),
        legato: p.flag("legato"),
        glide: p.value("glide"),
        bend_range: p.int("bendRange").clamp(0, 24) as f32,
        velocity: p.value("velocity"),
        volume: p.value("volume"),
    };

    // `loadTable`: the tree's number, clamped, A's default 0 and B's 1.
    let tables = [
        p.int("aTable").clamp(0, num_tables - 1) as usize,
        p.int("bTable").clamp(0, num_tables - 1) as usize,
    ];
    Ok(WavetablePatch { settings, tables })
}

// ---------------------------------------------------------------------------
// Drum Synth and Kick Designer: carve-core already reads the app's property
// names (`drumSynth`'s knobs, `gabberKick`'s patch fields), so the patch only
// needs its type and the properties those know.

/// carve-core's spec for a Drum Synth or Kick Designer patch.
pub fn core_spec(kind: Kind, props: &Value) -> Result<Value, String> {
    let map = as_object(props)?;
    let mut spec = Map::new();

    match kind {
        Kind::DrumSynth => {
            spec.insert("type".into(), "drumSynth".into());
            let known = generator("carveDrumSynth")
                .and_then(|g| g["params"].as_array())
                .ok_or("no Drum Synth in generators.json")?;
            for param in known {
                let name = param["property"].as_str().unwrap_or_default();
                if let Some(v) = map.get(name).and_then(number) {
                    spec.insert(name.into(), v.into());
                }
            }
        }
        Kind::GabberKick => {
            spec.insert("type".into(), "gabberKick".into());
            for name in [
                "base",
                "sweep",
                "pitchDecay",
                "attack",
                "duration",
                "click",
                "noise",
                "gain",
            ] {
                if let Some(v) = map.get(name).and_then(number) {
                    spec.insert(name.into(), v.into());
                }
            }
            if let Some(v) = map.get("normalize").and_then(number) {
                spec.insert("normalize".into(), (v != 0.0).into());
            }
            // The tree keeps the stages as JSON text (`stagesToJson`).
            match map.get("stages") {
                // Its numbers read as juce::JSON reads them, as the app does.
                Some(Value::String(text)) => {
                    let stages = carve_core::instruments::gabber_kick::dsp::juce_json_parse(text)
                        .map_err(|e| format!("stages: {e}"))?;
                    spec.insert("stages".into(), stages);
                }
                Some(stages @ Value::Array(_)) => {
                    spec.insert("stages".into(), stages.clone());
                }
                _ => {}
            }
        }
        Kind::Wavetable | Kind::Port | Kind::Vocal => {
            return Err("this generator is played from its parameters, not a spec".into());
        }
    }

    Ok(Value::Object(spec))
}

// ---------------------------------------------------------------------------
// Ported kernels (Slate, the Electric Bass, the Modelled Piano, the Modelled
// Bass, Acoustic Drums, the Sampler, the SF2 player, the break slicer): one takes one value per parameter, in the order of the
// app's table, which generators.json lists in that order.

/// A ported generator's parameters from a patch, in the app's table order:
/// what the patch leaves out at its default, as loading a preset does.
pub fn port_params(app_type: &str, props: &Value) -> Result<Vec<f32>, String> {
    let map = as_object(props)?;
    let p = Props { app_type, map };
    let known = generator(app_type)
        .and_then(|g| g["params"].as_array())
        .ok_or_else(|| format!("no {app_type} in generators.json"))?;
    Ok(known.iter().map(|param| p.value(param["property"].as_str().unwrap_or_default())).collect())
}

/// What a ported generator takes in `Context::inputs` (its kernel's
/// PortBridge): the switches the plugin keeps beside its parameters, as the
/// patch names them, and each one's value when the patch leaves it out
/// (the plugin's `readSwitches`). A choice is a list of its words, the
/// input being the index of the patch's word in it.
enum Input {
    Flag(&'static str, bool),
    Word(&'static str, &'static [&'static str], usize),
    /// Acoustic Drums' knobs, seven a drum (`<pad>_<key>`, as
    /// AcousticDrumsPlugin::readValues reads them: clamped, the knob's
    /// default when left out), pad by pad.
    DrumKnobs,
}

const PORT_INPUTS: &[(&str, &[Input])] = &[
    (
        "carveElectricBass",
        &[
            Input::Word("technique", &["pluck", "hammer", "slide"], 1),
            Input::Flag("mono", true),
            Input::Flag("fretless", false),
            Input::Flag("ampOn", false),
        ],
    ),
    ("carveAcousticDrums", &[Input::DrumKnobs, Input::Flag("compOn", false)]),
];

/// A ported generator's inputs from a patch (none for a type without).
pub fn port_inputs(app_type: &str, props: &Value) -> Result<Vec<f32>, String> {
    let map = as_object(props)?;
    let Some((_, inputs)) = PORT_INPUTS.iter().find(|t| t.0 == app_type) else {
        return Ok(Vec::new());
    };
    let mut values = Vec::new();
    for input in inputs.iter() {
        match *input {
            Input::Flag(name, default) => {
                let on = map.get(name).and_then(number).map_or(default, |v| v != 0.0);
                values.push(if on { 1.0 } else { 0.0 });
            }
            Input::Word(name, words, default) => {
                let word = map.get(name).and_then(Value::as_str).unwrap_or_default();
                values.push(words.iter().position(|w| *w == word).unwrap_or(default) as f32);
            }
            Input::DrumKnobs => {
                for pad in &acoustic_drums::PADS {
                    for spec in &acoustic_drums::PARAM_SPECS {
                        let key = format!("{}_{}", pad.id, spec.key);
                        let v = map.get(&key).and_then(number).map_or(spec.default_value, |v| v as f32);
                        values.push(v.clamp(spec.minimum, spec.maximum));
                    }
                }
            }
        }
    }
    Ok(values)
}
