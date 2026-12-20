//! carve-daw's UTAU singer as it plays (src/plugins/UtauKernel.cpp), ported
//! line for line: the UTAU generator's sound on the audio thread.
//!
//! What it sings is made before it plays. The host's singer (UtauSinger)
//! works out which recording each note of a part takes and where, and
//! synthesises the note on a worker with the WORLD vocoder -- the pitch and
//! the length moved, the formants kept -- into a snippet of finished audio.
//! The sync puts a trigger SysEx naming the snippet ahead of the note (by
//! its preutterance: the consonant sounds before the beat). This plays them:
//!
//!   * a trigger starts its snippet, resampled to the host's rate (linear),
//!     skipping into it for a note whose lead-in starts before its clip;
//!   * a snippet that joins one still sounding is held back a few ms to come
//!     in on the same phase, so the two do not cancel where they overlap
//!     (`alignment_delay`);
//!   * plain MIDI notes (a keyboard, the piano roll's previews) play the
//!     bank's live-note recording, transposed by resampling, with a short
//!     fade on note-off;
//!   * CC 11 is the part's dynamics, a gain eased towards over 5 ms, on top
//!     of the voice's Gain knob (input 0).
//!
//! The snippets and the live-note recording are the host's, handed over as
//! `effects::SnippetView`s (KernelEffect::set_snippets): before a block, the
//! snippets its triggers name that are ready, and the recording if it has a
//! note-on. A voice keeps the view while it plays; after the block the host
//! asks which it still reads (KernelEffect::held) and keeps those alive, as
//! the C++ kernel's `playing` counts do. Sample for sample the same as the
//! C++ (`carve-render --check-rust-ports`), whose source is built without
//! fused multiply-adds.
//!
//! Played natively (native.rs), nobody hands the snippets over: the host
//! binds its singer's table once (`KernelEffect::bind_snippets`, a
//! `SnippetTable` its workers publish into as they finish, while the song
//! plays), and `Lending` does here what the port's bridge did in carve-daw
//! (UtauKernel::PortBridge): before a block, the snippets its triggers name
//! that are ready, and the live-note recording if it has a note-on, each
//! counted in its `playing` for the block; after it, those its voices still
//! read, counted until a later block no longer reads them. The host frees
//! none that is counted, so no voice reads a freed snippet and nothing is
//! freed (or allocated) here.

use std::ffi::c_void;
use std::sync::atomic::Ordering;

use crate::effects::{
    Context, KernelEffect, MidiMessage, SnippetHead, SnippetTable, SnippetView, decibels_to_gain, jlimit, jmax, jmin, round_to_int,
};

/// No automatable parameters: the voice's settings shape the synthesis,
/// which is the host's.
pub const NUM_PARAMS: usize = 0;

/// What the host hands over each block besides MIDI: the Gain knob, as a
/// linear gain (UtauKernel::Shared::outputGain).
pub const INPUT_OUTPUT_GAIN: usize = 0;
pub const NUM_INPUTS: usize = 1;

/// The trigger SysEx: the non-commercial manufacturer id, then "CU", then
/// the snippet's id and the skip into it in 0.1 ms, each as three 7-bit
/// bytes, most significant first.
pub const TRIGGER_HEADER: [u8; 3] = [0x7d, 0x43, 0x55];

/// Snippet ids run from 0 to below this (UtauKernel::maxSnippets).
pub const MAX_SNIPPETS: i32 = 1 << 16;

/// How many sounds play at once.
pub const NUM_VOICES: usize = 32;

/// How many snippets one block's triggers may name (the host's room for a
/// block's MIDI).
pub const MAX_OFFERED: usize = 1024;

// A live note let go of fades out over this long (voice::utau::releaseMs).
const RELEASE_MS: f64 = 30.0;

// The dynamics' range (voice::sungDynamics): dB from what the velocities
// say, 0 dB at step 96.
const DYNAMICS_MIN_DB: f32 = -24.0;
const DYNAMICS_MAX_DB: f32 = 12.0;
const DYNAMICS_REST_STEP: i32 = 96;

