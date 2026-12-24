//! The UTAU help page's singer: one recording of a voicebank sung as a note,
//! and the notes put together into a phrase. The page reads the voicebank
//! (www/help/utau/voicebank.js), from the visitor's own disk; what is here
//! takes the samples and never sees a file.
//!
//! A note is the app's: `Line` is src/voice/SungPitch.h and `sing` is
//! renderNote in src/voice/VoiceSynth.cpp, ported line for line (without the
//! pitch drawn by hand, which the page has no way to draw), on the vocoder
//! the app uses (carve_core::world). The phrase is played by carve-core's own
//! UTAU instrument, so its joins are the app's.

use std::cell::RefCell;
use std::f64::consts::{PI, TAU};

use carve_core::effects::{Context, KernelEffect, SnippetView};
use carve_core::instruments::utau::{Utau, create_trigger};
use carve_core::world::{self, Analysis, Reading};
use serde_json::Value;

const FRAME_MS: f64 = 5.0;
const READING: Reading = Reading { f0_floor: 70.0, f0_ceil: 1100.0, frame_period_ms: FRAME_MS };

const VIBRATO_DELAY_MS: f64 = 180.0;
const VIBRATO_GROW_MS: f64 = 250.0;
const VIBRATO_HANDOVER_MS: f64 = 80.0;
const DOWNWARD_GLIDE_SHARE: f64 = 0.9;
const DOWNWARD_OVERSHOOT_SHARE: f64 = 0.4;
const OVERSHOOT_SHARE: f64 = 0.14;
const PREPARATION_SHARE: f64 = 0.05;
const PREPARATION_MS: f64 = 80.0;
const SCOOP_MS: f64 = 80.0;
const SCOOP_MAX_SEMITONES: f64 = 1.2;
const ORNAMENT_MIN_LENGTH_MS: f64 = 300.0;

const NORMALIZE_TARGET_DB: f64 = -16.0;
const NORMALIZE_MAX_BOOST_DB: f64 = 18.0;
const NORMALIZE_MAX_CUT_DB: f64 = 12.0;

fn midi_for_hz(hz: f64) -> f64 {
    69.0 + 12.0 * (hz / 440.0).log2()
}

fn hz_for_midi(note: f64) -> f64 {
    440.0 * 2f64.powf((note - 69.0) / 12.0)
}

/// sung::Shape. SungPitch.h has the reasons for the numbers.
#[derive(Clone, Default)]
struct Shape {
    midi: f64,
    from_midi: Option<f64>,
    glide_ms: f64,
    vibrato: f64,
    vibrato_hz: f64,
    overshoot: f64,
    scoop: f64,
    length_ms: f64,
    before_midi: Option<f64>,
    after_midi: Option<f64>,
    handover_ms: Option<f64>,
}

impl Shape {
    fn glide(&self) -> f64 {
        let glide = self.glide_ms.clamp(0.0, 200.0);
        if self.from_midi.is_some_and(|from| self.midi < from) { glide * DOWNWARD_GLIDE_SHARE } else { glide }
    }

    fn prepares(&self) -> bool {
        self.from_midi.is_some_and(|from| self.midi > from) && self.overshoot > 0.0
    }

    fn lead(&self) -> f64 {
        self.glide() + if self.prepares() { PREPARATION_MS } else { 0.0 }
    }

    fn scoop_depth(&self) -> f64 {
        let amount = self.scoop.clamp(0.0, 100.0) / 100.0;
        if amount <= 0.0
            || self.length_ms < ORNAMENT_MIN_LENGTH_MS
            || self.before_midi.is_none_or(|before| self.midi <= before)
            || self.after_midi.is_some_and(|after| after > self.midi)
        {
            return 0.0;
        }
        let depth = amount * SCOOP_MAX_SEMITONES;
        self.from_midi.map_or(depth, |from| depth.min((self.midi - from) * 0.5))
    }

