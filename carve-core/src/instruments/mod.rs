//! The instruments, by the `type` a song names them with. One table, the same
//! rule as carve-daw's GeneratorTypes.cpp: per-type differences live here and
//! in each module, never in a branch on the type name elsewhere.

use crate::instrument::{Instrument, Silence, Update};
use hosted::CarveInstrumentHost;

pub mod break_slicer;
pub mod drum_synth;
pub mod gabber_kick;
pub mod hosted;
pub mod sampler;
pub mod soundfont;
pub mod test_tone;
pub mod wavetable;

// The instruments that are ported kernels and need nothing of the host are a
// crate of their own (crates/instruments), so they compile apart from the
// rest of carve-core; here they are where they were.
pub use carve_instruments::{acoustic_drums, bass_model, electric_bass, piano, slate, utau, vocal_model};

/// The spec, and the instrument host of the engine it is made for (only
/// "hosted" and "native" read it).
type Factory = fn(&serde_json::Value, Option<&CarveInstrumentHost>) -> Result<Box<dyn Instrument>, String>;

/// Turns a changed spec (the old one, then the new) into new settings for an
/// instrument of the same type that is already playing
/// (`Instrument::apply_update`), at the given sample rate; None when the
/// change needs a new instrument after all. Off the audio thread: may
/// allocate and take its time. A type without one is rebuilt whenever its
/// spec changes, cutting what it was playing. The engine's instrument host,
/// for a native instrument's patch (what it may lend: native.rs).
type UpdateFactory = fn(&serde_json::Value, &serde_json::Value, f64, Option<&CarveInstrumentHost>) -> Option<Result<Update, String>>;

struct Type {
    name: &'static str,
    create: Factory,
    update: Option<UpdateFactory>,
}

const TYPES: &[Type] = &[
    Type { name: "testTone", create: |s, _| test_tone::from_json(s), update: Some(|_, s, r, _| Some(test_tone::prepare_update(s, r))) },
    Type { name: "wavetable", create: |s, _| wavetable::from_json(s), update: Some(|_, s, r, _| Some(wavetable::prepare_update(s, r))) },
    Type { name: "drumSynth", create: |s, _| drum_synth::from_json(s), update: Some(|_, s, r, _| Some(drum_synth::prepare_update(s, r))) },
    Type { name: "gabberKick", create: |s, _| gabber_kick::from_json(s), update: Some(|_, s, r, _| Some(gabber_kick::prepare_update(s, r))) },
    // One of carve-daw's instruments played here (native.rs): its knobs the
    // host's, live. New settings (automation, the tempo, a patch built here)
    // are handed to it as it plays; any other change makes it anew.
    Type { name: "native", create: crate::native::create_instrument, update: Some(crate::native::instrument_update) },
    // A plugin the host loads (hosted.rs). A changed spec rebuilds it.
    Type { name: "hosted", create: hosted::create, update: None },
];

pub fn type_names() -> impl Iterator<Item = &'static str> {
    TYPES.iter().map(|t| t.name)
}

fn type_name(spec: &serde_json::Value) -> Option<&str> {
    spec.get("type").and_then(|t| t.as_str())
}

/// New settings for a playing instrument whose spec changed from `old` to
/// `new`, or `None` when it has to be rebuilt: another type, or a type that
/// cannot take updates. `host`: the engine's instrument host.
pub fn prepare_update(
    old: &serde_json::Value,
    new: &serde_json::Value,
    sample_rate: f64,
    host: Option<&CarveInstrumentHost>,
) -> Option<Result<Update, String>> {
    let name = type_name(new)?;
    if type_name(old) != Some(name) {
        return None;
    }
    let f = TYPES.iter().find(|t| t.name == name)?.update?;
    f(old, new, sample_rate, host)
}

/// `spec` is `{ "type": "...", ...settings }`. An unknown type is an error
/// rather than silence: this is a test bench, and a typo should be loud.
/// No instrument host: a "hosted" instrument is an error.
pub fn create(spec: &serde_json::Value) -> Result<Box<dyn Instrument>, String> {
    create_with_host(spec, None)
}

/// `create`, for an engine with an instrument host (`host`) to make
/// "hosted" instruments with.
pub fn create_with_host(spec: &serde_json::Value, host: Option<&CarveInstrumentHost>) -> Result<Box<dyn Instrument>, String> {
    let name = type_name(spec).ok_or("instrument has no \"type\"")?;
    match TYPES.iter().find(|t| t.name == name) {
        Some(t) => (t.create)(spec, host),
        None if name == "silence" => Ok(Box::new(Silence)),
        None => Err(format!("unknown instrument type '{name}' (known: {})", type_names().collect::<Vec<_>>().join(", "))),
    }
}

/// Reads an instrument's settings from its spec, ignoring the "type" key.
/// Unknown keys are an error, missing ones take the default.
pub fn settings_from_json<T: serde::de::DeserializeOwned>(spec: &serde_json::Value) -> Result<T, String> {
    let mut v = spec.clone();
    if let Some(o) = v.as_object_mut() {
        o.remove("type");
    }
    serde_json::from_value(v).map_err(|e| e.to_string())
}