/// juce::MidiMessage for a trigger: plays snippet `id`, `skip_sec` into it.
pub fn create_trigger(time: f64, id: i32, skip_sec: f64) -> MidiMessage {
    let skip = jlimit(0, (1 << 21) - 1, (skip_sec * 10000.0).round() as i32);
    let bytes = [
        0xf0,
        TRIGGER_HEADER[0],
        TRIGGER_HEADER[1],
        TRIGGER_HEADER[2],
        ((id >> 14) & 0x7f) as u8,
        ((id >> 7) & 0x7f) as u8,
        (id & 0x7f) as u8,
        ((skip >> 14) & 0x7f) as u8,
        ((skip >> 7) & 0x7f) as u8,
        (skip & 0x7f) as u8,
        0xf7,
    ];
    MidiMessage::from_bytes(time, &bytes)
}

/// UtauKernel::parseTrigger: the snippet's id and the seconds to skip, or
/// None for any other message.
pub fn parse_trigger(m: &MidiMessage) -> Option<(i32, f64)> {
    let d = m.sysex_data()?;
    if d.len() != 9 || d[0] != TRIGGER_HEADER[0] || d[1] != TRIGGER_HEADER[1] || d[2] != TRIGGER_HEADER[2] {
        return None;
    }
    let id = (i32::from(d[3]) << 14) | (i32::from(d[4]) << 7) | i32::from(d[5]);
    let skip = ((i32::from(d[6]) << 14) | (i32::from(d[7]) << 7) | i32::from(d[8])) as f64 / 10000.0;
    Some((id, skip))
}

/// voice::sungDynamics::fromStep: CC 11's step as dB.
fn dynamics_db(step: i32) -> f32 {
    let step = jlimit(0, 127, step);
    if step <= DYNAMICS_REST_STEP {
        DYNAMICS_MIN_DB * (1.0 - step as f32 / DYNAMICS_REST_STEP as f32)
    } else {
        DYNAMICS_MAX_DB * (step - DYNAMICS_REST_STEP) as f32 / (127 - DYNAMICS_REST_STEP) as f32
    }
}

/// UtauKernel::gainForExpressionStep: CC 11's step as the gain it stands for.
pub fn gain_for_expression_step(step: i32) -> f32 {
    decibels_to_gain(dynamics_db(step))
}

/// voice::hzForMidiNote.
fn hz_for_midi_note(note: f64) -> f64 {
    440.0 * 2.0f64.powf((note - 69.0) / 12.0)
}

#[derive(Clone, Copy)]
struct Voice {
    snippet: Option<SnippetView>, // a sung note, or
    raw: Option<SnippetView>,     // the live-note recording
    position: f64,                // below 0: still waiting to start
    step: f64,
    started_at: u64, // order the sung notes started in
    note: i32,       // live notes only, for their note-off
    gain: f32,
    release_left: i32, // counting down a fade-out; -1 while held
    release_length: i32,
    active: bool,
}

impl Voice {
    const IDLE: Voice = Voice {
        snippet: None,
        raw: None,
        position: 0.0,
        step: 1.0,
        started_at: 0,
        note: -1,
        gain: 1.0,
        release_left: -1,
        release_length: 1,
        active: false,
    };

    fn source(&self) -> Option<&SnippetView> {
        self.snippet.as_ref().or(self.raw.as_ref())
    }
}

const NO_VIEW: SnippetView = SnippetView {
    audio: std::ptr::null(),
    frames: 0,
    id: -1,
    sample_rate: 44100.0,
    hz: 0.0,
    handle: std::ptr::null(),
};

/// The sample at `i` of a view's audio, which the host keeps alive while a
/// voice holds the view.
#[inline]
fn at(view: &SnippetView, i: i32) -> f32 {
    // SAFETY: callers check 0 <= i < frames; the host's pointer holds
    // `frames` samples for as long as the view is held (module docs).
    unsafe { *view.audio.add(i as usize) }
}

/// Played natively, the host's table and what this counts itself on in it
/// (see the module's header): this block's lookups, and what the voices
/// read after the last block.
struct Lending {
    table: *const SnippetTable,
    lent: [*const SnippetHead; MAX_OFFERED + 1],
    num_lent: usize,
    held: [*const SnippetHead; NUM_VOICES],
    num_held: usize,
}

impl Lending {
    fn count(head: *const SnippetHead) {
        // SAFETY: a head the host keeps while it is counted, or was just
        // read from its table (and is kept for seconds after it goes).
        unsafe { &*head }.playing.fetch_add(1, Ordering::SeqCst);
    }

    fn uncount(head: *const SnippetHead) {
        // SAFETY: counted, so still the host's.
        unsafe { &*head }.playing.fetch_sub(1, Ordering::SeqCst);
    }