    fn overshoot_at(&self, ms: f64) -> f64 {
        let amount = self.overshoot.clamp(0.0, 100.0) / 100.0;
        let Some(from) = self.from_midi.filter(|_| amount > 0.0) else { return 0.0 };
        let leap = self.midi - from;
        let share = if leap < 0.0 {
            DOWNWARD_OVERSHOOT_SHARE
        } else {
            1.0 - self.scoop.clamp(0.0, 100.0) / 100.0 * if self.scoop_depth() > 0.0 { 1.0 } else { 0.0 }
        };
        let size = (leap.abs() * OVERSHOOT_SHARE * amount).min(1.0) * share;
        let length = 2.0 * (self.glide() + 25.0);
        if size <= 0.0 || ms <= 0.0 || ms >= length {
            return 0.0;
        }
        let bump = (PI * ms / length).sin();
        (if leap > 0.0 { size } else { -size }) * bump * bump
    }

    fn preparation_at(&self, ms: f64) -> f64 {
        let Some(note_before) = self.from_midi.filter(|_| self.prepares()) else { return 0.0 };
        let amount = self.overshoot.clamp(0.0, 100.0) / 100.0;
        let size = ((self.midi - note_before) * PREPARATION_SHARE * amount).min(0.6);
        let glide = self.glide();
        let (from, to) = (-glide - PREPARATION_MS, -glide + 20.0);
        if ms <= from || ms >= to {
            return 0.0;
        }
        let bump = (PI * (ms - from) / (to - from)).sin();
        -size * bump * bump
    }

    fn scoop_at(&self, ms: f64) -> f64 {
        let depth = self.scoop_depth();
        if depth <= 0.0 {
            return 0.0;
        }
        if self.from_midi.is_none() {
            let u = ((ms + 20.0) / SCOOP_MS).clamp(0.0, 1.0);
            return -depth * (1.0 - u) * (1.0 - u);
        }
        let glide = self.glide();
        let u = ((ms + glide) / (glide + SCOOP_MS)).clamp(0.0, 1.0);
        -depth * (PI * u).sin()
    }

    fn glided_at(&self, ms: f64) -> f64 {
        let mut line = self.midi;
        if let Some(from) = self.from_midi {
            let glide = self.glide();
            let a = if glide <= 0.0 {
                if ms >= 0.0 { 1.0 } else { 0.0 }
            } else {
                ((ms + glide) / (2.0 * glide)).clamp(0.0, 1.0)
            };
            let eased = 0.5 - 0.5 * (PI * a).cos();
            line = from + (self.midi - from) * eased;
        }
        line + self.preparation_at(ms) + self.overshoot_at(ms) + self.scoop_at(ms)
    }

    fn vibrato_at(&self, ms: f64) -> f64 {
        let mut depth = self.vibrato.clamp(0.0, 100.0) * 0.005;
        let held = ms - VIBRATO_DELAY_MS;
        if depth <= 0.0 || held <= 0.0 {
            return 0.0;
        }

        let mut hz = self.vibrato_hz.clamp(3.0, 8.0);
        let above = self.midi - 65.0;
        depth *= (1.0 - 0.01 * above).clamp(0.8, 1.2);
        hz *= (1.0 + 0.004 * above).clamp(0.92, 1.08);

        if self.length_ms > 0.0 {
            let seconds = self.length_ms / 1000.0;
            depth *= (1.1 - 0.1 * seconds).clamp(0.85, 1.1);
            hz *= (1.03 - 0.03 * seconds).clamp(0.94, 1.03);
        }

        const QUICKEN_MS: f64 = 400.0;
        const QUICKEN_SHARE: f64 = 0.12;
        let end_held = if self.length_ms > 0.0 { self.length_ms - VIBRATO_DELAY_MS } else { -1.0 };
        let cycles_at = |h: f64, rate: f64| {
            let mut extra = 0.0;
            if end_held > 0.0 {
                let from = end_held - QUICKEN_MS;
                if h > from {
                    let inside = h.min(end_held) - from;
                    extra = QUICKEN_SHARE * (inside * inside / (2.0 * QUICKEN_MS) + (h - end_held).max(0.0));
                }
            }
            rate * (h + extra) / 1000.0
        };

        if let Some(handover) = self.handover_ms {
            if self.after_midi.is_some_and(|after| after > self.midi) {
                let at_handover = cycles_at(handover - VIBRATO_DELAY_MS, hz);
                let whole = at_handover.round();
                if at_handover > 1.0 && whole >= 1.0 {
                    hz *= (whole / at_handover).clamp(0.85, 1.15);
                }
            }
            depth *= ((handover - ms) / VIBRATO_HANDOVER_MS).clamp(0.0, 1.0);
        }

        let grown = (held / VIBRATO_GROW_MS).min(1.0);
        depth * grown * (TAU * cycles_at(held, hz)).sin()
    }

