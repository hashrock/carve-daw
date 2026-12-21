//! A built-in effect or instrument played here, in carve-core:
//! `{ "type": "native", ... }`.
//!
//! Carve's own effects (src/effects) and the instruments ported the same way
//! (src/instruments, played through `KernelEffect` too) used to reach the
//! player as hosted ones: every block went out to the C++ host, which read
//! the parameters and their automation and called the same Rust DSP back
//! through carve_fx_*. Now the player runs them itself. What the host did for
//! them per block is here:
//!
//! - **Parameters.** One value per parameter, in the order of the C++ table
//!   (`effects::KernelEffect`). Their live values are the host's: a table of
//!   atomic floats it writes as the song's tree changes (a knob turned while
//!   the song plays is heard at the next block), handed over once when the
//!   effect is made (`CarveInstrumentHost::bind`). Without a host, the
//!   spec's `"params"`.
//! - **Automation.** A curve per automated parameter, in the spec's
//!   `"settings"`, read as tracktion read it (`automation`, rounding as the
//!   C++ did): at the start of every 128 samples (scaled for the rate) of
//!   a block, the curve's value replacing the live one, clipped to the
//!   parameter's range. A curve sampled into a single step holds its value.
//! - **Time.** The song time each (sub-)block starts at, less the latency
//!   before the effect and its own (`Effect::set_shift`, worked out by the
//!   player), so its automation moves with the sound it works on; and for a
//!   type that follows the tempo, the tempo there (the spec's `"tempo"`).
//! - **Events.** Timed data a type reads beside its audio, sorted (the
//!   Ducker's kick notes: pairs of a time in seconds and the seconds a beat
//!   lasts there), in the spec's `"events"`. They are settings, so a note
//!   added to the kick while the song plays reaches the Ducker without it
//!   being made again.
//! - **The sidechain.** The spec's `"wires"` lay the effect's channels out
//!   from the track's two and the source's two, as tracktion's graph did;
//!   its `"inputs"` are the values a type reads beside its audio (whether a
//!   compressor's trigger is wired).
//! - **Inputs.** Values a type reads beside its audio that are not
//!   parameters, in its own order: fixed by the song (the spec's
//!   `"inputs"`: whether a compressor's trigger is wired), or live, a second
//!   table of the host's atomics (an instrument's switches, which its tree
//!   holds beside the knobs: the Electric Bass's technique, the Acoustic
//!   Drums' per-pad knobs).
//! - **Meters.** What the effect reports after each block (a compressor's
//!   gain reduction) goes into a ring the host reads on its own thread and
//!   hands its windows (`CarveMeterRing`). Nothing calls the host per block.
//! - **Notes**, for an instrument (a spec with no `"effect"`): the block's
//!   events as the MIDI messages the host's kernel was handed (bytes as
//!   `hosted` wrote them, timestamps in seconds from the block's start),
//!   split between the sub-blocks as tracktion's PluginNode split them.
//!
//! A spec, as carve-daw's sync writes it:
//!
//! ```json
//! { "type": "native", "plugin": "carveEq", "effect": "<model id>", "generator": "<owner>",
//!   "sidechain": "<track>", "wires": [[0, 0], [1, 1], [2, 2], [3, 2]], "inputs": [1],
//!   "settings": { "automation": [ { "param": 3, "range": [20, 20000],
//!                                   "points": [ { "s": "1.5", "v": 440, "c": 0 } ] } ],
//!                 "tempo": [ ["0", "128"] ], "events": ["0.5", "0.46875"] } }
//! ```
//!
//! An instrument's is the same without `"effect"`, `"sidechain"` and
//! `"wires"`: `{ "type": "native", "plugin": "carveSlate", "generator": "<id>",
//! "settings": { ... } }`.
//!
//! Everything but `"settings"` says which effect it is: a new version of the
//! song with the same chain but other settings (an automation point moved)
//! keeps the effect, tails and all, and hands it the new settings
//! (`Effect::adopt`; for an instrument, `Instrument::apply_update`, voices
//! and all). Seconds and tempos in the settings are strings with every
//! digit, so they arrive as the doubles the host had.

use std::ffi::{CString, c_void};
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};

use serde::Deserialize;

use crate::automation::{AutoPoint, Automation, Rounding};
use crate::effect::Effect;
use crate::effects::{self, BuildFn, Built, Context, KernelEffect, MidiMessage, jlimit, jmax, round_to_int};
use crate::event::{Event, TimedEvent};
use crate::instrument::{Instrument, Silence, Update};
use crate::instruments::hosted::{self, CarveInstrumentHost};

/// What the host hands a native effect when it is made (carve_engine.h's
/// CarveNativeBinding). Every pointer stays valid until the binding is
/// let go of (`CarveInstrumentHost::unbind`).
#[repr(C)]
pub struct CarveNativeBinding {
    /// The parameters' live values, `num_values` atomic floats (as bits) in
    /// the order of the C++ table, written by the host whenever they change.
    pub values: *const AtomicU32,
    pub num_values: usize,
    /// Whether the transport runs, for playback (the host's own flag, read
    /// every block); null for a render, which always plays.
    pub playing: *const AtomicBool,
    /// Non-zero for a render (an export, an analysis, a preview), where an
    /// effect may spend more on quality than it would live.
    pub rendering: i32,
    /// Where the meters go; null when nobody reads them (anything but
    /// playback).
    pub meters: *const CarveMeterRing,
    /// The type's inputs (`Context::inputs`) as live values: `num_inputs`
    /// atomic floats the host keeps in step with what they come from, read
    /// every (sub-)block. Null: the spec's `"inputs"`, if any.
    pub inputs: *const AtomicU32,
    pub num_inputs: usize,
    /// For an instrument whose window shows pads (a drum kit's): where the
    /// notes it is handed are counted for them to light. Null for the rest.
    pub notes: *const CarveNoteMonitor,
    /// For an instrument that plays snippets the host prepares as it goes
    /// (the UTAU singer): where it looks them up. Null for the rest.
    pub snippets: *const effects::SnippetTable,
    /// For an instrument that sings plans the host makes ahead and a live
    /// lyric it replaces as it goes (the Modelled Voice): where it finds
    /// them. Null for the rest.
    pub plans: *const crate::instruments::vocal_model::kernel::PlanTable,
}

/// The notes an instrument is handed, as its window's pads read them
/// (carve_engine.h's CarveNoteMonitor, carve-daw's NoteMonitorKernel::Shared):
/// per key, how many times it was struck (a count, as a hit is over between
/// two looks) and whether it is held. Written by the audio thread, read by
/// the host's on its own.
#[repr(C)]
pub struct CarveNoteMonitor {
    pub hits: [AtomicU32; 128],
    pub held: [AtomicBool; 128],
}

impl CarveNoteMonitor {
    /// The messages an instrument was handed, read as carve-daw's
    /// NoteMonitorKernel read them (juce::MidiMessage's predicates).
    fn note(&self, messages: &[MidiMessage]) {
        for m in messages {
            let [status, key, value] = [m.data[0] & 0xf0, m.data[1], m.data[2]];
            let key = usize::from(key & 0x7f);
            if status == 0x90 && value != 0 {
                self.hits[key].fetch_add(1, Ordering::Relaxed);
                self.held[key].store(true, Ordering::Relaxed);
            } else if status == 0x80 || status == 0x90 {
                self.held[key].store(false, Ordering::Relaxed);
            } else if status == 0xb0 && (m.data[1] == 123 || m.data[1] == 120) {
                for h in &self.held {
                    h.store(false, Ordering::Relaxed);
                }
            }
        }
    }
}

/// Records in a meter ring: more blocks than pass between two reads of it.
pub const METER_RECORDS: usize = 256;
/// The most values one record holds: the widest report, the Modelled Bass's
/// four strings at 34 values each, with room to spare.
pub const METER_VALUES: usize = 160;

/// The meters a native effect reports after each block, in order, for the
/// host to read on another thread (carve_engine.h's CarveMeterRing): record
/// `n % METER_RECORDS` holds the `n`th report, `counts` how many of its
/// values there are. One writer (the audio thread), one reader. A reader
/// that falls more than the ring behind loses the oldest; one reading a
/// record as it is overwritten reads a mix of two reports (meters only).
#[repr(C)]
pub struct CarveMeterRing {
    /// Reports written so far. Stored after the record it completes.
    pub written: AtomicU64,
    pub counts: [AtomicU32; METER_RECORDS],
    pub values: [[AtomicU32; METER_VALUES]; METER_RECORDS],
}