    // The ready snippet the table has for `id`, if any.
    fn snippet(&self, id: i32) -> Option<*const SnippetHead> {
        // SAFETY: the host's table, valid until unbind.
        let table = unsafe { &*self.table };
        let id = usize::try_from(id).ok().filter(|&i| i < table.count)?;
        // SAFETY: `count` atomic pointers.
        let p = unsafe { &*table.slots.add(id) }.load(Ordering::SeqCst);
        if p.is_null() {
            return None;
        }
        let head = p.wrapping_add(table.head_offset).cast::<SnippetHead>().cast_const();
        // SAFETY: published by the host, alive for seconds after it is not.
        unsafe { &*head }.ready.load(Ordering::Acquire).then_some(head)
    }

    // The live-note recording, if the host has one.
    fn live(&self) -> Option<*const SnippetHead> {
        // SAFETY: the host's table, valid until unbind.
        let live = unsafe { &*self.table }.live;
        if live.is_null() {
            return None;
        }
        // SAFETY: an atomic pointer the host keeps with the table.
        let head = unsafe { &*live }.load(Ordering::Acquire).cast_const();
        (!head.is_null()).then_some(head)
    }

    fn view(head: *const SnippetHead, id: i32) -> SnippetView {
        // SAFETY: ready (or the recording): written once, before.
        let h = unsafe { &*head };
        SnippetView { audio: h.audio, frames: h.frames, id, sample_rate: h.sample_rate, hz: h.hz, handle: head.cast() }
    }

    fn release_all(&mut self) {
        for &h in &self.held[..self.num_held] {
            Self::uncount(h);
        }
        for &h in &self.lent[..self.num_lent] {
            Self::uncount(h);
        }
        self.num_held = 0;
        self.num_lent = 0;
    }
}

pub struct Utau {
    sample_rate: f64,
    expression_target: f32,
    expression_gain: f32,
    voices_started: u64,
    voices: [Voice; NUM_VOICES],
    output_gain: f32,

    // This block's snippets and live-note recording (set_snippets).
    offered: Box<[SnippetView; MAX_OFFERED]>,
    num_offered: usize,
    live: Option<SnippetView>,

    // alignment_delay's scratch: the C++ keeps them on the stack.
    score: Box<[f64; 4096]>,
    head: Box<[f32; 2048]>,

    // Played natively, the host's table (bind_snippets).
    lending: Option<Box<Lending>>,
}

// SAFETY: the table's pointers are the host's, valid until unbind, and only
// read (and counted on, atomically); the singer moves to the audio thread
// whole and is touched on one thread at a time.
unsafe impl Send for Utau {}

impl Drop for Utau {
    fn drop(&mut self) {
        self.bind_snippets(std::ptr::null());
    }
}

impl Default for Utau {
    fn default() -> Self {
        Utau {
            sample_rate: 44100.0,
            expression_target: 1.0,
            expression_gain: 1.0,
            voices_started: 0,
            voices: [Voice::IDLE; NUM_VOICES],
            output_gain: 1.0,
            offered: Box::new([NO_VIEW; MAX_OFFERED]),
            num_offered: 0,
            live: None,
            score: Box::new([0.0; 4096]),
            head: Box::new([0.0; 2048]),
            lending: None,
        }
    }
}

impl Utau {
    fn stop_all(&mut self, fade_samples: i32) {
        for voice in self.voices.iter_mut() {
            if voice.active && voice.release_left < 0 {
                voice.release_length = jmax(1, fade_samples);
                voice.release_left = voice.release_length;
            }
        }
    }

    // A stop or a seek (`effects::HALT`): the sung notes fade out as
    // stop_all's do, those still waiting to start too; live notes carry on
    // to their note-off.
    fn halt(&mut self, fade_samples: i32) {
        for voice in self.voices.iter_mut() {
            if voice.active && voice.snippet.is_some() && voice.release_left < 0 {
                voice.release_length = jmax(1, fade_samples);
                voice.release_left = voice.release_length;
            }
        }
    }