    fn at(&self, ms: f64) -> f64 {
        self.glided_at(ms) + self.vibrato_at(ms)
    }
}

fn snapped(midi: f64, snap: f64) -> f64 {
    midi + (midi.round() - midi) * (snap.clamp(0.0, 100.0) / 100.0)
}

/// The pitch a note is sung at, over to the next note's where that one's
/// glide begins. Times are ms from the note's start.
struct Line {
    note: Shape,
    next: Option<(Shape, f64)>,
}

impl Line {
    fn at(&self, ms: f64) -> f64 {
        match &self.next {
            Some((next, start)) if ms >= start - next.lead() => next.at(ms - start),
            _ => self.note.at(ms),
        }
    }
}

/// The page's request, read: a number it must have, or one that may be null.
struct Request<'a>(&'a Value);

impl Request<'_> {
    fn maybe(&self, key: &str) -> Option<f64> {
        self.0[key].as_f64()
    }

    fn number(&self, key: &str) -> Result<f64, String> {
        self.maybe(key).filter(|v| v.is_finite()).ok_or_else(|| format!("no {key}"))
    }

    // Through Hz and back, as the app's request goes: the last bit of the
    // pitch is then the app's too.
    fn pitch(&self, key: &str) -> Option<f64> {
        self.maybe(key).map(|midi| midi_for_hz(hz_for_midi(midi)))
    }

    fn line(&self) -> Result<Line, String> {
        let mut note = Shape {
            midi: self.pitch("midi").ok_or("no midi")?,
            from_midi: self.pitch("fromMidi"),
            glide_ms: self.number("portamento")?,
            vibrato: self.number("vibrato")?,
            vibrato_hz: self.number("vibratoRate")?,
            overshoot: self.number("overshoot")?,
            scoop: self.number("scoop")?,
            length_ms: self.number("noteLengthMs")?,
            before_midi: self.maybe("beforeMidi"),
            after_midi: self.maybe("afterMidi"),
            handover_ms: None,
        };
        let next = match self.pitch("nextMidi") {
            None => None,
            Some(midi) => {
                let next = Shape {
                    midi,
                    from_midi: Some(note.midi),
                    glide_ms: note.glide_ms,
                    vibrato_hz: 5.5,
                    overshoot: note.overshoot,
                    before_midi: Some(note.midi),
                    ..Shape::default()
                };
                let start = self.number("nextStartMs")?;
                note.handover_ms = Some(start - next.lead());
                Some((next, start))
            }
        };
        Ok(Line { note, next })
    }
}

/// A stretch of a recording, taken apart.
pub struct Recording {
    analysis: Analysis,
    fs: f64,
    samples: usize,
}

impl Recording {
    pub fn new(x: &[f64], fs: f64) -> Result<Self, String> {
        if !(8000.0..=192_000.0).contains(&fs) {
            return Err(format!("cannot sing from a recording at {fs} Hz"));
        }
        if (x.len() as f64) < fs * 3.0 * FRAME_MS / 1000.0 {
            return Err("the recording's region is too short".into());
        }
        Ok(Recording { analysis: world::analyse(x, fs, READING)?, fs, samples: x.len() })
    }

    fn median_hz(&self) -> f64 {
        let mut voiced: Vec<f64> = self.analysis.f0.iter().copied().filter(|hz| *hz > 0.0).collect();
        voiced.sort_by(f64::total_cmp);
        voiced.get(voiced.len() / 2).copied().unwrap_or(0.0)
    }
}

/// One frame's row, read between frames.
fn row_at(rows: &[f32], bins: usize, last: usize, frame: f64, out: &mut Vec<f64>) {
    let i0 = (frame.floor() as usize).min(last);
    let i1 = (i0 + 1).min(last);
    let a = (frame - i0 as f64).clamp(0.0, 1.0);
    out.clear();
    out.extend((0..bins).map(|b| f64::from(rows[i0 * bins + b]) * (1.0 - a) + f64::from(rows[i1 * bins + b]) * a));
}