/// A native effect's settings: what may change from one version of the song
/// to the next while the effect plays on (see the module's header). Made off
/// the audio thread; swapped in by `Effect::adopt`.
pub struct Settings {
    /// Per parameter, in the table's order.
    params: Vec<Param>,
    /// (seconds, bpm) where each tempo starts, in order: for a type that
    /// follows the tempo. Empty for the rest (which are told 120).
    tempo: Vec<(f64, f64)>,
    /// The type's events (`Context::events`), as the host had them.
    events: Vec<f64>,
    /// Whether any parameter follows a curve: the block is then read in
    /// sub-blocks.
    automated: bool,
    /// The type's patch, for its port's `build` (see the module's header).
    patch: Option<serde_json::Value>,
    /// What the port built from `patch` for a playing instrument, made with
    /// the settings (`instrument_update`); afterwards, what it replaced.
    built: Option<Built>,
    /// The rate `built` was built at.
    built_at: f64,
}

enum Param {
    /// The live value (or the spec's).
    Live,
    /// A curve too short to follow: its first value, clipped.
    Fixed(f32),
    /// A curve, and the parameter's range its values are clipped to.
    Curve(Automation, f32, f32),
}

// The spec's settings, as JSON.
#[derive(Deserialize, Default)]
#[serde(deny_unknown_fields)]
struct SettingsSpec {
    #[serde(default)]
    automation: Vec<CurveSpec>,
    #[serde(default)]
    tempo: Vec<(Exact, Exact)>,
    #[serde(default)]
    events: Vec<Exact>,
    #[serde(default)]
    patch: Option<serde_json::Value>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct CurveSpec {
    param: usize,
    range: (Exact, Exact),
    points: Vec<PointSpec>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct PointSpec {
    /// Seconds into the song.
    s: Exact,
    v: Exact,
    #[serde(default)]
    c: Exact,
}

/// A double given as a string with all its digits (or as a plain number).
#[derive(Deserialize, Clone, Copy, Default)]
#[serde(try_from = "serde_json::Value")]
pub(crate) struct Exact(pub(crate) f64);

impl TryFrom<serde_json::Value> for Exact {
    type Error = String;
    fn try_from(v: serde_json::Value) -> Result<Exact, String> {
        match &v {
            serde_json::Value::String(s) => s.parse().map(Exact).map_err(|e| format!("'{s}': {e}")),
            serde_json::Value::Number(n) => n.as_f64().map(Exact).ok_or_else(|| format!("{n}")),
            other => Err(format!("a number, not {other}")),
        }
    }
}

impl Settings {
    /// From a native spec's `"settings"`, for a type of `num_params`
    /// parameters. Off the audio thread.
    pub fn from_spec(spec: &serde_json::Value, num_params: usize) -> Result<Settings, String> {
        let s: SettingsSpec = match spec.get("settings") {
            Some(v) => serde_json::from_value(v.clone()).map_err(|e| format!("native effect settings: {e}"))?,
            None => SettingsSpec::default(),
        };
        let mut params: Vec<Param> = (0..num_params).map(|_| Param::Live).collect();
        for curve in s.automation {
            let Some(slot) = params.get_mut(curve.param) else {
                return Err(format!("automation of parameter {} of {num_params}", curve.param));
            };
            // Floats the host widened to doubles: narrowed back exactly.
            let (lo, hi) = (curve.range.0.0 as f32, curve.range.1.0 as f32);
            let mut points: Vec<AutoPoint> =
                curve.points.iter().map(|p| AutoPoint { beat: p.s.0, value: p.v.0 as f32, curve: p.c.0 as f32 }).collect();
            // In time order, those at one time as given (AutomationCurve::addPoint).
            points.sort_by(|a, b| a.beat.partial_cmp(&b.beat).unwrap_or(std::cmp::Ordering::Equal));
            let Some(first) = points.first().map(|p| p.value) else { continue };
            // The range's length as juce::Range<float> has it.
            let Some(stream) = Automation::with_rounding(&points, hi - lo, |s| s, Rounding::Fused) else { continue };
            *slot = if stream.is_constant() { Param::Fixed(jlimit(lo, hi, first)) } else { Param::Curve(stream, lo, hi) };
        }
        let automated = params.iter().any(|p| matches!(p, Param::Curve(..)));
        Ok(Settings {
            params,
            tempo: s.tempo.iter().map(|(t, b)| (t.0, b.0)).collect(),
            events: s.events.iter().map(|e| e.0).collect(),
            automated,
            patch: s.patch,
            built: None,
            built_at: 0.0,
        })
    }

    // The tempo at `time`: the last section starting at or before it, or
    // the first (TempoSequence::Position::getTempo).
    fn bpm_at(&self, time: f64) -> f64 {
        let i = self.tempo.partition_point(|s| s.0 <= time).saturating_sub(1);
        self.tempo[i].1
    }
}

/// Where a native effect's parameter values come from.
enum Values {
    /// The host's table, bound for as long as the effect lives.
    Live { table: *const AtomicU32, len: usize, binding: *mut c_void, unbind: unsafe extern "C" fn(*mut c_void) },
    /// The spec's, fixed.
    Given(Vec<f32>),
}

pub struct Native {
    kernel: Box<dyn KernelEffect>,
    values: Values,
    playing: *const AtomicBool,
    rendering: bool,
    meters: *const CarveMeterRing,
    reports: u64,
    settings: Box<Settings>,
    /// This block's parameter values. Sized once.
    block: Vec<f32>,
    /// This block's inputs: the spec's, or read from `live_inputs`.
    inputs: Vec<f32>,
    live_inputs: *const AtomicU32,
    /// Sidechain wires: (source channel, the effect's channel), the sources
    /// being the track's left and right, then the sidechain's.
    wires: Vec<(usize, usize)>,
    /// The channels a sidechained block is laid out in. `max_block` each.
    side: Vec<Vec<f32>>,
    /// An instrument (it writes its block, from notes) rather than an effect.
    instrument: bool,
    /// An instrument's block of notes, as MIDI messages, and a sub-block's
    /// share of them. `MAX_MIDI` each, made once.
    midi: Vec<MidiMessage>,
    sub_midi: Vec<MidiMessage>,
    rate: f64,
    sub_block: usize,
    position: i64,
    shift: i64,
    latency: usize,
    /// The port's, for a type with a patch, and the rate what the kernel
    /// has was built at from `settings.patch` (0: nothing built yet).
    build: Option<BuildFn>,
    built_rate: f64,
    /// The engine's instrument host, for what a patch's build borrows from
    /// it (hosted.rs's `lend_audio`).
    host: Option<CarveInstrumentHost>,
    /// The host's pads, if it has any for this instrument.
    notes: *const CarveNoteMonitor,
}

// SAFETY: the pointers are the host's, valid until unbind (see
// CarveNativeBinding) and only read through atomics; the effect moves to the
// audio thread whole and is touched on one thread at a time.
unsafe impl Send for Native {}

/// The most channels an effect is handed (the track's pair and what a
/// sidechain adds), as ffi_effects allows.
const MAX_CHANNELS: usize = 8;

/// The most MIDI messages an instrument is handed in one block: what the
/// hosted path passed on (`hosted`), the rest dropped as it dropped them.
const MAX_MIDI: usize = hosted::MAX_EVENTS;

#[derive(Deserialize)]
struct Wire(usize, usize);

/// What a spec makes: one of Carve's own, or a stand-in for one the host
/// has none of.
enum Made {
    Native(Box<Native>),
    Missing,
}

/// A native effect from its spec: bound to the host's live values when there
/// is a host that binds (an effect it has none of passes its input
/// through), else playing the spec's `"params"`. Off the audio thread; not
/// yet prepared.
pub fn create(spec: &serde_json::Value, host: Option<&CarveInstrumentHost>) -> Result<Box<dyn Effect>, String> {
    Ok(match make(spec, host, false)? {
        Made::Native(n) => n,
        Made::Missing => Box::new(PassThrough),
    })
}

/// A native instrument from its spec, as `create` makes an effect: one the
/// host has none of is silent (as a hosted instrument without a plugin is).
pub fn create_instrument(spec: &serde_json::Value, host: Option<&CarveInstrumentHost>) -> Result<Box<dyn Instrument>, String> {
    Ok(match make(spec, host, true)? {
        Made::Native(n) => n,
        Made::Missing => Box::new(Silence),
    })
}

fn make(spec: &serde_json::Value, host: Option<&CarveInstrumentHost>, instrument: bool) -> Result<Made, String> {
    let name = spec.get("plugin").and_then(|p| p.as_str()).ok_or("a native plugin needs a \"plugin\"")?;
    let port = effects::port(name).ok_or_else(|| format!("no built-in plugin '{name}'"))?;
    let settings = Box::new(Settings::from_spec(spec, port.num_params)?);
    let wires: Vec<(usize, usize)> = match spec.get("wires") {
        Some(w) => serde_json::from_value::<Vec<Wire>>(w.clone()).map_err(|e| format!("wires: {e}"))?.into_iter().map(|w| (w.0, w.1)).collect(),
        None => Vec::new(),
    };
    if wires.iter().any(|&(from, to)| from >= 4 || to >= MAX_CHANNELS) || (instrument && !wires.is_empty()) {
        return Err("a sidechain wire out of range".into());
    }
    let mut inputs: Vec<f32> = match spec.get("inputs") {
        Some(i) => serde_json::from_value::<Vec<Exact>>(i.clone()).map_err(|e| format!("inputs: {e}"))?.iter().map(|v| v.0 as f32).collect(),
        None => Vec::new(),
    };

    let mut binding = CarveNativeBinding {
        values: std::ptr::null(),
        num_values: 0,
        playing: std::ptr::null(),
        rendering: 1,
        meters: std::ptr::null(),
        inputs: std::ptr::null(),
        num_inputs: 0,
        notes: std::ptr::null(),
        snippets: std::ptr::null(),
        plans: std::ptr::null(),
    };
    let values = match host.and_then(|h| h.bind.map(|bind| (h, bind))) {
        Some((h, bind)) => {
            let json = CString::new(spec.to_string()).map_err(|e| e.to_string())?;
            // SAFETY: the host's bind, with a NUL-terminated spec and a binding to fill.
            let handle = unsafe { bind(h.context, json.as_ptr(), &mut binding) };
            let unbind = h.unbind.ok_or("a host that binds and cannot unbind")?;
            if handle.is_null() {
                return Ok(Made::Missing);
            }
            // A type of no parameters (the Kick Designer) may get no table.
            if (binding.values.is_null() && port.num_params > 0) || binding.num_values < port.num_params {
                // SAFETY: the handle just bound.
                unsafe { unbind(handle) };
                return Err(format!("the host bound {} values for '{name}', which has {}", binding.num_values, port.num_params));
            }
            Values::Live { table: binding.values, len: binding.num_values, binding: handle, unbind }
        }
        None => {
            let given: Vec<f32> = match spec.get("params") {
                Some(p) => serde_json::from_value(p.clone()).map_err(|e| format!("params: {e}"))?,
                None => return Err(format!("native plugin '{name}': no host to bind and no \"params\"")),
            };
            if given.len() < port.num_params {
                return Err(format!("native plugin '{name}': {} params of {}", given.len(), port.num_params));
            }
            Values::Given(given)
        }
    };
    if !binding.inputs.is_null() {
        inputs = vec![0.0; binding.num_inputs];
    }
    let midi_room = if instrument { MAX_MIDI } else { 0 };
    let mut kernel = (port.make)();
    if instrument && !binding.snippets.is_null() {
        kernel.bind_snippets(binding.snippets);
    }
    if instrument && !binding.plans.is_null() {
        kernel.bind_plans(binding.plans);
    }
    Ok(Made::Native(Box::new(Native {
        kernel,
        values,
        playing: binding.playing,
        rendering: binding.rendering != 0,
        meters: binding.meters,
        reports: 0,
        settings,
        block: vec![0.0; port.num_params],
        inputs,
        live_inputs: binding.inputs,
        wires,
        side: Vec::new(),
        instrument,
        midi: Vec::with_capacity(midi_room),
        sub_midi: Vec::with_capacity(midi_room),
        rate: 44100.0,
        sub_block: 128,
        position: 0,
        shift: 0,
        latency: 0,
        build: port.build,
        built_rate: 0.0,
        host: host.copied(),
        notes: if instrument { binding.notes } else { std::ptr::null() },
    })))
}

/// The spec without its settings: what says which effect it is (see the
/// module's header). Any other spec as it is.
pub fn identity(spec: &serde_json::Value) -> std::borrow::Cow<'_, serde_json::Value> {
    match spec.as_object() {
        Some(o) if o.contains_key("settings") && spec.get("type").and_then(|t| t.as_str()) == Some("native") => {
            let mut o = o.clone();
            o.remove("settings");
            std::borrow::Cow::Owned(serde_json::Value::Object(o))
        }
        _ => std::borrow::Cow::Borrowed(spec),
    }
}

/// Whether `a` and `b` are the same effect or instrument, settings aside:
/// `identity (a) == identity (b)`, without copying either.
pub fn same_identity(a: &serde_json::Value, b: &serde_json::Value) -> bool {
    fn entries(v: &serde_json::Value) -> Option<impl Iterator<Item = (&String, &serde_json::Value)>> {
        let native = v.get("type").and_then(|t| t.as_str()) == Some("native");
        v.as_object().map(move |o| o.iter().filter(move |(k, _)| !(native && k.as_str() == "settings")))
    }
    match (entries(a), entries(b)) {
        (Some(x), Some(y)) => x.eq(y),
        _ => a == b,
    }
}

/// The settings to hand a native effect a new version of the song keeps:
/// None when the spec is not a native one, or `old`'s settings are the same.
pub fn new_settings(old: &serde_json::Value, new: &serde_json::Value) -> Result<Option<Box<Settings>>, String> {
    if new.get("type").and_then(|t| t.as_str()) != Some("native") || old.get("settings") == new.get("settings") {
        return Ok(None);
    }
    let name = new.get("plugin").and_then(|p| p.as_str()).unwrap_or("");
    let port = effects::port(name).ok_or_else(|| format!("no built-in effect '{name}'"))?;
    Settings::from_spec(new, port.num_params).map(|s| Some(Box::new(s)))
}

/// New settings for a native instrument a new version of the song keeps
/// (`instruments::prepare_update`), playing at `sample_rate`: None when it
/// is to be made again (not the same instrument, settings aside). A new
/// patch is built here, off the audio thread (a kick rendered, a table
/// built, a sampler's audio lent by `host`), from what changed since `old`'s.
pub fn instrument_update(
    old: &serde_json::Value,
    new: &serde_json::Value,
    sample_rate: f64,
    host: Option<&CarveInstrumentHost>,
) -> Option<Result<Update, String>> {
    if !same_identity(old, new) {
        return None;
    }
    let name = new.get("plugin").and_then(|p| p.as_str()).unwrap_or("");
    let Some(port) = effects::port(name) else { return Some(Err(format!("no built-in plugin '{name}'"))) };
    Some((|| {
        let mut settings = Settings::from_spec(new, port.num_params)?;
        if let (Some(build), Some(patch)) = (port.build, settings.patch.as_ref()) {
            let was = old.get("settings").and_then(|s| s.get("patch"));
            settings.built = build(patch, was, sample_rate, host)?;
            settings.built_at = sample_rate;
        }
        Ok(Box::new(settings) as Update)
    })())
}

impl Native {
    // One block of `channels` (all as long), in sub-blocks when automated,
    // as carve-daw's host ran its kernels (tracktion's PluginNode): each
    // sub-block's parameters and time read at its own start, the time a
    // share of the block's span in seconds.
    fn run(&mut self, channels: &mut [&mut [f32]]) {
        let n = channels.first().map_or(0, |c| c.len());
        if n == 0 {
            return;
        }
        let block_start = self.position as f64 / self.rate;
        let block_length = (self.position + n as i64) as f64 / self.rate - block_start;
        let adjust = -(self.shift as f64) / self.rate;
        let sub = if self.settings.automated { self.sub_block } else { n };
        let playing = if self.playing.is_null() {
            true
        } else {
            // SAFETY: the host's flag, live until unbind (CarveNativeBinding).
            unsafe { &*self.playing }.load(Ordering::Relaxed)
        };
        let mut done = 0;
        let mut next_midi = 0;
        while done < n {
            let len = sub.min(n - done);
            let sub_start = block_length * (done as f64 / n as f64);
            let sub_end = block_length * ((done + len) as f64 / n as f64);
            // A sub-block's notes: those before its end not yet handed on,
            // timed from its start (PluginNode::process).
            let whole = len == n;
            if !whole {
                self.sub_midi.clear();
                while let Some(m) = self.midi.get(next_midi) {
                    if m.time >= sub_end {
                        break;
                    }
                    self.sub_midi.push(MidiMessage { time: m.time - sub_start, ..*m });
                    next_midi += 1;
                }
            }
            let time = block_start + sub_start + adjust;
            self.read_values(time);
            let bpm = if self.settings.tempo.is_empty() { 120.0 } else { jmax(1.0, self.settings.bpm_at(time)) };
            let ctx = Context {
                playing,
                time,
                bpm,
                inputs: &self.inputs,
                events: &self.settings.events,
                midi: if whole { &self.midi } else { &self.sub_midi },
                all_notes_off: false,
                rendering: self.rendering,
            };
            let mut part: [&mut [f32]; MAX_CHANNELS] = Default::default();
            let used = channels.len().min(MAX_CHANNELS);
            for (slot, c) in part.iter_mut().zip(channels.iter_mut()) {
                *slot = &mut c[done..done + len];
            }
            self.kernel.process_with(&mut part[..used], &self.block, &ctx);
            self.report();
            done += len;
        }
        self.position += n as i64;
    }

