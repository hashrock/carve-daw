//! What differs from type to type, from the app's own tables (tables.json,
//! written by `carve-render --dump-web-tables`): which plugin plays a
//! generator, what its clips hold, what an effect is built as, and each
//! plugin's parameters. No type is named in the code that uses it.

use std::sync::OnceLock;

use serde_json::Value;

use crate::tree::Tree;

fn tables() -> &'static Value {
    static T: OnceLock<Value> = OnceLock::new();
    T.get_or_init(|| serde_json::from_str(include_str!("tables.json")).expect("tables.json is JSON"))
}

/// What a clip holds for an instrument (sync/InstrumentTypes.h's NoteContent).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Content {
    Notes,
    Bass,
    Modelled,
    Voicebank,
    Break,
}

#[derive(Clone, Copy)]
pub struct GeneratorType(&'static Value);

impl GeneratorType {
    /// None for a type this version does not know.
    pub fn of(name: &str) -> Option<GeneratorType> {
        tables()["generators"].as_array()?.iter().find(|g| g["type"] == name).map(GeneratorType)
    }

    fn flag(self, key: &str) -> bool {
        self.0[key].as_bool().unwrap_or(false)
    }

    pub fn family(self) -> &'static str {
        self.0["family"].as_str().unwrap_or("instrument")
    }

    /// The plugin that plays it; None for one with no instrument (audio, pictures).
    pub fn plugin(self) -> Option<&'static str> {
        self.0["plugin"].as_str()
    }

    pub fn content(self) -> Content {
        match self.0["content"].as_str() {
            Some("bass") => Content::Bass,
            Some("modelled") => Content::Modelled,
            Some("voicebank") => Content::Voicebank,
            Some("break") => Content::Break,
            _ => Content::Notes,
        }
    }

    pub fn english(self) -> bool {
        self.flag("english")
    }
    pub fn keeps_state(self) -> bool {
        self.flag("keepsState")
    }
    pub fn pitch_bend(self) -> bool {
        self.flag("pitchBend")
    }
    pub fn mod_wheel(self) -> bool {
        self.flag("modWheel")
    }
    pub fn sing_dynamics(self) -> bool {
        self.flag("singDynamics")
    }
    /// The pitch it sings at can be drawn over the notes (line.rs).
    pub fn sung_pitch(self) -> bool {
        self.flag("sungPitch")
    }
    pub fn new_state(self) -> Tree {
        state_from(&self.0["newState"])
    }
}

#[derive(Clone, Copy)]
pub struct EffectType(&'static Value);

impl EffectType {
    pub fn of(name: &str) -> Option<EffectType> {
        tables()["effects"].as_array()?.iter().find(|e| e["type"] == name || e["legacy"] == name).map(EffectType)
    }

    pub fn plugin(self) -> &'static str {
        self.0["plugin"].as_str().unwrap_or_default()
    }
    pub fn name(self) -> &'static str {
        self.0["name"].as_str().unwrap_or_default()
    }
    /// It pumps to a kick's notes, not to a track's sound (the Ducker).
    /// What it can listen to beside its own track: a kick's notes, another
    /// track, or nothing.
    pub fn hears(self) -> Option<&'static str> {
        let another = PluginType::of(self.plugin()).is_some_and(|p| p.inputs(true).is_some());
        if self.follows_kick() { Some("kick") } else { another.then_some("track") }
    }
    /// The property that names it. The EQ's is its own: versions before it
    /// would play the other track through a sidechainSource
    /// (Effect::getSidechainSourceId).
    pub fn source_key(self) -> &'static str {
        if self.plugin() == "carveEq" { "duckSource" } else { "sidechainSource" }
    }
    pub fn type_name(self) -> &'static str {
        self.0["type"].as_str().unwrap_or_default()
    }
    pub fn all() -> impl Iterator<Item = EffectType> {
        tables()["effects"].as_array().into_iter().flatten().map(EffectType)
    }
    pub fn follows_kick(self) -> bool {
        self.0["followsKick"].as_bool().unwrap_or(false)
    }
    pub fn new_state(self) -> Tree {
        state_from(&self.0["newState"])
    }
}

/// A PLUGIN's type as the engine has it now (plugins::getEngineEffectType).
pub fn engine_effect_type(name: &str) -> &str {
    EffectType::of(name).map_or(name, |t| t.plugin())
}

pub struct Param {
    /// What an automation lane names it by.
    pub id: &'static str,
    /// The PLUGIN's property that holds it.
    pub property: &'static str,
    pub min: f64,
    pub max: f64,
    pub default: f64,
    narrower_min: Option<f64>,
}

impl Param {
    /// The range a curve of these values is read with (automationRangeOf).
    pub fn automation_range(&self, mut values: impl Iterator<Item = f64>) -> (f64, f64) {
        match self.narrower_min {
            Some(narrow) if values.all(|v| v as f32 >= narrow as f32) => (narrow, self.max),
            _ => (self.min, self.max),
        }
    }
}

#[derive(Clone, Copy)]
pub struct PluginType(&'static Value);

impl PluginType {
    pub fn of(name: &str) -> Option<PluginType> {
        tables()["plugins"].get(name).map(PluginType)
    }

    pub fn params(self) -> impl Iterator<Item = Param> {
        // Floats in the app: read back as the floats they were.
        let float = |v: &Value| v.as_f64().map(|v| f64::from(v as f32));
        self.0["params"].as_array().into_iter().flatten().map(move |p| Param {
            id: p["id"].as_str().unwrap_or_default(),
            property: p["property"].as_str().unwrap_or_default(),
            min: float(&p["min"]).unwrap_or(0.0),
            max: float(&p["max"]).unwrap_or(1.0),
            default: float(&p["default"]).unwrap_or(0.0),
            narrower_min: float(&p["narrowerMin"]),
        })
    }

    pub fn reads_tempo(self) -> bool {
        self.0["readsTempo"].as_bool().unwrap_or(false)
    }
    pub fn input_channels(self) -> i64 {
        self.0["inputChannels"].as_i64().unwrap_or(2)
    }
    /// What it is told beside its audio (NativePlugin::inputs).
    pub fn inputs(self, sidechain: bool) -> Option<&'static Value> {
        self.0.get(if sidechain { "inputsWithSidechain" } else { "inputs" })
    }
}

fn state_from(props: &Value) -> Tree {
    let mut state = Tree::new("PLUGIN");
    for (k, v) in props.as_object().into_iter().flatten() {
        match v {
            Value::String(s) => state.set(k, s),
            other => state.set(k, other),
        }
    }
    state
}