/// Gender: the row read at `ratio` times each bin's frequency.
fn warp(row: &mut [f64], source: &mut Vec<f64>, ratio: f64, above_the_top: f64) {
    source.clear();
    source.extend_from_slice(row);
    for (b, v) in row.iter_mut().enumerate() {
        let at = b as f64 * ratio;
        let i = at as usize;
        *v = if i + 1 >= source.len() {
            source[source.len() - 1] * above_the_top
        } else {
            source[i] + (source[i + 1] - source[i]) * (at - i as f64)
        };
    }
}

fn to_samples(ms: f64, fs: f64) -> usize {
    (ms * 0.001 * fs).round().max(0.0) as usize
}

/// The level of the loudest `window` samples of `y`.
fn loudest(y: &[f64], window: usize) -> f64 {
    let (mut sum, mut loudest) = (0.0f64, 0.0f64);
    for i in 0..y.len() {
        sum += y[i] * y[i];
        if i >= window {
            sum -= y[i - window] * y[i - window];
        }
        if i + 1 >= window {
            loudest = loudest.max(sum / window as f64);
        }
    }
    loudest.max(0.0).sqrt()
}

/// renderNote, from the recording's analysis on: the region the page cut out
/// already starts where a shortened preutterance enters it.
pub fn sing(recording: &Recording, request: &Value) -> Result<Vec<f32>, String> {
    let r = Request(request);
    let (analysis, fs) = (&recording.analysis, recording.fs);
    let stretch = r.number("stretch")?.clamp(0.25, 4.0);
    let consonant_ms = r.number("consonantMs")?;
    let consonant_out_ms = consonant_ms * stretch;
    let length_ms = r.number("lengthMs")?.clamp(10.0, 30_000.0);
    let source_ms = 1000.0 * recording.samples as f64 / fs;
    let vowel_source_ms = (source_ms - consonant_ms).max(FRAME_MS);

    let source_time = |out_ms: f64| {
        if out_ms <= consonant_out_ms {
            return out_ms / stretch;
        }
        let vowel_out_ms = (length_ms - consonant_out_ms).max(FRAME_MS);
        let into = out_ms - consonant_out_ms;
        if vowel_out_ms <= vowel_source_ms {
            consonant_ms + into
        } else {
            consonant_ms + into * vowel_source_ms / vowel_out_ms
        }
    };

    let line = r.line()?;
    let preutter_ms = r.number("preutterMs")?;
    let note_start_ms = preutter_ms - r.number("anchorMs")?;
    let snap = r.number("snap")?;

    let bins = analysis.bins();
    let last = analysis.f0.len().checked_sub(1).ok_or("nothing in the recording")?;
    let out_frames = ((length_ms / FRAME_MS).ceil() as usize + 1).max(2);

    let formant_ratio = 2f64.powf(r.number("gender")? / 100.0 * 0.6);
    let breath_factor = 2f64.powf((r.number("breath")? - 50.0) / 25.0);
    let tilt_db = r.number("brightness")? / 100.0 * 6.0;
    let modulation = (r.number("modulation")? / 100.0).clamp(0.0, 1.0);
    let median_hz = if modulation > 0.0 { recording.median_hz() } else { 0.0 };
    let warps = (formant_ratio - 1.0).abs() > 1.0e-9;
    let breathes = (breath_factor - 1.0).abs() > 1.0e-9;

    let mut tilt = Vec::new();
    if tilt_db.abs() > 1.0e-9 {
        tilt.extend((0..bins).map(|b| {
            let hz = (b.max(1) as f64 * fs / analysis.fft_size as f64).max(100.0);
            10f64.powf(tilt_db * (hz / 1000.0).log2() / 10.0)
        }));
    }

    let mut f0 = Vec::with_capacity(out_frames);
    let mut spectrum = Vec::with_capacity(out_frames * bins);
    let mut aperiodicity = Vec::with_capacity(out_frames * bins);
    let (mut sp, mut ap, mut scratch) = (Vec::new(), Vec::new(), Vec::new());

    for k in 0..out_frames {
        let out_ms = k as f64 * FRAME_MS;
        let frame = (source_time(out_ms) / FRAME_MS).clamp(0.0, last as f64);
        row_at(&analysis.spectrum, bins, last, frame, &mut sp);
        row_at(&analysis.aperiodicity, bins, last, frame, &mut ap);

        if warps {
            warp(&mut sp, &mut scratch, formant_ratio, 1.0e-3);
            warp(&mut ap, &mut scratch, formant_ratio, 1.0);
        }
        for (v, t) in sp.iter_mut().zip(&tilt) {
            *v *= t;
        }
        if breathes {
            for v in &mut ap {
                *v = (*v * breath_factor).clamp(0.001, 0.999999);
            }
        }

        let source_hz = analysis.f0[(frame.round() as usize).min(last)];
        let mut hz = if source_hz > 0.0 { hz_for_midi(line.at(out_ms - note_start_ms)) } else { 0.0 };
        if hz > 0.0 && median_hz > 0.0 {
            hz *= (source_hz / median_hz).powf(modulation);
        }
        if hz > 0.0 && snap > 0.0 {
            hz = hz_for_midi(snapped(midi_for_hz(hz), snap));
        }

        f0.push(hz);
        spectrum.extend_from_slice(&sp);
        aperiodicity.extend_from_slice(&ap);
    }

    let out_samples = ((out_frames - 1) as f64 * FRAME_MS * 0.001 * fs).floor() as usize + 1;
    let y = world::synthesise(&f0, &spectrum, &aperiodicity, analysis.fft_size, FRAME_MS, fs, out_samples)?;

    // Its level evened out: the note's own sound by itself, what comes before
    // its preutterance point by the whole (VoiceSynth.cpp has the reasons).
    let wanted = to_samples(length_ms, fs).max(1);
    let length = out_samples.min(wanted);
    let normalize = r.number("normalize")?;
    // The app's gain is a float.
    let gain = f64::from(r.number("gain")? as f32);
    let (mut head_gain, mut own_gain) = (gain, gain);
    let (mut ramp_from, mut ramp_to) = (0, 0);

    if normalize > 0.0 {
        let window = to_samples(50.0, fs).min(length).max(1);
        let gain_for = |level: f64| {
            if level <= 1.0e-6 {
                return 1.0;
            }
            let db = (NORMALIZE_TARGET_DB - (20.0 * level.log10()).max(-100.0)) * normalize / 100.0;
            10f64.powf(db.clamp(-NORMALIZE_MAX_CUT_DB, NORMALIZE_MAX_BOOST_DB) * 0.05)
        };
        let own_from = to_samples(preutter_ms, fs).min(length);
        head_gain *= gain_for(loudest(&y[..length], window));
        own_gain = if length - own_from >= window { gain * gain_for(loudest(&y[own_from..length], window)) } else { head_gain };
        ramp_to = own_from;
        ramp_from = own_from.saturating_sub(to_samples(40.0, fs));
    }

    let mut out = vec![0.0f32; wanted];
    for i in 0..length {
        let a = if i >= ramp_to {
            1.0
        } else if i < ramp_from {
            0.0
        } else {
            (i - ramp_from) as f64 / (ramp_to - ramp_from).max(1) as f64
        };
        out[i] = (y[i] * (head_gain + (own_gain - head_gain) * a)) as f32;
    }

    let fade_in = to_samples(r.number("fadeInMs")?, fs).min(wanted);
    let fade_out = to_samples(r.number("fadeOutMs")?, fs).min(wanted);
    for (i, v) in out.iter_mut().take(fade_in).enumerate() {
        *v *= i as f32 / fade_in as f32;
    }
    for (i, v) in out.iter_mut().rev().take(fade_out).enumerate() {
        *v *= i as f32 / fade_out as f32;
    }
    Ok(out)
}

