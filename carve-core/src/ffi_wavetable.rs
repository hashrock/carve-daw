//! A C interface to the Wavetable synth alone (not the player), for a host
//! that keeps its own sequencer, parameters and editor and only wants the
//! sound: carve-daw's WavetableKernel (src/kernels/wavetable/RustWavetableEngine.h).
//! Declared in include/carve_wavetable.h; keep the two in step.
//!
//! Raw MIDI in, a block out, settings handed over per block as a plain struct.
//!
//! Tables are the host's: it gets a reference from `carve_wt_table_*`, keeps
//! it alive while an engine plays it, and lets go of it with
//! `carve_wt_table_release` on a thread where freeing is fine. An engine only
//! borrows the tables it is given: it never
//! changes their count, so the audio thread can never be the one to free one.
//!
//! Every function catches panics: unwinding into C is undefined behaviour.
//! An engine that panicked stays silent from then on.

// The functions take raw pointers from C and dereference them, under the
// contract the header states; marking each `unsafe` would change nothing for
// a C caller.
#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::{CString, c_char, c_int};
use std::mem::ManuallyDrop;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::sync::{Arc, OnceLock};

use crate::event::Event;
use crate::instruments::wavetable::engine::Engine;
use crate::instruments::wavetable::synth::{
    EnvSettings, FilterType, LfoSettings, LfoShape, MAX_POLYPHONY, MAX_UNISON, ModSlot, NUM_MOD_SLOTS, OscSettings, Settings, Warp,
};
use crate::instruments::wavetable::table::{self, FRAME_SIZE, Table};