    fn start_snippet(&mut self, id: i32, skip_sec: f64) {
        if !(0..MAX_SNIPPETS).contains(&id) {
            return;
        }

        // Only a snippet that is ready is handed over: one that is not is
        // silent this time round, as in the C++.
        let Some(snippet) = self.offered[..self.num_offered].iter().find(|s| s.id == id).copied() else {
            return;
        };

        let Some(free) = self.voices.iter().position(|v| !v.active) else { return };

        let step = snippet.sample_rate / self.sample_rate;
        let position = skip_sec * snippet.sample_rate;
        let delay = self.alignment_delay(&snippet, position, step);

        self.voices_started += 1;
        let voice = &mut self.voices[free];
        voice.active = true;
        voice.snippet = Some(snippet);
        voice.step = step;
        voice.position = position - delay as f64 * step;
        voice.started_at = self.voices_started;
        voice.gain = 1.0;
    }

    /// UtauKernel::alignmentDelay: how long to hold back a note's sound, in
    /// host samples, so it comes in on the phase of the sound it crossfades
    /// with (each note is synthesised on its own, and two waves half a
    /// period apart cancel where they overlap). At most one period of the
    /// voice; 0 when nothing is sounding to join.
    fn alignment_delay(&mut self, next: &SnippetView, next_position: f64, next_step: f64) -> i32 {
        // The sound it joins: the sung note that started last and still plays.
        let mut previous: Option<usize> = None;
        for (i, voice) in self.voices.iter().enumerate() {
            if voice.active
                && voice.snippet.is_some()
                && voice.release_left < 0
                && voice.position >= 0.0
                && previous.is_none_or(|p| voice.started_at > self.voices[p].started_at)
            {
                previous = Some(i);
            }
        }
        let Some(previous) = previous else { return 0 };
        let previous = self.voices[previous];
        let Some(b_view) = previous.snippet else { return 0 };

        let window = (0.025 * self.sample_rate) as i32;
        let score = &mut *self.score;
        score.fill(0.0);
        let max_delay = jmin(score.len() as i32 - 1, (self.sample_rate / 70.0) as i32);
        let a_length = next.frames;
        let b_length = b_view.frames;

        let next_at = |j: i32| -> f32 {
            let i = (next_position + j as f64 * next_step) as i32;
            if i >= 0 && i < a_length { at(next, i) } else { 0.0 }
        };
        let previous_at = |k: i32| -> f32 {
            let i = (previous.position + k as f64 * previous.step) as i32;
            if i >= 0 && i < b_length { at(&b_view, i) } else { 0.0 }
        };

        // Too little of the other left to join: no crossfade worth aligning.
        if (b_length as f64 - previous.position) / previous.step < (window + max_delay) as f64 {
            return 0;
        }

        let head = &mut *self.head;
        head.fill(0.0);
        let count = jmin(head.len() as i32, window / 2);
        let mut head_energy = 0.0f64;

        for j in 0..count {
            let h = next_at(j * 2);
            head[j as usize] = h;
            head_energy += f64::from(h * h);
        }

        if head_energy < 1.0e-8 {
            return 0;
        }

        let mut best = -1.0f64;

        for d in 0..=max_delay {
            let mut dot = 0.0f64;
            let mut energy = 0.0f64;
            for j in 0..count {
                let p = previous_at(d + j * 2);
                dot += f64::from(head[j as usize] * p);
                energy += f64::from(p * p);
            }
            score[d as usize] = if energy > 1.0e-8 { dot / (head_energy * energy).sqrt() } else { 0.0 };
            best = jmax(best, score[d as usize]);
        }

        // Already in phase, or nothing alike to line up: as it is.
        if best < 0.3 || score[0] >= best - 0.05 {
            return 0;
        }

        // The shortest delay that does nearly as well as the best: within
        // the first period, not one further on.
        for d in 0..=max_delay {
            if score[d as usize] >= best - 0.05 {
                return d;
            }
        }
        0
    }

    fn start_live_note(&mut self, note: i32, velocity: f32) {
        let Some(sample) = self.live else { return };
        if sample.hz <= 0.0 {
            return;
        }

        let Some(voice) = self.voices.iter_mut().find(|v| !v.active) else { return };
        voice.active = true;
        voice.raw = Some(sample);
        voice.note = note;
        voice.step = hz_for_midi_note(f64::from(note)) / sample.hz * sample.sample_rate / self.sample_rate;
        voice.position = 0.0;
        voice.gain = velocity;
    }

    fn release_live_note(&mut self, note: i32) {
        let fade = jmax(1, (RELEASE_MS * 0.001 * self.sample_rate) as i32);
        for voice in self.voices.iter_mut() {
            if voice.active && voice.raw.is_some() && voice.note == note && voice.release_left < 0 {
                voice.release_length = fade;
                voice.release_left = fade;
            }
        }
    }

