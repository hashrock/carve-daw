//! carve-daw's break slicer (kernels/breakslicer/BreakSlicer.cpp), ported
//! line for line: the Break generator. One loop cut into slices, slice i on
//! note FIRST_NOTE + i, played the way a slicer for breakcore has to:
//!
//!   * one slice at a time: a new note chokes the one sounding, with a short
//!     fade, so a fast roll of one slice is a stutter, not a pile of tails;
//!   * as long as the note: note-off fades it out, so a sixteenth on a long
//!     slice plays a sixteenth of it;
//!   * up to the next cut and no further.
//!
//! A note can also play its slice backwards, slow it to a halt like a tape
//! machine losing power, fade it in or out over the note, buzz it at a pitch,
//! or play it tuned: the sync puts a SysEx trigger beside such a note naming
//! the mode and how long the note lasts (SYSEX_ID).
//!
//! The loop and its cuts are the host's: it reads the file and hands them
//! over as an `effects::LoopView` (KernelEffect::set_loop), pointers into
//! audio it keeps alive, the way the C++ kernel takes its Program from its
//! Shared. How fast the loop plays (to fit the song's tempo) comes with it.
//! Sample for sample the same as the C++ (`carve-render --check-rust-ports`),
//! whose source is built without fused multiply-adds.
//!
//! Played natively (native.rs), the song's patch names the file, its cuts in
//! seconds and how many of the song's beats the loop is to last (`build`);
//! the host lends the loop as its slicer read it (hosted.rs's `lend_loop`),
//! and the loop built from it is handed over with `take_built`.

use serde::Deserialize;

use crate::effects::{Built, Context, KernelEffect, LoopView, MidiMessage, jlimit, jmax, jmin, round_to_int};
use crate::instruments::hosted::{self, CarveInstrumentHost, Lent};
use crate::native::Exact;

/// It has no parameters: what it plays is the song's, handed over whole.
pub const NUM_PARAMS: usize = 0;

/// Slice 0's note (Generator::breakFirstNote).
pub const FIRST_NOTE: i32 = 36;

/// The start of every SysEx it reads: the non-commercial manufacturer id,
/// then "CB". After it come the mode, the note it is for, the note's length
/// in milliseconds as three 7-bit bytes, most significant first, then the
/// tune in semitones plus 64. A buzz adds the MIDI note it sounds and the
/// rate it starts from, in tenths of a hertz, three bytes the same way.
pub const SYSEX_ID: [u8; 3] = [0x7d, 0x43, 0x42];

/// The furthest a trigger tunes a slice, either way.
pub const MAX_TUNE: i32 = 36;

/// What it reports for its editor after a block: the slice sounding (-1 for
/// none) and how far into the loop it is, in seconds.
pub const METER_SLICE: usize = 0;
pub const METER_SECONDS: usize = 1;

// Long enough that a cut mid-wave doesn't click, short enough that a hit
// keeps its snap.
const ATTACK_SECONDS: f64 = 0.0005;
const RELEASE_SECONDS: f64 = 0.003;

// How far apart a trigger and its note-on may arrive: written at the same
// beat, but a block boundary can fall between them.
const PAIRING_WINDOW_SECONDS: f64 = 0.02;

// A tape stop or a fade whose note length no trigger gave.
const DEFAULT_EFFECT_SECONDS: f64 = 0.25;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Mode {
    Forward,
    Reverse,
    TapeStop,
    FadeIn,
    FadeOut,
    Buzz,
}

impl Mode {
    /// model::Note::PlayMode's number, as the C++ casts it after holding it
    /// to 0..6. 3 is gone from the modes since: such a trigger plays forward.
    fn from_number(n: i32) -> Mode {
        match n {
            1 => Mode::Reverse,
            2 => Mode::TapeStop,
            4 => Mode::FadeIn,
            5 => Mode::FadeOut,
            6 => Mode::Buzz,
            _ => Mode::Forward,
        }
    }
}

#[derive(Clone, Copy)]
struct Voice {
    active: bool,
    note: i32,
    slice: i32,
    mode: Mode,
    position: f64,
    start: f64,
    end: f64,
    elapsed: f64,
    duration: f64,
    buzz_from: f64,
    buzz_to: f64,
    cycle: f64,
    tune_rate: f64,
    gain: f32,
    envelope: f32,
    envelope_step: f32,
}

impl Voice {
    const IDLE: Voice = Voice {
        active: false,
        note: -1,
        slice: -1,
        mode: Mode::Forward,
        position: 0.0,
        start: 0.0,
        end: 0.0,
        elapsed: 0.0,
        duration: 0.0,
        buzz_from: 0.0,
        buzz_to: 0.0,
        cycle: 0.0,
        tune_rate: 1.0,
        gain: 1.0,
        envelope: 0.0,
        envelope_step: 0.0,
    };