/// A note's sound and when it starts in the phrase.
pub struct Placed {
    pub audio: Vec<f32>,
    pub fs: f64,
    pub start_sec: f64,
}

/// The phrase, played by the app's UTAU instrument, `gain` its Gain knob.
pub fn play(notes: &[Placed], fs: f64, seconds: f64, gain: f32) -> Vec<f32> {
    const BLOCK: usize = 512;
    let views: Vec<SnippetView> = notes
        .iter()
        .enumerate()
        .map(|(id, n)| SnippetView {
            audio: n.audio.as_ptr(),
            frames: n.audio.len() as i32,
            id: id as i32,
            sample_rate: n.fs,
            hz: 0.0,
            handle: n.audio.as_ptr().cast(),
        })
        .collect();

    let mut singer = Utau::default();
    singer.prepare(fs, BLOCK);

    let mut out = vec![0.0f32; (seconds.clamp(0.0, 120.0) * fs) as usize];
    let mut right = [0.0f32; BLOCK];
    for (k, block) in out.chunks_mut(BLOCK).enumerate() {
        let from = (k * BLOCK) as f64 / fs;
        let to = ((k + 1) * BLOCK) as f64 / fs;
        let mut midi: Vec<_> = notes
            .iter()
            .enumerate()
            .filter(|(_, n)| (from..to).contains(&n.start_sec))
            .map(|(id, n)| (n.start_sec - from, id as i32))
            .collect();
        midi.sort_by(|a, b| a.0.total_cmp(&b.0));
        let triggers: Vec<_> = midi.iter().map(|&(time, id)| create_trigger(time, id, 0.0)).collect();
        // Handed over a block at a time, as the host does: it forgets them after.
        let named: Vec<SnippetView> = midi.iter().map(|&(_, id)| views[id as usize]).collect();
        singer.set_snippets(&named, None);
        let n = block.len();
        let context = Context { midi: &triggers, inputs: &[gain], ..Context::IDLE };
        singer.process_with(&mut [block, &mut right[..n]], &[], &context);
    }
    out
}