    fn render_voices(&mut self, left: &mut [f32], mut right: Option<&mut [f32]>) {
        let num_samples = left.len();
        for voice in self.voices.iter_mut() {
            if !voice.active {
                continue;
            }
            let Some(&source) = voice.source() else {
                *voice = Voice::IDLE;
                continue;
            };
            let length = source.frames;

            for i in 0..num_samples {
                // Held back to come in on the phase of the sound it joins.
                if voice.position < 0.0 {
                    voice.position += voice.step;
                    continue;
                }

                let index = voice.position as i32;

                if index + 1 >= length {
                    *voice = Voice::IDLE;
                    break;
                }

                let frac = (voice.position - index as f64) as f32;
                let a = at(&source, index);
                let b = at(&source, index + 1);
                let mut sample = (a + (b - a) * frac) * voice.gain;

                if voice.release_left >= 0 {
                    sample *= voice.release_left as f32 / voice.release_length as f32;
                    voice.release_left -= 1;
                    if voice.release_left <= 0 {
                        *voice = Voice::IDLE;
                        break;
                    }
                }

                left[i] += sample;
                if let Some(r) = right.as_deref_mut() {
                    r[i] += sample;
                }

                voice.position += voice.step;
            }
        }
    }

    /// The dynamics, as CC 11 brings them, and the Gain knob: a gain on
    /// everything sung, eased towards over a few ms so the curve's steps do
    /// not click.
    fn apply_expression(&mut self, channels: &mut [&mut [f32]], from: usize, to: usize) {
        // A one-pole glide with a 5 ms time constant.
        let coefficient = (-1.0 / (0.005 * self.sample_rate)).exp() as f32;
        let target = self.expression_target * self.output_gain;

        if (self.expression_gain - target).abs() < 1.0e-4 {
            self.expression_gain = target;
            if (self.expression_gain - 1.0).abs() > 1.0e-6 {
                for c in channels.iter_mut() {
                    for s in c[from..to].iter_mut() {
                        *s *= self.expression_gain;
                    }
                }
            }
            return;
        }

        for i in from..to {
            self.expression_gain = target + (self.expression_gain - target) * coefficient;
            for c in channels.iter_mut() {
                c[i] *= self.expression_gain;
            }
        }
    }

    fn render_span(&mut self, channels: &mut [&mut [f32]], from: usize, to: usize) {
        match channels {
            [] => {}
            [left] => self.render_voices(&mut left[from..to], None),
            [left, right, ..] => self.render_voices(&mut left[from..to], Some(&mut right[from..to])),
        }
        self.apply_expression(channels, from, to);
    }

    // Natively, before a block: what UtauKernel::PortBridge::before and
    // handSnippets did. The snippets the block's triggers name that are
    // ready (each once, in the order named, as many as the room for a
    // block's MIDI), and the live-note recording if the block has a
    // note-on, each counted for the block.
    fn lend(&mut self, midi: &[MidiMessage]) {
        let Some(lending) = self.lending.as_deref_mut() else { return };
        let mut wants_live = false;
        let mut n = 0;
        for m in midi {
            if let Some((id, _)) = parse_trigger(m) {
                if !(0..MAX_SNIPPETS).contains(&id) || n == MAX_OFFERED {
                    continue;
                }
                let Some(head) = lending.snippet(id) else { continue };
                if lending.lent[..lending.num_lent].contains(&head) {
                    continue;
                }
                Lending::count(head);
                lending.lent[lending.num_lent] = head;
                lending.num_lent += 1;
                self.offered[n] = Lending::view(head, id);
                n += 1;
            } else if m.data[0] & 0xf0 == 0x90 && m.data[2] != 0 {
                wants_live = true;
            }
        }
        self.num_offered = n;
        self.live = None;
        // Looked at only for a note-on, as the bridge did.
        if wants_live && let Some(head) = lending.live() {
            Lending::count(head);
            lending.lent[lending.num_lent] = head;
            lending.num_lent += 1;
            self.live = Some(Lending::view(head, -1));
        }
    }