    /// Fading in or sustaining, rather than fading out.
    fn is_held(&self) -> bool {
        self.envelope_step >= 0.0
    }
}

#[derive(Clone, Copy)]
struct PendingTrigger {
    set: bool,
    mode: Mode,
    seconds: f64,
    buzz_from: f64,
    buzz_to: f64,
    tune: i32,
    age: f64,
}

impl PendingTrigger {
    const NONE: PendingTrigger =
        PendingTrigger { set: false, mode: Mode::Forward, seconds: 0.0, buzz_from: 0.0, buzz_to: 0.0, tune: 0, age: 0.0 };
}

/// juce::MidiMessage::getMidiNoteInHertz, with A at 440.
fn note_in_hertz(note: i32) -> f64 {
    440.0 * 2.0f64.powf(f64::from(note - 69) / 12.0)
}

/// How fast a voice moves through its slice, `progress` of the way through
/// its note.
fn speed_for(mode: Mode, progress: f64) -> f64 {
    match mode {
        Mode::Reverse => -1.0,
        // The motor losing power: slowing all the way to nothing by the
        // note's end, faster at first.
        Mode::TapeStop => jmax(0.0, 1.0 - progress).powf(1.6),
        _ => 1.0,
    }
}

/// How loud a voice is, `progress` of the way through its note.
fn fade_gain_for(mode: Mode, progress: f64) -> f32 {
    match mode {
        Mode::FadeIn => progress as f32,
        Mode::FadeOut => (1.0 - progress) as f32,
        _ => 1.0,
    }
}

pub struct BreakSlicer {
    /// The loop and its cuts, as last handed over; None before any.
    source: Option<LoopView>,
    /// Played natively, the loop `source` points into: it keeps the audio
    /// lent and the cuts alive while they play.
    held: Option<Box<Loop>>,
    sample_rate: f64,
    attack_step: f32,
    release_step: f32,
    /// One sounding, the rest fading out from being choked.
    voices: [Voice; 4],
    pending: [PendingTrigger; 128],
    any_pending: bool,
    meters: [f32; 2],
    meter_count: usize,
}

// SAFETY: the loop's pointers borrow audio the host keeps alive for as long
// as it is the slicer's (effects::LoopView); the slicer moves to the audio
// thread with them and only reads.
unsafe impl Send for BreakSlicer {}

impl Default for BreakSlicer {
    fn default() -> Self {
        BreakSlicer {
            source: None,
            held: None,
            sample_rate: 44100.0,
            attack_step: 1.0,
            release_step: 1.0,
            voices: [Voice::IDLE; 4],
            pending: [PendingTrigger::NONE; 128],
            any_pending: false,
            meters: [0.0; 2],
            meter_count: 0,
        }
    }
}

/// A loop built from a native slicer's patch: the view handed to the
/// slicer, the cuts it points at, and the audio, lent by the host for as
/// long as this lives (none when the file did not load).
pub struct Loop {
    view: LoopView,
    _slices: Vec<f64>,
    _lent: Option<Lent>,
}

// SAFETY: the view points into the lent audio and the cuts here, which
// nothing writes.
unsafe impl Send for Loop {}

/// What `build` makes, for `BreakSlicer::take_built`: the new loop, and in
/// its place afterwards the one it replaced, which leaves the audio thread
/// here.
struct BuiltLoop {
    held: Option<Box<Loop>>,
}

// The patch, as carve-daw's BreakPlugin nativePatch writes it from the
// generator: the file (with its time, so a file rewritten makes another
// patch), the cuts in seconds, and, when the loop is repitched, how many
// beats it lasts at what tempo (0 for neither). Numbers with every digit.
#[derive(Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
struct PatchSpec {
    path: String,
    // Only to tell a rewritten file's patch from the last.
    #[serde(default)]
    modified: String,
    slices: Vec<ExactEq>,
    beats: ExactEq,
    bpm: ExactEq,
}

// An exact number, compared by its bits.
#[derive(Deserialize, Clone, Copy)]
#[serde(transparent)]
struct ExactEq(Exact);

impl PartialEq for ExactEq {
    fn eq(&self, other: &Self) -> bool {
        self.0.0.to_bits() == other.0.0.to_bits()
    }
}

/// How fast a loop of `frames` at `sample_rate` plays to last `beats` of the
/// song's beats at `bpm`, as carve-daw's setBreakSource works it out: 1 as
/// recorded when it is not repitched.
fn rate_for(frames: i32, sample_rate: f64, beats: f64, bpm: f64) -> f64 {
    if beats > 0.0 && bpm > 0.0 {
        jlimit(0.125, 8.0, (f64::from(frames) / sample_rate) / (beats * 60.0 / bpm))
    } else {
        1.0
    }
}

