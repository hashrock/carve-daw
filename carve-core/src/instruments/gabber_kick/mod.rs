//! Gabber Kick: a gabber/hardcore kick designer. A port of carve-daw's Kick
//! Designer (src/plugins/GabberKickKernel.{h,cpp}, GabberKickDsp.cpp): the
//! patch is rendered offline (see `dsp`) and the finished kick is what a note
//! plays.
//!
//! The app plays it as a ported kernel (`GabberKickPort`, through
//! kernels::Ported<GabberKickKernel>): the app renders the kick with `dsp`
//! (through ffi_gabber) off the audio thread, as the C++ did, and hands the
//! port a view of it. carve-core's own song renderer and the web playground
//! play `GabberKick`, which renders its kick itself.
//!
//! Note 36 plays the kick at the pitch it was designed; other notes repitch
//! it, a sampler's way. One kick at a time: a new hit cuts the last with a few
//! milliseconds of fade, since two of these overlapping is two
//! limited-to-the-ceiling signals adding up. Velocity scales it; note-offs do
//! nothing.
//!
//! The C++ renders on a background thread whenever the patch changes and the
//! audio thread picks the result up with a try-lock. Here the patch never
//! changes after construction, so the render happens in `prepare` -- which is
//! also where the C++ does it synchronously for an export (`initialise`).
//! That removes the whole publish/retain machinery: no shared pointers, no
//! locks, and a voice needs no reference to "its" kick because the kick can
//! only be replaced while nothing plays.
//!
//! Settings: `{ "preset": <index or name>, ...patch fields, "stages": [...] }`.
//! Everything absent is preset 0's, the way a new generator starts as it.
//! The stages' numbers are rounded as the plugin tree's JSON rounds them
//! (`dsp::juce_json_round_trip`); read JSON text with `dsp::juce_json_parse`
//! to read its numbers as juce::JSON does.

pub mod dsp;

use serde::Deserialize;

use crate::effects::{Context, KernelEffect, KickView, jlimit, jmax, round_to_int};
use crate::event::{Event, TimedEvent};
use crate::instrument::{Instrument, Update, render_split};
use dsp::{FACTORY_PRESET_NAMES, Patch, Point, Shape, Stage};

pub const ROOT_NOTE: i32 = 36;
const CUT_FADE_SECONDS: f64 = 0.003;

// ---------------------------------------------------------------------------
// Settings

#[derive(Deserialize)]
#[serde(untagged)]
pub enum PresetRef {
    Index(usize),
    Name(String),
}

/// One stage, in the shape `stagesToJson` writes: every field optional and
/// defaulting to a fresh stage's, `shape` by its display name, `points` as
/// `[x, y]` pairs (fewer than two: the shape's own curve).
#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct StageJson {
    enabled: Option<bool>,
    start_freq: Option<f64>,
    end_freq: Option<f64>,
    start_gain: Option<f64>,
    end_gain: Option<f64>,
    q: Option<f64>,
    drive: Option<f64>,
    mix: Option<f64>,
    output: Option<f64>,
    shape: Option<String>,
    points: Option<Vec<[f64; 2]>>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct Settings {
    preset: Option<PresetRef>,
    base: Option<f64>,
    sweep: Option<f64>,
    pitch_decay: Option<f64>,
    attack: Option<f64>,
    duration: Option<f64>,
    click: Option<f64>,
    noise: Option<f64>,
    gain: Option<f64>,
    normalize: Option<bool>,
    stages: Option<Vec<StageJson>>,
}

/// A stage from the JSON. The numbers the JSON gives are rounded as the
/// plugin tree's JSON rounds them (`Stage::round_trip`); what it leaves out
/// is the default, as stagesFromJson leaves it, unrounded.
fn stage_from_json(j: StageJson) -> Result<Stage, String> {
    let shape = match &j.shape {
        Some(name) => Shape::from_name(name).ok_or_else(|| {
            format!("gabberKick: unknown shape '{name}' (known: {})", Shape::ALL.map(Shape::name).join(", "))
        })?,
        None => Shape::SoftClip,
    };
    let d = Stage::new(shape);
    let r = dsp::juce_json_round_trip;
    let points = match j.points {
        Some(p) if p.len() >= 2 => p.into_iter().map(|[x, y]| Point { x: r(x), y: r(y) }).collect(),
        _ => d.points.clone(),
    };
    let number = |v: Option<f64>, default: f64| v.map_or(default, r);
    Ok(Stage {
        enabled: j.enabled.unwrap_or(d.enabled),
        start_freq: number(j.start_freq, d.start_freq),
        end_freq: number(j.end_freq, d.end_freq),
        start_gain: number(j.start_gain, d.start_gain),
        end_gain: number(j.end_gain, d.end_gain),
        q: number(j.q, d.q),
        drive: number(j.drive, d.drive),
        mix: number(j.mix, d.mix),
        output: number(j.output, d.output),
        shape,
        points,
    })
}

