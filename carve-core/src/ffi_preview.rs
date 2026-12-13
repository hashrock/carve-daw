//! The look-ahead preview for a host (carve-daw): what one effect hears,
//! rendered ahead of time (preview.rs). Declared in include/carve_engine.h;
//! keep the two in step.
//!
//! Split in three as carve_analysis_* is, so the host's instruments are
//! made and destroyed on its UI thread: carve_preview_new plans and
//! prepares there, carve_preview_run renders on any one thread, and
//! carve_preview_free drops the instruments back on the UI thread.

// C entry points take raw pointers by design; each documents what it expects.
#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::c_char;

use crate::ffi_util::{guard, read_str};
use crate::preview::{self, Prepared, Preview};
use crate::render::Played;

pub struct CarvePreview {
    prepared: Option<Prepared>,
    preview: Option<Preview>,
    played: Option<Played>,
}

/// Plans and prepares the preview of effect `effect_id` (an effect spec's
/// "effect") in `song_json`, with track `overlay_track_id` beside it (null
/// for none); null with `err` filled on failure. The host's thread for
/// instruments.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_new(song_json: *const c_char, effect_id: *const c_char, overlay_track_id: *const c_char, err: *mut c_char, err_len: usize) -> *mut CarvePreview {
    guard(
        || {
            let song: serde_json::Value = serde_json::from_str(read_str(song_json)?).map_err(|e| e.to_string())?;
            let overlay = if overlay_track_id.is_null() { None } else { Some(read_str(overlay_track_id)?) };
            let plan = preview::plan(&song, read_str(effect_id)?, overlay.filter(|o| !o.is_empty()))?;
            let prepared = preview::prepare(plan)?;
            Ok(Box::into_raw(Box::new(CarvePreview { prepared: Some(prepared), preview: None, played: None })))
        },
        err,
        err_len,
    )
    .unwrap_or(std::ptr::null_mut())
}

/// Renders, once. 0, or -1 with `err` filled. Any thread, not two at once
/// with the same preview.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_run(p: *mut CarvePreview, err: *mut c_char, err_len: usize) -> i32 {
    guard(
        || {
            // SAFETY: the caller passes a live preview it is not using elsewhere.
            let p = unsafe { p.as_mut() }.ok_or("null preview")?;
            let prepared = p.prepared.take().ok_or("preview already run")?;
            let (result, played) = preview::render(prepared)?;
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
/// overlay track), mono from the song's start at `sample_rate`. Valid while
/// the preview lives. An overlay there is none of is 0 samples long.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_signal(p: *const CarvePreview, which: i32, data: *mut *const f32, length: *mut usize, sample_rate: *mut f64) -> i32 {
    // SAFETY: a live preview, only read.
    let Some(result) = (unsafe { p.as_ref() }).and_then(|p| p.preview.as_ref()) else { return -1 };
    let signal = match which {
        0 => &result.input,
        1 => &result.overlay,
        _ => return -1,
    };
    if data.is_null() || length.is_null() || sample_rate.is_null() {
        return -1;
    }
    // SAFETY: the caller's out-pointers, checked above.
    unsafe {
        *data = signal.as_ptr();
        *length = signal.len();
        *sample_rate = result.sample_rate;
    }
    0
}

/// The host's thread for instruments: their destroy runs here.
#[unsafe(no_mangle)]
pub extern "C" fn carve_preview_free(p: *mut CarvePreview) {
    if !p.is_null() {
        // SAFETY: made by carve_preview_new and freed once.
        drop(unsafe { Box::from_raw(p) });
    }
}
