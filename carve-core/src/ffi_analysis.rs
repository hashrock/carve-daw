//! Mix analysis for a host (carve-daw): the song rendered with every track's
//! stem and measured (analysis.rs), the report handed back as JSON. Declared
//! in include/carve_engine.h; keep the two in step.
//!
//! Split in three so a host can keep its instruments on its UI thread, as
//! carve_engine_* does: `carve_analysis_new` prepares the song there (the
//! host's create and prepare run then), `carve_analysis_run` renders and
//! measures on any one thread, and `carve_analysis_free` drops the
//! instruments back on the UI thread.

// C entry points take raw pointers by design; each documents what it expects.
#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::{CString, c_char};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::sync::Arc;
use std::sync::atomic::{AtomicI32, Ordering};

use crate::analysis::{self, Settings, StemMeasure};
use crate::ffi_song::CarveSong;
use crate::ffi_util::{guard, read_str};
use crate::instruments::hosted::CarveInstrumentHost;
use crate::kept::KeptSignal;
use crate::player::Arrangement;
use crate::preview::CANCELLED;
use crate::render::{self, BLOCK_SIZE, Keep, Played, Rendered, Stem};
use crate::song::Song;

pub struct CarveAnalysis {
    song: Song,
    arrangement: Option<Arrangement>,
    played: Option<Played>,
    keep: Keep,
    /// The dry signals it plays in place of the instruments, if it does.
    replaying: Option<Arc<Vec<KeptSignal>>>,
    /// When it copies tracks: the stems' measurements from the render it
    /// copies them from, and which tracks it re-renders instead.
    reuse: Option<(Arc<Vec<StemMeasure>>, Vec<usize>)>,
    /// What `run` kept, for carve_analysis_take_dry.
    kept: Option<CarveDry>,
    /// What `run` measured, for carve_analysis_stem.
    measured: Option<(Rendered, Vec<Stem>)>,
}

/// Every track's dry signal from one analysis, and its signal after its
/// fader: see carve_analysis_take_dry.
pub struct CarveDry {
    dry: Arc<Vec<KeptSignal>>,
    wet: Option<Arc<Vec<KeptSignal>>>,
    /// The stems' measurements from the same render as `wet`: a copied
    /// track's stem is the same signal, so they need no measuring again.
    measured: Option<Arc<Vec<StemMeasure>>>,
}

/// Prepares `song_json` for analysis; null (with `err` filled) on failure.
/// `host`: the table that makes its hosted instruments and effects, copied
/// (null for none); its context must outlive the analysis. The host's thread
/// for instruments.
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_new(song_json: *const c_char, host: *const CarveInstrumentHost, err: *mut c_char, err_len: usize) -> *mut CarveAnalysis {
    guard(
        || {
            let song = Song::from_json(read_str(song_json)?)?;
            // SAFETY: the caller passes a valid table or null.
            let host = unsafe { host.as_ref() };
            let arrangement = Arrangement::prepare_hosted(&song, song.sample_rate, BLOCK_SIZE, host)?;
            Ok(Box::into_raw(Box::new(CarveAnalysis { song, arrangement: Some(arrangement), played: None, keep: Keep::default(), replaying: None, reuse: None, kept: None, measured: None })))
        },
        err,
        err_len,
    )
    .unwrap_or(std::ptr::null_mut())
}

/// `carve_analysis_new` for a song handed over as structs (ffi_song.rs):
/// what the app analyses. The song stays the caller's.
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_new_song(song: *const CarveSong, host: *const CarveInstrumentHost, err: *mut c_char, err_len: usize) -> *mut CarveAnalysis {
    guard(
        || {
            // SAFETY: the caller passes a live song or null.
            let song = unsafe { song.as_ref() }.ok_or("null song")?.song.clone();
            // SAFETY: the caller passes a valid table or null.
            let host = unsafe { host.as_ref() };
            let arrangement = Arrangement::prepare_hosted(&song, song.sample_rate, BLOCK_SIZE, host)?;
            Ok(Box::into_raw(Box::new(CarveAnalysis { song, arrangement: Some(arrangement), played: None, keep: Keep::default(), replaying: None, reuse: None, kept: None, measured: None })))
        },
        err,
        err_len,
    )
    .unwrap_or(std::ptr::null_mut())
}