pub fn find_preset(r: &PresetRef) -> Result<usize, String> {
    match r {
        PresetRef::Index(i) if *i < FACTORY_PRESET_NAMES.len() => Ok(*i),
        PresetRef::Index(i) => Err(format!("gabberKick: no preset {i} (0..{})", FACTORY_PRESET_NAMES.len() - 1)),
        PresetRef::Name(n) => FACTORY_PRESET_NAMES.iter().position(|p| p == n).ok_or_else(|| format!("gabberKick: no preset '{n}'")),
    }
}

pub fn patch_from_json(spec: &serde_json::Value) -> Result<Patch, String> {
    let s: Settings = super::settings_from_json(spec).map_err(|e| format!("gabberKick: {e}"))?;
    let mut p = dsp::factory_preset(match &s.preset {
        Some(r) => find_preset(r)?,
        None => 0,
    });
    // Picking a preset in the app writes its stages to the tree's JSON
    // (patchProperties), so they are read back rounded. A tree with no
    // stages at all (a new generator) plays preset 0's as they are.
    if s.preset.is_some() {
        p.stages = p.stages.iter().map(Stage::round_trip).collect();
    }
    let set = |field: &mut f64, v: Option<f64>| {
        if let Some(v) = v {
            *field = v;
        }
    };
    set(&mut p.base, s.base);
    set(&mut p.sweep, s.sweep);
    set(&mut p.pitch_decay, s.pitch_decay);
    set(&mut p.attack, s.attack);
    set(&mut p.duration, s.duration);
    set(&mut p.click, s.click);
    set(&mut p.noise, s.noise);
    set(&mut p.gain, s.gain);
    if let Some(n) = s.normalize {
        p.normalize = n;
    }
    if let Some(stages) = s.stages {
        p.stages = stages.into_iter().map(stage_from_json).collect::<Result<_, _>>()?;
    }
    Ok(p)
}

pub fn from_json(spec: &serde_json::Value) -> Result<Box<dyn Instrument>, String> {
    Ok(Box::new(GabberKick::new(patch_from_json(spec)?)))
}

/// A new patch, with its kick already rendered at the rate it will play at:
/// the render is the expensive part, and it happens here, off the audio
/// thread. A hit already sounding plays on from the new kick.
struct KickUpdate {
    patch: Patch,
    kick: Vec<f32>,
    kick_rate: f64,
}

pub fn prepare_update(spec: &serde_json::Value, sample_rate: f64) -> Result<Update, String> {
    let patch = patch_from_json(spec)?;
    let kick = dsp::render(&patch, sample_rate).samples;
    Ok(Box::new(KickUpdate { patch, kick, kick_rate: sample_rate }))
}

// ---------------------------------------------------------------------------
// Playback

#[derive(Clone, Copy)]
struct Voice {
    playing: bool,
    position: f64,
    increment: f64,
    gain: f64,
    fade: f64,
    fade_step: f64, // 0: not fading out
}

impl Default for Voice {
    fn default() -> Self {
        Voice { playing: false, position: 0.0, increment: 1.0, gain: 1.0, fade: 1.0, fade_step: 0.0 }
    }
}

/// A 4-point Hermite, for a kick played off its root note. Single precision,
/// as in the C++.
fn interpolate(s: &[f32], i: i32, t: f32) -> f32 {
    let last = s.len() as i32 - 1;
    let at = |k: i32| s[k.clamp(0, last) as usize];
    let (a, b, c, d) = (at(i - 1), at(i), at(i + 1), at(i + 2));
    let c1 = 0.5f32 * (c - a);
    let c2 = a - 2.5f32 * b + 2.0f32 * c - 0.5f32 * d;
    let c3 = 0.5f32 * (d - a) + 1.5f32 * (b - c);
    ((c3 * t + c2) * t + c1) * t + b
}

pub struct GabberKick {
    patch: Patch,
    rate: f64,
    kick: Vec<f32>,
    kick_rate: f64, // 0 until the first render
    voices: [Voice; 2],
}

impl GabberKick {
    pub fn new(patch: Patch) -> GabberKick {
        GabberKick { patch, rate: 44100.0, kick: Vec::new(), kick_rate: 0.0, voices: [Voice::default(); 2] }
    }