    // Natively, after a block: UtauKernel::PortBridge::heldAfter. What the
    // voices read now is counted before the last block's counts go, so a
    // snippet still read never touches 0.
    fn keep_held(&mut self) {
        let Some(lending) = self.lending.as_deref_mut() else { return };
        let mut now = [std::ptr::null::<SnippetHead>(); NUM_VOICES];
        let mut n = 0;
        for voice in self.voices.iter().filter(|v| v.active) {
            if let Some(source) = voice.source() {
                let head = source.handle.cast::<SnippetHead>();
                Lending::count(head);
                now[n] = head;
                n += 1;
            }
        }
        lending.release_all();
        lending.held = now;
        lending.num_held = n;
    }

    fn handle(&mut self, m: &MidiMessage) {
        if let Some((id, skip)) = parse_trigger(m) {
            self.start_snippet(id, skip);
            return;
        }
        if m.is_halt() {
            self.halt((0.005 * self.sample_rate) as i32);
            return;
        }
        let kind = m.data[0] & 0xf0;
        let (d1, d2) = (m.data[1], m.data[2]);
        if kind == 0x90 && d2 != 0 {
            self.start_live_note(i32::from(d1), f32::from(d2) * (1.0f32 / 127.0));
        } else if kind == 0x80 || (kind == 0x90 && d2 == 0) {
            self.release_live_note(i32::from(d1));
        } else if kind == 0xb0 && (d1 == 123 || d1 == 120) {
            self.stop_all((0.005 * self.sample_rate) as i32);
        } else if kind == 0xb0 && d1 == 11 {
            self.expression_target = gain_for_expression_step(i32::from(d2));
        }
    }
}

impl KernelEffect for Utau {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], _params: &[f32], ctx: &Context) {
        if channels.is_empty() {
            return;
        }
        for c in channels.iter_mut() {
            c.fill(0.0);
        }

        self.output_gain = ctx.inputs.get(INPUT_OUTPUT_GAIN).copied().unwrap_or(1.0);
        self.lend(ctx.midi);

        if ctx.all_notes_off {
            self.stop_all((0.005 * self.sample_rate) as i32);
        }

        // Up to each event, then the event, so a note lands on its own
        // sample. Only the first two channels are sung into.
        let num_samples = channels[0].len();
        let voiced = jmin(channels.len(), 2);
        let channels = &mut channels[..voiced];
        let mut pos = 0usize;

        for message in ctx.midi {
            let end = jlimit(0, num_samples as i32, round_to_int(message.time * self.sample_rate)) as usize;
            if end > pos {
                self.render_span(channels, pos, end);
                pos = end;
            }
            self.handle(message);
        }

        if num_samples > pos {
            self.render_span(channels, pos, num_samples);
        }
        self.keep_held();

