//! The Wavetable synth, ported from carve-daw's src/kernels/wavetable: up to
//! two wavetable oscillators with warps and unison, a sub and noise, a
//! state-variable filter, three envelopes, two LFOs and an 8-slot matrix.
//!
//! - fft.rs: the FFT JUCE builds tables with (vDSP on macOS, its fallback elsewhere)
//! - table.rs: tables, the mip ladder, the 64 factory tables
//! - synth.rs: voices and everything they play
//! - engine.rs: MIDI to the synth
//! - settings.rs: a song's JSON to the synth's settings
//! - port.rs: carve-daw's WavetableKernel, played natively (native.rs)
//!
//! A port of what was the C++ synth, sample for sample when it was made.

pub mod engine;
pub mod fft;
pub mod port;
pub mod settings;
pub mod synth;
pub mod table;
mod util;

use std::sync::Arc;

use crate::event::TimedEvent;
use crate::instrument::{Instrument, Update, render_split};

pub struct Wavetable {
    engine: engine::Engine,
}

impl Wavetable {
    /// Builds (or shares) the tables the settings name: may take a while
    /// the first time, and allocates, so not on the audio path.
    pub fn new(r: &settings::Resolved) -> Wavetable {
        let mut engine = engine::Engine::default();
        engine.set_tables(table::factory_table(r.tables[0]), table::factory_table(r.tables[1]));
        engine.set_settings(&r.settings);
        Wavetable { engine }
    }

    pub fn voice_count(&self) -> usize {
        self.engine.voice_count()
    }
}

pub fn from_json(spec: &serde_json::Value) -> Result<Box<dyn Instrument>, String> {
    Ok(Box::new(Wavetable::new(&settings::from_spec(spec)?)))
}

/// New settings and tables for a synth that is playing. The tables are looked
/// up (and built, the first time) here, off the audio thread. On the audio
/// thread the old tables take their place in the update, because the factory
/// cache holds tables weakly: dropping the last reference there would free a
/// table where nothing may be freed.
struct SynthUpdate {
    settings: synth::Settings,
    tables: [Option<Arc<table::Table>>; 2],
}

pub fn prepare_update(spec: &serde_json::Value, _sample_rate: f64) -> Result<Update, String> {
    let r = settings::from_spec(spec)?;
    Ok(Box::new(SynthUpdate { settings: r.settings, tables: [table::factory_table(r.tables[0]), table::factory_table(r.tables[1])] }))
}

impl Instrument for Wavetable {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.engine.prepare(sample_rate);
    }

    fn render(&mut self, events: &[TimedEvent], left: &mut [f32], right: &mut [f32]) {
        render_split(self, events, left, right, |s, e| s.engine.handle(e), |s, l, r| s.engine.render(l, r));
    }

    /// As the plugin does every block: sounding voices carry on with the new
    /// settings, as they do when a knob moves in carve-daw.
    fn apply_update(&mut self, update: &mut Update) -> bool {
        let Some(u) = update.downcast_mut::<SynthUpdate>() else { return false };
        self.engine.set_settings(&u.settings);
        let [a, b] = [u.tables[0].take(), u.tables[1].take()];
        u.tables = self.engine.replace_tables(a, b);
        true
    }
}
