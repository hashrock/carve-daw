//! A C interface to the Modelled Voice's sound (instruments/vocal_model), for
//! carve-daw's VocalModelKernel: the app keeps planning what is sung (a
//! part's notes, the live keys) and hands the events here; the voice and
//! its room are rendered by this code. Declared in include/carve_vocal.h;
//! keep the two in step.
//!
//! Every function catches panics: unwinding into C is undefined behaviour. A
//! voice that panicked renders silence from then on.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::c_int;
use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::instruments::vocal_model::score::{self, EventList, Mora, PlanState, SungNote};
use crate::instruments::vocal_model::{Event, Key, Options, Voice};

/// The synth's settings, as include/carve_vocal.h lays them out.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveVocalOptions {
    pub tract_length: f64,
    pub fold: f64,
    pub breath: f64,
    pub vibrato: f64,
    pub vibrato_rate: f64,
    pub drift: f64,
    pub volume: f64,
    pub brightness: f64,
    pub throat: f64,
    pub nasal: f64,
    pub press: f64,
    pub clarity: f64,
    pub body: f64,
    pub ring: f64,
    pub air: f64,
    pub register_mix: f64,
    pub twang: f64,
    pub resonance: f64,
    pub pharynx: f64,
    pub jitter: f64,
    pub shimmer: f64,
    pub vowel_nasal: [f64; 5],
    pub seed: i32,
    pub vowel_preset: i32,
}

impl From<&CarveVocalOptions> for Options {
    fn from(c: &CarveVocalOptions) -> Options {
        Options {
            tract_length: c.tract_length,
            fold: c.fold,
            breath: c.breath,
            vibrato: c.vibrato,
            vibrato_rate: c.vibrato_rate,
            drift: c.drift,
            volume: c.volume,
            seed: c.seed,
            brightness: c.brightness,
            vowel_preset: c.vowel_preset,
            throat: c.throat,
            nasal: c.nasal,
            press: c.press,
            clarity: c.clarity,
            body: c.body,
            ring: c.ring,
            air: c.air,
            register_mix: c.register_mix,
            twang: c.twang,
            resonance: c.resonance,
            pharynx: c.pharynx,
            jitter: c.jitter,
            shimmer: c.shimmer,
            vowel_nasal: c.vowel_nasal,
        }
    }
}

pub struct CarveVocal {
    voice: Voice,
    poisoned: bool,
}

/// A new voice at `sample_rate`. Not on the audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_new(sample_rate: f64, options: *const CarveVocalOptions) -> *mut CarveVocal {
    // SAFETY: the caller passes a valid struct (or null for the defaults).
    let options = unsafe { options.as_ref() }.map_or_else(Options::default, Options::from);
    catch_unwind(|| Box::into_raw(Box::new(CarveVocal { voice: Voice::new(sample_rate, &options), poisoned: false })))
        .unwrap_or(std::ptr::null_mut())
}

/// Not on the audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_free(voice: *mut CarveVocal) {
    if !voice.is_null() {
        // SAFETY: from carve_vocal_new, freed once.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(voice) })));
    }
}

fn with(voice: *mut CarveVocal, f: impl FnOnce(&mut Voice)) {
    // SAFETY: from carve_vocal_new, used by one thread at a time.
    let Some(v) = (unsafe { voice.as_mut() }) else { return };
    if v.poisoned {
        return;
    }
    if catch_unwind(AssertUnwindSafe(|| f(&mut v.voice))).is_err() {
        v.poisoned = true;
    }
}

fn read<T: Default>(voice: *const CarveVocal, f: impl FnOnce(&Voice) -> T) -> T {
    // SAFETY: from carve_vocal_new.
    let Some(v) = (unsafe { voice.as_ref() }) else { return T::default() };
    catch_unwind(AssertUnwindSafe(|| f(&v.voice))).unwrap_or_default()
}

/// One setting on a running voice: `key` is VocalModel.h's Synth::Key.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_set_option(voice: *mut CarveVocal, key: c_int, value: f64) {
    if let Some(key) = Key::from_index(key) {
        with(voice, |v| v.synth.set_option(key, value));
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_set_vowel_preset(voice: *mut CarveVocal, index: c_int) {
    with(voice, |v| v.synth.set_vowel_preset(index));
}

/// Queues `count` events at their times plus `offset` (the voice's clock,
/// carve_vocal_time). Audio thread: no allocation.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_schedule(voice: *mut CarveVocal, events: *const Event, count: c_int, offset: f64) {
    let Ok(count) = usize::try_from(count) else { return };
    if events.is_null() || count == 0 {
        return;
    }
    // SAFETY: the caller passes `count` events.
    let events = unsafe { std::slice::from_raw_parts(events, count) };
    with(voice, |v| v.synth.schedule(events, offset));
}

