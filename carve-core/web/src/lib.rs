//! carve-core's generators for a web page: one `Player` per generator the
//! page plays, made from a patch in the app's own format (patch.rs), fed MIDI
//! bytes and asked for blocks, through a chain of carve-core's ported effects
//! (carve_core::effects, the same code the app plays them with). The C interface below is what www/worklet.js
//! calls from its AudioWorklet; the same `Player` runs natively in the tests,
//! so the wasm and a native build can be compared sample for sample.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

pub mod patch;

use std::cell::RefCell;
use std::sync::Arc;

use carve_core::effects::{self, KernelEffect};
use carve_core::event::{Event, TimedEvent};
use carve_core::instrument::{Instrument, render_split};
use carve_core::instruments;
use carve_core::instruments::break_slicer;
use carve_core::instruments::soundfont;
use carve_core::instruments::vocal_model::{self, KnobVoice};
use carve_core::instruments::wavetable::engine::Engine;
use carve_core::instruments::wavetable::table;
use serde_json::Value;

use patch::Kind;

/// The most frames one `render` makes. A worklet asks for 128.
pub const MAX_BLOCK: usize = 2048;

enum Voice {
    /// The engine the app's Wavetable runs (CARVE_RUST_WAVETABLE), driven
    /// as the plugin drives it: new settings whenever the patch moves.
    Wavetable {
        engine: Box<Engine>,
        tables: [usize; 2],
    },
    /// carve-core's instrument, updated in place where its type can be.
    Core {
        instrument: Box<dyn Instrument>,
        spec: Value,
    },
    /// A kernel ported from the app (Slate, the Electric Bass), the code
    /// the app plays: its parameters in the app's table order, its switches
    /// beside them, the notes as MIDI.
    Port {
        kernel: Box<dyn KernelEffect>,
        params: Vec<f32>,
        inputs: Vec<f32>,
    },
    /// The Modelled Voice: carve-core's port of its voice and room, the code
    /// the app plays, singing a phrase the app planned (generators.json's
    /// `phrases`, written by carve-render --dump-web-generators). The page
    /// has no planner, so there are no live keys, and the knobs that change
    /// the plan (Folds' pitch centre, Expression, Speed) take effect only on
    /// the phrases' next dump.
    Vocal {
        voice: Box<KnobVoice>,
        params: Vec<f32>,
        phrase: Vec<PlannedNote>,
        next: usize,
        /// Seconds since the phrase started.
        clock: f64,
    },
}

/// One note of a phrase as the app's sync hands it on: its trigger's time,
/// how far ahead of the note that is, and its events relative to the note.
struct PlannedNote {
    at: f64,
    lead: f64,
    events: Vec<vocal_model::Event>,
}

/// A phrase's notes from generators.json, in trigger order.
fn planned_phrase(app_type: &str, index: usize) -> Result<Vec<PlannedNote>, String> {
    let phrase = patch::generator(app_type)
        .and_then(|g| g["phrases"].as_array())
        .and_then(|list| list.get(index))
        .ok_or_else(|| format!("{app_type} has no phrase {index}"))?;
    let mut notes = Vec::new();
    for note in phrase["notes"].as_array().ok_or("a phrase without notes")? {
        let number = |v: &Value| v.as_f64().ok_or("a phrase's number is not a number");
        let mut events = Vec::new();
        for e in note["events"].as_array().ok_or("a note without events")? {
            let e = e.as_array().filter(|e| e.len() == 5).ok_or("an event is not five numbers")?;
            events.push(vocal_model::Event {
                t: number(&e[0])?,
                kind: number(&e[1])? as u8,
                target: number(&e[2])? as u8,
                value: number(&e[3])?,
                duration: number(&e[4])?,
            });
        }
        notes.push(PlannedNote { at: number(&note["at"])?, lead: number(&note["lead"])?, events });
    }
    notes.sort_by(|a, b| a.at.total_cmp(&b.at));
    Ok(notes)
}

/// The audio a sampler plays, the page's: kept here for as long as the
/// kernel holds pointers into it (effects::Sound).
struct Sample {
    left: Vec<f32>,
    /// None for a mono sample, which plays its one channel on both sides.
    right: Option<Vec<f32>>,
    rate: f64,
    root: i32,
}

impl Sample {
    /// What the page plays before it is handed a file: a plucked string on
    /// middle C (Karplus-Strong, a fixed seed), a second and a half at 48kHz.
    fn built_in() -> Sample {
        let rate = 48000.0;
        let period = (rate / 261.625_565_3_f64).round() as usize;
        let mut line: Vec<f32> = Vec::with_capacity(period);
        let mut seed = 0x1234_5678u32;
        for _ in 0..period {
            seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            line.push(((seed >> 8) as f32 / (1u32 << 24) as f32) * 2.0 - 1.0);
        }
        let n = (rate * 1.5) as usize;
        let mut left = Vec::with_capacity(n);
        for i in 0..n {
            let a = line[i % period];
            let b = line[(i + 1) % period];
            let y = 0.4985 * (a + b);
            line[i % period] = y;
            // Faded out over its last tenth, so it ends at silence.
            let tail = ((n - i) as f32 / (n as f32 * 0.1)).min(1.0);
            left.push(a * 0.6 * tail);
        }
        Sample { left, right: None, rate, root: 60 }
    }

