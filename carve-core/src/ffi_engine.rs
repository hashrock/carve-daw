//! Playback for a host that runs the audio device itself (carve-daw, through
//! JUCE): no cpal here. The host calls `carve_engine_process` from its audio
//! callback and everything else from its UI thread, and may give each engine
//! a table of the instruments it can host (VST3, AU...) in `carve_engine_new`.
//! Declared in include/carve_engine.h; keep the two in step.
//!
//! Two handles, one per thread, so neither side ever holds a reference the
//! other is using: the engine (UI) and its audio half.

use std::ffi::{c_char, c_int};
use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::ffi_song::CarveSong;
use crate::ffi_util::{guard, read_str};
use crate::instruments::hosted::CarveInstrumentHost;
use crate::player::{self, Player, SCRATCH, Session};
use crate::song::Song;

pub struct CarveEngine {
    session: Session,
    rate: f64,
    /// How long the last load took, in ms: reading the song, preparing the
    /// arrangement, handing it over (`carve_engine_load_times`).
    times: [f64; 3],
}

pub struct CarveEngineAudio {
    player: Player,
}

/// An engine at `sample_rate`. `*audio` gets its audio half, for the device
/// callback; free both, the audio half once the device has stopped. `host`:
/// the table that makes the songs' hosted instruments and effects, copied
/// (null for none: such a song is refused); its context must outlive both
/// halves.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_new(sample_rate: f64, host: *const CarveInstrumentHost, audio: *mut *mut CarveEngineAudio) -> *mut CarveEngine {
    let Some(audio) = (unsafe { audio.as_mut() }) else { return std::ptr::null_mut() };
    // SAFETY: the caller passes a valid table or null.
    let host = unsafe { host.as_ref() }.copied();
    guard(
        || {
            let (controller, player) = player::new(SCRATCH);
            *audio = Box::into_raw(Box::new(CarveEngineAudio { player }));
            let session = Session::with_host(controller, sample_rate, SCRATCH, host);
            Ok(Box::into_raw(Box::new(CarveEngine { session, rate: sample_rate, times: [0.0; 3] })))
        },
        std::ptr::null_mut(),
        0,
    )
    .unwrap_or(std::ptr::null_mut())
}

/// 1 when an audio clip can play this file as it is: a WAV of a kind
/// carve-core reads, judged by its headers. A song with a clip of any other
/// file is refused. Any thread but the audio one.
#[unsafe(no_mangle)]
pub extern "C" fn carve_wav_readable(path: *const c_char) -> c_int {
    guard(|| Ok(crate::audio_clip::AudioFile::is_readable_wav(std::path::Path::new(read_str(path)?))), std::ptr::null_mut(), 0)
        .map_or(0, c_int::from)
}

/// Prepares the song and hands it to the audio half, keeping unchanged
/// tracks playing. UI thread. 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_load(e: *mut CarveEngine, song_json: *const c_char, err: *mut c_char, err_len: usize) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return -1 };
    guard(
        || {
            let started = std::time::Instant::now();
            let song = Song::from_json(read_str(song_json)?)?;
            let read = started.elapsed().as_secs_f64() * 1000.0;
            let (prepare, replace) = e.session.load_timed(&song)?;
            e.times = [read, prepare, replace];
            Ok(())
        },
        err,
        err_len,
    )
    .map_or(-1, |_| 0)
}

/// `carve_engine_load` for a song handed over as structs (ffi_song.rs):
/// what the app loads. The song stays the caller's. UI thread. 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_load_song(e: *mut CarveEngine, song: *const CarveSong, err: *mut c_char, err_len: usize) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return -1 };
    guard(
        || {
            // SAFETY: the caller passes a live song or null.
            let song = unsafe { song.as_ref() }.ok_or("null song")?;
            let (prepare, replace) = e.session.load_timed(&song.song)?;
            e.times = [0.0, prepare, replace];
            Ok(())
        },
        err,
        err_len,
    )
    .map_or(-1, |_| 0)
}