    // The values the host has for the parameters now, or those given.
    fn read_live_values(&self, out: &mut [f32]) {
        match &self.values {
            Values::Live { len: 0, .. } => {}
            Values::Live { table, len, .. } => {
                // SAFETY: `len` atomics the host keeps until unbind.
                let table = unsafe { std::slice::from_raw_parts(*table, *len) };
                for (v, t) in out.iter_mut().zip(table) {
                    *v = f32::from_bits(t.load(Ordering::Relaxed));
                }
            }
            Values::Given(given) => {
                let n = out.len().min(given.len());
                out[..n].copy_from_slice(&given[..n]);
            }
        }
    }

    // The values for a (sub-)block at `time`: the live ones, a curve's where
    // a parameter follows one.
    fn read_values(&mut self, time: f64) {
        let mut block = std::mem::take(&mut self.block);
        self.read_live_values(&mut block);
        self.block = block;
        for (v, p) in self.block.iter_mut().zip(self.settings.params.iter_mut()) {
            match p {
                Param::Live => {}
                Param::Fixed(f) => *v = *f,
                // AutomatableParameter::setParameterValue clips to the range.
                Param::Curve(stream, lo, hi) => *v = jlimit(*lo, *hi, stream.value_at(time)),
            }
        }
        if !self.live_inputs.is_null() {
            // SAFETY: as many atomics as `inputs` was sized for, the host's
            // until unbind.
            let table = unsafe { std::slice::from_raw_parts(self.live_inputs, self.inputs.len()) };
            for (v, t) in self.inputs.iter_mut().zip(table) {
                *v = f32::from_bits(t.load(Ordering::Relaxed));
            }
        }
    }

