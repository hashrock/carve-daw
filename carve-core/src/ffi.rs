//! A C interface to playback, for hosts written in something else: the iPad
//! probe app (ios/), and later carve-daw's JUCE app. Declared in
//! include/carve_core.h; keep the two in step.
//!
//! Every function catches panics: unwinding into C is undefined behaviour,
//! and a host should get an error, not a crash in someone else's frame.

use std::ffi::{c_char, c_int};
use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::audio::{Output, Running};
use crate::ffi_util::{guard, read_str};
use crate::player::{self, Arrangement, Session, SCRATCH};
use crate::song::Song;

pub struct CarvePlayer {
    session: Session,
    running: Running,
    rate: f64,
    end: u64,
}

#[repr(C)]
#[derive(Default)]
pub struct CarveStatus {
    pub position_seconds: f64,
    pub end_seconds: f64,
    pub sample_rate: f64,
    /// Highest callback load since the last call; 1.0 = all of the buffer's time.
    pub peak_load: f64,
    pub playing: c_int,
    pub buffer_frames: u32,
    pub callbacks: u64,
    pub overruns: u64,
    pub device_errors: u64,
}

/// The song and where its last note ends, in samples.
fn parse(json: &str, rate: f64) -> Result<(Song, u64), String> {
    let song = Song::from_json(json)?;
    let end = Arrangement::prepare(&song, rate, 1)?.end();
    Ok((song, end))
}

/// Opens the default output, prepares `song_json` at its rate, and starts the
/// device (silent until play). `buffer_frames` 0 takes the device's default.
/// Null on failure, with the reason in `err`.
#[unsafe(no_mangle)]
pub extern "C" fn carve_player_open(song_json: *const c_char, buffer_frames: u32, err: *mut c_char, err_len: usize) -> *mut CarvePlayer {
    guard(
        || {
            let json = read_str(song_json)?;
            let output = Output::open_default((buffer_frames > 0).then_some(buffer_frames))?;
            let rate = output.sample_rate();
            let (controller, player) = player::new(SCRATCH);
            let mut session = Session::new(controller, rate, SCRATCH);
            let (song, end) = parse(json, rate)?;
            session.load(&song)?;
            let running = output.start(player)?;
            Ok(Box::into_raw(Box::new(CarvePlayer { session, running, rate, end })))
        },
        err,
        err_len,
    )
    .unwrap_or(std::ptr::null_mut())
}

/// Swaps the song while it plays, keeping the position (in beats) and every
/// track whose id is unchanged, with what it is sounding. 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn carve_player_load(p: *mut CarvePlayer, song_json: *const c_char, err: *mut c_char, err_len: usize) -> c_int {
    let Some(p) = (unsafe { p.as_mut() }) else { return -1 };
    guard(
        || {
            let (song, end) = parse(read_str(song_json)?, p.rate)?;
            p.session.load(&song)?;
            p.end = end;
            Ok(())
        },
        err,
        err_len,
    )
    .map_or(-1, |_| 0)
}

fn command(p: *mut CarvePlayer, f: impl FnOnce(&mut CarvePlayer) -> Result<(), String>) -> c_int {
    let Some(p) = (unsafe { p.as_mut() }) else { return -1 };
    guard(|| f(p), std::ptr::null_mut(), 0).map_or(-1, |_| 0)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_player_play(p: *mut CarvePlayer) -> c_int {
    command(p, |p| p.session.controller().play())
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_player_stop(p: *mut CarvePlayer) -> c_int {
    command(p, |p| p.session.controller().stop())
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_player_seek(p: *mut CarvePlayer, seconds: f64) -> c_int {
    command(p, |p| {
        let s = (seconds.max(0.0) * p.rate).round() as u64;
        p.session.controller().seek(s)
    })
}

/// Loops `start..end` seconds; `end <= start` turns looping off.
#[unsafe(no_mangle)]
pub extern "C" fn carve_player_set_loop(p: *mut CarvePlayer, start: f64, end: f64) -> c_int {
    command(p, |p| {
        let s = |t: f64| (t.max(0.0) * p.rate).round() as u64;
        p.session.controller().set_loop((end > start).then(|| (s(start), s(end))))
    })
}

/// Also frees what the audio thread has let go of: call it from a UI timer.
#[unsafe(no_mangle)]
pub extern "C" fn carve_player_status(p: *mut CarvePlayer, out: *mut CarveStatus) -> c_int {
    let Some(out) = (unsafe { out.as_mut() }) else { return -1 };
    command(p, |p| {
        let c = p.session.controller();
        c.collect_garbage();
        let st = c.status().clone();
        let s = &p.running.stats;
        *out = CarveStatus {
            position_seconds: st.position() as f64 / p.rate,
            end_seconds: p.end as f64 / p.rate,
            sample_rate: p.rate,
            peak_load: s.take_peak_load(),
            playing: c_int::from(st.is_playing()),
            buffer_frames: s.max_frames(),
            callbacks: s.callbacks(),
            overruns: s.overruns(),
            device_errors: s.errors(),
        };
        Ok(())
    })
}

/// Stops the device and frees everything. `p` may be null.
#[unsafe(no_mangle)]
pub extern "C" fn carve_player_close(p: *mut CarvePlayer) {
    if !p.is_null() {
        // SAFETY: `p` came from carve_player_open and is not used again.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(p) })));
    }
}