/// The port's `effects::Port::build`: the loop the patch names, lent by the
/// host, cut where it says, at the rate that fits the song, as carve-daw's
/// setBreakSource makes its Program. A file the host lends nothing for
/// (missing, unreadable, too long) makes a loop without audio, which stops
/// what sounds and plays nothing, as there. Nothing when the patch is the
/// one built already, or differs from it only by a rate within 1e-12 of the
/// old one (setBreakSource hands nothing over then).
pub fn build(
    patch: &serde_json::Value,
    old: Option<&serde_json::Value>,
    _sample_rate: f64,
    host: Option<&CarveInstrumentHost>,
) -> Result<Option<Built>, String> {
    if old == Some(patch) {
        return Ok(None);
    }
    let read = |p: &serde_json::Value| serde_json::from_value::<PatchSpec>(p.clone()).map_err(|e| format!("break patch: {e}"));
    let spec = read(patch)?;
    let lent = if spec.path.is_empty() { None } else { hosted::lend_loop(host, &spec.path) };

    if let (Some(old), Some((_, audio))) = (old.map(read).transpose()?, lent.as_ref()) {
        if old.path == spec.path && old.modified == spec.modified && old.slices == spec.slices {
            let was = rate_for(audio.frames, audio.sample_rate, old.beats.0.0, old.bpm.0.0);
            let now = rate_for(audio.frames, audio.sample_rate, spec.beats.0.0, spec.bpm.0.0);
            if (was - now).abs() < 1.0e-12 {
                return Ok(None);
            }
        }
    }

    let mut view = LoopView {
        left: std::ptr::null(),
        right: std::ptr::null(),
        audio: std::ptr::null(),
        sample_rate: 44100.0,
        frames: 0,
        num_slices: 0,
        slices: std::ptr::null(),
        rate: 1.0,
    };
    let mut slices = Vec::new();
    if let Some((_, audio)) = lent.as_ref() {
        let length = f64::from(audio.frames);
        slices = spec.slices.iter().map(|s| jlimit(0.0, length, s.0.0 * audio.sample_rate)).collect();
        view = LoopView {
            left: audio.left,
            right: audio.right,
            audio: audio.audio,
            sample_rate: audio.sample_rate,
            frames: audio.frames,
            num_slices: slices.len() as i32,
            slices: slices.as_ptr(),
            rate: rate_for(audio.frames, audio.sample_rate, spec.beats.0.0, spec.bpm.0.0),
        };
    }
    let held = Box::new(Loop { view, _slices: slices, _lent: lent.map(|(l, _)| l) });
    Ok(Some(Box::new(BuiltLoop { held: Some(held) })))
}

impl BreakSlicer {
    /// The loop's cuts, in its own frames.
    fn slices(source: &LoopView) -> &[f64] {
        let n = usize::try_from(source.num_slices).unwrap_or(0);
        if source.slices.is_null() || n == 0 {
            return &[];
        }
        // SAFETY: the host keeps `num_slices` cuts alive with the loop.
        unsafe { std::slice::from_raw_parts(source.slices, n) }
    }

    fn apply_mode(&mut self, v: usize, trigger: &PendingTrigger) {
        let sample_rate = self.sample_rate;
        let frames = self.source.map(|s| s.frames);
        let voice = &mut self.voices[v];
        let mode = trigger.mode;
        voice.mode = mode;
        voice.duration = if trigger.seconds > 0.0 { trigger.seconds * sample_rate } else { 0.0 };
        voice.buzz_from = trigger.buzz_from;
        voice.buzz_to = trigger.buzz_to;
        voice.cycle = 0.0;
        voice.tune_rate = 2.0f64.powf(f64::from(trigger.tune) / 12.0);

        // Backwards starts from the far end of the slice; everything else
        // from its cut.
        voice.position = if mode == Mode::Reverse { jmax(voice.start, voice.end - 1.0) } else { voice.start };

        // A tape stop coasts on past the next cut.
        if mode == Mode::TapeStop
            && let Some(frames) = frames
        {
            voice.end = f64::from(frames);
        }
    }

    fn start_slice(&mut self, note: i32, velocity: f32) {
        let Some(source) = self.source else { return };
        let slice = note - FIRST_NOTE;
        let starts = Self::slices(&source);

        if slice < 0 || slice as usize >= starts.len() || source.audio.is_null() {
            return;
        }

        // Choke whatever is sounding.
        self.release_all();

        // A free voice, or failing that the one furthest into its fade.
        let mut chosen = 0usize;
        for i in 0..self.voices.len() {
            if !self.voices[i].active {
                chosen = i;
                break;
            }
            if self.voices[i].envelope < self.voices[chosen].envelope {
                chosen = i;
            }
        }

        let attack_step = self.attack_step;
        let voice = &mut self.voices[chosen];
        voice.active = true;
        voice.note = note;
        voice.slice = slice;
        voice.start = starts[slice as usize];
        voice.end = if (slice as usize) + 1 < starts.len() { starts[slice as usize + 1] } else { f64::from(source.frames) };
        voice.elapsed = 0.0;
        voice.gain = velocity;
        voice.envelope = 0.0;
        voice.envelope_step = attack_step;

        // A note is a data byte, under 128; the pending triggers are kept per
        // note.
        let index = (note as usize).min(self.pending.len() - 1);
        let trigger = if self.pending[index].set { self.pending[index] } else { PendingTrigger::NONE };
        self.apply_mode(chosen, &trigger);
        self.pending[index].set = false;
    }