    // Prepare, for either kind.
    fn prepare_for(&mut self, sample_rate: f64, max_block: usize) {
        self.rate = sample_rate;
        // tracktion's fine-grain automation: every 128 samples, scaled for
        // rates far from 44.1k.
        self.sub_block = 128usize.max(128 * round_to_int(sample_rate / 44100.0).max(0) as usize);
        // With the values as the host's kernels were prepared with them: the
        // live ones, curves aside (KernelCorePlugin::prepare).
        let mut values = std::mem::take(&mut self.block);
        self.read_live_values(&mut values);
        self.kernel.prepare_with(sample_rate, max_block, &values);
        self.block = values;
        // The latency in whole samples as the host's PluginNode had it: the
        // kernel's (a fraction, for an oversampler) in seconds and back.
        self.latency = round_to_int(self.kernel.latency_samples() / sample_rate * sample_rate).max(0) as usize;
        let channels = self.wires.iter().map(|w| w.1 + 1).max().map_or(0, |c| c.max(2));
        self.side = (0..channels).map(|_| vec![0.0; max_block]).collect();
        // Nothing comes before an instrument: its time trails the song by
        // its own latency alone (an effect's is set by the player).
        if self.instrument {
            self.shift = self.latency as i64;
        }
        // What the patch builds, at this rate: anew unless it was built at
        // it already (prepared again, the kick playing is kept).
        if let (Some(build), Some(patch)) = (self.build, self.settings.patch.as_ref()) {
            let was = (self.built_rate == sample_rate).then_some(patch);
            match build(patch, was, sample_rate, self.host.as_ref()) {
                Ok(Some(mut built)) => {
                    // Off the audio thread: what it replaces is freed here.
                    self.kernel.take_built(&mut built);
                    self.built_rate = sample_rate;
                }
                Ok(None) => {}
                // A patch the type cannot read: it plays what it had (none
                // at first), as a hosted one with a failed render did.
                Err(e) => eprintln!("carve-core: {e}"),
            }
        }
    }

    // What the kernel reports after a block, into the host's ring.
    fn report(&mut self) {
        // SAFETY: the host's ring, live until unbind.
        let Some(ring) = (unsafe { self.meters.as_ref() }) else { return };
        let meters = self.kernel.meters();
        if meters.is_empty() {
            return;
        }
        let slot = (self.reports % METER_RECORDS as u64) as usize;
        let count = meters.len().min(METER_VALUES);
        for (to, &v) in ring.values[slot].iter().zip(&meters[..count]) {
            to.store(v.to_bits(), Ordering::Relaxed);
        }
        ring.counts[slot].store(count as u32, Ordering::Relaxed);
        self.reports += 1;
        ring.written.store(self.reports, Ordering::Release);
    }
}

impl Effect for Native {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        self.prepare_for(sample_rate, max_block);
    }

    fn process(&mut self, left: &mut [f32], right: &mut [f32]) {
        let mut channels = [left, right];
        self.run(&mut channels);
    }

    fn process_sidechain(&mut self, left: &mut [f32], right: &mut [f32], side_left: &[f32], side_right: &[f32]) {
        if self.side.is_empty() {
            return self.process(left, right);
        }
        let n = left.len();
        // The track's channels and the source's, added into the effect's
        // along the wires (in their order: a sum's order is its rounding).
        let mut side = std::mem::take(&mut self.side);
        for c in side.iter_mut() {
            c[..n].fill(0.0);
        }
        let sources: [&[f32]; 4] = [left, right, side_left, side_right];
        for &(from, to) in &self.wires {
            for (d, s) in side[to][..n].iter_mut().zip(sources[from]) {
                *d += s;
            }
        }
        {
            let mut part: [&mut [f32]; MAX_CHANNELS] = Default::default();
            let used = side.len().min(MAX_CHANNELS);
            for (slot, c) in part.iter_mut().zip(side.iter_mut()) {
                *slot = &mut c[..n];
            }
            self.run(&mut part[..used]);
        }
        left.copy_from_slice(&side[0][..n]);
        right.copy_from_slice(&side[1][..n]);
        self.side = side;
    }

    fn locate(&mut self, sample: i64) {
        self.position = sample;
    }

    fn latency(&self) -> usize {
        self.latency
    }

    fn set_shift(&mut self, samples: i64) {
        self.shift = samples;
    }

    fn adopt(&mut self, settings: &mut Option<Box<Settings>>) {
        if let Some(s) = settings.as_mut() {
            std::mem::swap(&mut self.settings, s);
        }
    }
}

impl Instrument for Native {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        self.prepare_for(sample_rate, max_block);
    }

    fn render(&mut self, events: &[TimedEvent], left: &mut [f32], right: &mut [f32]) {
        // The bytes the hosted path sent (`hosted::midi`), timed as the
        // host's kernel had them: seconds from the block's start.
        self.midi.clear();
        for e in events.iter().take(MAX_MIDI) {
            let time = e.offset as u32 as f64 / self.rate;
            let message = match e.event {
                Event::Raw(raw) => MidiMessage::from_bytes(time, raw.bytes()),
                Event::Halt => MidiMessage::from_bytes(time, &effects::HALT),
                ref other => match hosted::midi(other) {
                    Some((bytes, _)) => MidiMessage::short(time, bytes),
                    None => continue,
                },
            };
            self.midi.push(message);
        }
        // SAFETY: the host's pads, live until unbind.
        if let Some(pads) = unsafe { self.notes.as_ref() } {
            pads.note(&self.midi);
        }
        // The kernel adds to what it is given.
        left.fill(0.0);
        right.fill(0.0);
        let n = left.len().min(right.len());
        let mut channels = [&mut left[..n], &mut right[..n]];
        self.run(&mut channels);
    }

    fn apply_update(&mut self, update: &mut Update) -> bool {
        let Some(s) = update.downcast_mut::<Settings>() else { return false };
        // What was built for the new patch goes to the kernel; what it
        // replaces stays in the update, freed off the audio thread with the
        // old settings.
        let mut built = s.built.take();
        std::mem::swap(&mut *self.settings, s);
        if let Some(b) = built.as_mut() {
            self.kernel.take_built(b);
            self.built_rate = self.settings.built_at;
        }
        s.built = built;
        true
    }

    fn locate(&mut self, sample: i64) {
        self.position = sample;
    }

    fn latency(&self) -> usize {
        self.latency
    }
}