        // What was handed over for this block is not looked up again.
        self.num_offered = 0;
        self.live = None;
    }

    fn set_snippets(&mut self, snippets: &[SnippetView], live: Option<SnippetView>) {
        let n = snippets.len().min(MAX_OFFERED);
        self.offered[..n].copy_from_slice(&snippets[..n]);
        self.num_offered = n;
        self.live = live;
    }

    fn bind_snippets(&mut self, table: *const SnippetTable) {
        if let Some(lending) = self.lending.as_deref_mut() {
            lending.release_all();
        }
        self.lending = (!table.is_null()).then(|| {
            Box::new(Lending {
                table,
                lent: [std::ptr::null(); MAX_OFFERED + 1],
                num_lent: 0,
                held: [std::ptr::null(); NUM_VOICES],
                num_held: 0,
            })
        });
    }

    fn held(&self, out: &mut [*const c_void]) -> usize {
        let mut n = 0;
        for voice in self.voices.iter().filter(|v| v.active) {
            if n == out.len() {
                break;
            }
            if let Some(source) = voice.source() {
                out[n] = source.handle;
                n += 1;
            }
        }
        n
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn view(audio: &[f32], id: i32, sample_rate: f64, hz: f64) -> SnippetView {
        SnippetView {
            audio: audio.as_ptr(),
            frames: audio.len() as i32,
            id,
            sample_rate,
            hz,
            handle: audio.as_ptr().cast(),
        }
    }

    fn play(u: &mut Utau, midi: &[MidiMessage], n: usize) -> Vec<f32> {
        let mut l = vec![0.0f32; n];
        let mut r = vec![0.0f32; n];
        let mut chans: [&mut [f32]; 2] = [&mut l, &mut r];
        let ctx = Context { midi, inputs: &[1.0], ..Context::IDLE };
        u.process_with(&mut chans, &[], &ctx);
        l
    }

    #[test]
    fn trigger_round_trips() {
        let m = create_trigger(0.0, 12345, 1.2345);
        assert_eq!(parse_trigger(&m), Some((12345, 1.2345)));
        assert_eq!(parse_trigger(&MidiMessage::short(0.0, [0x90, 60, 100])), None);
    }

    #[test]
    fn a_trigger_plays_its_snippet_and_lets_go_at_its_end() {
        let audio: Vec<f32> = (0..1000).map(|i| (i as f32 * 0.05).sin() * 0.5).collect();
        let mut u = Utau::default();
        u.prepare(44100.0, 512);
        u.set_snippets(&[view(&audio, 7, 44100.0, 0.0)], None);
        let out = play(&mut u, &[create_trigger(0.0, 7, 0.0)], 512);
        assert_eq!(out[10], audio[10]);
        let mut held = [std::ptr::null(); 4];
        assert_eq!(u.held(&mut held), 1);
        assert_eq!(held[0], audio.as_ptr().cast());
        play(&mut u, &[], 1024);
        assert_eq!(u.held(&mut held), 0);
    }

    #[test]
    fn a_snippet_not_handed_over_is_silent() {
        let mut u = Utau::default();
        u.prepare(44100.0, 512);
        let out = play(&mut u, &[create_trigger(0.0, 3, 0.0)], 256);
        assert!(out.iter().all(|&s| s == 0.0));
    }

    #[test]
    fn a_live_note_is_transposed_and_fades_on_release() {
        let audio: Vec<f32> = (0..44100).map(|i| (i as f32 * 0.01).sin()).collect();
        let mut u = Utau::default();
        u.prepare(44100.0, 512);
        u.set_snippets(&[], Some(view(&audio, -1, 44100.0, 220.0)));
        // A57 is 220 Hz: as recorded, at the velocity's level.
        let out = play(&mut u, &[MidiMessage::short(0.0, [0x90, 57, 127])], 64);
        assert_eq!(out[5], audio[5]);
        play(&mut u, &[MidiMessage::short(0.0, [0x80, 57, 0])], 2000);
        let mut held = [std::ptr::null(); 4];
        assert_eq!(u.held(&mut held), 0);
    }

    #[test]
    fn a_halt_fades_the_sung_notes_and_leaves_a_live_one() {
        let sung: Vec<f32> = (0..44100).map(|i| (i as f32 * 0.05).sin() * 0.5).collect();
        let ah: Vec<f32> = (0..44100).map(|i| (i as f32 * 0.01).sin()).collect();
        let halt = MidiMessage::from_bytes(0.0, &crate::effects::HALT);
        assert!(halt.is_halt() && !create_trigger(0.0, 0, 0.0).is_halt());

        // A sung note, stopped: silent once its 5 ms fade is over.
        let mut u = Utau::default();
        u.prepare(44100.0, 512);
        u.set_snippets(&[view(&sung, 7, 44100.0, 0.0)], None);
        play(&mut u, &[create_trigger(0.0, 7, 0.0)], 512);
        let out = play(&mut u, &[halt], 512);
        assert!(out[..100].iter().any(|v| v.abs() > 0.01));
        assert!(out[300..].iter().all(|&v| v == 0.0), "the sung note plays on");

        // A key held live sings through it.
        let mut u = Utau::default();
        u.prepare(44100.0, 512);
        u.set_snippets(&[], Some(view(&ah, -1, 44100.0, 220.0)));
        let key = play(&mut u, &[MidiMessage::short(0.0, [0x90, 57, 127])], 512);
        let mut v = Utau::default();
        v.prepare(44100.0, 512);
        v.set_snippets(&[], Some(view(&ah, -1, 44100.0, 220.0)));
        assert_eq!(key, play(&mut v, &[MidiMessage::short(0.0, [0x90, 57, 127])], 512));
        assert_eq!(play(&mut u, &[halt], 512), play(&mut v, &[], 512), "the key is cut");
    }

    // A snippet as a host keeps it: something before its head (as
    // carve-daw's Snippet has its head first, or not), then the head.
    #[repr(C)]
    struct HostSnippet {
        before: u64,
        head: SnippetHead,
    }

    fn host_snippet(audio: &[f32], rate: f64, hz: f64, ready: bool) -> Box<HostSnippet> {
        Box::new(HostSnippet {
            before: 0,
            head: SnippetHead {
                ready: std::sync::atomic::AtomicBool::new(ready),
                playing: std::sync::atomic::AtomicI32::new(0),
                audio: audio.as_ptr(),
                frames: audio.len() as i32,
                sample_rate: rate,
                hz,
            },
        })
    }

    #[test]
    fn natively_it_looks_up_what_the_host_publishes_as_it_plays_and_counts_what_it_reads() {
        use std::sync::atomic::AtomicPtr;
        let note: Vec<f32> = (0..3000).map(|i| (i as f32 * 0.03).sin() * 0.5).collect();
        let later: Vec<f32> = (0..800).map(|i| (i as f32 * 0.07).cos() * 0.4).collect();
        let ah: Vec<f32> = (0..44100).map(|i| (i as f32 * 0.01).sin()).collect();
        let (a, b, live) = (host_snippet(&note, 32000.0, 0.0, true), host_snippet(&later, 44100.0, 0.0, false), host_snippet(&ah, 44100.0, 220.0, true));
        let slots: Vec<AtomicPtr<u8>> = (0..16).map(|_| AtomicPtr::new(std::ptr::null_mut())).collect();
        let offset = std::mem::offset_of!(HostSnippet, head);
        slots[3].store((&*a as *const HostSnippet).cast_mut().cast(), Ordering::SeqCst);
        slots[9].store((&*b as *const HostSnippet).cast_mut().cast(), Ordering::SeqCst);
        let live_slot = AtomicPtr::new(std::ptr::null_mut::<SnippetHead>());
        let table = SnippetTable { slots: slots.as_ptr(), count: slots.len(), head_offset: offset, live: &live_slot };
        let playing = |s: &HostSnippet| s.head.playing.load(Ordering::SeqCst);

        // The same, handed over by hand as the port's bridge did.
        let mut native = Utau::default();
        native.prepare(44100.0, 512);
        native.bind_snippets(&table);
        let mut reference = Utau::default();
        reference.prepare(44100.0, 512);
        let as_handed = |s: &HostSnippet, id: i32| SnippetView {
            audio: s.head.audio,
            frames: s.head.frames,
            id,
            sample_rate: s.head.sample_rate,
            hz: s.head.hz,
            handle: (&s.head as *const SnippetHead).cast(),
        };

        // Two triggers, the second not synthesised yet: it is silent.
        let midi = [create_trigger(0.0, 3, 0.0), create_trigger(0.001, 9, 0.0)];
        reference.set_snippets(&[as_handed(&a, 3)], None);
        assert_eq!(play(&mut native, &midi, 512), play(&mut reference, &midi, 512));
        assert_eq!((playing(&a), playing(&b)), (1, 0), "counted while a voice reads it");

        // Synthesised as it plays: the next trigger of it sounds.
        b.head.ready.store(true, Ordering::Release);
        let midi = [create_trigger(0.002, 9, 0.0)];
        reference.set_snippets(&[as_handed(&b, 9)], None);
        assert_eq!(play(&mut native, &midi, 512), play(&mut reference, &midi, 512));
        assert_eq!((playing(&a), playing(&b)), (1, 1));

        // A key: the live-note recording, only once there is one.
        let key = [MidiMessage::short(0.0, [0x90, 57, 127])];
        reference.set_snippets(&[], None);
        assert_eq!(play(&mut native, &key, 256), play(&mut reference, &key, 256));
        live_slot.store((&live.head as *const SnippetHead).cast_mut(), Ordering::Release);
        let key = [MidiMessage::short(0.0, [0x90, 60, 100])];
        reference.set_snippets(&[], Some(as_handed(&live, -1)));
        let out = play(&mut native, &key, 256);
        assert!(out.iter().any(|v| v.abs() > 0.05), "it sounds");
        assert_eq!(out, play(&mut reference, &key, 256));
        assert_eq!(playing(&live), 1);

        // Let go of as the voices finish, and all of it at unbind.
        for _ in 0..10 {
            reference.set_snippets(&[], None);
            assert_eq!(play(&mut native, &[], 512), play(&mut reference, &[], 512));
        }
        assert_eq!((playing(&a), playing(&b)), (0, 0), "both played out");
        assert_eq!(playing(&live), 1, "the key is still held");
        drop(native);
        assert_eq!(playing(&live), 0);
    }

    #[test]
    fn expression_steps_match_the_scale() {
        assert_eq!(gain_for_expression_step(96), 1.0);
        assert!(gain_for_expression_step(0) < 0.07);
        assert!(gain_for_expression_step(127) > 3.9);
    }
}