    /// The one sound it is: the whole sample on every key, from its root.
    fn sound(&self) -> effects::Sound {
        let left = self.left.as_ptr();
        effects::Sound {
            left,
            right: self.right.as_ref().map_or(left, |r| r.as_ptr()),
            audio: left.cast(),
            sample_rate: self.rate,
            frames: self.left.len() as i32,
            start: 0,
            length: self.left.len() as i32,
            root_note: self.root,
            min_note: 0,
            max_note: 127,
            gain_db: 0.0,
            pan: 0.0,
        }
    }
}

/// The loop a break slicer plays, the page's: kept here for as long as the
/// kernel holds pointers into it (effects::LoopView).
struct Loop {
    left: Vec<f32>,
    right: Vec<f32>,
    rate: f64,
    slices: Vec<f64>,
    /// How many beats the whole loop lasts when it follows the page's tempo
    /// (the app's Repitch: played faster or slower, pitch and all), or 0 to
    /// play it as recorded.
    beats: f64,
}

impl Loop {
    /// What the page plays before it is handed a file: a bar of breakbeat
    /// made in Rust, cut on its sixteenths, following the tempo.
    fn built_in() -> Loop {
        let b = break_slicer::built_in_loop();
        Loop { left: b.left, right: b.right, rate: b.sample_rate, slices: b.slices, beats: 4.0 }
    }

    /// The loop as the kernel reads it, at `bpm`: the speed the app's
    /// setBreakSource works out, held to the same range.
    fn view(&self, bpm: f64) -> effects::LoopView {
        let seconds = self.left.len() as f64 / self.rate;
        let speed = if self.beats > 0.0 && bpm > 0.0 { (seconds / (self.beats * 60.0 / bpm)).clamp(0.125, 8.0) } else { 1.0 };
        effects::LoopView {
            left: self.left.as_ptr(),
            right: self.right.as_ptr(),
            audio: self.left.as_ptr().cast(),
            sample_rate: self.rate,
            frames: self.left.len() as i32,
            num_slices: self.slices.len() as i32,
            slices: self.slices.as_ptr(),
            rate: speed,
        }
    }
}

/// One effect after the generator: a ported kernel and its parameters, in
/// the order of the app's table (as the page reads it from generators.json).
pub struct EffectSlot {
    effect: Box<dyn KernelEffect>,
    params: Vec<f32>,
    bypass: bool,
}

pub struct Player {
    app_type: String,
    kind: Kind,
    voice: Voice,
    sample_rate: f64,
    bpm: f64,
    patch: Value,
    events: Vec<TimedEvent>,
    /// The same messages as bytes, for a `Voice::Port` (offsets in samples
    /// until `render` turns them into seconds).
    raw: Vec<(usize, [u8; 3])>,
    midi: Vec<effects::MidiMessage>,
    left: Vec<f32>,
    right: Vec<f32>,
    effects: Vec<EffectSlot>,
    /// The transport the effects see: whether the loop runs, and where in it
    /// (seconds) the next block starts. The worklet sets it every block.
    playing: bool,
    time: f64,
    /// The beats around the block, as the Ducker's kick notes: (time,
    /// seconds per beat) pairs. The page has no kick to key from, so every
    /// beat is one, four on the floor.
    beats: Vec<f64>,
    /// A second source's block, written by the worklet before `render`:
    /// `into` goes through the effects with the generator's sound (a band
    /// under the EQ), `beside` is added after them, dry (the kick a ducked
    /// pad makes room for). Each is cleared once used.
    into: [Vec<f32>; 2],
    beside: [Vec<f32>; 2],
    /// A sampler's sound (patch::SAMPLE_PLAYERS), None for the rest.
    sample: Option<Sample>,
    /// An SF2 player's font (patch::FONT_PLAYERS), kept here for as long as
    /// the kernel holds views into it, and the bank and program it plays.
    font: Option<Box<soundfont::Font>>,
    preset: (i32, i32),
    /// A break slicer's loop (patch::LOOP_PLAYERS), None for the rest.
    lp: Option<Loop>,
}

/// Adds a second-source block to the output, leaving the buffers empty.
fn add_and_clear(left: &mut [f32], right: &mut [f32], from: &mut [Vec<f32>; 2]) {
    for (out, add) in [left, right].into_iter().zip(from.iter_mut()) {
        for (o, a) in out.iter_mut().zip(add.iter_mut()) {
            *o += *a;
            *a = 0.0;
        }
    }
}

/// Which of a player's second-source buffers.
#[derive(Clone, Copy)]
pub enum Mix {
    Into,
    Beside,
}

