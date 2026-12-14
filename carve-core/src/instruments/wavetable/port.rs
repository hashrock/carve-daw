//! The Wavetable synth as carve-daw plays it natively: its `WavetableKernel`
//! (src/kernels/wavetable/WavetableKernel.cpp), line for line, as a ported
//! kernel. The C++ kernel drives this same engine through ffi_wavetable;
//! here nothing goes through C:
//!
//! - **Parameters**: the type's 55, in `wt::Param` order, turned into the
//!   synth's settings every block as `wt::makeSettings` does (the tempo
//!   only for a synced LFO), then as `carve_wt_engine_set_settings` hands
//!   them on (`CarveWtSettings` into `Settings`, the same conversion).
//! - **The patch** (native.rs's `"patch"`, `build`): the choices the C++
//!   read from the tree (`wt::readChoices`) and each oscillator's table, a
//!   factory one by number or the imported frames as the tree keeps them
//!   (16-bit, here in base64). Tables are built off the audio thread, and
//!   only when their source changed.
//! - **MIDI**: each message at its sample (`roundToInt (time * rate)`),
//!   decoded as `carve_wt_engine_handle_midi` decodes it; all-notes-off.
//! - **Denormals** flushed, as the C++ kernel's `ScopedNoDenormals` did.
//! - **Meters**: the voices sounding and where each oscillator reads its
//!   table (`WavetableKernel::Shared`'s voiceCount and livePosition).

use std::sync::Arc;

use serde::Deserialize;

use super::engine::Engine;
use super::synth::{MAX_POLYPHONY, MAX_UNISON, NUM_MOD_SLOTS, Settings, dst, src};
use super::table::{self, FRAME_SIZE, Table};
use crate::effects::{Built, Context, KernelEffect, NoDenormals, jlimit, round_to_int};
use crate::ffi_wavetable::{CarveWtEnv, CarveWtLfo, CarveWtModSlot, CarveWtOsc, CarveWtSettings, decode};

/// `wt::numParams`.
pub const NUM_PARAMS: usize = 55;

// `wt::Param`, as far as the mapping needs it.
const A_POSITION: usize = 0;
const B_POSITION: usize = 11;
const SUB_LEVEL: usize = 22;
const NOISE_LEVEL: usize = 23;
const NOISE_COLOUR: usize = 24;
const CUTOFF: usize = 25;
const RESONANCE: usize = 26;
const DRIVE: usize = 27;
const KEY_TRACK: usize = 28;
const FILTER_ENV: usize = 29;
const AMP_ATTACK: usize = 30;
const ENV2_ATTACK: usize = 34;
const ENV3_ATTACK: usize = 38;
const LFO1_RATE: usize = 42;
const LFO2_RATE: usize = 43;
const MOD1_AMOUNT: usize = 44;
const GLIDE: usize = 52;
const VELOCITY: usize = 53;
const VOLUME: usize = 54;

// The C++'s counts the choices are clamped to.
const NUM_WARPS: i32 = 8;
const NUM_FILTER_TYPES: i32 = 7;
const NUM_LFO_SHAPES: i32 = 7;

/// `wt::Choices` as `wt::readChoices` read them from the tree (the table
/// numbers aside: those are the tables' sources).
#[derive(Deserialize, Clone, Copy, PartialEq, Debug)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Choices {
    pub osc_on: [bool; 2],
    pub voices: [i32; 2],
    pub warp: [i32; 2],
    pub lfo_shape: [i32; 2],
    pub lfo_sync: [i32; 2],
    pub lfo_retrigger: [bool; 2],
    pub sub_on: bool,
    pub sub_shape: i32,
    pub sub_octave: i32,
    pub noise_on: bool,
    pub filter_type: i32,
    pub polyphony: i32,
    pub legato: bool,
    pub bend_range: i32,
    pub mod_source: [i32; NUM_MOD_SLOTS],
    pub mod_dest: [i32; NUM_MOD_SLOTS],
}

impl Default for Choices {
    /// `wt::Choices`' defaults: a synth whose tree has none of them.
    fn default() -> Self {
        Choices {
            osc_on: [true, false],
            voices: [1, 1],
            warp: [0, 0],
            lfo_shape: [0, 0],
            lfo_sync: [0, 0],
            lfo_retrigger: [true, true],
            sub_on: false,
            sub_shape: 0,
            sub_octave: -1,
            noise_on: false,
            filter_type: 0,
            polyphony: 8,
            legato: false,
            bend_range: 2,
            mod_source: [0; NUM_MOD_SLOTS],
            mod_dest: [0; NUM_MOD_SLOTS],
        }
    }
}

/// `wt::getLfoSyncBeats`: 0 for free running.
fn lfo_sync_beats(index: i32) -> f64 {
    const BEATS: [f64; 14] = [0.0, 16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.125, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0, 1.5, 0.75];
    usize::try_from(index).ok().and_then(|i| BEATS.get(i).copied()).unwrap_or(0.0)
}