/// Renders and measures, once: the report as JSON (free it with
/// carve_string_free), or null with `err` filled. Any thread, but not two at
/// once with the same analysis. `cancel`: null, or an int another thread may
/// set non-zero to stop it (between blocks, and before it measures), which
/// fails with "cancelled".
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_run(a: *mut CarveAnalysis, cancel: *const i32, err: *mut c_char, err_len: usize) -> *mut c_char {
    guard(
        || {
            // SAFETY: the caller passes a live analysis it is not using elsewhere.
            let a = unsafe { a.as_mut() }.ok_or("null analysis")?;
            let arrangement = a.arrangement.take().ok_or("analysis already run")?;
            let t0 = std::time::Instant::now();
            let cancelled = || {
                // SAFETY: the caller keeps the int alive, aligned, and only
                // touched atomically, until this returns.
                !cancel.is_null() && unsafe { AtomicI32::from_ptr(cancel.cast_mut()) }.load(Ordering::Relaxed) != 0
            };
            let (result, played) = render::render_prepared_stems_until(&a.song, arrangement, a.keep, cancelled)?;
            let rendered = t0.elapsed();
            // Kept for carve_analysis_free, which drops the instruments.
            a.played = Some(played);
            let (mix, stems, kept) = result.filter(|_| !cancelled()).ok_or(CANCELLED)?;
            let reuse: Vec<Option<&StemMeasure>> = match &a.reuse {
                Some((measured, redone)) => (0..stems.len()).map(|i| if redone.contains(&i) { None } else { measured.get(i) }).collect(),
                None => Vec::new(),
            };
            let (mut report, measured) = analysis::analyse_reusing(&a.song, &mix, &stems, &Settings::default(), &reuse);
            let dry = if a.keep.dry { Some(Arc::new(kept.dry)) } else { a.replaying.clone() };
            if let Some(dry) = dry {
                let wet = a.keep.wet.then(|| Arc::new(kept.wet));
                a.kept = Some(CarveDry { dry, measured: wet.as_ref().map(|_| Arc::new(measured)), wet });
            }
            report.timing = Some(analysis::Timing {
                render_ms: rendered.as_secs_f64() * 1000.0,
                analyse_ms: (t0.elapsed() - rendered).as_secs_f64() * 1000.0,
            });
            a.measured = Some((mix, stems));
            let json = serde_json::to_string(&report).map_err(|e| e.to_string())?;
            Ok(CString::new(json).map_err(|e| e.to_string())?.into_raw())
        },
        err,
        err_len,
    )
    .unwrap_or(std::ptr::null_mut())
}

/// The host's thread for instruments: their destroy runs here.
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_free(a: *mut CarveAnalysis) {
    if !a.is_null() {
        // SAFETY: made by carve_analysis_new and freed once.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(a) })));
    }
}

/// Before carve_analysis_run: keep every track's dry signal, and its signal
/// after its fader. 0 on success.
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_capture_dry(a: *mut CarveAnalysis) -> i32 {
    // SAFETY: the caller passes a live analysis it is not using elsewhere.
    match unsafe { a.as_mut() } {
        Some(a) if a.arrangement.is_some() => {
            a.keep = Keep { dry: true, wet: true };
            0
        }
        _ => -1,
    }
}

/// After carve_analysis_run: the signals it kept, or null. From a replay,
/// the dry signals it played with the signals after the faders it made:
/// what the next replay_changed copies its unchanged tracks from.
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_take_dry(a: *mut CarveAnalysis) -> *mut CarveDry {
    // SAFETY: the caller passes a live analysis it is not using elsewhere.
    match unsafe { a.as_mut() }.and_then(|a| a.kept.take()) {
        Some(kept) => Box::into_raw(Box::new(kept)),
        None => std::ptr::null_mut(),
    }
}

/// Before carve_analysis_run: play `dry` in place of the instruments.
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_replay_dry(a: *mut CarveAnalysis, dry: *const CarveDry, err: *mut c_char, err_len: usize) -> i32 {
    carve_analysis_replay_changed(a, dry, std::ptr::null(), 0, err, err_len).min(0)
}