impl Drop for Native {
    fn drop(&mut self) {
        // What the kernel counts itself on in the host's tables, given back
        // while the binding (which may keep them) still holds.
        self.kernel.bind_snippets(std::ptr::null());
        self.kernel.bind_plans(std::ptr::null());
        if let Values::Live { binding, unbind, .. } = self.values {
            // SAFETY: bound once in create, let go of once here, where
            // arrangements are dropped (never the audio thread).
            unsafe { unbind(binding) };
        }
    }
}

/// An effect the host has none of: the sound goes through as it is (as a
/// hosted effect without a plugin does).
struct PassThrough;

impl Effect for PassThrough {
    fn prepare(&mut self, _: f64, _: usize) {}
    fn process(&mut self, _: &mut [f32], _: &mut [f32]) {}
}

/// Takes what a meter ring has reported since `read` (the reports read so
/// far), oldest first, into `f`, and returns the new count. For a host
/// written in Rust, and the tests; carve-daw reads the same layout in C++.
pub fn read_meters(ring: &CarveMeterRing, read: u64, mut f: impl FnMut(&[f32])) -> u64 {
    let written = ring.written.load(Ordering::Acquire);
    let from = read.max(written.saturating_sub(METER_RECORDS as u64 / 2));
    let mut values = [0.0f32; METER_VALUES];
    for n in from..written {
        let slot = (n % METER_RECORDS as u64) as usize;
        let count = (ring.counts[slot].load(Ordering::Relaxed) as usize).min(METER_VALUES);
        for (v, a) in values.iter_mut().zip(&ring.values[slot][..count]) {
            *v = f32::from_bits(a.load(Ordering::Relaxed));
        }
        f(&values[..count]);
    }
    written
}