/// `wt::makeSettings`, then `RustWavetableEngine.cpp`'s `toC`: the struct
/// `carve_wt_engine_set_settings` was handed.
fn make_settings(v: &[f32], c: &Choices, bpm: f64) -> CarveWtSettings {
    let osc = |o: usize| {
        let p = |of_a: usize| v[of_a + if o == 0 { 0 } else { B_POSITION - A_POSITION }];
        CarveWtOsc {
            on: c.osc_on[o],
            position: p(A_POSITION),
            // std::round on a float: halves away from zero, as f32::round.
            semitones: p(A_POSITION + 1).round(),
            cents: p(A_POSITION + 2),
            level: p(A_POSITION + 3),
            pan: p(A_POSITION + 4),
            voices: jlimit(1, MAX_UNISON as i32, c.voices[o]),
            detune: p(A_POSITION + 5),
            blend: p(A_POSITION + 6),
            width: p(A_POSITION + 7),
            phase: p(A_POSITION + 8),
            random_phase: p(A_POSITION + 9),
            warp: jlimit(0, NUM_WARPS - 1, c.warp[o]),
            warp_amount: p(A_POSITION + 10),
        }
    };
    let env = |attack: usize| CarveWtEnv { attack: v[attack], decay: v[attack + 1], sustain: v[attack + 2], release: v[attack + 3] };
    let lfo = |i: usize| {
        let beats = lfo_sync_beats(c.lfo_sync[i]);
        CarveWtLfo {
            shape: jlimit(0, NUM_LFO_SHAPES - 1, c.lfo_shape[i]),
            rate_hz: if beats > 0.0 { (bpm / 60.0 / beats) as f32 } else { v[if i == 0 { LFO1_RATE } else { LFO2_RATE }] },
            retrigger: c.lfo_retrigger[i],
        }
    };
    let slot = |i: usize| CarveWtModSlot {
        source: jlimit(0, src::COUNT as i32 - 1, c.mod_source[i]),
        dest: jlimit(0, dst::COUNT as i32 - 1, c.mod_dest[i]),
        amount: v[MOD1_AMOUNT + i],
    };
    CarveWtSettings {
        osc: [osc(0), osc(1)],
        sub_on: c.sub_on,
        sub_shape: jlimit(0, 3, c.sub_shape),
        sub_octave: jlimit(-2, 0, c.sub_octave),
        sub_level: v[SUB_LEVEL],
        noise_on: c.noise_on,
        noise_level: v[NOISE_LEVEL],
        noise_colour: v[NOISE_COLOUR],
        filter: jlimit(0, NUM_FILTER_TYPES - 1, c.filter_type),
        cutoff: v[CUTOFF],
        resonance: v[RESONANCE],
        drive: v[DRIVE],
        key_track: v[KEY_TRACK],
        env_amount: v[FILTER_ENV],
        amp: env(AMP_ATTACK),
        env2: env(ENV2_ATTACK),
        env3: env(ENV3_ATTACK),
        lfo: [lfo(0), lfo(1)],
        mod_slots: std::array::from_fn(slot),
        polyphony: jlimit(1, MAX_POLYPHONY as i32, c.polyphony),
        legato: c.legato,
        glide: v[GLIDE],
        bend_range: jlimit(0, 24, c.bend_range) as f32,
        velocity: v[VELOCITY],
        volume: v[VOLUME],
    }
}

// ---------------------------------------------------------------------------
// The patch.

/// Where an oscillator's table comes from, as `rust::loadTable` chose it.
#[derive(Deserialize, Clone, PartialEq, Debug)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
enum TableSource {
    /// A factory table, by number (clamped by the C++).
    Factory(usize),
    /// The imported frames as the tree keeps them: 16-bit samples, little
    /// endian, in standard base64.
    Frames(String),
}

#[derive(Deserialize, PartialEq, Debug)]
#[serde(deny_unknown_fields)]
struct Patch {
    choices: Choices,
    tables: [TableSource; 2],
}

/// What `build` made: the choices, and per oscillator a new table (None:
/// keep the one it has; Some(None): none). The tables it replaces leave the
/// audio thread in here.
struct BuiltSynth {
    choices: Choices,
    tables: [Option<Option<Arc<Table>>>; 2],
}

/// Standard base64, padded or not: None for anything else.
fn from_base64(text: &str) -> Option<Vec<u8>> {
    let value = |c: u8| match c {
        b'A'..=b'Z' => Some(c - b'A'),
        b'a'..=b'z' => Some(c - b'a' + 26),
        b'0'..=b'9' => Some(c - b'0' + 52),
        b'+' => Some(62),
        b'/' => Some(63),
        _ => None,
    };
    let text = text.trim_end_matches('=').as_bytes();
    let mut out = Vec::with_capacity(text.len() * 3 / 4);
    let (mut bits, mut count) = (0u32, 0);
    for &c in text {
        bits = (bits << 6) | u32::from(value(c)?);
        count += 6;
        if count >= 8 {
            count -= 8;
            out.push((bits >> count) as u8);
        }
    }
    Some(out)
}

/// The frames `WavetableParams.cpp`'s `decodeFrames` gives: each sample
/// `(float) short / 32767.0f`.
fn decode_frames(text: &str) -> Result<Vec<f32>, String> {
    let bytes = from_base64(text).ok_or("wavetable frames: not base64")?;
    Ok(bytes.chunks_exact(2).map(|b| f32::from(i16::from_le_bytes([b[0], b[1]])) / 32767.0).collect())
}