/// carve_analysis_replay_dry, re-rendering only the tracks whose `changed`
/// byte (in the stems' order, `count` of them) is not 0 -- and any whose
/// sidechain hears one of those. The others are copied from `dry`'s signals
/// after their faders, so a track whose effects or fader differ from the
/// render that made `dry` must be marked. With `changed` null, or `dry`
/// holding no such signals, everything re-renders. The number of tracks
/// re-rendered, or -1.
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_replay_changed(a: *mut CarveAnalysis, dry: *const CarveDry, changed: *const u8, count: usize, err: *mut c_char, err_len: usize) -> i32 {
    guard(
        || {
            // SAFETY: live pointers from this library, not used elsewhere meanwhile.
            let a = unsafe { a.as_mut() }.ok_or("null analysis")?;
            let dry = unsafe { dry.as_ref() }.ok_or("null dry signals")?;
            let marks: Vec<bool> = if changed.is_null() {
                Vec::new()
            } else {
                // SAFETY: the caller's `count` bytes.
                unsafe { std::slice::from_raw_parts(changed, count) }.iter().map(|&b| b != 0).collect()
            };
            let wet = if changed.is_null() { None } else { dry.wet.as_ref() };
            let redone = a.arrangement.as_mut().ok_or("analysis already run")?.replay_changed(&dry.dry, wet, &marks)?;
            a.replaying = Some(Arc::clone(&dry.dry));
            a.reuse = match (wet, &dry.measured) {
                (Some(_), Some(m)) => Some((Arc::clone(m), redone.clone())),
                _ => None,
            };
            a.keep = Keep { dry: false, wet: true };
            Ok(i32::try_from(redone.len()).unwrap_or(i32::MAX))
        },
        err,
        err_len,
    )
    .unwrap_or(-1)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_dry_free(d: *mut CarveDry) {
    if !d.is_null() {
        // SAFETY: made by carve_analysis_take_dry and freed once.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(d) })));
    }
}

fn hand_out(l: &[f32], r: &[f32], left: *mut *const f32, right: *mut *const f32, length: *mut usize) -> i32 {
    if left.is_null() || right.is_null() || length.is_null() {
        return -1;
    }
    // SAFETY: the caller's out-pointers, checked above.
    unsafe {
        *left = l.as_ptr();
        *right = r.as_ptr();
        *length = l.len().min(r.len());
    }
    0
}

/// After carve_analysis_run: stem `index`, or the mix for usize::MAX.
#[unsafe(no_mangle)]
pub extern "C" fn carve_analysis_stem(a: *const CarveAnalysis, index: usize, left: *mut *const f32, right: *mut *const f32, length: *mut usize) -> i32 {
    // SAFETY: a live analysis, only read.
    let Some((mix, stems)) = unsafe { a.as_ref() }.and_then(|a| a.measured.as_ref()) else { return -1 };
    if index == usize::MAX {
        return hand_out(&mix.left, &mix.right, left, right, length);
    }
    stems.get(index).map_or(-1, |s| hand_out(&s.left, &s.right, left, right, length))
}

/// Track `index`'s dry signal's length in samples.
#[unsafe(no_mangle)]
pub extern "C" fn carve_dry_length(d: *const CarveDry, index: usize, length: *mut usize) -> i32 {
    // SAFETY: a live CarveDry, only read; `length` the caller's.
    let Some(d) = (unsafe { d.as_ref() }) else { return -1 };
    match (d.dry.get(index), unsafe { length.as_mut() }) {
        (Some(k), Some(length)) => {
            *length = k.len();
            0
        }
        _ => -1,
    }
}

/// Track `index`'s dry signal from sample `from`: `count` samples into each
/// of `left` and `right`, zeros past its end.
#[unsafe(no_mangle)]
pub extern "C" fn carve_dry_read(d: *const CarveDry, index: usize, from: usize, left: *mut f32, right: *mut f32, count: usize) -> i32 {
    // SAFETY: a live CarveDry, only read.
    let Some(d) = (unsafe { d.as_ref() }) else { return -1 };
    let Some(k) = d.dry.get(index) else { return -1 };
    if left.is_null() || right.is_null() {
        return -1;
    }
    // SAFETY: the caller's `count` floats each.
    let (l, r) = unsafe { (std::slice::from_raw_parts_mut(left, count), std::slice::from_raw_parts_mut(right, count)) };
    k.read(from, l, r);
    0
}

/// Bytes the kept signals hold, dry and after the faders.
#[unsafe(no_mangle)]
pub extern "C" fn carve_dry_bytes(d: *const CarveDry) -> usize {
    // SAFETY: a live CarveDry, only read.
    let Some(d) = (unsafe { d.as_ref() }) else { return 0 };
    d.dry.iter().chain(d.wet.iter().flat_map(|w| w.iter())).map(KeptSignal::bytes).sum()
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_string_free(s: *mut c_char) {
    if !s.is_null() {
        // SAFETY: made by CString::into_raw here and freed once.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { CString::from_raw(s) })));
    }
}