/// An opaque table: what `Arc::into_raw` gives for an `Arc<Table>`.
pub type CarveWtTable = Table;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveWtOsc {
    pub on: bool,
    pub position: f32,
    pub semitones: f32,
    pub cents: f32,
    pub level: f32,
    pub pan: f32,
    pub voices: i32,
    pub detune: f32,
    pub blend: f32,
    pub width: f32,
    pub phase: f32,
    pub random_phase: f32,
    /// `wt::Warp` as a number: off, sync, bend, pwm, mirror, fm, feedback, fold.
    pub warp: i32,
    pub warp_amount: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveWtEnv {
    pub attack: f32,
    pub decay: f32,
    pub sustain: f32,
    pub release: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveWtLfo {
    /// sine, triangle, sawUp, sawDown, square, sampleHold, smoothRandom
    pub shape: i32,
    pub rate_hz: f32,
    pub retrigger: bool,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveWtModSlot {
    pub source: i32,
    pub dest: i32,
    pub amount: f32,
}

/// `wt::Settings`, field for field, enums as numbers.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveWtSettings {
    pub osc: [CarveWtOsc; 2],
    pub sub_on: bool,
    pub sub_shape: i32,
    pub sub_octave: i32,
    pub sub_level: f32,
    pub noise_on: bool,
    pub noise_level: f32,
    pub noise_colour: f32,
    /// off, lp12, lp24, hp12, hp24, bp12, notch
    pub filter: i32,
    pub cutoff: f32,
    pub resonance: f32,
    pub drive: f32,
    pub key_track: f32,
    pub env_amount: f32,
    pub amp: CarveWtEnv,
    pub env2: CarveWtEnv,
    pub env3: CarveWtEnv,
    pub lfo: [CarveWtLfo; 2],
    pub mod_slots: [CarveWtModSlot; NUM_MOD_SLOTS],
    pub polyphony: i32,
    pub legato: bool,
    pub glide: f32,
    pub bend_range: f32,
    pub velocity: f32,
    pub volume: f32,
}

fn warp(i: i32) -> Warp {
    match i {
        1 => Warp::Sync,
        2 => Warp::Bend,
        3 => Warp::Pwm,
        4 => Warp::Mirror,
        5 => Warp::Fm,
        6 => Warp::Feedback,
        7 => Warp::Fold,
        _ => Warp::Off,
    }
}

fn filter(i: i32) -> FilterType {
    match i {
        1 => FilterType::Lp12,
        2 => FilterType::Lp24,
        3 => FilterType::Hp12,
        4 => FilterType::Hp24,
        5 => FilterType::Bp12,
        6 => FilterType::Notch,
        _ => FilterType::Off,
    }
}

fn lfo_shape(i: i32) -> LfoShape {
    match i {
        1 => LfoShape::Triangle,
        2 => LfoShape::SawUp,
        3 => LfoShape::SawDown,
        4 => LfoShape::Square,
        5 => LfoShape::SampleHold,
        6 => LfoShape::SmoothRandom,
        _ => LfoShape::Sine,
    }
}

fn env(e: &CarveWtEnv) -> EnvSettings {
    EnvSettings { attack: e.attack, decay: e.decay, sustain: e.sustain, release: e.release }
}

/// The host has already clamped (`makeSettings`); the counts are clamped
/// again because the synth indexes fixed arrays with them.
impl From<&CarveWtSettings> for Settings {
    fn from(c: &CarveWtSettings) -> Settings {
        let osc = |o: &CarveWtOsc| OscSettings {
            on: o.on,
            position: o.position,
            semitones: o.semitones,
            cents: o.cents,
            level: o.level,
            pan: o.pan,
            voices: o.voices.clamp(1, MAX_UNISON as i32),
            detune: o.detune,
            blend: o.blend,
            width: o.width,
            phase: o.phase,
            random_phase: o.random_phase,
            warp: warp(o.warp),
            warp_amount: o.warp_amount,
        };
        let lfo = |l: &CarveWtLfo| LfoSettings { shape: lfo_shape(l.shape), rate_hz: l.rate_hz, retrigger: l.retrigger };
        let slot = |m: &CarveWtModSlot| ModSlot { source: m.source, dest: m.dest, amount: m.amount };
        Settings {
            osc: [osc(&c.osc[0]), osc(&c.osc[1])],
            sub_on: c.sub_on,
            sub_shape: c.sub_shape.clamp(0, 3),
            sub_octave: c.sub_octave.clamp(-2, 0),
            sub_level: c.sub_level,
            noise_on: c.noise_on,
            noise_level: c.noise_level,
            noise_colour: c.noise_colour,
            filter: filter(c.filter),
            cutoff: c.cutoff,
            resonance: c.resonance,
            drive: c.drive,
            key_track: c.key_track,
            env_amount: c.env_amount,
            amp: env(&c.amp),
            env2: env(&c.env2),
            env3: env(&c.env3),
            lfo: [lfo(&c.lfo[0]), lfo(&c.lfo[1])],
            mod_slots: c.mod_slots.map(|m| slot(&m)),
            polyphony: c.polyphony.clamp(1, MAX_POLYPHONY as i32),
            legato: c.legato,
            glide: c.glide,
            bend_range: c.bend_range,
            velocity: c.velocity,
            volume: c.volume,
        }
    }
}

/// So the host can check at run time that its copy of the header matches.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_settings_size() -> usize {
    std::mem::size_of::<CarveWtSettings>()
}

//==============================================================================
// Tables. Not on the audio thread: building allocates and takes a while.

fn table_out(t: Option<Arc<Table>>) -> *const CarveWtTable {
    t.map_or(std::ptr::null(), Arc::into_raw)
}

/// A factory table (0 ..< carve_wt_num_factory_tables()), built on first use
/// and shared. Null for an index out of range.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_table_factory(index: c_int) -> *const CarveWtTable {
    catch_unwind(|| table_out(usize::try_from(index).ok().and_then(table::factory_table))).unwrap_or(std::ptr::null())
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_num_factory_tables() -> c_int {
    table::num_factory_tables() as c_int
}

/// The factory tables' names and categories as C strings.
fn factory_names() -> &'static [(CString, CString)] {
    static NAMES: OnceLock<Vec<(CString, CString)>> = OnceLock::new();
    NAMES.get_or_init(|| {
        let c = |s: Option<&str>| CString::new(s.unwrap_or_default()).unwrap_or_default();
        (0..table::num_factory_tables()).map(|i| (c(table::factory_table_name(i)), c(table::factory_table_category(i)))).collect()
    })
}

/// UTF-8, never freed; empty for an index out of range.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_factory_table_name(index: c_int) -> *const c_char {
    let names = usize::try_from(index).ok().and_then(|i| factory_names().get(i));
    names.map_or(c"".as_ptr(), |n| n.0.as_ptr())
}

/// UTF-8, never freed; empty for an index out of range.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_factory_table_category(index: c_int) -> *const c_char {
    let names = usize::try_from(index).ok().and_then(|i| factory_names().get(i));
    names.map_or(c"".as_ptr(), |n| n.1.as_ptr())
}

/// A table from `num_samples` samples of single-cycle frames of 2048 (an
/// imported table, as the song keeps it). DC is removed and the table
/// normalised. Null with fewer than one frame.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_table_from_frames(frames: *const f32, num_samples: usize) -> *const CarveWtTable {
    if frames.is_null() || num_samples < FRAME_SIZE {
        return std::ptr::null();
    }
    // SAFETY: the caller promises `num_samples` readable floats.
    let frames = unsafe { std::slice::from_raw_parts(frames, num_samples) };
    catch_unwind(|| table_out(Some(Arc::new(Table::build("", frames))))).unwrap_or(std::ptr::null())
}

/// Lets go of a reference from carve_wt_table_*. Frees the table if it was
/// the last, so not on the audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_table_release(t: *const CarveWtTable) {
    if !t.is_null() {
        // SAFETY: `t` came from Arc::into_raw and the caller gives up this reference.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Arc::from_raw(t) })));
    }
}

