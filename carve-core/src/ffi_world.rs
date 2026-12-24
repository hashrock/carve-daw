//! A C interface to the WORLD vocoder (world.rs), for the UTAU singer's note
//! synthesis (src/voice/VoiceSynth.cpp). Declared in include/carve_world.h;
//! keep the two in step. Not for the audio thread: everything here allocates.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::{c_char, c_int};

use crate::ffi_util::guard;
use crate::world::{self, Analysis, Reading};

/// How a recording is read, as include/carve_world.h lays it out.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveWorldReading {
    pub f0_floor: f64,
    pub f0_ceil: f64,
    pub frame_period_ms: f64,
}

impl From<CarveWorldReading> for Reading {
    fn from(c: CarveWorldReading) -> Reading {
        Reading { f0_floor: c.f0_floor, f0_ceil: c.f0_ceil, frame_period_ms: c.frame_period_ms }
    }
}

/// `count` doubles at `data`; an error for a null.
fn input<'a>(data: *const f64, count: usize) -> Result<&'a [f64], String> {
    if data.is_null() {
        return Err("null data".into());
    }
    // SAFETY: the caller promises `count` readable doubles that outlive the call.
    Ok(unsafe { std::slice::from_raw_parts(data, count) })
}

fn size(count: c_int) -> Result<usize, String> {
    usize::try_from(count).map_err(|_| "negative size".into())
}

/// Takes a recording apart. Null, with the reason in `err`, when it cannot
/// be; else to be let go with `carve_world_free`.
#[unsafe(no_mangle)]
pub extern "C" fn carve_world_analyse(
    x: *const f64,
    num_samples: c_int,
    sample_rate: f64,
    reading: CarveWorldReading,
    pitch_only: bool,
    err: *mut c_char,
    err_len: c_int,
) -> *mut Analysis {
    let analysed = guard(
        || {
            let x = input(x, size(num_samples)?)?;
            if pitch_only {
                let f0 = world::pitch(x, sample_rate, reading.into())?;
                return Ok(Analysis { fft_size: 0, f0, spectrum: Vec::new(), aperiodicity: Vec::new() });
            }
            world::analyse(x, sample_rate, reading.into())
        },
        err,
        usize::try_from(err_len).unwrap_or(0),
    );
    analysed.map_or(std::ptr::null_mut(), |a| Box::into_raw(Box::new(a)))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_world_free(analysis: *mut Analysis) {
    if !analysis.is_null() {
        // SAFETY: made by carve_world_analyse, and freed once.
        drop(unsafe { Box::from_raw(analysis) });
    }
}

/// An analysis's sizes and rows, as include/carve_world.h lays them out:
/// valid until it is freed.
#[repr(C)]
pub struct CarveWorldFrames {
    pub num_frames: c_int,
    pub fft_size: c_int,
    pub f0: *const f64,
    pub spectrum: *const f32,
    pub aperiodicity: *const f32,
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_world_frames(analysis: *const Analysis) -> CarveWorldFrames {
    // SAFETY: null, or made by carve_world_analyse and not yet freed.
    match unsafe { analysis.as_ref() } {
        Some(a) => CarveWorldFrames {
            num_frames: a.f0.len() as c_int,
            fft_size: a.fft_size as c_int,
            f0: a.f0.as_ptr(),
            spectrum: a.spectrum.as_ptr(),
            aperiodicity: a.aperiodicity.as_ptr(),
        },
        None => CarveWorldFrames {
            num_frames: 0,
            fft_size: 0,
            f0: std::ptr::null(),
            spectrum: std::ptr::null(),
            aperiodicity: std::ptr::null(),
        },
    }
}

/// Puts a sound together: `num_samples` doubles into `out`. False, with the
/// reason in `err` and `out` untouched, when it cannot.
#[unsafe(no_mangle)]
pub extern "C" fn carve_world_synthesise(
    f0: *const f64,
    spectrum: *const f64,
    aperiodicity: *const f64,
    num_frames: c_int,
    fft_size: c_int,
    frame_period_ms: f64,
    sample_rate: f64,
    out: *mut f64,
    num_samples: c_int,
    err: *mut c_char,
    err_len: c_int,
) -> bool {
    guard(
        || {
            let (frames, fft, length) = (size(num_frames)?, size(fft_size)?, size(num_samples)?);
            let cells = frames.checked_mul(fft / 2 + 1).ok_or("too many frames")?;
            if out.is_null() {
                return Err("null data".into());
            }
            let y = world::synthesise(
                input(f0, frames)?,
                input(spectrum, cells)?,
                input(aperiodicity, cells)?,
                fft,
                frame_period_ms,
                sample_rate,
                length,
            )?;
            debug_assert_eq!(y.len(), length);
            // SAFETY: the caller promises `num_samples` writable doubles.
            unsafe { std::ptr::copy_nonoverlapping(y.as_ptr(), out, y.len().min(length)) };
            Ok(())
        },
        err,
        usize::try_from(err_len).unwrap_or(0),
    )
    .is_some()
}