/// How long the last successful load took, in ms, into the three (any may
/// be null): reading the song, preparing its arrangement, handing it to the
/// audio half. For timing an edit. UI thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_load_times(e: *mut CarveEngine, read: *mut f64, prepare: *mut f64, replace: *mut f64) {
    let Some(e) = (unsafe { e.as_mut() }) else { return };
    for (out, t) in [read, prepare, replace].into_iter().zip(e.times) {
        // SAFETY: the caller passes doubles or nulls.
        if let Some(out) = unsafe { out.as_mut() } {
            *out = t;
        }
    }
}

/// The next load takes over nothing from the song playing now
/// (`Session::start_over`). UI thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_start_over(e: *mut CarveEngine) {
    let Some(e) = (unsafe { e.as_mut() }) else { return };
    let _ = catch_unwind(AssertUnwindSafe(|| e.session.start_over()));
}

/// 1 plays, 0 stops. UI thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_set_playing(e: *mut CarveEngine, playing: c_int) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return -1 };
    guard(|| if playing != 0 { e.session.controller().play() } else { e.session.controller().stop() }, std::ptr::null_mut(), 0)
        .map_or(-1, |_| 0)
}

/// Plays once `seconds` have gone by, to the sample: a count-in. Nothing if
/// it plays already; a stop before then takes it back. UI thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_play_after(e: *mut CarveEngine, seconds: f64) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return -1 };
    let samples = (seconds.max(0.0) * e.rate).round() as usize;
    guard(|| e.session.controller().play_after(samples), std::ptr::null_mut(), 0).map_or(-1, |_| 0)
}

/// Samples of a count-in still to go after the last `carve_engine_process`,
/// 0 for none. The audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_audio_counting(a: *const CarveEngineAudio) -> i64 {
    let Some(a) = (unsafe { a.as_ref() }) else { return 0 };
    a.player.counting() as i64
}

/// Moves playback to `seconds` into the song, releasing what sounds. UI
/// thread. 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_seek(e: *mut CarveEngine, seconds: f64) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return -1 };
    let sample = (seconds.max(0.0) * e.rate).round() as u64;
    guard(|| e.session.controller().seek(sample), std::ptr::null_mut(), 0).map_or(-1, |_| 0)
}

/// Loops `start..end` (seconds) when `looping` is not 0, else plays straight
/// through. The jump at the end releases what sounds. UI thread. 0 on
/// success; -1 for a loop shorter than a sample.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_set_loop(e: *mut CarveEngine, looping: c_int, start: f64, end: f64) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return -1 };
    let at = |s: f64| (s.max(0.0) * e.rate).round() as u64;
    let region = (looping != 0).then(|| (at(start), at(end)));
    guard(|| e.session.controller().set_loop(region), std::ptr::null_mut(), 0).map_or(-1, |_| 0)
}

/// Plays a key live into the loaded song's track `track_id` (a generator's
/// id), at the start of the audio half's next block, playing or not: struck
/// at `velocity` (1..127), released at 0. The track holds it until its
/// release, through stops, seeks and new versions of the song. UI thread.
/// 0 when sent, 1 when the song has no such track, -1 on error.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_live_note(e: *mut CarveEngine, track_id: *const c_char, note: c_int, velocity: c_int) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return -1 };
    let note = note.clamp(0, 127) as u8;
    let velocity = (velocity > 0).then(|| crate::event::Event::velocity_from_midi(velocity.min(127) as u8));
    guard(|| e.session.live(read_str(track_id)?, note, velocity), std::ptr::null_mut(), 0).map_or(-1, |sent| if sent { 0 } else { 1 })
}