    /// The rendered kick, for tests and the reference comparison.
    pub fn kick(&self) -> &[f32] {
        &self.kick
    }

    fn trigger(&mut self, note: u8, velocity: f32) {
        if self.kick.is_empty() {
            return;
        }
        if self.voices[0].playing {
            // The old hit moves to the second voice and fades out there; a
            // hit already fading in it is dropped.
            self.voices[0].fade_step = 1.0 / (CUT_FADE_SECONDS * self.rate).max(1.0);
            self.voices[1] = self.voices[0];
        }
        self.voices[0] = Voice {
            playing: true,
            increment: (self.kick_rate / self.rate) * 2.0f64.powf(f64::from(i32::from(note) - ROOT_NOTE) / 12.0),
            gain: 0.25 + 0.75 * f64::from(velocity),
            ..Voice::default()
        };
    }

    fn render_span(&mut self, out: &mut [f32]) {
        let samples = &self.kick[..];
        let size = samples.len() as i32;
        for v in self.voices.iter_mut().filter(|v| v.playing) {
            let exact_rate = v.increment == 1.0;
            for o in out.iter_mut() {
                // `(int) position`: truncation, and position is never negative.
                let index = v.position as i32;
                if index >= size || v.fade <= 0.0 {
                    v.playing = false;
                    break;
                }
                let sample = if exact_rate {
                    samples[index as usize]
                } else {
                    interpolate(samples, index, (v.position - f64::from(index)) as f32)
                };
                *o += (f64::from(sample) * v.gain * v.fade) as f32;
                v.position += v.increment;
                v.fade -= v.fade_step;
            }
        }
    }

    fn handle(&mut self, e: &Event) {
        match *e {
            Event::NoteOn { note, velocity } if velocity > 0.0 => self.trigger(note, velocity),
            Event::AllNotesOff => self.voices.iter_mut().for_each(|v| v.playing = false),
            _ => {}
        }
    }
}

impl Instrument for GabberKick {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.rate = sample_rate;
        self.voices = [Voice::default(); 2];
        // Rendered at the output rate, so the root note plays the samples as
        // they are. The same patch at the same rate gives the same kick, so a
        // repeated prepare at one rate keeps it.
        if self.kick_rate != sample_rate {
            self.kick = dsp::render(&self.patch, sample_rate).samples;
            self.kick_rate = sample_rate;
        }
    }

    fn render(&mut self, events: &[TimedEvent], left: &mut [f32], right: &mut [f32]) {
        left.fill(0.0);
        render_split(self, events, left, right, |s, e| s.handle(e), |s, l, _| s.render_span(l));
        right.copy_from_slice(left);
    }

    fn apply_update(&mut self, update: &mut Update) -> bool {
        let Some(new) = update.downcast_mut::<KickUpdate>() else { return false };
        std::mem::swap(&mut self.patch, &mut new.patch);
        std::mem::swap(&mut self.kick, &mut new.kick);
        std::mem::swap(&mut self.kick_rate, &mut new.kick_rate);
        true
    }
}

// ---------------------------------------------------------------------------
// The port the app plays: `GabberKickKernel`, line for line.

/// The patch is not automatable: the kernel has no parameters.
pub const NUM_PARAMS: usize = 0;

#[derive(Clone, Copy)]
struct PortVoice {
    kick: Option<KickView>, // None: silent (the C++'s null shared pointer)
    position: f64,
    increment: f64,
    gain: f64,
    fade: f64,
    fade_step: f64, // 0: not fading out
}

impl Default for PortVoice {
    fn default() -> Self {
        PortVoice { kick: None, position: 0.0, increment: 1.0, gain: 1.0, fade: 1.0, fade_step: 0.0 }
    }
}

/// `GabberKickKernel`: plays the kick the host hands over (`set_kick`).
pub struct GabberKickPort {
    rate: f64,
    live: Option<KickView>,
    voices: [PortVoice; 2],
}

impl Default for GabberKickPort {
    fn default() -> Self {
        GabberKickPort { rate: 44100.0, live: None, voices: [PortVoice::default(); 2] }
    }
}

impl GabberKickPort {
    fn trigger(&mut self, note: i32, velocity: f32) {
        let Some(live) = self.live else { return };
        if live.samples.is_null() || live.frames <= 0 {
            return;
        }
        if self.voices[0].kick.is_some() {
            self.voices[0].fade_step = 1.0 / jmax(1.0, CUT_FADE_SECONDS * self.rate);
            self.voices[1] = self.voices[0];
        }
        self.voices[0] = PortVoice {
            kick: Some(live),
            increment: (live.sample_rate / self.rate) * 2.0f64.powf(f64::from(note - ROOT_NOTE) / 12.0),
            gain: 0.25 + 0.75 * f64::from(velocity),
            ..PortVoice::default()
        };
    }