    fn handle_trigger(&mut self, m: &MidiMessage) {
        let Some(data) = m.sysex_data() else { return };
        let size = data.len();

        if (size != 9 && size != 13) || data[0] != SYSEX_ID[0] || data[1] != SYSEX_ID[1] || data[2] != SYSEX_ID[2] {
            return;
        }

        let three_bytes = |at: usize| {
            (i32::from(data[at] & 0x7f) << 14) | (i32::from(data[at + 1] & 0x7f) << 7) | i32::from(data[at + 2] & 0x7f)
        };

        let mut trigger = PendingTrigger {
            set: true,
            mode: Mode::from_number(jlimit(0, 6, i32::from(data[3]))),
            seconds: f64::from(three_bytes(5)) / 1000.0,
            tune: jlimit(-MAX_TUNE, MAX_TUNE, i32::from(data[8] & 0x7f) - 64),
            ..PendingTrigger::NONE
        };

        let note = i32::from(data[4] & 0x7f);

        if trigger.mode == Mode::Buzz {
            if size != 13 {
                return;
            }
            trigger.buzz_to = note_in_hertz(i32::from(data[9] & 0x7f));
            trigger.buzz_from = f64::from(three_bytes(10)) / 10.0;
        }

        // After its note-on: the voice it is for has only just started.
        let window = PAIRING_WINDOW_SECONDS * self.sample_rate;
        for v in 0..self.voices.len() {
            let voice = &self.voices[v];
            if voice.active && voice.note == note && voice.elapsed < window && voice.is_held() {
                self.apply_mode(v, &trigger);
                return;
            }
        }

        trigger.age = 0.0;
        self.pending[note as usize] = trigger;
        self.any_pending = true;
    }

    fn release_note(&mut self, note: i32) {
        let release_step = self.release_step;
        for voice in self.voices.iter_mut() {
            if voice.active && voice.note == note && voice.is_held() {
                voice.envelope_step = -release_step;
            }
        }
    }

    fn release_all(&mut self) {
        let release_step = self.release_step;
        for voice in self.voices.iter_mut() {
            if voice.active && voice.is_held() {
                voice.envelope_step = -release_step;
            }
        }
    }

    /// One message, decoded as juce::MidiMessage's predicates decode it.
    fn handle(&mut self, m: &MidiMessage) {
        let [d0, d1, d2] = [m.data[0], m.data[1], m.data[2]];
        let kind = d0 & 0xf0;

        if kind == 0x90 && d2 != 0 {
            self.start_slice(i32::from(d1), f32::from(d2) * (1.0f32 / 127.0));
        } else if kind == 0x80 || (kind == 0x90 && d2 == 0) {
            self.release_note(i32::from(d1));
        } else if m.is_sysex() {
            self.handle_trigger(m);
        } else if kind == 0xb0 && (d1 == 123 || d1 == 120) {
            self.release_all();
        }
    }

