//! A C interface to what the singers share (singing/), for carve-daw's
//! src/voice. Declared in include/carve_singing.h; keep the two in step.
//! Every function catches panics, and then answers as for nothing.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::{c_char, c_int};
use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::ffi_util::{fill, guard, text, write_str};
use crate::singing::english::{self, Share};
use crate::singing::kana;
use crate::singing::layout::{self, Next, Note, Part, Previous, Timing};
use crate::singing::pitch::{self, Line, Shape};
use crate::singing::utau::{self, Recording, Request};
use crate::singing::voicebank::{self, Kind, Oto, Region, Voicebank};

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

/// From here on a panic ends the process, as a crash in C++ would, rather than
/// being caught: for the fuzzers, which would not see it otherwise.
#[unsafe(no_mangle)]
pub extern "C" fn carve_abort_on_panic() {
    let report = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        report(info);
        std::process::abort();
    }));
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

//==============================================================================
// Kana, and a voicebank (singing/kana.rs, voicebank.rs, layout.rs)

impl CarveText {
    fn of(text: &str) -> CarveText {
        CarveText { text: text.as_ptr().cast(), len: text.len() }
    }
}

/// The vowel a lyric ends on, 'n' for ん; 0 for none.
#[unsafe(no_mangle)]
pub extern "C" fn carve_kana_vowel_of(lyric: CarveText) -> c_char {
    // SAFETY: as CarveText says.
    caught(|| kana::vowel_of(&unsafe { lyric.read() }).map_or(0, |vowel| vowel as c_char))
}

/// The kana a romaji lyric spells into `out`, 0 at its end: empty when it is
/// not romaji.
#[unsafe(no_mangle)]
pub extern "C" fn carve_kana_from_romaji(romaji: CarveText, out: *mut c_char, capacity: usize) {
    // SAFETY: as CarveText says.
    let kana = caught(|| kana::romaji_to_kana(&unsafe { romaji.read() }));
    write_str(&kana.unwrap_or_default(), out, capacity);
}

/// The names of a lyric's first consonant into `out`, a space between them.
#[unsafe(no_mangle)]
pub extern "C" fn carve_kana_consonants_of(lyric: CarveText, out: *mut c_char, capacity: usize) {
    // SAFETY: as CarveText says.
    write_str(&caught(|| kana::consonants_of(&unsafe { lyric.read() }).join(" ")), out, capacity);
}

/// "C4" is 60; -1 for no note of MIDI's.
#[unsafe(no_mangle)]
pub extern "C" fn carve_midi_note_from_name(name: CarveText) -> c_int {
    // SAFETY: as CarveText says.
    caught(|| kana::midi_note_from_name(&unsafe { name.read() })).unwrap_or(-1)
}

/// The singer's name in a character.txt into `out`; empty for none.
#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_name(character: CarveText, out: *mut c_char, capacity: usize) {
    // SAFETY: as CarveText says.
    write_str(&caught(|| voicebank::read_name(&unsafe { character.read() }).unwrap_or("").to_owned()), out, capacity);
}

/// A voicebank from the text of its oto.ini files, prefix.map and
/// character.yaml. Null only for a bug.
#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_new(
    otos: *const CarveText,
    count: c_int,
    prefix_map: CarveText,
    character_yaml: CarveText,
) -> *mut Voicebank {
    let bank = caught(|| {
        let otos = match usize::try_from(count) {
            // SAFETY: the caller passes `count` of them.
            Ok(n) if !otos.is_null() => unsafe { std::slice::from_raw_parts(otos, n) },
            _ => &[],
        };
        // SAFETY: as CarveText says.
        unsafe {
            let otos: Vec<_> = otos.iter().map(|oto| oto.read()).collect();
            let otos: Vec<_> = otos.iter().map(AsRef::as_ref).collect();
            Some(Voicebank::new(&otos, &prefix_map.read(), &character_yaml.read()))
        }
    });
    bank.map_or(std::ptr::null_mut(), |bank| Box::into_raw(Box::new(bank)))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_free(bank: *mut Voicebank) {
    if !bank.is_null() {
        // SAFETY: from carve_voicebank_new, freed once.
        drop(unsafe { Box::from_raw(bank) });
    }
}

/// What `f` finds in a bank; nothing of none.
fn of_bank<T>(bank: *const Voicebank, f: impl FnOnce(&Voicebank) -> Option<T>) -> Option<T> {
    // SAFETY: null, or from carve_voicebank_new and not yet freed.
    let bank = unsafe { bank.as_ref() }?;
    caught(|| f(bank))
}

fn number_of(entry: Option<usize>) -> c_int {
    entry.map_or(-1, |i| i as c_int)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_size(bank: *const Voicebank) -> c_int {
    of_bank(bank, |b| Some(b.entries().len() as c_int)).unwrap_or(0)
}

/// 0 for a Japanese bank, 1 for an ARPAsing one, 2 for a Korean one.
#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_kind(bank: *const Voicebank) -> c_int {
    of_bank(bank, |b| Some(b.kind())).map_or(0, |kind| match kind {
        Kind::Japanese => 0,
        Kind::Arpasing => 1,
        Kind::Korean => 2,
    })
}

/// One line of an oto.ini, as include/carve_singing.h lays it out.
#[repr(C)]
pub struct CarveOtoEntry {
    pub alias: CarveText,
    pub oto: c_int,
    pub wav: CarveText,
    pub times: Oto,
}

/// Entry `i`, its text the bank's own. False for none.
#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_entry(bank: *const Voicebank, i: c_int, out: *mut CarveOtoEntry) -> bool {
    let entry = of_bank(bank, |b| {
        let e = b.entries().get(usize::try_from(i).ok()?)?;
        Some(CarveOtoEntry { alias: CarveText::of(&e.alias), oto: e.oto as c_int, wav: CarveText::of(&e.wav), times: e.times })
    });
    match entry {
        Some(entry) if !out.is_null() => {
            // SAFETY: the caller has room for one.
            unsafe { out.write(entry) };
            true
        }
        _ => false,
    }
}