/// The loudest sample on each side (`*left`, `*right`) of the loaded song's
/// track `id` (a generator's id), bus ("group:" or "return:", then its id) or
/// "master" since the last call for it: what its meter shows. Tracks after
/// their faders (a muted one is left out: 1); busses after theirs; the master as it
/// leaves. UI thread. 0 with the peaks, 1 when the song has no such thing,
/// -1 on error.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_take_peaks(e: *mut CarveEngine, id: *const c_char, left: *mut f32, right: *mut f32) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return -1 };
    let (l, r) = match guard(|| Ok(e.session.take_peaks(read_str(id)?)), std::ptr::null_mut(), 0) {
        Some(Some(peaks)) => peaks,
        Some(None) => return 1,
        None => return -1,
    };
    // SAFETY: the caller passes two floats (or nulls, skipped).
    unsafe {
        if let Some(left) = left.as_mut() {
            *left = l;
        }
        if let Some(right) = right.as_mut() {
            *right = r;
        }
    }
    0
}

/// 1 while the audio half plays, as of its last block. UI thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_is_playing(e: *mut CarveEngine) -> c_int {
    let Some(e) = (unsafe { e.as_mut() }) else { return 0 };
    c_int::from(e.session.controller().status().is_playing())
}

/// Samples the loaded song's output lags it by (its effects' latency, as
/// compensated): an export drops this many from its start. UI thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_latency(e: *mut CarveEngine) -> u32 {
    let Some(e) = (unsafe { e.as_mut() }) else { return 0 };
    e.session.latency() as u32
}

/// Where the sound leaving now is in the song, in seconds: what a playhead
/// shows (`Status::audible`: the rendered position less the output's
/// latency, held at a start or a jump until its sound arrives). Also frees
/// what the audio half has let go of (a replaced song's instruments): call it
/// from a UI timer.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_position(e: *mut CarveEngine) -> f64 {
    let Some(e) = (unsafe { e.as_mut() }) else { return 0.0 };
    let rate = e.rate;
    catch_unwind(AssertUnwindSafe(|| {
        let c = e.session.controller();
        c.collect_garbage();
        c.status().audible() as f64 / rate
    }))
    .unwrap_or(0.0)
}

/// Renders `num_samples` into both channels (written, not added). The audio
/// thread; never allocates (except inside external plugins). Debug builds
/// (CARVE_RUST_PROFILE=dev) abort on an allocation here, as `render` does,
/// so Carve's own plugins the host calls back into carve-core for are
/// checked too.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_process(a: *mut CarveEngineAudio, left: *mut f32, right: *mut f32, num_samples: u32) {
    let Some(a) = (unsafe { a.as_mut() }) else { return };
    if left.is_null() || right.is_null() {
        return;
    }
    // SAFETY: the caller passes two buffers of `num_samples`.
    let (l, r) = unsafe { (std::slice::from_raw_parts_mut(left, num_samples as usize), std::slice::from_raw_parts_mut(right, num_samples as usize)) };
    let result = catch_unwind(AssertUnwindSafe(|| {
        assert_no_alloc::assert_no_alloc(|| {
            for (l, r) in l.chunks_mut(SCRATCH).zip(r.chunks_mut(SCRATCH)) {
                a.player.process(l, r);
            }
        });
    }));
    if result.is_err() {
        l.fill(0.0);
        r.fill(0.0);
    }
}

/// Where in the song, in samples, the sound the last `carve_engine_process`
/// ended with is (`Status::audible`, as of that block's end): what a
/// recording is placed by. -1 while stopped. The audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_audio_heard(a: *const CarveEngineAudio) -> i64 {
    let Some(a) = (unsafe { a.as_ref() }) else { return -1 };
    a.player.heard().map_or(-1, |s| s as i64)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_free(e: *mut CarveEngine) {
    if !e.is_null() {
        // SAFETY: from carve_engine_new, not used again.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(e) })));
    }
}

/// Frees the audio half, with whatever song it still holds. Not while the
/// device can still call carve_engine_process with it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_engine_audio_free(a: *mut CarveEngineAudio) {
    if !a.is_null() {
        // SAFETY: from carve_engine_new, not used again.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(a) })));
    }
}