    fn render_segment(&mut self, out_l: &mut [f32], mut out_r: Option<&mut [f32]>) {
        let num_samples = out_l.len();
        if num_samples == 0 {
            return;
        }

        let sample_rate = self.sample_rate;

        // A trigger nothing has claimed for a moment was for a note that
        // never came; it must not wait for a later one.
        if self.any_pending {
            self.any_pending = false;
            let window = PAIRING_WINDOW_SECONDS * sample_rate;
            for trigger in self.pending.iter_mut() {
                if trigger.set {
                    trigger.age += num_samples as f64;
                    trigger.set = trigger.age < window;
                    self.any_pending = self.any_pending || trigger.set;
                }
            }
        }

        let Some(source) = self.source else { return };
        let frames = source.frames;
        if frames <= 0 || source.left.is_null() || source.right.is_null() {
            return;
        }
        // SAFETY: the host keeps `frames` samples alive at both pointers while
        // the loop is the slicer's (effects::LoopView).
        let (in_l, in_r) = unsafe {
            (
                std::slice::from_raw_parts(source.left, frames as usize),
                std::slice::from_raw_parts(source.right, frames as usize),
            )
        };

        let step = source.sample_rate / sample_rate * source.rate;
        let release_step = self.release_step;

        for voice in self.voices.iter_mut() {
            if !voice.active {
                continue;
            }

            let duration = if voice.duration > 0.0 { voice.duration } else { DEFAULT_EFFECT_SECONDS * sample_rate };

            for i in 0..num_samples {
                let progress = jmin(1.0, voice.elapsed / duration);
                let speed = speed_for(voice.mode, progress);
                let mv = step * speed * voice.tune_rate;

                // Fade out in time to reach silence at the slice's edge in
                // the direction of travel; a buzz only at its note's end; a
                // tape stop as it comes to rest.
                if voice.is_held() {
                    let fade_samples = 1.0 / jmax(1.0e-6, f64::from(release_step));
                    let mut fade = false;

                    if voice.mode == Mode::Buzz {
                        fade = voice.elapsed >= duration - fade_samples;
                    } else if mv > 0.0 {
                        fade = voice.position + mv * fade_samples >= voice.end;
                    } else if mv < 0.0 {
                        fade = voice.position + mv * fade_samples <= voice.start;
                    }

                    if voice.mode == Mode::TapeStop && progress >= 1.0 - 1.0e-3 {
                        fade = true;
                    }

                    if fade {
                        voice.envelope_step = -release_step;
                    }
                }

                voice.envelope += voice.envelope_step;

                if voice.envelope >= 1.0 {
                    voice.envelope = 1.0;
                    voice.envelope_step = 0.0;
                }

                let outside = voice.mode != Mode::Buzz && (voice.position >= voice.end || voice.position < voice.start);

                // A buzz is its slice's head over and over, `period` output
                // samples at a time, each restart faded in and out.
                let mut grain_gain = 1.0f32;
                let mut period = 0.0f64;

                if voice.mode == Mode::Buzz {
                    let to = jmax(1.0, voice.buzz_to);
                    let from = if voice.buzz_from > 0.0 { voice.buzz_from } else { to };
                    let rate = jlimit(1.0, 4000.0, from * (to / from).powf(progress));
                    period = sample_rate / rate;

                    let grain_fade = jmax(1.0, jmin(32.0, period / 4.0));
                    grain_gain =
                        (jmin(1.0, voice.cycle / grain_fade) * jmin(1.0, (period - voice.cycle) / grain_fade)) as f32;

                    // A restart longer than the slice runs out of slice.
                    if voice.position >= voice.end - 1.0 {
                        grain_gain = 0.0;
                    }
                }

                if voice.envelope <= 0.0 || outside || voice.position >= f64::from(frames - 1) || voice.position < 0.0 {
                    voice.active = false;
                    break;
                }

                let index = voice.position as i32 as usize;
                let fraction = (voice.position - index as f64) as f32;
                let gain = voice.envelope * voice.gain * fade_gain_for(voice.mode, progress) * grain_gain;

                let left = in_l[index] + (in_l[index + 1] - in_l[index]) * fraction;
                let right = in_r[index] + (in_r[index + 1] - in_r[index]) * fraction;

                if let Some(r) = out_r.as_deref_mut() {
                    out_l[i] += left * gain;
                    r[i] += right * gain;
                } else {
                    out_l[i] += 0.5 * (left + right) * gain;
                }

                voice.position += mv;
                voice.elapsed += 1.0;

                if voice.mode == Mode::Buzz {
                    voice.position = jmin(voice.position, jmax(voice.start, voice.end - 1.0));
                    voice.cycle += 1.0;

                    // Back to the head, keeping the fraction of a sample the
                    // period overshot by.
                    if voice.cycle >= period {
                        voice.cycle -= period;
                        voice.position = voice.start + voice.cycle * step * voice.tune_rate;
                    }
                }
            }
        }
    }

    fn render_span(&mut self, channels: &mut [&mut [f32]], from: usize, to: usize) {
        let (first, rest) = channels.split_at_mut(1);
        let right = rest.first_mut().map(|r| &mut r[from..to]);
        self.render_segment(&mut first[0][from..to], right);
    }
}