fn build_table(source: &TableSource) -> Result<Option<Arc<Table>>, String> {
    Ok(match source {
        TableSource::Factory(index) => table::factory_table(*index),
        // As carve_wt_table_from_frames: none with less than a frame.
        TableSource::Frames(text) => {
            let frames = decode_frames(text)?;
            (frames.len() >= FRAME_SIZE).then(|| Arc::new(Table::build("", &frames)))
        }
    })
}

/// The port's `effects::Port::build`: the choices, and the tables whose
/// source is new. The rate is not needed.
pub fn build(
    patch: &serde_json::Value,
    old: Option<&serde_json::Value>,
    _sample_rate: f64,
    _host: Option<&crate::instruments::hosted::CarveInstrumentHost>,
) -> Result<Option<Built>, String> {
    if old == Some(patch) {
        return Ok(None);
    }
    let new: Patch = serde_json::from_value(patch.clone()).map_err(|e| format!("wavetable patch: {e}"))?;
    let old: Option<Patch> = old.and_then(|o| serde_json::from_value(o.clone()).ok());
    let mut tables = [None, None];
    for (osc, slot) in tables.iter_mut().enumerate() {
        if old.as_ref().is_none_or(|o| o.tables[osc] != new.tables[osc]) {
            *slot = Some(build_table(&new.tables[osc])?);
        }
    }
    Ok(Some(Box::new(BuiltSynth { choices: new.choices, tables })))
}

/// Which oscillators' tables `build` builds anew (tests).
#[cfg(test)]
pub(crate) fn tables_built(patch: &serde_json::Value, old: Option<&serde_json::Value>) -> [bool; 2] {
    let built = build(patch, old, 48000.0, None).unwrap().unwrap();
    let b = built.downcast_ref::<BuiltSynth>().unwrap();
    [b.tables[0].is_some(), b.tables[1].is_some()]
}

// ---------------------------------------------------------------------------
// The kernel.

/// `WavetableKernel`, playing what `build` made.
pub struct WavetablePort {
    engine: Engine,
    rate: f64,
    choices: Choices,
    meters: [f32; 3],
}

impl Default for WavetablePort {
    fn default() -> Self {
        WavetablePort { engine: Engine::default(), rate: 44100.0, choices: Choices::default(), meters: [0.0, -1.0, -1.0] }
    }
}

impl WavetablePort {
    // `engine.render`, for the block's `from..to`: both channels, or with
    // one the two mixed into it.
    fn render(&mut self, channels: &mut [&mut [f32]], from: usize, to: usize) {
        if to <= from {
            return;
        }
        match channels {
            [left, right, ..] => self.engine.render(&mut left[from..to], &mut right[from..to]),
            [mono] => self.engine.render_mono(&mut mono[from..to]),
            [] => {}
        }
    }
}

impl KernelEffect for WavetablePort {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.rate = sample_rate;
        self.engine.prepare(sample_rate);
        self.meters = [0.0, -1.0, -1.0];
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], params: &[f32], ctx: &Context) {
        let _no_denormals = NoDenormals::new();
        if channels.is_empty() {
            return;
        }

        // The tempo only for a synced LFO, as the plugin had it.
        let c = &self.choices;
        let bpm = if c.lfo_sync[0] > 0 || c.lfo_sync[1] > 0 { ctx.bpm } else { 120.0 };
        self.engine.set_settings(&Settings::from(&make_settings(params, c, bpm)));

        if ctx.all_notes_off {
            self.engine.all_notes_off();
        }

        let n = channels[0].len();
        let mut pos = 0;
        for m in ctx.midi {
            let at = jlimit(0, n as i32, round_to_int(m.time * self.rate)) as usize;
            self.render(channels, pos, at);
            pos = pos.max(at);
            let size = (m.size as usize).min(m.data.len());
            if let Some(event) = decode(&m.data[..size]) {
                self.engine.handle(&event);
            }
        }
        self.render(channels, pos, n);

        for c in channels.iter_mut().skip(2) {
            c.fill(0.0);
        }

        self.meters = [self.engine.voice_count() as f32, self.engine.live_position(0), self.engine.live_position(1)];
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }

    fn take_built(&mut self, built: &mut Built) {
        let Some(b) = built.downcast_mut::<BuiltSynth>() else { return };
        self.choices = b.choices;
        if b.tables.iter().all(Option::is_none) {
            return;
        }
        // One kept is put straight back; the ones replaced go out in `b`.
        let [a, bt] = [b.tables[0].take(), b.tables[1].take()];
        let [old_a, old_b] = self.engine.replace_tables(None, None);
        let (new_a, out_a) = match a {
            Some(t) => (t, old_a),
            None => (old_a, None),
        };
        let (new_b, out_b) = match bt {
            Some(t) => (t, old_b),
            None => (old_b, None),
        };
        let _empty = self.engine.replace_tables(new_a, new_b);
        b.tables = [Some(out_a), Some(out_b)];
    }
}