impl Player {
    /// `app_type` is the app's (`carveWavetable`...), `patch` the PLUGIN
    /// element's properties as JSON.
    pub fn new(
        app_type: &str,
        patch: &Value,
        sample_rate: f64,
        bpm: f64,
    ) -> Result<Player, String> {
        let kind = patch::kind_of(app_type)?;
        let voice = match kind {
            Kind::Wavetable => {
                let p = patch::wavetable(patch, bpm)?;
                let mut engine = Box::<Engine>::default();
                engine.set_tables(
                    table::factory_table(p.tables[0]),
                    table::factory_table(p.tables[1]),
                );
                engine.set_settings(&p.settings);
                engine.prepare(sample_rate);
                Voice::Wavetable {
                    engine,
                    tables: p.tables,
                }
            }
            Kind::DrumSynth | Kind::GabberKick => {
                let spec = patch::core_spec(kind, patch)?;
                let mut instrument = instruments::create(&spec)?;
                instrument.prepare(sample_rate, MAX_BLOCK);
                Voice::Core { instrument, spec }
            }
            Kind::Port => {
                let port = effects::port(app_type).ok_or_else(|| format!("'{app_type}' is not ported"))?;
                let params = patch::port_params(app_type, patch)?;
                if params.len() < port.num_params {
                    return Err(format!("{app_type}: generators.json has {} parameters, the port takes {}", params.len(), port.num_params));
                }
                let mut kernel = (port.make)();
                kernel.prepare(sample_rate, MAX_BLOCK);
                let inputs = patch::port_inputs(app_type, patch)?;
                Voice::Port { kernel, params, inputs }
            }
            Kind::Vocal => {
                let params = patch::port_params(app_type, patch)?;
                if params.len() < vocal_model::param::COUNT {
                    return Err(format!("{app_type}: generators.json has {} parameters, the voice takes {}", params.len(), vocal_model::param::COUNT));
                }
                let voice = Box::new(KnobVoice::new(sample_rate, &params));
                Voice::Vocal { voice, params, phrase: Vec::new(), next: 0, clock: 0.0 }
            }
        };
        let mut player = Player {
            app_type: app_type.to_string(),
            kind,
            voice,
            sample_rate,
            bpm,
            patch: patch.clone(),
            events: Vec::with_capacity(256),
            raw: Vec::with_capacity(256),
            midi: Vec::with_capacity(256),
            left: vec![0.0; MAX_BLOCK],
            right: vec![0.0; MAX_BLOCK],
            effects: Vec::new(),
            playing: false,
            time: 0.0,
            beats: Vec::new(),
            into: [vec![0.0; MAX_BLOCK], vec![0.0; MAX_BLOCK]],
            beside: [vec![0.0; MAX_BLOCK], vec![0.0; MAX_BLOCK]],
            sample: None,
            font: None,
            preset: (0, 0),
            lp: None,
        };
        if patch::SAMPLE_PLAYERS.contains(&app_type) {
            player.replace_sample(Sample::built_in());
        }
        if patch::FONT_PLAYERS.contains(&app_type) {
            player.replace_font(soundfont::built_in());
        }
        if patch::LOOP_PLAYERS.contains(&app_type) {
            player.replace_loop(Loop::built_in());
        }
        Ok(player)
    }

    /// An SF2 player's new font, on its first preset: the kernel is handed
    /// it before the old one goes, so no voice reads a freed region.
    fn replace_font(&mut self, font: soundfont::Font) {
        if let Voice::Port { kernel, .. } = &mut self.voice {
            let font = Box::new(font);
            self.preset = font.presets().first().map_or((0, 0), |p| (i32::from(p.bank), i32::from(p.preset)));
            kernel.set_font(Some(font.view()), self.preset.0, self.preset.1);
            let old = self.font.replace(font);
            drop(old);
        }
    }

    /// The page's own font for an SF2 player, from a dropped file's bytes.
    /// An error for a type that plays none, or bytes that are no SF2.
    pub fn set_font(&mut self, bytes: &[u8]) -> Result<(), String> {
        if self.font.is_none() {
            return Err(format!("{} plays no SF2 font", self.app_type));
        }
        let font = soundfont::font::parse(bytes).ok_or("not an SF2 font this player can read (an SF3 is not)")?;
        if font.presets().is_empty() {
            return Err("an SF2 font without presets".into());
        }
        self.replace_font(font);
        Ok(())
    }

    /// An SF2 player's preset: one its font lacks leaves the one playing.
    pub fn set_preset(&mut self, bank: i32, program: i32) -> Result<(), String> {
        let (Some(font), Voice::Port { kernel, .. }) = (&self.font, &mut self.voice) else {
            return Err(format!("{} plays no SF2 font", self.app_type));
        };
        if font.view().preset_index(bank, program) < 0 {
            return Err(format!("the font has no preset {bank}:{program}"));
        }
        self.preset = (bank, program);
        kernel.set_font(Some(font.view()), bank, program);
        Ok(())
    }

    /// An SF2 player's presets, as JSON for the page: `{ "presets":
    /// [{ "name", "bank", "program" }...], "bank", "program" }` (what plays).
    pub fn font_presets(&self) -> Option<String> {
        let font = self.font.as_ref()?;
        let presets: Vec<Value> = font
            .presets()
            .iter()
            .map(|p| serde_json::json!({ "name": p.name(), "bank": p.bank, "program": p.preset }))
            .collect();
        Some(serde_json::json!({ "presets": presets, "bank": self.preset.0, "program": self.preset.1 }).to_string())
    }