impl KernelEffect for BreakSlicer {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        self.attack_step = (1.0 / jmax(1.0, ATTACK_SECONDS * sample_rate)) as f32;
        self.release_step = (1.0 / jmax(1.0, RELEASE_SECONDS * sample_rate)) as f32;
    }

    fn set_loop(&mut self, source: Option<LoopView>) {
        // A different loop stops what was sounding: it was a slice of the
        // old one, whose audio may be freed once the host lets go of it.
        let same_audio = matches!((&self.source, &source), (Some(a), Some(b)) if a.audio == b.audio);
        if !same_audio {
            for voice in self.voices.iter_mut() {
                voice.active = false;
            }
        }
        self.source = source;
    }

    fn take_built(&mut self, built: &mut Built) {
        let Some(b) = built.downcast_mut::<BuiltLoop>() else { return };
        let Some(new) = b.held.as_deref() else { return };
        // Voices of other audio stop here, before the old loop (and the
        // audio it keeps lent) leaves with `built`.
        self.set_loop(Some(new.view));
        std::mem::swap(&mut self.held, &mut b.held);
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], _params: &[f32], ctx: &Context) {
        self.meter_count = 0;
        if channels.is_empty() {
            return;
        }
        for c in channels.iter_mut() {
            c.fill(0.0);
        }

        let Some(source) = self.source else { return };
        if source.audio.is_null() {
            return;
        }

        if ctx.all_notes_off {
            for voice in self.voices.iter_mut() {
                voice.active = false;
            }
        }

        // Up to each event, then the event, so a note lands on its own
        // sample. Only the first two channels are played into.
        let num_samples = channels[0].len();
        let played = jmin(channels.len(), 2);
        let channels = &mut channels[..played];
        let mut pos = 0usize;

        for message in ctx.midi {
            let at = jlimit(0, num_samples as i32, round_to_int(message.time * self.sample_rate)) as usize;
            if at > pos {
                self.render_span(channels, pos, at);
                pos = at;
            }
            self.handle(message);
        }

        if pos < num_samples {
            self.render_span(channels, pos, num_samples);
        }

        // The sounding slice for the editor: the one fading in or held.
        let mut slice = -1;
        let mut seconds = 0.0f64;
        for voice in self.voices.iter() {
            if voice.active && voice.envelope_step >= 0.0 {
                slice = voice.slice;
                seconds = voice.position / source.sample_rate;
            }
        }
        self.meters[METER_SLICE] = slice as f32;
        self.meters[METER_SECONDS] = seconds as f32;
        self.meter_count = 2;
    }

    fn meters(&self) -> &[f32] {
        &self.meters[..self.meter_count]
    }
}

/// A loop for the web page to start on, before it is handed a file: a
/// breakbeat made here (kick, snare, hats, a ghost note) at 170 bpm, one bar
/// at 48 kHz, cut on its sixteenths. Deterministic (a fixed seed).
pub struct BuiltInLoop {
    pub left: Vec<f32>,
    pub right: Vec<f32>,
    pub sample_rate: f64,
    pub slices: Vec<f64>,
}