/// The table's frames as given, normalised (what an editor draws): a pointer
/// into the table itself, valid for as long as the caller holds its
/// reference, and the number of frames of 2048 there. Null for a null table.
/// Lets a host draw the table without a copy of its own.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_table_raw(t: *const CarveWtTable, num_frames: *mut usize) -> *const f32 {
    // SAFETY: `t` is null or a live reference from carve_wt_table_*.
    let Some(t) = (unsafe { t.as_ref() }) else { return std::ptr::null() };
    if let Some(n) = unsafe { num_frames.as_mut() } {
        *n = t.num_frames;
    }
    t.raw.as_ptr()
}

//==============================================================================
// Engines.

pub struct CarveWtEngine {
    engine: Engine,
    tables: [*const CarveWtTable; 2],
    /// Set when a call panicked: the engine's state is not to be trusted, so
    /// it renders silence until it is destroyed.
    poisoned: bool,
}

/// Off the audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_new() -> *mut CarveWtEngine {
    catch_unwind(|| Box::into_raw(Box::new(CarveWtEngine { engine: Engine::default(), tables: [std::ptr::null(); 2], poisoned: false })))
        .unwrap_or(std::ptr::null_mut())
}

/// Off the audio thread. Does not release the tables it was playing (they
/// were only borrowed).
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_free(e: *mut CarveWtEngine) {
    if e.is_null() {
        return;
    }
    // SAFETY: `e` came from carve_wt_engine_new and is not used again.
    let mut e = unsafe { Box::from_raw(e) };
    let _ = catch_unwind(AssertUnwindSafe(|| {
        for t in e.engine.replace_tables(None, None) {
            std::mem::forget(t);
        }
    }));
}

/// Runs `f` on the engine, catching a panic, and in debug builds aborting if
/// it allocates (the audio path must not).
fn on_audio_thread<R>(e: *mut CarveWtEngine, fallback: R, f: impl FnOnce(&mut CarveWtEngine) -> R) -> R {
    // SAFETY: the caller promises `e` is a live engine used by one thread at a time.
    let Some(e) = (unsafe { e.as_mut() }) else { return fallback };
    if e.poisoned {
        return fallback;
    }
    match catch_unwind(AssertUnwindSafe(|| assert_no_alloc::assert_no_alloc(|| f(e)))) {
        Ok(r) => r,
        Err(_) => {
            e.poisoned = true;
            fallback
        }
    }
}

/// Off the audio thread (it builds the sub oscillator's table on first use).
/// Ends every note.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_prepare(e: *mut CarveWtEngine, sample_rate: f64) {
    // SAFETY: as in on_audio_thread.
    let Some(e) = (unsafe { e.as_mut() }) else { return };
    if catch_unwind(AssertUnwindSafe(|| e.engine.prepare(sample_rate))).is_err() {
        e.poisoned = true;
    }
}

/// Audio thread. The engine borrows the tables (null: none) until the next
/// call; the host keeps them alive till then.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_set_tables(e: *mut CarveWtEngine, a: *const CarveWtTable, b: *const CarveWtTable) {
    on_audio_thread(e, (), |e| {
        if e.tables == [a, b] {
            return;
        }
        // SAFETY: both came from Arc::into_raw and are kept alive by the host
        // while borrowed. The Arcs made here own no count: ManuallyDrop and
        // the forget below keep this side from ever changing it.
        let borrow = |t: *const CarveWtTable| (!t.is_null()).then(|| ManuallyDrop::into_inner(ManuallyDrop::new(unsafe { Arc::from_raw(t) })));
        for old in e.engine.replace_tables(borrow(a), borrow(b)) {
            std::mem::forget(old);
        }
        e.tables = [a, b];
    });
}

/// Audio thread, per block before rendering it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_set_settings(e: *mut CarveWtEngine, s: *const CarveWtSettings) {
    // SAFETY: the caller promises a valid struct for the call.
    let Some(s) = (unsafe { s.as_ref() }) else { return };
    on_audio_thread(e, (), |e| e.engine.set_settings(&Settings::from(s)));
}

/// A MIDI message as JUCE's `MidiMessage` tests it:
/// note on (velocity 0 is off), note off, pitch wheel, CC 1 (mod wheel),
/// CC 64 (sustain), CC 120 / 123 (all sound / notes off). Others are ignored.
pub(crate) fn decode(m: &[u8]) -> Option<Event> {
    let (&status, data) = m.split_first()?;
    let (d1, d2) = (*data.first()?, data.get(1).copied().unwrap_or(0));
    match status & 0xf0 {
        0x90 if d2 != 0 => Some(Event::NoteOn { note: d1 & 127, velocity: Event::velocity_from_midi(d2 & 127) }),
        0x90 | 0x80 => Some(Event::NoteOff { note: d1 & 127 }),
        // JUCE: (getPitchWheelValue() - 8192) / 8192.0f
        0xe0 => {
            let v = i32::from(d1 & 127) | (i32::from(d2 & 127) << 7);
            Some(Event::PitchBend((v - 8192) as f32 / 8192.0))
        }
        0xb0 => Some(Event::Controller { number: d1 & 127, value: d2 & 127 }),
        _ => None,
    }
}

/// Audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_handle_midi(e: *mut CarveWtEngine, data: *const u8, size: usize) {
    if data.is_null() || size == 0 {
        return;
    }
    // SAFETY: the caller promises `size` readable bytes.
    let m = unsafe { std::slice::from_raw_parts(data, size) };
    on_audio_thread(e, (), |e| {
        if let Some(ev) = decode(m) {
            e.engine.handle(&ev);
        }
    });
}

/// Audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_all_notes_off(e: *mut CarveWtEngine) {
    on_audio_thread(e, (), |e| e.engine.all_notes_off());
}

/// Audio thread. Writes (does not add) `num_samples` to each channel. With
/// no right channel the two are mixed into the left.
/// A poisoned engine writes silence.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_render(e: *mut CarveWtEngine, left: *mut f32, right: *mut f32, num_samples: c_int) {
    let Ok(n) = usize::try_from(num_samples) else { return };
    if left.is_null() || n == 0 {
        return;
    }
    // SAFETY: the caller promises `n` writable floats in each non-null
    // channel, not overlapping.
    let l = unsafe { std::slice::from_raw_parts_mut(left, n) };
    let mut r = (!right.is_null()).then(|| unsafe { std::slice::from_raw_parts_mut(right, n) });

    let ok = on_audio_thread(e, false, |e| {
        match r.as_deref_mut() {
            Some(r) => e.engine.render(l, r),
            None => e.engine.render_mono(l),
        }
        true
    });
    if !ok {
        l.fill(0.0);
        if let Some(r) = r {
            r.fill(0.0);
        }
    }
}

/// The voices sounding after the last block. Audio thread (the host keeps
/// its own copy for other threads).
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_voice_count(e: *mut CarveWtEngine) -> c_int {
    on_audio_thread(e, 0, |e| e.engine.voice_count() as c_int)
}

/// Where the newest sounding note reads osc 0 / 1's table; -1 with nothing
/// sounding. Audio thread, as carve_wt_engine_voice_count.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wt_engine_live_position(e: *mut CarveWtEngine, osc: c_int) -> f32 {
    on_audio_thread(e, -1.0, |e| e.engine.live_position((osc & 1) as usize))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn midi_is_decoded_as_juce_does() {
        assert_eq!(decode(&[0x90, 60, 127]), Some(Event::NoteOn { note: 60, velocity: 1.0 }));
        assert_eq!(decode(&[0x91, 60, 0]), Some(Event::NoteOff { note: 60 }));
        assert_eq!(decode(&[0x80, 61, 30]), Some(Event::NoteOff { note: 61 }));
        assert_eq!(decode(&[0xe0, 0, 64]), Some(Event::PitchBend(0.0)));
        assert_eq!(decode(&[0xe0, 0, 0]), Some(Event::PitchBend(-1.0)));
        assert_eq!(decode(&[0xb0, 64, 127]), Some(Event::Controller { number: 64, value: 127 }));
        assert_eq!(decode(&[0xf8]), None);
    }

    #[test]
    fn tables_are_borrowed_not_owned() {
        // A table of its own: a factory one is shared with the tests running
        // alongside, and its count would move under this one's feet.
        let frames: Vec<f32> = (0..2048).map(|i| (i as f32 / 2048.0 * std::f32::consts::TAU).sin()).collect();
        let t = carve_wt_table_from_frames(frames.as_ptr(), frames.len());
        assert!(!t.is_null());
        let arc = unsafe { Arc::from_raw(t) };
        let before = Arc::strong_count(&arc);
        let _ = Arc::into_raw(arc);

        let e = carve_wt_engine_new();
        carve_wt_engine_prepare(e, 48000.0);
        carve_wt_engine_set_tables(e, t, t);
        carve_wt_engine_handle_midi(e, [0x90, 60, 100].as_ptr(), 3);
        let (mut l, mut r) = ([0.0f32; 512], [0.0f32; 512]);
        carve_wt_engine_render(e, l.as_mut_ptr(), r.as_mut_ptr(), 512);
        assert!(l.iter().any(|x| *x != 0.0));
        carve_wt_engine_set_tables(e, std::ptr::null(), t);
        carve_wt_engine_free(e);

        let arc = unsafe { Arc::from_raw(t) };
        assert_eq!(Arc::strong_count(&arc), before);
        drop(arc);
    }
}