//==============================================================================
// The C interface www/help/utau/ calls. Errors go to cw_error_*.

thread_local! {
    static OUT: RefCell<Vec<f32>> = const { RefCell::new(Vec::new()) };
    static PHRASE: RefCell<Vec<Placed>> = const { RefCell::new(Vec::new()) };
}

fn give(result: Result<Vec<f32>, String>) -> i32 {
    match result {
        Ok(audio) => OUT.with_borrow_mut(|o| {
            *o = audio;
            o.len() as i32
        }),
        Err(e) => {
            crate::fail(e);
            -1
        }
    }
}

/// What the last call that gave a length left.
#[unsafe(no_mangle)]
pub extern "C" fn cu_output() -> *const f32 {
    OUT.with_borrow(|o| o.as_ptr())
}

/// `n` mono samples of a recording taken apart, or null.
#[unsafe(no_mangle)]
pub extern "C" fn cu_analyse(x: *const f64, n: usize, fs: f64) -> *mut Recording {
    // SAFETY: the page passes `n` doubles at `x`.
    let x = if x.is_null() { &[] } else { unsafe { std::slice::from_raw_parts(x, n) } };
    match Recording::new(x, fs) {
        Ok(r) => Box::into_raw(Box::new(r)),
        Err(e) => {
            crate::fail(e);
            std::ptr::null_mut()
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_free(r: *mut Recording) {
    if !r.is_null() {
        // SAFETY: from cu_analyse, given back once.
        drop(unsafe { Box::from_raw(r) });
    }
}

/// The note a JSON request asks for, sung: its length in samples, at the
/// recording's rate, or -1.
#[unsafe(no_mangle)]
pub extern "C" fn cu_sing(r: *const Recording, request: *const u8, len: usize) -> i32 {
    // SAFETY: from cu_analyse, not yet freed.
    let Some(r) = (unsafe { r.as_ref() }) else { return -1 };
    give(crate::json(request, len).and_then(|request| sing(r, &request)))
}

/// The line a request's note is sung on, as MIDI notes, for drawing: `count`
/// of them from `from_ms` (from the note's start), `step_ms` apart.
#[unsafe(no_mangle)]
pub extern "C" fn cu_line(request: *const u8, len: usize, from_ms: f64, step_ms: f64, count: usize) -> i32 {
    give(crate::json(request, len).and_then(|request| {
        let r = Request(&request);
        let (line, snap) = (r.line()?, r.number("snap")?);
        Ok((0..count).map(|i| snapped(line.at(from_ms + i as f64 * step_ms), snap) as f32).collect())
    }))
}

/// A phrase: cu_phrase_clear, cu_phrase_add for each note's sound, and
/// cu_phrase_play for the whole.
#[unsafe(no_mangle)]
pub extern "C" fn cu_phrase_clear() {
    PHRASE.with_borrow_mut(Vec::clear);
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_phrase_add(audio: *const f32, n: usize, fs: f64, start_sec: f64) {
    if !audio.is_null() {
        // SAFETY: the page passes `n` floats at `audio`.
        let audio = unsafe { std::slice::from_raw_parts(audio, n) }.to_vec();
        PHRASE.with_borrow_mut(|p| p.push(Placed { audio, fs, start_sec }));
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_phrase_play(fs: f64, seconds: f64, gain: f32) -> i32 {
    give(Ok(PHRASE.with_borrow(|p| play(p, fs, seconds, gain))))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    const FS: f64 = 44100.0;

    fn recording() -> Recording {
        let x: Vec<f64> = (0..(0.6 * FS) as usize)
            .map(|n| {
                let t = n as f64 / FS;
                (1..=8).map(|h| (TAU * 220.0 * f64::from(h) * t).sin() / f64::from(h)).sum::<f64>() * 0.05
            })
            .collect();
        Recording::new(&x, FS).unwrap()
    }

    fn request() -> Value {
        json!({ "stretch": 1, "consonantMs": 60, "lengthMs": 700, "preutterMs": 40, "anchorMs": 0,
                "fadeInMs": 5, "fadeOutMs": 30, "gain": 1, "midi": 64, "noteLengthMs": 660,
                "portamento": 40, "vibrato": 0, "vibratoRate": 5.5, "overshoot": 0, "scoop": 0, "snap": 0,
                "gender": 0, "breath": 50, "brightness": 0, "modulation": 0, "normalize": 100 })
    }

    #[test]
    fn a_note_is_as_long_as_asked_at_its_pitch_and_level() {
        let y = sing(&recording(), &request()).unwrap();
        assert_eq!(y.len(), 30870);
        let wide: Vec<f64> = y.iter().map(|v| f64::from(*v)).collect();
        let f0 = world::pitch(&wide, FS, READING).unwrap();
        assert!((f0[f0.len() / 2] - 329.6).abs() < 1.0, "{}", f0[f0.len() / 2]);
        let db = 20.0 * loudest(&wide, 2205).log10();
        assert!((db - NORMALIZE_TARGET_DB).abs() < 0.5, "{db}");
    }

    #[test]
    fn a_request_without_a_number_says_which() {
        let mut r = request();
        r["gender"] = Value::Null;
        assert_eq!(sing(&recording(), &r).unwrap_err(), "no gender");
    }

    #[test]
    fn the_line_hands_over_to_the_next_note() {
        let mut r = request();
        r["nextMidi"] = json!(67);
        r["nextStartMs"] = json!(660);
        let line = Request(&r).line().unwrap();
        assert!((line.at(300.0) - 64.0).abs() < 1.0e-6);
        assert!((line.at(660.0) - 65.5).abs() < 1.0e-6);
        assert!((line.at(720.0) - 67.0).abs() < 1.0e-6);
        assert!((snapped(65.4, 100.0) - 65.0).abs() < 1.0e-9);
    }

    #[test]
    fn a_phrase_has_its_notes_where_they_were_placed() {
        let audio = sing(&recording(), &request()).unwrap();
        let notes = [Placed { audio: audio.clone(), fs: FS, start_sec: 0.1 }, Placed { audio, fs: FS, start_sec: 1.0 }];
        let y = play(&notes, FS, 2.0, 1.0);
        let loud = |from: f64, to: f64| y[(from * FS) as usize..(to * FS) as usize].iter().any(|v| v.abs() > 0.02);
        assert_eq!(y.len(), 88200);
        assert!(!loud(0.0, 0.099) && loud(0.2, 0.7) && !loud(0.82, 0.99) && loud(1.1, 1.6) && !loud(1.75, 2.0));
    }
}