pub fn built_in_loop() -> BuiltInLoop {
    let rate = 48000.0f64;
    let bpm = 170.0f64;
    let sixteenth = 60.0 / bpm / 4.0;
    let frames = (sixteenth * 16.0 * rate).round() as usize;
    let mut left = vec![0.0f32; frames];
    let mut right = vec![0.0f32; frames];
    let mut seed = 0x2468_ace1u32;
    let mut noise = move || {
        seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        ((seed >> 8) as f32 / (1u32 << 24) as f32) * 2.0 - 1.0
    };

    // (sixteenth, which, level): 0 kick, 1 snare, 2 closed hat. Something
    // starts on every sixteenth, so every slice sounds on its own.
    let hits: &[(usize, u8, f32)] = &[
        (0, 0, 1.0),
        (1, 2, 0.25),
        (2, 2, 0.5),
        (3, 2, 0.3),
        (4, 1, 0.9),
        (5, 2, 0.25),
        (6, 2, 0.4),
        (7, 1, 0.3),
        (8, 2, 0.5),
        (9, 2, 0.3),
        (10, 0, 0.9),
        (11, 2, 0.35),
        (12, 1, 0.9),
        (13, 2, 0.25),
        (14, 2, 0.5),
        (15, 1, 0.35),
    ];
    for &(at, which, level) in hits {
        let start = (at as f64 * sixteenth * rate).round() as usize;
        let length = ((if which == 2 { 0.05 } else { 0.25 }) * rate) as usize;
        let mut phase = 0.0f64;
        for i in 0..length.min(frames - start) {
            let t = i as f64 / rate;
            let (l, r) = match which {
                0 => {
                    // A sine falling from 150 Hz to 45 Hz, a click on top.
                    let hz = 45.0 + 105.0 * (-t * 30.0).exp();
                    phase += std::f64::consts::TAU * hz / rate;
                    let y = (phase.sin() * (-t * 9.0).exp()) as f32 + if i < 48 { 0.3 * noise() } else { 0.0 };
                    (y, y)
                }
                1 => {
                    // Noise and a 190 Hz body.
                    phase += std::f64::consts::TAU * 190.0 / rate;
                    let body = (phase.sin() * (-t * 25.0).exp()) as f32 * 0.5;
                    let env = (-t * 14.0).exp() as f32;
                    (body + noise() * env * 0.7, body + noise() * env * 0.7)
                }
                _ => {
                    // Noise, gone in a few tens of milliseconds.
                    let env = (-t * 90.0).exp() as f32;
                    (noise() * env * 0.5, noise() * env * 0.5)
                }
            };
            left[start + i] += l * level * 0.6;
            right[start + i] += r * level * 0.6;
        }
    }

    let slices = (0..16).map(|s| (s as f64 * sixteenth * rate).round()).collect();
    BuiltInLoop { left, right, sample_rate: rate, slices }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn view(l: &[f32], r: &[f32], rate: f64, slices: &[f64], speed: f64) -> LoopView {
        LoopView {
            left: l.as_ptr(),
            right: r.as_ptr(),
            audio: l.as_ptr().cast(),
            sample_rate: rate,
            frames: l.len() as i32,
            num_slices: slices.len() as i32,
            slices: slices.as_ptr(),
            rate: speed,
        }
    }

    fn play(s: &mut BreakSlicer, midi: &[MidiMessage], n: usize) -> (Vec<f32>, Vec<f32>) {
        let (mut l, mut r) = (vec![0.0; n], vec![0.0; n]);
        let ctx = Context { midi, ..Context::IDLE };
        s.process_with(&mut [&mut l, &mut r], &[], &ctx);
        (l, r)
    }

    fn trigger(mode: u8, note: u8, ms: i32, tune: i32) -> MidiMessage {
        let bytes = [
            0xf0,
            SYSEX_ID[0],
            SYSEX_ID[1],
            SYSEX_ID[2],
            mode,
            note,
            ((ms >> 14) & 127) as u8,
            ((ms >> 7) & 127) as u8,
            (ms & 127) as u8,
            (tune + 64) as u8,
            0xf7,
        ];
        MidiMessage::from_bytes(0.0, &bytes)
    }

    #[test]
    fn a_note_plays_its_slice_and_stops_at_the_next_cut() {
        let audio: Vec<f32> = (0..4800).map(|i| if i < 2400 { 0.5 } else { -0.5 }).collect();
        let slices = [0.0, 2400.0];
        let mut s = BreakSlicer::default();
        s.prepare(48000.0, 8192);
        s.set_loop(Some(view(&audio, &audio, 48000.0, &slices, 1.0)));
        let (l, _) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 36, 127])], 4800);
        assert!((l[1000] - 0.5).abs() < 1.0e-4);
        assert!(l[2400..].iter().all(|&x| x >= 0.0));
        assert_eq!(s.meters(), &[-1.0, 0.0][..]);
    }

    #[test]
    fn a_reverse_trigger_plays_the_slice_backwards() {
        let audio: Vec<f32> = (0..4800).map(|i| i as f32 / 4800.0).collect();
        let slices = [0.0, 2400.0];
        let mut s = BreakSlicer::default();
        s.prepare(48000.0, 8192);
        s.set_loop(Some(view(&audio, &audio, 48000.0, &slices, 1.0)));
        let (l, _) = play(&mut s, &[trigger(1, 36, 50, 0), MidiMessage::short(0.0, [0x90, 36, 127])], 1000);
        assert!(l[100] > l[500]);
    }

    #[test]
    fn a_new_loop_stops_what_plays_and_a_note_past_the_cuts_is_silent() {
        let audio = vec![0.5f32; 48000];
        let other = vec![0.25f32; 48000];
        let slices = [0.0];
        let mut s = BreakSlicer::default();
        s.prepare(48000.0, 512);
        s.set_loop(Some(view(&audio, &audio, 48000.0, &slices, 1.0)));
        let (l, _) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 36, 127])], 512);
        assert!(l[511] != 0.0);
        assert_eq!(s.meters()[METER_SLICE], 0.0);
        s.set_loop(Some(view(&other, &other, 48000.0, &slices, 1.0)));
        let (l, _) = play(&mut s, &[], 512);
        assert!(l.iter().all(|&x| x == 0.0));
        let (l, _) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 37, 127])], 512);
        assert!(l.iter().all(|&x| x == 0.0));
    }

    // A loop a fake host lends, by path; how many lends were given back.
    struct Library {
        path: &'static str,
        left: Vec<f32>,
        right: Vec<f32>,
        released: std::sync::atomic::AtomicUsize,
    }

    unsafe extern "C" fn lend(context: *mut std::ffi::c_void, path: *const std::ffi::c_char, out: *mut hosted::CarveLentAudio) -> *mut std::ffi::c_void {
        let library = unsafe { &*context.cast::<Library>() };
        if unsafe { std::ffi::CStr::from_ptr(path) }.to_str().unwrap() != library.path {
            return std::ptr::null_mut();
        }
        unsafe {
            *out = hosted::CarveLentAudio {
                left: library.left.as_ptr(),
                right: library.right.as_ptr(),
                audio: library.left.as_ptr().cast(),
                sample_rate: 32000.0,
                frames: library.left.len() as i32,
            };
        }
        (&library.released as *const std::sync::atomic::AtomicUsize).cast_mut().cast()
    }

    unsafe extern "C" fn release(handle: *mut std::ffi::c_void) {
        unsafe { &*handle.cast::<std::sync::atomic::AtomicUsize>() }.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
    }

    #[test]
    fn a_native_patch_plays_the_lent_loop_cut_and_repitched_as_the_host_did_and_gives_it_back() {
        use std::sync::atomic::Ordering;
        let library = Library {
            path: "/amen.wav",
            left: (0..40000).map(|i| ((i as f32) * 0.013).sin() * 0.6).collect(),
            right: (0..40000).map(|i| ((i as f32) * 0.007).cos() * 0.5).collect(),
            released: Default::default(),
        };
        let mut host = hosted::lending_host((&library as *const Library).cast_mut().cast(), None, None, release);
        host.lend_loop = Some(lend);
        let x = |v: f64| serde_json::json!(format!("{v:?}"));
        let patch = |path: &str, slices: &[f64], beats: f64, bpm: f64| {
            serde_json::json!({ "path": path, "modified": "7", "slices": slices.iter().map(|&s| x(s)).collect::<Vec<_>>(),
                                "beats": x(beats), "bpm": x(bpm) })
        };
        let first = patch("/amen.wav", &[0.0, 0.25, 0.5, 2.0], 4.0, 140.0);
        assert!(build(&first, Some(&first), 48000.0, Some(&host)).unwrap().is_none(), "nothing new");

        // As setBreakSource makes its Program: cuts in the file's frames,
        // clipped to its length; the rate to last four beats at 140 bpm.
        let length = 40000.0f64;
        let cuts = [0.0, 0.25 * 32000.0, 0.5 * 32000.0, length];
        let rate = jlimit(0.125, 8.0, (length / 32000.0) / (4.0 * 60.0 / 140.0));
        let mut reference = BreakSlicer::default();
        reference.prepare(48000.0, 4096);
        reference.set_loop(Some(view(&library.left, &library.right, 32000.0, &cuts, rate)));
        let mut native = BreakSlicer::default();
        native.prepare(48000.0, 4096);
        let mut built = build(&first, None, 48000.0, Some(&host)).unwrap().unwrap();
        native.take_built(&mut built);
        drop(built);
        assert_eq!(library.released.load(Ordering::SeqCst), 0, "the loop taken keeps it lent");
        let notes = [MidiMessage::short(0.0, [0x90, 37, 120])];
        let played = play(&mut native, &notes, 2048);
        assert!(played.0.iter().any(|v| v.abs() > 0.1), "it sounds");
        assert_eq!(played, play(&mut reference, &notes, 2048));
        assert_eq!(native.meters(), reference.meters());

        // A rate within 1e-12 of the last: nothing handed over.
        let nudged = patch("/amen.wav", &[0.0, 0.25, 0.5, 2.0], 4.0, 140.0 * (1.0 + 1.0e-15));
        assert!(build(&nudged, Some(&first), 48000.0, Some(&host)).unwrap().is_none());
        assert_eq!(library.released.load(Ordering::SeqCst), 1, "what it looked at, given back");

        // Other cuts of the same audio: the slice sounding plays on, and
        // the old loop goes back off the audio thread.
        let moved = patch("/amen.wav", &[0.0, 0.3], 0.0, 0.0);
        let mut built = build(&moved, Some(&first), 48000.0, Some(&host)).unwrap().unwrap();
        native.take_built(&mut built);
        reference.set_loop(Some(view(&library.left, &library.right, 32000.0, &[0.0, 0.3 * 32000.0], 1.0)));
        assert_eq!(library.released.load(Ordering::SeqCst), 1, "not on the audio thread");
        drop(built);
        assert_eq!(library.released.load(Ordering::SeqCst), 2);
        let played = play(&mut native, &[], 2048);
        assert!(played.0.iter().any(|v| v.abs() > 0.1), "it plays on");
        assert_eq!(played, play(&mut reference, &[], 2048));

        // A file there is nothing to lend for: what sounds stops.
        let gone = patch("/missing.wav", &[0.0], 0.0, 0.0);
        let mut built = build(&gone, Some(&moved), 48000.0, Some(&host)).unwrap().unwrap();
        native.take_built(&mut built);
        drop(built);
        assert_eq!(library.released.load(Ordering::SeqCst), 3);
        let played = play(&mut native, &[MidiMessage::short(0.0, [0x90, 36, 120])], 512);
        assert!(played.0.iter().all(|&v| v == 0.0));
    }

    #[test]
    fn the_built_in_loop_has_sixteen_cuts_and_sound() {
        let b = built_in_loop();
        assert_eq!(b.slices.len(), 16);
        assert!(b.left.iter().any(|&x| x.abs() > 0.1));
        assert!(b.slices.windows(2).all(|w| w[0] < w[1]));
    }
}