/// Drops what is queued.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_clear(voice: *mut CarveVocal) {
    with(voice, |v| v.synth.clear());
}

/// Drops what is queued and stops singing, softly.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_silence(voice: *mut CarveVocal) {
    with(voice, |v| v.synth.silence());
}

/// `num_samples` samples into `left` and `right` (null for one channel),
/// overwriting, `wet` of the room added. Audio thread: no allocation.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_render(voice: *mut CarveVocal, left: *mut f32, right: *mut f32, num_samples: c_int, wet: f32) {
    let Ok(n) = usize::try_from(num_samples) else { return };
    if left.is_null() || n == 0 {
        return;
    }
    // SAFETY: the caller passes `num_samples` floats in each (distinct) channel.
    let left = unsafe { std::slice::from_raw_parts_mut(left, n) };
    let right = (!right.is_null()).then(|| unsafe { std::slice::from_raw_parts_mut(right, n) });
    // SAFETY: as above.
    let poisoned = unsafe { voice.as_ref() }.is_none_or(|v| v.poisoned);
    if poisoned {
        left.fill(0.0);
        if let Some(right) = right {
            right.fill(0.0);
        }
        return;
    }
    let mut right = right;
    with(voice, |v| v.render(left, right.as_deref_mut(), wet));
}

/// The voice's clock [s]: what event times are on.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_time(voice: *const CarveVocal) -> f64 {
    read(voice, |v| v.synth.time())
}

/// The middle of the voice's comfortable range (a midi note).
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_center(voice: *const CarveVocal) -> f64 {
    read(voice, |v| v.synth.center())
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_is_voiced(voice: *const CarveVocal) -> bool {
    read(voice, |v| v.synth.is_voiced())
}

/// The pitch the folds are measured at [Hz] (0 before they start).
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_measured_hz(voice: *const CarveVocal) -> f64 {
    read(voice, |v| v.synth.measured_hz())
}

// The live keys' planning (instruments/vocal_model/score.rs), for
// carve-daw's tests/VocalPlannerTests.cpp to hold against the app's.

/// planNote into `out` (room for 128 events): how many it wrote.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_plan_note(
    note: *const SungNote,
    prev: *const SungNote,
    next: *const SungNote,
    state: *mut PlanState,
    center: f64,
    out: *mut Event,
) -> c_int {
    // SAFETY: the caller passes a note and a state, and `prev`/`next` live
    // or null, laid out as include/carve_vocal.h has them.
    let (Some(note), Some(state)) = (unsafe { note.as_ref() }, unsafe { state.as_mut() }) else { return 0 };
    let (prev, next) = unsafe { (prev.as_ref(), next.as_ref()) };
    catch_unwind(AssertUnwindSafe(|| {
        let mut list = EventList::default();
        score::plan_note(note, prev, next, state, center, &mut list);
        copy_out(&list, out)
    }))
    .unwrap_or(0)
}

/// planRelease into `out` (room for 128): `narrow` -1 for the short form.
#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_plan_release(
    te: f64,
    dur: f64,
    gap_after: f64,
    state: *mut PlanState,
    narrow: c_int,
    quick: c_int,
    out: *mut Event,
) -> c_int {
    // SAFETY: the caller passes a state laid out as include/carve_vocal.h has it.
    let Some(state) = (unsafe { state.as_mut() }) else { return 0 };
    catch_unwind(AssertUnwindSafe(|| {
        let mut list = EventList::default();
        if narrow < 0 {
            score::plan_release(te, dur, gap_after, state, &mut list);
        } else {
            score::plan_release_with(te, dur, gap_after, state, narrow != 0, quick != 0, &mut list);
        }
        copy_out(&list, out)
    }))
    .unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_lead_time(mora: *const Mora) -> f64 {
    // SAFETY: the caller passes a mora, or null.
    unsafe { mora.as_ref() }.map_or(0.0, score::lead_time)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_vocal_pressure_for(midi: c_int, vowel: u8, center: f64, dyn_: f64) -> f64 {
    score::pressure_for(midi, vowel, center, dyn_)
}

fn copy_out(list: &EventList, out: *mut Event) -> c_int {
    if out.is_null() {
        return 0;
    }
    // SAFETY: the caller has room for EventList::CAPACITY events.
    let out = unsafe { std::slice::from_raw_parts_mut(out, EventList::CAPACITY) };
    out[..list.size].copy_from_slice(list.as_slice());
    list.size as c_int
}