    fn render_voices(&mut self, out: &mut [f32]) {
        for v in &mut self.voices {
            let Some(kick) = v.kick else { continue };
            // SAFETY: the host keeps the samples alive while `held` reports
            // the kick (KickView), and frames > 0 (checked at the trigger).
            let samples = unsafe { std::slice::from_raw_parts(kick.samples, kick.frames as usize) };
            let size = kick.frames;
            let exact_rate = v.increment == 1.0;
            for o in out.iter_mut() {
                // `(int) position`: truncation, and position is never negative.
                let index = v.position as i32;
                if index >= size || v.fade <= 0.0 {
                    v.kick = None;
                    break;
                }
                let sample = if exact_rate {
                    samples[index as usize]
                } else {
                    interpolate(samples, index, (v.position - f64::from(index)) as f32)
                };
                *o += (f64::from(sample) * v.gain * v.fade) as f32;
                v.position += v.increment;
                v.fade -= v.fade_step;
            }
        }
    }
}

impl KernelEffect for GabberKickPort {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        // The C++ only takes the rate: a hit sounding plays on.
        self.rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], _params: &[f32], ctx: &Context) {
        if channels.is_empty() {
            return;
        }
        let n = channels[0].len();
        for c in channels.iter_mut() {
            c.fill(0.0);
        }

        if ctx.all_notes_off {
            for v in &mut self.voices {
                v.kick = None;
            }
        }

        let mut pos = 0;
        for m in ctx.midi {
            // juce::MidiMessage::isNoteOn: velocity 0 is a note-off.
            if m.data[0] & 0xf0 != 0x90 || m.data[2] == 0 {
                continue;
            }
            let at = jlimit(0, n as i32, round_to_int(m.time * self.rate)) as usize;
            if at > pos {
                self.render_voices(&mut channels[0][pos..at]);
                pos = at;
            }
            // getFloatVelocity, a float.
            self.trigger(i32::from(m.data[1]), f32::from(m.data[2]) * (1.0f32 / 127.0));
        }
        if pos < n {
            self.render_voices(&mut channels[0][pos..n]);
        }

        if channels.len() > 1 {
            let (first, rest) = channels.split_at_mut(1);
            rest[0].copy_from_slice(first[0]);
        }
    }

    fn set_kick(&mut self, kick: Option<KickView>) {
        self.live = kick;
    }

    fn held(&self, out: &mut [*const std::ffi::c_void]) -> usize {
        let mut count = 0;
        for v in &self.voices {
            if let (Some(kick), Some(slot)) = (v.kick, out.get_mut(count)) {
                *slot = kick.handle;
                count += 1;
            }
        }
        count
    }
}

#[cfg(test)]
mod port_tests {
    use super::*;
    use crate::effects::MidiMessage;

    fn view(kick: &[f32], rate: f64) -> KickView {
        KickView { samples: kick.as_ptr(), frames: kick.len() as i32, sample_rate: rate, handle: kick.as_ptr().cast() }
    }

    #[test]
    fn the_root_note_plays_the_kick_as_rendered() {
        let kick = dsp::render(&dsp::factory_preset(0), 48000.0).samples;
        let mut port = GabberKickPort::default();
        KernelEffect::prepare(&mut port, 48000.0, 512);
        port.set_kick(Some(view(&kick, 48000.0)));
        let (mut l, mut r) = (vec![0.0f32; 512], vec![0.0f32; 512]);
        let midi = [MidiMessage::short(0.0, [0x90, ROOT_NOTE as u8, 127])];
        port.process_with(&mut [&mut l, &mut r], &[], &Context { midi: &midi, ..Context::IDLE });
        assert_eq!(l, kick[..512]);
        assert_eq!(l, r);
        let mut held = [std::ptr::null(); 4];
        assert_eq!(port.held(&mut held), 1);
        assert_eq!(held[0], kick.as_ptr().cast());
    }

    #[test]
    fn without_a_kick_a_note_is_silent() {
        let mut port = GabberKickPort::default();
        let (mut l, mut r) = (vec![1.0f32; 64], vec![1.0f32; 64]);
        let midi = [MidiMessage::short(0.0, [0x90, 36, 100])];
        port.process_with(&mut [&mut l, &mut r], &[], &Context { midi: &midi, ..Context::IDLE });
        assert!(l.iter().chain(&r).all(|s| *s == 0.0));
        assert_eq!(port.held(&mut [std::ptr::null(); 2]), 0);
    }
}