    /// A sampler's new sound: the kernel is handed it before the old one goes,
    /// so no voice reads audio that has been freed.
    fn replace_sample(&mut self, sample: Sample) {
        if let Voice::Port { kernel, .. } = &mut self.voice {
            kernel.set_sounds(&[sample.sound()]);
            let old = self.sample.replace(sample);
            drop(old);
        }
    }

    /// The page's own sample for a sampler, from a decoded file: one channel
    /// or two, at `rate`, played from `root` on every key. An error for a
    /// type that plays none.
    pub fn set_sample(&mut self, left: Vec<f32>, right: Option<Vec<f32>>, rate: f64, root: i32) -> Result<(), String> {
        if self.sample.is_none() {
            return Err(format!("{} plays no sample", self.app_type));
        }
        if left.is_empty() || right.as_ref().is_some_and(|r| r.len() != left.len()) || !(rate > 0.0) {
            return Err("an empty sample, or channels of different lengths".into());
        }
        self.replace_sample(Sample { left, right, rate, root: root.clamp(0, 127) });
        Ok(())
    }

    /// A break slicer's new loop: the kernel is handed it before the old one
    /// goes, so no voice reads audio that has been freed.
    fn replace_loop(&mut self, lp: Loop) {
        if let Voice::Port { kernel, .. } = &mut self.voice {
            kernel.set_loop(Some(lp.view(self.bpm)));
            let old = self.lp.replace(lp);
            drop(old);
        }
    }

    /// The page's own loop for a break slicer, from a decoded file: one
    /// channel or two at `rate`, cut at `slices` (seconds, in order; held to
    /// the file), lasting `beats` of the page's tempo, or 0 to play as
    /// recorded. An error for a type that plays none.
    pub fn set_loop(&mut self, left: Vec<f32>, right: Option<Vec<f32>>, rate: f64, slices: &[f64], beats: f64) -> Result<(), String> {
        if self.lp.is_none() {
            return Err(format!("{} plays no loop", self.app_type));
        }
        if left.len() < 2 || right.as_ref().is_some_and(|r| r.len() != left.len()) || !(rate > 0.0) {
            return Err("an empty loop, or channels of different lengths".into());
        }
        let length = left.len() as f64;
        let mut cuts: Vec<f64> = slices.iter().map(|s| (s * rate).clamp(0.0, length)).collect();
        cuts.sort_by(f64::total_cmp);
        let right = right.unwrap_or_else(|| left.clone());
        self.replace_loop(Loop { left, right, rate, slices: cuts, beats: beats.max(0.0) });
        Ok(())
    }

    /// Appends an effect of a ported type to the chain; its index.
    pub fn add_effect(&mut self, type_name: &str) -> Result<usize, String> {
        let port = effects::port(type_name).ok_or_else(|| format!("'{type_name}' is not ported to carve-core"))?;
        let mut effect = (port.make)();
        effect.prepare(self.sample_rate, MAX_BLOCK);
        self.effects.push(EffectSlot { effect, params: vec![0.0; port.num_params], bypass: false });
        Ok(self.effects.len() - 1)
    }

    pub fn clear_effects(&mut self) {
        self.effects.clear();
    }

    /// An effect's parameters (as many as its table has) and whether it is
    /// bypassed. A bypassed effect keeps its state but is not run.
    pub fn set_effect(&mut self, index: usize, params: &[f32], bypass: bool) -> Result<(), String> {
        let slot = self.effects.get_mut(index).ok_or("no such effect")?;
        if params.len() < slot.params.len() {
            return Err(format!("the effect takes {} parameters", slot.params.len()));
        }
        let n = slot.params.len();
        slot.params.copy_from_slice(&params[..n]);
        slot.bypass = bypass;
        Ok(())
    }

    /// A new patch for what is playing: held notes carry on with it, as
    /// they do when a knob moves in the app.
    pub fn set_patch(&mut self, patch: &Value) -> Result<(), String> {
        match &mut self.voice {
            Voice::Wavetable { engine, tables } => {
                let p = patch::wavetable(patch, self.bpm)?;
                engine.set_settings(&p.settings);
                if p.tables != *tables {
                    let old = engine.replace_tables(
                        table::factory_table(p.tables[0]),
                        table::factory_table(p.tables[1]),
                    );
                    drop(old);
                    *tables = p.tables;
                }
            }
            Voice::Core { instrument, spec } => {
                let new = patch::core_spec(self.kind, patch)?;
                let updated = match instruments::prepare_update(spec, &new, self.sample_rate) {
                    Some(Ok(mut update)) => instrument.apply_update(&mut update),
                    Some(Err(e)) => return Err(e),
                    None => false,
                };
                if !updated {
                    let mut fresh = instruments::create(&new)?;
                    fresh.prepare(self.sample_rate, MAX_BLOCK);
                    *instrument = fresh;
                }
                *spec = new;
            }
            Voice::Port { params, inputs, .. } => {
                *params = patch::port_params(&self.app_type, patch)?;
                *inputs = patch::port_inputs(&self.app_type, patch)?;
            }
            Voice::Vocal { params, .. } => {
                *params = patch::port_params(&self.app_type, patch)?;
            }
        }
        self.patch = patch.clone();
        Ok(())
    }

