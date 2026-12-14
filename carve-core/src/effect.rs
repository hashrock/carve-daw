//! An insert effect: what sits between a track's instrument and its fader,
//! or on the master before its volume. Two kinds: Carve's built-in effects,
//! run here (`{ "type": "native", ... }`, see `native`), and the host's
//! (`{ "type": "hosted", ... }`): external plugins, and whatever of Carve's
//! has not moved yet, called through the same host as its instruments (see
//! `instruments::hosted`).

use crate::instruments::hosted::{self, CarveInstrumentHost};

pub trait Effect: Send {
    /// Before the first block and whenever the rate changes. May allocate;
    /// `process` may not.
    fn prepare(&mut self, sample_rate: f64, max_block: usize);

    /// Processes the block in place. At most `max_block` samples, both
    /// channels the same length. Must not allocate, lock or block.
    fn process(&mut self, left: &mut [f32], right: &mut [f32]);

    /// `process` for an effect whose spec names a sidechain source: the
    /// source track's signal this block (after its fader, before its mute),
    /// as long as `left`. An effect with no use for it processes as usual.
    fn process_sidechain(&mut self, left: &mut [f32], right: &mut [f32], side_left: &[f32], side_right: &[f32]) {
        let _ = (side_left, side_right);
        self.process(left, right);
    }

    /// As `Instrument::locate`: where in the song the next `process` is.
    fn locate(&mut self, _sample: i64) {}

    /// Samples the effect delays its output by (a limiter's lookahead), once
    /// prepared. The player delays the other tracks to match, as tracktion's
    /// latency compensation does.
    fn latency(&self) -> usize {
        0
    }

    /// How late the effect's input is in the song, in samples: the latency
    /// of everything before it on the way from the instrument, and its own
    /// (tracktion's automationAdjustmentTime). Its automation, and the song
    /// time it is told, trail `locate`'s sample by that much, so both move
    /// with the sound it works on. The player works it out (one place for
    /// latency) and sets it once prepared, and again on the audio thread
    /// when a new version of the song takes the effect over: it must only
    /// store the number.
    fn set_shift(&mut self, _samples: i64) {}

    /// Audio thread, when a new version of the song takes the effect over
    /// unchanged but for its settings (`native::Settings`: automation, the
    /// tempo, timed events): swaps them in, leaving the old ones in `settings`
    /// to be freed off the audio thread. Must not allocate or free.
    fn adopt(&mut self, _settings: &mut Option<Box<crate::native::Settings>>) {}
}

/// The track an effect's sidechain input listens to (`"sidechain": id`).
pub fn sidechain_source(spec: &serde_json::Value) -> Option<&str> {
    spec.get("sidechain").and_then(|s| s.as_str())
}

/// An effect from its spec, prepared, made by `host` (the engine's
/// instrument host, if it has one). Off the audio thread.
pub fn create(spec: &serde_json::Value, sample_rate: f64, max_block: usize, host: Option<&CarveInstrumentHost>) -> Result<Box<dyn Effect>, String> {
    let mut effect: Box<dyn Effect> = match spec.get("type").and_then(|t| t.as_str()) {
        Some("hosted") => hosted::create_effect(spec, host)?,
        Some("native") => crate::native::create(spec, host)?,
        Some(other) => return Err(format!("unknown effect type '{other}'")),
        None => return Err("an effect needs a \"type\"".into()),
    };
    effect.prepare(sample_rate, max_block);
    Ok(effect)
}

/// Every effect of a chain, in order: the first error stops it.
pub fn create_chain(specs: &[serde_json::Value], sample_rate: f64, max_block: usize, host: Option<&CarveInstrumentHost>) -> Result<Vec<Box<dyn Effect>>, String> {
    specs.iter().map(|s| create(s, sample_rate, max_block, host)).collect()
}
