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

use std::ffi::c_void;

use crate::effects::{Context, KernelEffect, MidiMessage, SnippetView, decibels_to_gain, jlimit, jmax, jmin, round_to_int};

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

    fn handle(&mut self, m: &MidiMessage) {
        if let Some((id, skip)) = parse_trigger(m) {
            self.start_snippet(id, skip);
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
    fn expression_steps_match_the_scale() {
        assert_eq!(gain_for_expression_step(96), 1.0);
        assert!(gain_for_expression_step(0) < 0.07);
        assert!(gain_for_expression_step(127) > 3.9);
    }
}