    /// The Modelled Voice sings one of its phrases (generators.json's
    /// `phrases`) from the start, cutting off what it was singing.
    pub fn sing(&mut self, index: usize) -> Result<(), String> {
        let Voice::Vocal { voice, phrase, next, clock, .. } = &mut self.voice else {
            return Err(format!("{} sings no phrases", self.app_type));
        };
        *phrase = planned_phrase(&self.app_type, index)?;
        *next = 0;
        *clock = 0.0;
        voice.voice.synth.silence();
        Ok(())
    }

    /// Where the loop is, for the effects that follow the song (the Ducker).
    pub fn set_transport(&mut self, playing: bool, time: f64) {
        self.playing = playing;
        self.time = time;
    }

    /// The tempo synced LFOs follow.
    pub fn set_bpm(&mut self, bpm: f64) -> Result<(), String> {
        self.bpm = bpm;
        // A loop that follows the tempo plays at another speed: the same
        // audio, so what sounds keeps sounding.
        if let (Some(lp), Voice::Port { kernel, .. }) = (&self.lp, &mut self.voice) {
            kernel.set_loop(Some(lp.view(bpm)));
        }
        let patch = self.patch.clone();
        self.set_patch(&patch)
    }

    /// One MIDI message, `offset` samples into the next block.
    pub fn midi(&mut self, status: u8, d1: u8, d2: u8, offset: usize) {
        let at = self.raw.partition_point(|e| e.0 <= offset);
        self.raw.insert(at, (offset, [status, d1 & 127, d2 & 127]));
        let event = match status & 0xf0 {
            0x90 if d2 > 0 => Event::NoteOn {
                note: d1 & 127,
                velocity: Event::velocity_from_midi(d2),
            },
            0x80 | 0x90 => Event::NoteOff { note: d1 & 127 },
            0xb0 => Event::Controller {
                number: d1 & 127,
                value: d2 & 127,
            },
            // As JUCE converts the wheel: (value - 8192) / 8192.0f.
            0xe0 => Event::PitchBend(
                (f32::from(u16::from(d2 & 127) << 7 | u16::from(d1 & 127)) - 8192.0) / 8192.0,
            ),
            _ => return,
        };
        // Sorted by offset, in arrival order on the same sample.
        let at = self.events.partition_point(|e| e.offset <= offset);
        self.events.insert(at, TimedEvent { offset, event });
    }

    /// Renders `n` frames (at most MAX_BLOCK) into `left` / `right`.
    pub fn render(&mut self, n: usize) -> usize {
        let n = n.min(MAX_BLOCK);
        for e in &mut self.events {
            e.offset = e.offset.min(n.saturating_sub(1));
        }
        let (left, right) = (&mut self.left[..n], &mut self.right[..n]);
        match &mut self.voice {
            Voice::Wavetable { engine, .. } => {
                render_split(
                    engine.as_mut(),
                    &self.events,
                    left,
                    right,
                    |e, ev| e.handle(ev),
                    |e, l, r| e.render(l, r),
                );
            }
            Voice::Core { instrument, .. } => instrument.render(&self.events, left, right),
            Voice::Port { kernel, params, inputs } => {
                self.midi.clear();
                for &(offset, data) in &self.raw {
                    let offset = offset.min(n.saturating_sub(1));
                    self.midi.push(effects::MidiMessage::short(offset as f64 / self.sample_rate, data));
                }
                let ctx = effects::Context {
                    playing: self.playing,
                    time: self.time,
                    bpm: self.bpm,
                    midi: &self.midi,
                    inputs,
                    ..effects::Context::IDLE
                };
                kernel.process_with(&mut [&mut *left, &mut *right], params, &ctx);
            }
            Voice::Vocal { voice, params, phrase, next, clock } => {
                // All notes off (the page's stop) silences it, as in the app.
                if self.raw.iter().any(|(_, d)| d[0] & 0xf0 == 0xb0 && (d[1] == 120 || d[1] == 123)) {
                    phrase.clear();
                    *next = 0;
                    voice.voice.synth.silence();
                }
                // Each note's events are handed over at its trigger's sample,
                // as the app's kernel takes them.
                let rate = self.sample_rate;
                let samples_to = |note: &PlannedNote, clock: f64| ((note.at - clock) * rate).round();
                let mut pos = 0;
                loop {
                    while let Some(note) = phrase.get(*next).filter(|note| samples_to(note, *clock) <= 0.0) {
                        let offset = voice.voice.synth.time() + note.lead;
                        voice.voice.synth.schedule(&note.events, offset);
                        *next += 1;
                    }
                    if pos >= n {
                        break;
                    }
                    let until = phrase.get(*next).map_or(n, |note| (pos + samples_to(note, *clock) as usize).min(n));
                    voice.render(params, &mut left[pos..until], Some(&mut right[pos..until]));
                    *clock += (until - pos) as f64 / rate;
                    pos = until;
                }
            }
        }
        add_and_clear(left, right, &mut self.into);

        // The two beats before the block (the Ducker weighs the last two
        // notes) and those in it.
        let seconds_per_beat = 60.0 / self.bpm.max(1.0);
        let first = (self.time / seconds_per_beat).floor() as i64 - 1;
        let last = ((self.time + n as f64 / self.sample_rate) / seconds_per_beat).floor() as i64;
        self.beats.clear();
        for beat in first.max(0)..=last {
            self.beats.extend([beat as f64 * seconds_per_beat, seconds_per_beat]);
        }

        for slot in self.effects.iter_mut().filter(|s| !s.bypass) {
            // The page's tempo, as the app gives the song's (a synced delay
            // follows the BPM box), and the loop's place in it (the Ducker
            // keys from its beats).
            let ctx = effects::Context {
                playing: self.playing,
                time: self.time,
                bpm: self.bpm,
                inputs: &[],
                events: &self.beats,
                ..effects::Context::IDLE
            };
            slot.effect.process_with(&mut [&mut *left, &mut *right], &slot.params, &ctx);
        }
        add_and_clear(left, right, &mut self.beside);
        if self.playing {
            self.time += n as f64 / self.sample_rate;
        }
        self.events.clear();
        self.raw.clear();
        n
    }