/// A meter ring with nothing in it (for a Rust host and the tests).
pub fn new_meter_ring() -> Box<CarveMeterRing> {
    Box::new(CarveMeterRing {
        written: AtomicU64::new(0),
        counts: std::array::from_fn(|_| AtomicU32::new(0)),
        values: std::array::from_fn(|_| std::array::from_fn(|_| AtomicU32::new(0))),
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::c_char;
    use std::sync::atomic::AtomicUsize;

    // What a fake host hands its native effects: a table of live values, a
    // transport flag and a meter ring, and how often it was let go of.
    struct FakeHost {
        values: [AtomicU32; 64],
        /// Live inputs, the first `num_inputs` of them handed over.
        inputs: [AtomicU32; 4],
        num_inputs: usize,
        playing: AtomicBool,
        ring: Box<CarveMeterRing>,
        unbound: AtomicUsize,
        /// Pads, handed over when `with_pads`.
        pads: Box<CarveNoteMonitor>,
        with_pads: bool,
    }

    unsafe extern "C" fn no_create(_: *mut c_void, _: *const c_char, _: *mut c_char, _: usize) -> *mut c_void {
        std::ptr::null_mut()
    }
    unsafe extern "C" fn prepare(_: *mut c_void, _: f64, _: u32) {}
    unsafe extern "C" fn render(_: *mut c_void, _: *const crate::instruments::hosted::CarveHostEvent, _: usize, _: *mut f32, _: *mut f32, _: u32) {}
    unsafe extern "C" fn destroy(_: *mut c_void) {}
    unsafe extern "C" fn latency(_: *mut c_void) -> u32 {
        0
    }
    unsafe extern "C" fn bind(context: *mut c_void, _: *const c_char, out: *mut CarveNativeBinding) -> *mut c_void {
        let host = unsafe { &*context.cast::<FakeHost>() };
        let out = unsafe { &mut *out };
        out.values = host.values.as_ptr();
        out.num_values = host.values.len();
        out.playing = &host.playing;
        out.rendering = 0;
        out.meters = &*host.ring;
        if host.num_inputs > 0 {
            out.inputs = host.inputs.as_ptr();
            out.num_inputs = host.num_inputs;
        }
        if host.with_pads {
            out.notes = &*host.pads;
        }
        context
    }
    unsafe extern "C" fn unbind(binding: *mut c_void) {
        unsafe { &*binding.cast::<FakeHost>() }.unbound.fetch_add(1, Ordering::SeqCst);
    }

    fn fake(values: &[f32]) -> Box<FakeHost> {
        let host = Box::new(FakeHost {
            values: std::array::from_fn(|_| AtomicU32::new(0)),
            inputs: std::array::from_fn(|_| AtomicU32::new(0)),
            num_inputs: 0,
            playing: AtomicBool::new(true),
            ring: new_meter_ring(),
            unbound: AtomicUsize::new(0),
            pads: Box::new(CarveNoteMonitor { hits: std::array::from_fn(|_| AtomicU32::new(0)), held: std::array::from_fn(|_| AtomicBool::new(false)) }),
            with_pads: false,
        });
        for (a, v) in host.values.iter().zip(values) {
            a.store(v.to_bits(), Ordering::Relaxed);
        }
        host
    }

    fn table(host: &FakeHost) -> CarveInstrumentHost {
        CarveInstrumentHost {
            context: (host as *const FakeHost).cast_mut().cast(),
            create: no_create,
            prepare,
            render,
            destroy,
            latency,
            render_sidechain: None,
            locate: None,
            external: None,
            bind: Some(bind),
            unbind: Some(unbind),
            set_delay: None,
            lend_audio: None,
            lend_font: None,
            release: None,
            lend_loop: None,
            lend_sfz: None,
        }
    }

    fn signal(n: usize, phase: usize) -> Vec<f32> {
        (0..n).map(|i| (((i + phase) as f32) * 0.05).sin() * 0.8).collect()
    }

    // The kernel itself, given `params` for a block of `channels`.
    fn reference(kernel: &mut dyn KernelEffect, left: &mut [f32], right: &mut [f32], params: &[f32], time: f64) {
        let ctx = Context { playing: true, time, bpm: 120.0, inputs: &[], events: &[], midi: &[], all_notes_off: false, rendering: false };
        kernel.process_with(&mut [left, right], params, &ctx);
    }

    #[test]
    fn a_knob_turned_while_playing_is_heard_from_the_next_block() {
        let (rate, block) = (44100.0, 256);
        let first = [4.0f32, 8000.0, 1.0, 0.0];
        let host = fake(&first);
        let spec = serde_json::json!({ "type": "native", "plugin": "carveBitcrusher", "effect": "fx" });
        let mut native = create(&spec, Some(&table(&host))).unwrap();
        native.prepare(rate, block);
        let mut kernel = effects::create("carveBitcrusher").unwrap();
        kernel.prepare(rate, block);

        let second = [12.0f32, 3000.0, 0.5, -3.0];
        for b in 0..6 {
            if b == 3 {
                for (a, v) in host.values.iter().zip(second) {
                    a.store(v.to_bits(), Ordering::Relaxed);
                }
            }
            let params = if b < 3 { &first } else { &second };
            let (mut l, mut r) = (signal(block, b * block), signal(block, b * block + 7));
            let (mut l2, mut r2) = (l.clone(), r.clone());
            native.process(&mut l, &mut r);
            reference(kernel.as_mut(), &mut l2, &mut r2, params, (b * block) as f64 / rate);
            assert!(l == l2 && r == r2, "block {b} is the kernel's with the values of then");
        }
        drop(native);
        assert_eq!(host.unbound.load(Ordering::SeqCst), 1, "let go of once, when the effect goes");
    }

    #[test]
    fn automation_is_read_every_sub_block_at_the_shifted_time_and_clipped() {
        let (rate, block) = (44100.0, 512);
        let given = [4.0f32, 8000.0, 1.0, 0.0];
        let points = [("0", "2", "0"), ("0.01", "20", "0.3"), ("0.02", "1", "-0.8"), ("0.03", "6", "0")];
        let spec = serde_json::json!({
            "type": "native", "plugin": "carveBitcrusher", "effect": "fx", "params": given,
            "settings": { "automation": [ { "param": 0, "range": ["1", "16"],
                "points": points.iter().map(|(s, v, c)| serde_json::json!({ "s": s, "v": v, "c": c })).collect::<Vec<_>>() } ] }
        });
        let mut native = create(&spec, None).unwrap();
        native.prepare(rate, block);
        native.set_shift(100);
        let mut kernel = effects::create("carveBitcrusher").unwrap();
        kernel.prepare(rate, block);
        let auto_points: Vec<AutoPoint> = points
            .iter()
            .map(|(s, v, c)| AutoPoint { beat: s.parse().unwrap(), value: v.parse().unwrap(), curve: c.parse().unwrap() })
            .collect();
        let mut curve = Automation::with_rounding(&auto_points, 15.0, |s| s, Rounding::Fused).unwrap();

        for b in 0..4 {
            let (mut l, mut r) = (signal(block, b * block), signal(block, b * block + 3));
            let (mut l2, mut r2) = (l.clone(), r.clone());
            native.process(&mut l, &mut r);
            let start = (b * block) as f64 / rate;
            let length = ((b + 1) * block) as f64 / rate - start;
            for s in (0..block).step_by(128) {
                let time = start + length * (s as f64 / block as f64) - 100.0 / rate;
                let mut params = given;
                params[0] = jlimit(1.0, 16.0, curve.value_at(time));
                reference(kernel.as_mut(), &mut l2[s..s + 128], &mut r2[s..s + 128], &params, time);
            }
            assert!(l == l2 && r == r2, "block {b}");
        }
    }

    #[test]
    fn new_settings_are_adopted_and_the_same_ones_are_not_made_again() {
        let spec = serde_json::json!({ "type": "native", "plugin": "carveBitcrusher", "effect": "fx", "params": [4, 8000, 1, 0] });
        let mut moved = spec.clone();
        moved["settings"] = serde_json::json!({ "automation": [ { "param": 2, "range": ["0", "1"], "points": [ { "s": "0", "v": "0.25" } ] } ] });
        assert_eq!(identity(&spec), identity(&moved), "settings aside, the same effect");
        // same_identity answers as identity does, either way round, and
        // tells another effect (or a hosted spec with settings) apart.
        let mut other = moved.clone();
        other["effect"] = serde_json::json!("fx2");
        let mut hosted = moved.clone();
        hosted["type"] = serde_json::json!("hosted");
        for (a, b) in [(&spec, &moved), (&moved, &spec), (&spec, &other), (&moved, &hosted), (&hosted, &spec), (&hosted, &hosted)] {
            assert_eq!(same_identity(a, b), identity(a) == identity(b), "{a} {b}");
        }
        assert!(new_settings(&spec, &spec).unwrap().is_none());
        let mut settings = new_settings(&spec, &moved).unwrap();
        assert!(settings.is_some());

        let mut native = create(&spec, None).unwrap();
        native.prepare(44100.0, 64);
        native.adopt(&mut settings);
        let mut kernel = effects::create("carveBitcrusher").unwrap();
        kernel.prepare(44100.0, 64);
        let (mut l, mut r) = (signal(64, 0), signal(64, 1));
        let (mut l2, mut r2) = (l.clone(), r.clone());
        native.process(&mut l, &mut r);
        reference(kernel.as_mut(), &mut l2, &mut r2, &[4.0, 8000.0, 0.25, 0.0], 0.0);
        assert!(l == l2 && r == r2, "the point alone holds its value");
    }

    #[test]
    fn a_ducker_follows_the_kick_notes_in_its_settings_and_new_ones_without_being_made_again() {
        let (rate, block) = (48000.0, 480);
        let params = [80.0f32, 3.0, 0.0, 200.0, 0.0, 0.0];
        let notes = |times: &[f64]| times.iter().flat_map(|t| [t.to_string(), "0.5".to_string()]).collect::<Vec<_>>();
        let first = [0.02, 0.21];
        let spec = serde_json::json!({ "type": "native", "plugin": "carveDucker", "effect": "fx", "params": params,
                                       "settings": { "events": notes(&first) } });
        let mut moved = spec.clone();
        let second = [0.05, 0.31];
        moved["settings"]["events"] = serde_json::json!(notes(&second));
        assert_eq!(identity(&spec), identity(&moved), "a note moved is the same effect");

        let mut native = create(&spec, None).unwrap();
        native.prepare(rate, block);
        let mut kernel = effects::create("carveDucker").unwrap();
        kernel.prepare(rate, block);
        for b in 0..80 {
            if b == 40 {
                native.adopt(&mut new_settings(&spec, &moved).unwrap());
            }
            let events: Vec<f64> = (if b < 40 { &first } else { &second }).iter().flat_map(|&t| [t, 0.5]).collect();
            let (mut l, mut r) = (signal(block, b * block), signal(block, b * block + 5));
            let (mut l2, mut r2) = (l.clone(), r.clone());
            native.process(&mut l, &mut r);
            let ctx = Context { playing: true, time: (b * block) as f64 / rate, bpm: 120.0, inputs: &[], events: &events, midi: &[], all_notes_off: false, rendering: true };
            kernel.process_with(&mut [&mut l2, &mut r2], &params, &ctx);
            assert!(l == l2 && r == r2, "block {b} is the kernel's with the notes of then");
        }
    }

    #[test]
    fn meters_reach_the_host_s_ring_in_order() {
        let host = fake(&[0.1, 0.5, 5.0, 50.0, 0.0, 0.0]);
        let spec = serde_json::json!({ "type": "native", "plugin": "carveCompressor", "effect": "fx" });
        let mut native = create(&spec, Some(&table(&host))).unwrap();
        native.prepare(44100.0, 128);
        let mut kernel = effects::create("carveCompressor").unwrap();
        kernel.prepare(44100.0, 128);
        let mut expected = Vec::new();
        for b in 0..5 {
            let (mut l, mut r) = (signal(128, b * 128), signal(128, b * 128));
            let (mut l2, mut r2) = (l.clone(), r.clone());
            native.process(&mut l, &mut r);
            reference(kernel.as_mut(), &mut l2, &mut r2, &[0.1, 0.5, 5.0, 50.0, 0.0, 0.0], 0.0);
            expected.push(kernel.meters().to_vec());
        }
        let mut seen = Vec::new();
        let read = read_meters(&host.ring, 0, |m| seen.push(m.to_vec()));
        assert_eq!(read, 5);
        assert_eq!(seen, expected);
        assert_eq!(read_meters(&host.ring, read, |_| panic!("nothing new")), 5);
    }
    fn store(table: &[AtomicU32], values: &[f32]) {
        for (a, v) in table.iter().zip(values) {
            a.store(v.to_bits(), Ordering::Relaxed);
        }
    }

    // What carve-daw's host handed a kernel for a block of events: the
    // bytes `hosted` sent, timed in seconds from the block's start, and for
    // a block read in sub-blocks each one's share, timed from its start
    // (CoreRender.cpp's process).
    fn host_midi(events: &[TimedEvent], rate: f64) -> Vec<MidiMessage> {
        events
            .iter()
            .map(|e| {
                let time = e.offset as f64 / rate;
                match e.event {
                    Event::Raw(raw) => MidiMessage::from_bytes(time, raw.bytes()),
                    ref other => MidiMessage::short(time, hosted::midi(other).unwrap().0),
                }
            })
            .collect()
    }

    fn note_on(offset: usize, note: u8, velocity: f32) -> TimedEvent {
        TimedEvent { offset, event: Event::NoteOn { note, velocity } }
    }

    fn note_off(offset: usize, note: u8) -> TimedEvent {
        TimedEvent { offset, event: Event::NoteOff { note } }
    }

    #[test]
    fn an_instrument_plays_its_notes_with_live_knobs_and_switches_and_reports_its_meters() {
        let (rate, block) = (48000.0, 512);
        let first: Vec<f32> =
            vec![0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0, 1.0, 0.12, -14.0, 0.8, 7.0, 0.0, 0.0, 0.3, 0.6, 0.0, 0.0, 700.0, 0.0, 0.0];
        let mut host = fake(&first);
        host.num_inputs = 4;
        store(&host.inputs, &[1.0, 1.0, 0.0, 0.0]);
        let spec = serde_json::json!({ "type": "native", "plugin": "carveElectricBass", "generator": "bass" });
        let mut native = create_instrument(&spec, Some(&table(&host))).unwrap();
        native.prepare(rate, block);
        let mut kernel = effects::create("carveElectricBass").unwrap();
        kernel.prepare(rate, block);

        let mut second = first.clone();
        second[crate::instruments::electric_bass::TONE] = 0.7;
        let blocks: [Vec<TimedEvent>; 6] = [
            vec![note_on(100, 40, 0.8)],
            vec![],
            vec![note_off(10, 40), note_on(10, 43, 0.5)],
            vec![note_on(0, 45, 1.0), note_off(300, 43)],
            vec![note_off(511, 45)],
            vec![],
        ];
        let mut expected_meters = Vec::new();
        for (b, events) in blocks.iter().enumerate() {
            if b == 3 {
                store(&host.values, &second);
                store(&host.inputs, &[0.0, 0.0, 1.0, 1.0]);
            }
            let (params, inputs) = if b < 3 { (&first, [1.0, 1.0, 0.0, 0.0]) } else { (&second, [0.0, 0.0, 1.0, 1.0]) };
            let (mut l, mut r) = (vec![9.0; block], vec![9.0; block]);
            native.locate((b * block) as i64);
            native.render(events, &mut l, &mut r);
            let (mut l2, mut r2) = (vec![0.0; block], vec![0.0; block]);
            let midi = host_midi(events, rate);
            let ctx = Context {
                playing: true,
                time: (b * block) as f64 / rate,
                bpm: 120.0,
                inputs: &inputs,
                events: &[],
                midi: &midi,
                all_notes_off: false,
                rendering: false,
            };
            kernel.process_with(&mut [&mut l2, &mut r2], params, &ctx);
            if !kernel.meters().is_empty() {
                expected_meters.push(kernel.meters().to_vec());
            }
            assert!(l == l2 && r == r2, "block {b} is the kernel's with the notes, knobs and switches of then");
        }
        assert!(expected_meters.len() == 3, "the blocks with notes struck reported them");
        let mut seen = Vec::new();
        read_meters(&host.ring, 0, |m| seen.push(m.to_vec()));
        assert_eq!(seen, expected_meters);
        drop(native);
        assert_eq!(host.unbound.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn an_instrument_with_pads_counts_the_notes_it_is_handed_for_them() {
        let mut host = fake(&[0.0]);
        host.with_pads = true;
        let spec = serde_json::json!({ "type": "native", "plugin": "carveSampler", "generator": "kit" });
        let mut native = create_instrument(&spec, Some(&table(&host))).unwrap();
        native.prepare(48000.0, 256);
        let hits = |k: usize| host.pads.hits[k].load(Ordering::Relaxed);
        let held = |k: usize| host.pads.held[k].load(Ordering::Relaxed);
        let (mut l, mut r) = (vec![0.0; 256], vec![0.0; 256]);
        native.render(&[note_on(0, 36, 1.0), note_on(10, 38, 0.5), note_on(20, 36, 0.8), note_off(30, 38)], &mut l, &mut r);
        assert_eq!((hits(36), held(36), hits(38), held(38)), (2, true, 1, false));
        // A raw note-on of no velocity is a note-off, as juce::MidiMessage reads it.
        let bytes = [0x99u8, 36, 0];
        let raw = crate::event::RawMidi::new(&bytes);
        native.render(&[TimedEvent { offset: 0, event: Event::Raw(raw) }, note_on(5, 42, 1.0)], &mut l, &mut r);
        assert_eq!((hits(36), held(36), hits(42), held(42)), (2, false, 1, true));
        native.render(&[TimedEvent { offset: 3, event: Event::AllNotesOff }], &mut l, &mut r);
        assert!(!held(42) && hits(42) == 1, "all notes off lets every pad go");

        // Without pads (any instrument but a kit's), nothing is counted.
        let other = fake(&[0.0]);
        let mut native = create_instrument(&spec, Some(&table(&other))).unwrap();
        native.prepare(48000.0, 256);
        native.render(&[note_on(0, 36, 1.0)], &mut l, &mut r);
        assert_eq!(other.pads.hits[36].load(Ordering::Relaxed), 0);
    }

    // Slate's knobs, as its tests set them up.
    fn slate_params() -> Vec<f32> {
        use crate::instruments::slate::*;
        let mut p = vec![0.0f32; NUM_PARAMS];
        p[oscillator(0, WAVE_SHAPE)] = 1.0;
        p[oscillator(0, PULSE_WIDTH)] = 0.5;
        p[oscillator(0, UNISON)] = 1.0;
        p[AMP_ATTACK] = 0.01;
        p[AMP_DECAY] = 0.1;
        p[AMP_SUSTAIN] = 80.0;
        p[AMP_RELEASE] = 0.05;
        p[AMP_VELOCITY] = 100.0;
        p[FILTER_SLOPE] = 12.0;
        p[FILTER_FREQ] = 69.0;
        p[FILTER_RESONANCE] = 0.5;
        p[VOICE_MODE] = 2.0;
        p[POLY_VOICES] = 8.0;
        p[LFO_WAVE_SHAPE] = 1.0;
        p[LFO_RATE] = 1.0;
        p[LFO_DEPTH] = 1.0;
        p[LFO_BEAT] = 1.0;
        p
    }

    #[test]
    fn an_automated_instrument_gets_each_sub_block_s_share_of_its_notes() {
        use crate::instruments::slate::FILTER_FREQ;
        let (rate, block) = (44100.0, 512);
        let given = slate_params();
        let points = [("0", "40", "0"), ("0.02", "100", "0.4"), ("0.04", "20", "-0.7")];
        let spec = serde_json::json!({
            "type": "native", "plugin": "carveSlate", "generator": "g", "params": given,
            "settings": {
                "automation": [ { "param": FILTER_FREQ, "range": ["0", "135"],
                    "points": points.iter().map(|(s, v, c)| serde_json::json!({ "s": s, "v": v, "c": c })).collect::<Vec<_>>() } ],
                "tempo": [["0", "128"], ["0.02", "97.5"]] }
        });
        let mut native = create_instrument(&spec, None).unwrap();
        native.prepare(rate, block);
        let mut kernel = effects::create("carveSlate").unwrap();
        kernel.prepare(rate, block);
        let auto_points: Vec<AutoPoint> = points
            .iter()
            .map(|(s, v, c)| AutoPoint { beat: s.parse().unwrap(), value: v.parse().unwrap(), curve: c.parse().unwrap() })
            .collect();
        let mut curve = Automation::with_rounding(&auto_points, 135.0, |s| s, Rounding::Fused).unwrap();

        let blocks: [Vec<TimedEvent>; 4] = [
            vec![note_on(0, 60, 0.7), note_on(127, 64, 0.6), note_on(128, 67, 0.9), note_on(300, 72, 0.4)],
            vec![note_off(5, 60), note_off(255, 64), note_on(256, 48, 1.0)],
            vec![note_off(511, 67), note_off(511, 72)],
            vec![note_off(0, 48)],
        ];
        for (b, events) in blocks.iter().enumerate() {
            let (mut l, mut r) = (vec![1.0; block], vec![1.0; block]);
            native.locate((b * block) as i64);
            native.render(events, &mut l, &mut r);

            let (mut l2, mut r2) = (vec![0.0; block], vec![0.0; block]);
            let midi = host_midi(events, rate);
            let start = (b * block) as f64 / rate;
            let length = ((b + 1) * block) as f64 / rate - start;
            let mut next = 0;
            for s in (0..block).step_by(128) {
                let sub_start = length * (s as f64 / block as f64);
                let sub_end = length * ((s + 128) as f64 / block as f64);
                let mut share = Vec::new();
                while next < midi.len() && midi[next].time < sub_end {
                    share.push(MidiMessage { time: midi[next].time - sub_start, ..midi[next] });
                    next += 1;
                }
                let time = start + sub_start;
                let mut params = given.clone();
                params[FILTER_FREQ] = jlimit(0.0, 135.0, curve.value_at(time));
                let bpm = if time < 0.02 { 128.0 } else { 97.5 };
                let ctx = Context { playing: true, time, bpm, midi: &share, rendering: true, ..Context::IDLE };
                kernel.process_with(&mut [&mut l2[s..s + 128], &mut r2[s..s + 128]], &params, &ctx);
            }
            assert!(l.iter().any(|x| x.abs() > 1e-3), "block {b} sounds");
            assert!(l == l2 && r == r2, "block {b}");
        }
    }

    #[test]
    fn an_instrument_takes_new_settings_as_it_plays_and_is_made_again_for_anything_else() {
        let given = slate_params();
        let spec = serde_json::json!({ "type": "native", "plugin": "carveSlate", "generator": "g", "params": given });
        let mut moved = spec.clone();
        moved["settings"] = serde_json::json!({ "automation": [ { "param": crate::instruments::slate::FILTER_FREQ,
            "range": ["0", "135"], "points": [ { "s": "0", "v": "30" } ] } ] });
        let mut other = spec.clone();
        other["plugin"] = serde_json::json!("carvePiano");
        assert!(instrument_update(&spec, &other, 48000.0, None).is_none(), "another type is made anew");
        let mut regenerated = moved.clone();
        regenerated["generator"] = serde_json::json!("h");
        assert!(instrument_update(&spec, &regenerated, 48000.0, None).is_none(), "another generator's is made anew");
        let mut update = instrument_update(&spec, &moved, 48000.0, None).unwrap().unwrap();

        let rate = 48000.0;
        let mut native = create_instrument(&spec, None).unwrap();
        native.prepare(rate, 256);
        let mut kernel = effects::create("carveSlate").unwrap();
        kernel.prepare(rate, 256);
        let mut fixed = given.clone();
        fixed[crate::instruments::slate::FILTER_FREQ] = 30.0;
        for b in 0..6 {
            if b == 2 {
                assert!(native.apply_update(&mut update), "new settings for a playing instrument");
            }
            let events = if b == 0 { vec![note_on(10, 57, 0.8)] } else { vec![] };
            let (mut l, mut r) = (vec![0.0; 256], vec![0.0; 256]);
            native.locate(b * 256);
            native.render(&events, &mut l, &mut r);
            let midi = host_midi(&events, rate);
            let (mut l2, mut r2) = (vec![0.0; 256], vec![0.0; 256]);
            let ctx = Context { playing: true, time: (b * 256) as f64 / rate, midi: &midi, rendering: true, ..Context::IDLE };
            kernel.process_with(&mut [&mut l2, &mut r2], if b < 2 { &given } else { &fixed }, &ctx);
            assert!(l == l2 && r == r2, "block {b}: the note plays on into the new settings");
        }
    }

    // A Kick Designer patch as carve-daw writes it (CorePlugin.cpp's
    // nativePatch): every number a string with all its digits.
    fn kick_patch(p: &crate::instruments::gabber_kick::dsp::Patch) -> serde_json::Value {
        let x = |v: f64| serde_json::json!(format!("{v:?}"));
        serde_json::json!({
            "base": x(p.base), "sweep": x(p.sweep), "pitchDecay": x(p.pitch_decay), "attack": x(p.attack),
            "duration": x(p.duration), "click": x(p.click), "noise": x(p.noise), "gain": x(p.gain),
            "normalize": p.normalize,
            "stages": p.stages.iter().map(|s| serde_json::json!({
                "enabled": s.enabled, "startFreq": x(s.start_freq), "endFreq": x(s.end_freq),
                "startGain": x(s.start_gain), "endGain": x(s.end_gain), "q": x(s.q), "drive": x(s.drive),
                "mix": x(s.mix), "output": x(s.output),
                "shape": crate::instruments::gabber_kick::dsp::Shape::ALL.iter().position(|&k| k == s.shape).unwrap(),
                "points": s.points.iter().map(|q| serde_json::json!([x(q.x), x(q.y)])).collect::<Vec<_>>() })).collect::<Vec<_>>()
        })
    }

    #[test]
    fn a_kick_designer_plays_its_patch_and_a_new_one_while_the_last_hit_plays_on() {
        use crate::instruments::gabber_kick::dsp;
        let rate = 48000.0;
        let first = dsp::factory_preset(0);
        let mut second = dsp::factory_preset(2);
        second.base = 51.0;
        let spec = |p: &dsp::Patch| serde_json::json!({ "type": "native", "plugin": "carveGabberKick", "generator": "k",
                                                        "params": [], "settings": { "patch": kick_patch(p) } });
        let (a, b) = (dsp::render(&first, rate).samples, dsp::render(&second, rate).samples);
        let mut native = create_instrument(&spec(&first), None).unwrap();
        native.prepare(rate, 256);

        // The root note at full velocity plays the kick as rendered.
        let mut played = Vec::new();
        for block in 0..4 {
            let events = if block == 0 { vec![note_on(0, 36, 1.0)] } else { vec![] };
            let (mut l, mut r) = (vec![0.0; 256], vec![0.0; 256]);
            native.render(&events, &mut l, &mut r);
            assert_eq!(l, r);
            played.extend(l);
        }
        assert_eq!(played[..], a[..1024], "the first patch's kick");

        // A new patch: the hit sounding plays on from the old kick; the next
        // hit plays the new one, the old fading out under it.
        let mut update = instrument_update(&spec(&first), &spec(&second), rate, None).unwrap().unwrap();
        assert!(instrument_update(&spec(&first), &spec(&first), rate, None).unwrap().unwrap().downcast_ref::<Settings>().unwrap().built.is_none(),
                "the same patch is not rendered again");
        assert!(native.apply_update(&mut update));
        let leftover = update.downcast_mut::<Settings>().unwrap();
        assert!(leftover.built.is_some(), "the old kick is still played: kept, not handed back");
        let (mut l, mut r) = (vec![0.0; 256], vec![0.0; 256]);
        native.render(&[], &mut l, &mut r);
        assert_eq!(l[..], a[1024..1280], "the sounding hit plays on");
        native.render(&[note_on(0, 36, 1.0)], &mut l, &mut r);
        assert_eq!(l[0], b[0] + a[1280], "both, the old one not faded yet");

        // A third patch, once the old hit is over: the first kick goes out
        // with the update, off the audio thread.
        for _ in 0..8 {
            native.render(&[], &mut l, &mut r);
        }
        let mut again = instrument_update(&spec(&second), &spec(&first), rate, None).unwrap().unwrap();
        assert!(native.apply_update(&mut again));
        let built = again.downcast_ref::<Settings>().unwrap().built.as_ref().unwrap();
        assert_eq!(crate::instruments::gabber_kick::retired_kicks(built), 1,
                   "out: the first kick, no longer played; the second stays while its hit plays");
    }

    #[test]
    fn a_wavetable_builds_a_table_only_when_its_source_changes() {
        use crate::instruments::wavetable::port;
        let choices = serde_json::json!({ "oscOn": [true, true], "voices": [1, 1], "warp": [0, 0], "lfoShape": [0, 0],
            "lfoSync": [0, 0], "lfoRetrigger": [true, true], "subOn": false, "subShape": 0, "subOctave": -1,
            "noiseOn": false, "filterType": 0, "polyphony": 8, "legato": false, "bendRange": 2,
            "modSource": [0, 0, 0, 0, 0, 0, 0, 0], "modDest": [0, 0, 0, 0, 0, 0, 0, 0] });
        // Two frames of 16-bit samples, little endian, in base64.
        let bytes: Vec<u8> = (0..4096).flat_map(|i| (((i as f32 / 2048.0 * std::f32::consts::TAU).sin() * 20000.0) as i16).to_le_bytes()).collect();
        let frames = base64(&bytes);
        let patch = serde_json::json!({ "choices": choices, "tables": [ { "factory": 3 }, { "frames": frames } ] });
        assert!(port::build(&patch, Some(&patch), 48000.0, None).unwrap().is_none(), "nothing new");
        assert!(port::build(&patch, None, 48000.0, None).unwrap().is_some());
        let mut moved = patch.clone();
        moved["choices"]["filterType"] = serde_json::json!(2);
        assert_eq!(port::tables_built(&moved, Some(&patch)), [false, false], "a choice alone builds no table");
        moved["tables"][0] = serde_json::json!({ "factory": 4 });
        assert_eq!(port::tables_built(&moved, Some(&patch)), [true, false], "osc A's alone");
    }

    fn base64(bytes: &[u8]) -> String {
        const ABC: &[u8] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        let mut out = String::new();
        for c in bytes.chunks(3) {
            let n = (u32::from(c[0]) << 16) | (u32::from(*c.get(1).unwrap_or(&0)) << 8) | u32::from(*c.get(2).unwrap_or(&0));
            for k in 0..=c.len() {
                out.push(ABC[(n >> (18 - 6 * k) & 63) as usize] as char);
            }
        }
        while out.len() % 4 != 0 {
            out.push('=');
        }
        out
    }
}
