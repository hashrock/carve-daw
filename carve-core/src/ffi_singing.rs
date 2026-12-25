//! A C interface to what the singers share (singing/), for carve-daw's
//! src/voice. Declared in include/carve_singing.h; keep the two in step.
//! Every function catches panics, and then answers as for nothing.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::{c_char, c_int};
use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::ffi_util::{fill, guard, text};
use crate::singing::english::{self, Share};
use crate::singing::pitch::{self, Line, Shape};
use crate::singing::utau::{self, Recording, Request};

/// Text, by where it is and how long.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveText {
    pub text: *const c_char,
    pub len: usize,
}

impl CarveText {
    /// # Safety
    /// It is as its maker says, for as long as what is returned.
    pub(crate) unsafe fn read<'a>(self) -> std::borrow::Cow<'a, str> {
        unsafe { text(self.text, self.len) }
    }
}

fn caught<T: Default>(f: impl FnOnce() -> T) -> T {
    catch_unwind(AssertUnwindSafe(f)).unwrap_or_default()
}

/// The pronouncing dictionary, kept where it is: it lives as long as the
/// process. The first one handed in stays.
#[unsafe(no_mangle)]
pub extern "C" fn carve_english_set_dictionary(dictionary: CarveText) {
    caught(|| {
        // SAFETY: the caller promises it is never freed.
        let bytes = unsafe { std::slice::from_raw_parts(dictionary.text.cast::<u8>(), dictionary.len) };
        if let Ok(text) = std::str::from_utf8(bytes) {
            english::set_dictionary(text);
        }
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_english_has_dictionary() -> bool {
    english::has_dictionary()
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_english_is_vowel(symbol: CarveText) -> bool {
    // SAFETY: as CarveText says.
    caught(|| english::is_vowel(&unsafe { symbol.read() }))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_english_is_symbol(symbol: CarveText) -> bool {
    // SAFETY: as CarveText says.
    caught(|| english::is_symbol(&unsafe { symbol.read() }))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_english_is_extender(lyric: CarveText) -> bool {
    // SAFETY: as CarveText says.
    caught(|| english::is_extender(&unsafe { lyric.read() }))
}

/// One sound of a lyric, as include/carve_singing.h lays it out.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveSymbol {
    pub name: [u8; 6],
    pub stress: i8,
    pub starts_word: bool,
}

/// The sounds a lyric sings into `out`: how many there are.
#[unsafe(no_mangle)]
pub extern "C" fn carve_english_pronounce(lyric: CarveText, out: *mut CarveSymbol, capacity: c_int) -> c_int {
    caught(|| {
        let mut symbols = Vec::new();
        // SAFETY: as CarveText says.
        for word in english::pronounce(&unsafe { lyric.read() }) {
            for (i, symbol) in word.iter().enumerate() {
                let mut name = [0; 6];
                // The last byte stays 0. No symbol is longer than three.
                for (to, from) in name[..5].iter_mut().zip(symbol.name.bytes()) {
                    *to = from;
                }
                symbols.push(CarveSymbol { name, stress: symbol.stress.map_or(-1, |s| s as i8), starts_word: i == 0 });
            }
        }
        // SAFETY: the caller has room for `capacity`.
        unsafe { fill(&symbols, out, capacity) }
    })
}

/// Words shared out over their notes: `count` lyrics, the syllables each has,
/// and room for as many shares.
#[unsafe(no_mangle)]
pub extern "C" fn carve_english_share_out(lyrics: *const CarveText, syllables: *const u32, count: c_int, out: *mut Share) {
    caught(|| {
        let n = usize::try_from(count).unwrap_or(0);
        if n == 0 || lyrics.is_null() || syllables.is_null() {
            return;
        }
        // SAFETY: the caller passes `count` of each.
        let (lyrics, syllables) = unsafe { (std::slice::from_raw_parts(lyrics, n), std::slice::from_raw_parts(syllables, n)) };
        let lyrics: Vec<_> = lyrics.iter().map(|l| unsafe { l.read() }).collect();
        let notes: Vec<_> = lyrics.iter().zip(syllables).map(|(l, s)| (l.as_ref(), *s as usize)).collect();
        // SAFETY: the caller has room for `count`.
        unsafe { fill(&english::share_out(&notes), out, count) };
    });
}

/// A note's pitch line (singing/pitch.rs's Shape), as include/carve_singing.h
/// lays it out: NaN for what there is none of.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveSungShape {
    pub midi: f64,
    pub from_midi: f64,
    pub glide_ms: f64,
    pub vibrato: f64,
    pub vibrato_hz: f64,
    pub overshoot: f64,
    pub scoop: f64,
    pub length_ms: f64,
    pub before_midi: f64,
    pub after_midi: f64,
    pub handover_ms: f64,
}

fn some(v: f64) -> Option<f64> {
    (!v.is_nan()).then_some(v)
}

impl From<CarveSungShape> for Shape {
    fn from(c: CarveSungShape) -> Shape {
        Shape {
            midi: c.midi,
            from_midi: some(c.from_midi),
            glide_ms: c.glide_ms,
            vibrato: c.vibrato,
            vibrato_hz: c.vibrato_hz,
            overshoot: c.overshoot,
            scoop: c.scoop,
            length_ms: c.length_ms,
            before_midi: some(c.before_midi),
            after_midi: some(c.after_midi),
            handover_ms: some(c.handover_ms),
        }
    }
}

/// How long before its start a note's line takes over from the one before.
#[unsafe(no_mangle)]
pub extern "C" fn carve_sung_lead_ms(shape: CarveSungShape) -> f64 {
    Shape::from(shape).lead()
}

/// The line, `ms` from the note's start; without its vibrato, what a drawn
/// pitch is measured from.
#[unsafe(no_mangle)]
pub extern "C" fn carve_sung_pitch_at(shape: CarveSungShape, ms: f64, with_vibrato: bool) -> f64 {
    let shape = Shape::from(shape);
    if with_vibrato { shape.at(ms) } else { shape.glided_at(ms) }
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_sung_snapped(midi: f64, snap: f64) -> f64 {
    pitch::snapped(midi, snap)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_sung_midi_for_hz(hz: f64) -> f64 {
    pitch::midi_for_hz(hz)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_sung_dynamics_db(step: c_int) -> f32 {
    crate::instruments::utau::dynamics_db(step)
}

/// `count` doubles at `x`; none for a null.
///
/// # Safety
/// They outlive what is returned.
unsafe fn samples<'a>(x: *const f64, count: c_int) -> &'a [f64] {
    match usize::try_from(count) {
        Ok(n) if !x.is_null() => unsafe { std::slice::from_raw_parts(x, n) },
        _ => &[],
    }
}

/// A stretch of a recording taken apart, to sing notes from. Null, with the
/// reason in `err`, when it cannot be.
#[unsafe(no_mangle)]
pub extern "C" fn carve_recording_new(
    x: *const f64,
    num_samples: c_int,
    sample_rate: f64,
    err: *mut c_char,
    err_len: usize,
) -> *mut Recording {
    // SAFETY: the caller passes `num_samples` doubles.
    let analysed = guard(|| Recording::new(unsafe { samples(x, num_samples) }, sample_rate), err, err_len);
    analysed.map_or(std::ptr::null_mut(), |r| Box::into_raw(Box::new(r)))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_recording_free(recording: *mut Recording) {
    if !recording.is_null() {
        // SAFETY: from carve_recording_new, freed once.
        drop(unsafe { Box::from_raw(recording) });
    }
}

/// How much memory it takes, and how many frames it is.
#[unsafe(no_mangle)]
pub extern "C" fn carve_recording_bytes(recording: *const Recording) -> usize {
    // SAFETY: from carve_recording_new.
    unsafe { recording.as_ref() }.map_or(0, Recording::bytes)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_recording_frames(recording: *const Recording) -> usize {
    // SAFETY: from carve_recording_new.
    unsafe { recording.as_ref() }.map_or(0, Recording::frames)
}

/// The middle of a recording's voiced pitch [Hz]; 0 if none was found.
#[unsafe(no_mangle)]
pub extern "C" fn carve_median_pitch(x: *const f64, num_samples: c_int, sample_rate: f64) -> f64 {
    // SAFETY: the caller passes `num_samples` doubles.
    caught(|| utau::median_pitch(unsafe { samples(x, num_samples) }, sample_rate))
}

/// A note to sing (singing/utau.rs's Request), as include/carve_singing.h lays
/// it out.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveSungNote {
    pub stretch: f64,
    pub consonant_ms: f64,
    pub length_ms: f64,
    pub preutter_ms: f64,
    pub anchor_ms: f64,
    pub fade_in_ms: f64,
    pub fade_out_ms: f64,
    pub gain: f64,
    pub shape: CarveSungShape,
    pub next_midi: f64,
    pub next_start_ms: f64,
    pub next_glide_ms: f64,
    pub pitch_cents: *const f32,
    pub pitch_count: usize,
    pub snap: f64,
    pub gender: f64,
    pub breath: f64,
    pub brightness: f64,
    pub modulation: f64,
    pub normalize: f64,
}

/// How many samples a note is, at its recording's rate.
#[unsafe(no_mangle)]
pub extern "C" fn carve_sung_note_samples(length_ms: f64, sample_rate: f64) -> c_int {
    c_int::try_from(utau::note_samples(length_ms, sample_rate)).unwrap_or(0)
}

/// The note sung into `out`, as much as there is room for. False, with the
/// reason in `err`, when it cannot be.
#[unsafe(no_mangle)]
pub extern "C" fn carve_sing_note(
    recording: *const Recording,
    note: *const CarveSungNote,
    out: *mut f32,
    capacity: c_int,
    err: *mut c_char,
    err_len: usize,
) -> bool {
    // SAFETY: the caller passes a recording and a note.
    let (Some(recording), Some(n)) = (unsafe { recording.as_ref() }, unsafe { note.as_ref() }) else { return false };
    let pitch_cents = if n.pitch_cents.is_null() {
        &[][..]
    } else {
        // SAFETY: the caller passes `pitch_count` of them.
        unsafe { std::slice::from_raw_parts(n.pitch_cents, n.pitch_count) }
    };
    let request = Request {
        stretch: n.stretch,
        consonant_ms: n.consonant_ms,
        length_ms: n.length_ms,
        preutter_ms: n.preutter_ms,
        anchor_ms: n.anchor_ms,
        fade_in_ms: n.fade_in_ms,
        fade_out_ms: n.fade_out_ms,
        gain: n.gain,
        line: Line::new(n.shape.into(), some(n.next_midi).map(|midi| (midi, n.next_start_ms, n.next_glide_ms))),
        pitch_cents,
        snap: n.snap,
        gender: n.gender,
        breath: n.breath,
        brightness: n.brightness,
        modulation: n.modulation,
        normalize: n.normalize,
    };
    // SAFETY: the caller has room for `capacity`.
    guard(|| utau::sing(recording, &request).map(|y| unsafe { fill(&y, out, capacity) }), err, err_len).is_some()
}