/// The prefix and suffix of the recordings for a note, the bank's own text.
#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_register(bank: *const Voicebank, midi: c_int, prefix: *mut CarveText, suffix: *mut CarveText) {
    let (before, after) = of_bank(bank, |b| {
        let (prefix, suffix) = b.register(midi);
        Some((CarveText::of(prefix), CarveText::of(suffix)))
    })
    .unwrap_or((CarveText::of(""), CarveText::of("")));
    if !prefix.is_null() && !suffix.is_null() {
        // SAFETY: the caller has room for one each.
        unsafe {
            prefix.write(before);
            suffix.write(after);
        }
    }
}

// Which entry: its number, -1 for none.

#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_find(bank: *const Voicebank, alias: CarveText) -> c_int {
    // SAFETY: as CarveText says.
    number_of(of_bank(bank, |b| b.find(&unsafe { alias.read() })))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_lookup(bank: *const Voicebank, alias: CarveText, midi: c_int) -> c_int {
    // SAFETY: as CarveText says.
    number_of(of_bank(bank, |b| b.lookup(&unsafe { alias.read() }, midi)))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_resolve(bank: *const Voicebank, lyric: CarveText, previous: CarveText, midi: c_int) -> c_int {
    // SAFETY: as CarveText says.
    number_of(of_bank(bank, |b| unsafe { b.resolve(&lyric.read(), &previous.read(), midi) }))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_resolve_vc(bank: *const Voicebank, lyric: CarveText, next: CarveText, midi: c_int) -> c_int {
    // SAFETY: as CarveText says.
    number_of(of_bank(bank, |b| unsafe { b.resolve_vc(&lyric.read(), &next.read(), midi) }))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_preview(bank: *const Voicebank) -> c_int {
    number_of(of_bank(bank, Voicebank::preview))
}

/// A note to lay out, as include/carve_singing.h has it.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveUtauNote {
    pub lyric: CarveText,
    pub midi: c_int,
    pub length_ms: f64,
    pub timing: Timing,
    pub has_previous: bool,
    pub previous_lyric: CarveText,
    pub previous_length_ms: f64,
    pub has_next: bool,
    pub next_lyric: CarveText,
    pub next_midi: c_int,
    pub next_start_ms: f64,
    pub next_timing: Timing,
}

/// The recordings that sing a note, at most two: how many, their entries'
/// numbers and where they are placed.
#[unsafe(no_mangle)]
pub extern "C" fn carve_voicebank_lay_out(
    bank: *const Voicebank,
    note: *const CarveUtauNote,
    entries: *mut c_int,
    parts: *mut Part,
) -> c_int {
    // SAFETY: the caller passes a note, its text as CarveText says.
    let Some(n) = (unsafe { note.as_ref() }) else { return 0 };
    let laid = of_bank(bank, |b| {
        let (lyric, previous, next) = unsafe { (n.lyric.read(), n.previous_lyric.read(), n.next_lyric.read()) };
        Some(layout::lay_out(
            b,
            &Note {
                lyric: &lyric,
                midi: n.midi,
                length_ms: n.length_ms,
                timing: n.timing,
                previous: n.has_previous.then_some(Previous { lyric: &previous, length_ms: n.previous_length_ms }),
                next: n.has_next.then_some(Next { lyric: &next, midi: n.next_midi, start_ms: n.next_start_ms, timing: n.next_timing }),
            },
        ))
    });
    let (numbers, placed): (Vec<_>, Vec<_>) = laid.unwrap_or_default().into_iter().map(|(i, part)| (i as c_int, part)).unzip();
    // SAFETY: the caller has room for two of each.
    unsafe {
        fill(&numbers, entries, 2);
        fill(&placed, parts, 2)
    }
}

/// One recording placed by itself; `previous_ms` NaN for no sound before it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_utau_place(oto: Oto, timing: Timing, anchor_ms: f64, previous_ms: f64) -> Part {
    layout::place(&oto, timing, anchor_ms, some(previous_ms))
}

/// Where in its file a recording's sound ends.
#[unsafe(no_mangle)]
pub extern "C" fn carve_oto_end_ms(oto: Oto, end_limit_ms: f64, file_ms: f64) -> f64 {
    oto.end_ms(end_limit_ms, file_ms)
}

/// What of its file a recording is sung from, `end_limit_ms` 0 for no limit.
#[unsafe(no_mangle)]
pub extern "C" fn carve_oto_region(oto: Oto, preutter_ms: f64, stretch: f64, end_limit_ms: f64, file_ms: f64) -> Region {
    oto.region(preutter_ms, stretch, end_limit_ms, file_ms)
}