    /// A second-source buffer (MAX_BLOCK samples), for the worklet to fill.
    pub fn mix_buffer(&mut self, which: Mix, channel: usize) -> &mut [f32] {
        let buffers = match which {
            Mix::Into => &mut self.into,
            Mix::Beside => &mut self.beside,
        };
        &mut buffers[channel.min(1)]
    }

    pub fn left(&self) -> &[f32] {
        &self.left
    }

    pub fn right(&self) -> &[f32] {
        &self.right
    }
}

// ---------------------------------------------------------------------------
// The C interface the worklet calls. Strings go in as UTF-8 the page writes
// into memory from `cw_alloc`; an error is left for `cw_error_*`.

thread_local! {
    static ERROR: RefCell<String> = const { RefCell::new(String::new()) };
}

fn fail(e: String) {
    ERROR.with(|s| *s.borrow_mut() = e);
}

/// # Safety
/// The page passes a region it got from `cw_alloc`.
fn text<'a>(ptr: *const u8, len: usize) -> &'a str {
    if ptr.is_null() || len == 0 {
        return "";
    }
    std::str::from_utf8(unsafe { std::slice::from_raw_parts(ptr, len) }).unwrap_or("")
}

fn json(ptr: *const u8, len: usize) -> Result<Value, String> {
    let t = text(ptr, len);
    if t.trim().is_empty() {
        Ok(Value::Object(Default::default()))
    } else {
        serde_json::from_str(t).map_err(|e| e.to_string())
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_alloc(len: usize) -> *mut u8 {
    let mut v = Vec::<u8>::with_capacity(len.max(1));
    let p = v.as_mut_ptr();
    std::mem::forget(v);
    p
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_dealloc(ptr: *mut u8, len: usize) {
    if !ptr.is_null() {
        drop(unsafe { Vec::from_raw_parts(ptr, 0, len.max(1)) });
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_error_ptr() -> *const u8 {
    ERROR.with(|s| s.borrow().as_ptr())
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_error_len() -> usize {
    ERROR.with(|s| s.borrow().len())
}

/// A player, or null (see `cw_error_*`).
#[unsafe(no_mangle)]
pub extern "C" fn cw_new(
    type_ptr: *const u8,
    type_len: usize,
    patch_ptr: *const u8,
    patch_len: usize,
    sample_rate: f64,
    bpm: f64,
) -> *mut Player {
    match json(patch_ptr, patch_len)
        .and_then(|p| Player::new(text(type_ptr, type_len), &p, sample_rate, bpm))
    {
        Ok(p) => Box::into_raw(Box::new(p)),
        Err(e) => {
            fail(e);
            std::ptr::null_mut()
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_drop(p: *mut Player) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}

/// 0, or -1 with the error left for `cw_error_*` (the old patch plays on).
#[unsafe(no_mangle)]
pub extern "C" fn cw_set_patch(p: *mut Player, patch_ptr: *const u8, patch_len: usize) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else {
        return -1;
    };
    match json(patch_ptr, patch_len).and_then(|v| p.set_patch(&v)) {
        Ok(()) => 0,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

/// A sampler's sound from the page: `frames` floats at `left` (and `right`,
/// or null for mono) that the page wrote into memory from `cw_alloc`, copied
/// here; at `rate`, played from `root`. 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn cw_set_sample(p: *mut Player, left: *const f32, right: *const f32, frames: usize, rate: f64, root: i32) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else { return -1 };
    if left.is_null() || frames == 0 {
        fail("no sample".into());
        return -1;
    }
    // SAFETY: the page passes `frames` floats at each pointer it gives.
    let l = unsafe { std::slice::from_raw_parts(left, frames) }.to_vec();
    let r = (!right.is_null()).then(|| unsafe { std::slice::from_raw_parts(right, frames) }.to_vec());
    match p.set_sample(l, r, rate, root) {
        Ok(()) => 0,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

/// A break slicer's loop from the page: `frames` floats at `left` (and
/// `right`, or null for mono) at `rate`, and `num_slices` cuts in seconds at
/// `slices`, all written into memory from `cw_alloc` and copied here; the
/// whole loop lasting `beats` of the page's tempo, or 0 to play as recorded.
/// 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn cw_set_loop(
    p: *mut Player,
    left: *const f32,
    right: *const f32,
    frames: usize,
    rate: f64,
    slices: *const f64,
    num_slices: usize,
    beats: f64,
) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else { return -1 };
    if left.is_null() || frames == 0 {
        fail("no loop".into());
        return -1;
    }
    // SAFETY: the page passes `frames` floats at each pointer it gives, and
    // `num_slices` doubles at `slices` (or null for none).
    let l = unsafe { std::slice::from_raw_parts(left, frames) }.to_vec();
    let r = (!right.is_null()).then(|| unsafe { std::slice::from_raw_parts(right, frames) }.to_vec());
    let cuts = if slices.is_null() { &[][..] } else { unsafe { std::slice::from_raw_parts(slices, num_slices) } };
    match p.set_loop(l, r, rate, cuts, beats) {
        Ok(()) => 0,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

/// An SF2 player's font from the page: the file's `len` bytes at `bytes`,
/// written into memory from `cw_alloc`, read here (and kept). It plays the
/// font's first preset. 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn cw_set_font(p: *mut Player, bytes: *const u8, len: usize) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else { return -1 };
    if bytes.is_null() || len == 0 {
        fail("no font".into());
        return -1;
    }
    // SAFETY: the page passes `len` bytes at `bytes`.
    match p.set_font(unsafe { std::slice::from_raw_parts(bytes, len) }) {
        Ok(()) => 0,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

/// An SF2 player's preset. 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn cw_set_preset(p: *mut Player, bank: i32, program: i32) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else { return -1 };
    match p.set_preset(bank, program) {
        Ok(()) => 0,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

/// The Modelled Voice sings its phrase `index` (`Player::sing`). 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn cw_sing(p: *mut Player, index: u32) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else { return -1 };
    match p.sing(index as usize) {
        Ok(()) => 0,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

thread_local! {
    static FONT_PRESETS: RefCell<String> = const { RefCell::new(String::new()) };
}

/// An SF2 player's presets as JSON (`Player::font_presets`), UTF-8, `*len`
/// bytes; null for a type that plays no font. Valid until the next call.
#[unsafe(no_mangle)]
pub extern "C" fn cw_font_presets(p: *const Player, len: *mut usize) -> *const u8 {
    let Some(json) = (unsafe { p.as_ref() }).and_then(Player::font_presets) else { return std::ptr::null() };
    FONT_PRESETS.with(|o| {
        let mut o = o.borrow_mut();
        *o = json;
        if let Some(l) = unsafe { len.as_mut() } {
            *l = o.len();
        }
        o.as_ptr()
    })
}

/// The loop's transport: running or not, and the seconds into it the next
/// block starts at.
#[unsafe(no_mangle)]
pub extern "C" fn cw_set_transport(p: *mut Player, playing: u32, time: f64) {
    if let Some(p) = unsafe { p.as_mut() } {
        p.set_transport(playing != 0, time);
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_set_bpm(p: *mut Player, bpm: f64) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else {
        return -1;
    };
    match p.set_bpm(bpm) {
        Ok(()) => 0,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_midi(p: *mut Player, status: u32, d1: u32, d2: u32, offset: u32) {
    if let Some(p) = unsafe { p.as_mut() } {
        p.midi(status as u8, d1 as u8, d2 as u8, offset as usize);
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_render(p: *mut Player, frames: u32) -> u32 {
    match unsafe { p.as_mut() } {
        Some(p) => p.render(frames as usize) as u32,
        None => 0,
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_left(p: *const Player) -> *const f32 {
    unsafe { p.as_ref() }.map_or(std::ptr::null(), |p| p.left.as_ptr())
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_right(p: *const Player) -> *const f32 {
    unsafe { p.as_ref() }.map_or(std::ptr::null(), |p| p.right.as_ptr())
}

/// Where the worklet writes a second source's block for the next render:
/// `beside` 0 = through the effects, 1 = after them, dry; `channel` 0 or 1.
#[unsafe(no_mangle)]
pub extern "C" fn cw_mix(p: *mut Player, beside: u32, channel: u32) -> *mut f32 {
    let which = if beside != 0 { Mix::Beside } else { Mix::Into };
    unsafe { p.as_mut() }.map_or(std::ptr::null_mut(), |p| p.mix_buffer(which, channel as usize).as_mut_ptr())
}

/// Appends a ported effect (its app type name) to the player's chain: its
/// index, or -1 (see `cw_error_*`).
#[unsafe(no_mangle)]
pub extern "C" fn cw_effect_add(p: *mut Player, type_ptr: *const u8, type_len: usize) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else {
        return -1;
    };
    match p.add_effect(text(type_ptr, type_len)) {
        Ok(i) => i as i32,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cw_effects_clear(p: *mut Player) {
    if let Some(p) = unsafe { p.as_mut() } {
        p.clear_effects();
    }
}

/// An effect's parameters (`n` floats from `cw_alloc`, in its table's
/// order) and bypass: 0, or -1 (see `cw_error_*`).
#[unsafe(no_mangle)]
pub extern "C" fn cw_effect_set(p: *mut Player, index: u32, params: *const f32, n: usize, bypass: u32) -> i32 {
    let Some(p) = (unsafe { p.as_mut() }) else {
        return -1;
    };
    let values = if params.is_null() || n == 0 { &[][..] } else { unsafe { std::slice::from_raw_parts(params, n) } };
    match p.set_effect(index as usize, values, bypass != 0) {
        Ok(()) => 0,
        Err(e) => {
            fail(e);
            -1
        }
    }
}

/// One of a ported type's editor graphs, for the page to draw:
/// `ys[i]` for `xs[i]` (`count` floats each, from `cw_alloc`), from the
/// parameters (`n` floats). 1, or 0 where the type has no such graph.
#[unsafe(no_mangle)]
pub extern "C" fn cw_fx_graph(
    type_ptr: *const u8,
    type_len: usize,
    name_ptr: *const u8,
    name_len: usize,
    params: *const f32,
    n: usize,
    sample_rate: f64,
    xs: *const f32,
    ys: *mut f32,
    count: usize,
) -> u32 {
    if params.is_null() || xs.is_null() || ys.is_null() {
        return 0;
    }
    let params = unsafe { std::slice::from_raw_parts(params, n) };
    let xs = unsafe { std::slice::from_raw_parts(xs, count) };
    let ys = unsafe { std::slice::from_raw_parts_mut(ys, count) };
    u32::from(effects::graph(text(type_ptr, type_len), text(name_ptr, name_len), params, sample_rate, xs, ys))
}

/// 1 when carve-core has a port of the type (the page lists only those).
#[unsafe(no_mangle)]
pub extern "C" fn cw_fx_supported(type_ptr: *const u8, type_len: usize) -> u32 {
    u32::from(effects::port(text(type_ptr, type_len)).is_some())
}

/// Builds every factory table now, so the first note on each does not
/// stall the audio thread while its mips are made.
#[unsafe(no_mangle)]
pub extern "C" fn cw_warm_tables() {
    let tables: Vec<Option<Arc<table::Table>>> = (0..table::num_factory_tables())
        .map(table::factory_table)
        .collect();
    // The factory cache holds tables weakly: keep these for good.
    std::mem::forget(tables);
}

// ---------------------------------------------------------------------------
// A fixed phrase, for comparing a wasm build with a native one (and for the
// tests): the same notes through the same calls the worklet makes, in
// 128-frame blocks. Interleaved stereo.

/// (block, offset, status, note, velocity)
const PHRASE: &[(usize, u32, u8, u8, u8)] = &[
    (0, 17, 0x90, 36, 110),
    (0, 17, 0x90, 48, 100),
    (40, 3, 0x90, 55, 90),
    (80, 64, 0x90, 60, 80),
    (120, 0, 0x90, 38, 120),
    (160, 100, 0x80, 48, 0),
    (200, 5, 0x90, 42, 70),
    (240, 9, 0x80, 55, 0),
    (240, 9, 0x80, 60, 0),
    (260, 0, 0x90, 46, 90),
    (300, 50, 0x80, 36, 0),
];
const PHRASE_BLOCKS: usize = 400;

pub fn render_phrase(app_type: &str, patch: &Value, sample_rate: f64) -> Result<Vec<f32>, String> {
    let mut player = Player::new(app_type, patch, sample_rate, 120.0)?;
    // The voice has no live keys on the page: it sings its first phrase.
    if player.kind == Kind::Vocal {
        player.sing(0)?;
    }
    let mut out = Vec::with_capacity(PHRASE_BLOCKS * 128 * 2);
    for block in 0..PHRASE_BLOCKS {
        for &(_, offset, status, note, velocity) in PHRASE.iter().filter(|e| e.0 == block) {
            player.midi(status, note, velocity, offset as usize);
        }
        let n = player.render(128);
        for i in 0..n {
            out.push(player.left[i]);
            out.push(player.right[i]);
        }
    }
    Ok(out)
}

thread_local! {
    static PHRASE_OUT: RefCell<Vec<f32>> = const { RefCell::new(Vec::new()) };
}

/// `render_phrase` for the page's checks: the frames (interleaved), or null.
/// `*len` gets the number of floats. Valid until the next call.
#[unsafe(no_mangle)]
pub extern "C" fn cw_render_phrase(
    type_ptr: *const u8,
    type_len: usize,
    patch_ptr: *const u8,
    patch_len: usize,
    sample_rate: f64,
    len: *mut usize,
) -> *const f32 {
    match json(patch_ptr, patch_len)
        .and_then(|p| render_phrase(text(type_ptr, type_len), &p, sample_rate))
    {
        Ok(v) => PHRASE_OUT.with(|o| {
            let mut o = o.borrow_mut();
            *o = v;
            if let Some(l) = unsafe { len.as_mut() } {
                *l = o.len();
            }
            o.as_ptr()
        }),
        Err(e) => {
            fail(e);
            std::ptr::null()
        }
    }
}
