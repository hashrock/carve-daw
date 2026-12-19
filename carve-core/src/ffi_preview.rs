//! The look-ahead preview for a host (carve-daw): what one effect hears,
//! rendered ahead of time (preview.rs). Declared in include/carve_engine.h;
//! keep the two in step.
//!
//! Split in three as carve_analysis_* is: carve_preview_new plans and
//! prepares (the host's create and prepare run there), carve_preview_run
//! renders, and carve_preview_free drops the instruments (the host's
//! destroy). carve-daw runs all three on one worker thread of its own, so
//! a preview never holds up its UI.

// C entry points take raw pointers by design; each documents what it expects.
#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::c_char;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};

use crate::ffi_song::CarveSong;
use crate::ffi_util::{guard, read_str};
use crate::instruments::hosted::CarveInstrumentHost;
use crate::preview::{self, Prepared, Preview};
use crate::render::Played;

pub struct CarvePreview {
    prepared: Option<Prepared>,
    preview: Option<Preview>,
    played: Option<Played>,
}

/// Plans and prepares the preview of effect `effect_id` (an effect spec's
/// "effect") in `song_json`, with track `overlay_track_id` beside it (null
/// for none); null with `err` filled on failure. `host`: the table that
/// makes its hosted instruments and effects, copied (null for none); its
/// context must outlive the preview. The host's thread for instruments.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_new(
    song_json: *const c_char,
    effect_id: *const c_char,
    overlay_track_id: *const c_char,
    host: *const CarveInstrumentHost,
    err: *mut c_char,
    err_len: usize,
) -> *mut CarvePreview {
    guard(
        || {
            let song: serde_json::Value = serde_json::from_str(read_str(song_json)?).map_err(|e| e.to_string())?;
            let overlay = if overlay_track_id.is_null() { None } else { Some(read_str(overlay_track_id)?) };
            let plan = preview::plan(&song, read_str(effect_id)?, overlay.filter(|o| !o.is_empty()))?;
            // SAFETY: the caller passes a valid table or null.
            let host = unsafe { host.as_ref() };
            let prepared = preview::prepare_hosted(plan, host)?;
            Ok(Box::into_raw(Box::new(CarvePreview { prepared: Some(prepared), preview: None, played: None })))
        },
        err,
        err_len,
    )
    .unwrap_or(std::ptr::null_mut())
}

/// `carve_preview_new` for a song handed over as structs (ffi_song.rs):
/// what the app previews. The song stays the caller's.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_new_song(
    song: *const CarveSong,
    effect_id: *const c_char,
    overlay_track_id: *const c_char,
    host: *const CarveInstrumentHost,
    err: *mut c_char,
    err_len: usize,
) -> *mut CarvePreview {
    guard(
        || {
            // SAFETY: the caller passes a live song or null.
            let song = unsafe { song.as_ref() }.ok_or("null song")?;
            let overlay = if overlay_track_id.is_null() { None } else { Some(read_str(overlay_track_id)?) };
            let plan = preview::plan_song(&song.song, read_str(effect_id)?, overlay.filter(|o| !o.is_empty()))?;
            // SAFETY: the caller passes a valid table or null.
            let host = unsafe { host.as_ref() };
            let prepared = preview::prepare_hosted(plan, host)?;
            Ok(Box::into_raw(Box::new(CarvePreview { prepared: Some(prepared), preview: None, played: None })))
        },
        err,
        err_len,
    )
    .unwrap_or(std::ptr::null_mut())
}

/// Renders song samples `[from, to)` once (`to` 0: to the song's end). 0,
/// or -1 with `err` filled. Any thread, not two at once with the same
/// preview. `cancel`: null, or an int another thread may set non-zero to
/// stop the render between blocks.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_run(p: *mut CarvePreview, from: u64, to: u64, cancel: *const i32, err: *mut c_char, err_len: usize) -> i32 {
    guard(
        || {
            // SAFETY: the caller passes a live preview it is not using elsewhere.
            let p = unsafe { p.as_mut() }.ok_or("null preview")?;
            let prepared = p.prepared.take().ok_or("preview already run")?;
            let window = if from == 0 && to == 0 { None } else { Some((from, if to == 0 { u64::MAX } else { to })) };
            let stop = AtomicBool::new(false);
            let (result, played) = if cancel.is_null() {
                preview::render_window(prepared, window, &stop)?
            } else {
                // SAFETY: the caller keeps the int alive, aligned, and only
                // touched atomically, until this returns.
                let flag = unsafe { AtomicI32::from_ptr(cancel.cast_mut()) };
                preview::render_window_until(prepared, window, || flag.load(Ordering::Relaxed) != 0)?
            };
            p.preview = Some(result);
            // Kept for carve_preview_free, which drops the instruments.
            p.played = Some(played);
            Ok(0)
        },
        err,
        err_len,
    )
    .unwrap_or(-1)
}

/// After carve_preview_run: signal `which` (0 what the effect hears, 1 the
/// overlay track, 2 what its detector hears on a sidechain), mono from song sample `start` at `sample_rate`. Valid while
/// the preview lives. An overlay or a sidechain there is none of is 0 samples long.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_signal(p: *const CarvePreview, which: i32, data: *mut *const f32, length: *mut usize, sample_rate: *mut f64, start: *mut u64) -> i32 {
    // SAFETY: a live preview, only read.
    let Some(result) = (unsafe { p.as_ref() }).and_then(|p| p.preview.as_ref()) else { return -1 };
    let signal = match which {
        0 => &result.input,
        1 => &result.overlay,
        2 => &result.sidechain,
        _ => return -1,
    };
    if data.is_null() || length.is_null() || sample_rate.is_null() || start.is_null() {
        return -1;
    }
    // SAFETY: the caller's out-pointers, checked above.
    unsafe {
        *data = signal.as_ptr();
        *length = signal.len();
        *sample_rate = result.sample_rate;
        *start = result.start;
    }
    0
}

/// The host's thread for instruments: their destroy runs here.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_free(p: *mut CarvePreview) {
    if !p.is_null() {
        // SAFETY: made by carve_preview_new and freed once.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(p) })));
    }
}
