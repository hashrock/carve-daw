//! A C interface to the Kick Designer's offline render
//! (instruments/gabber_kick/dsp.rs), for carve-daw's
//! GabberKickPlugin::renderKick: the app hands over its patch as it holds it
//! and gets the kick back, which it then hands to the ported kernel
//! (`carve_fx_set_kick`). Declared in include/carve_gabber.h; keep the two
//! in step.
//!
//! Every function catches panics: unwinding into C is undefined behaviour.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::{c_char, c_int};
use std::panic::catch_unwind;

use crate::ffi_util::read_str;
use crate::instruments::gabber_kick::{self, dsp};

/// GabberKickDsp.h's Point, as include/carve_gabber.h lays it out.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveGabberPoint {
    pub x: f64,
    pub y: f64,
}

#[repr(C)]
pub struct CarveGabberStage {
    pub enabled: bool,
    pub start_freq: f64,
    pub end_freq: f64,
    pub start_gain: f64,
    pub end_gain: f64,
    pub q: f64,
    pub drive: f64,
    pub mix: f64,
    pub output: f64,
    pub shape: c_int,
    pub points: *const CarveGabberPoint,
    pub num_points: usize,
}

#[repr(C)]
pub struct CarveGabberPatch {
    pub base: f64,
    pub sweep: f64,
    pub pitch_decay: f64,
    pub attack: f64,
    pub duration: f64,
    pub click: f64,
    pub noise: f64,
    pub stages: *const CarveGabberStage,
    pub num_stages: usize,
    pub gain: f64,
    pub normalize: bool,
}

/// # Safety
/// `ptr` is null or points at `len` values live for the returned borrow.
unsafe fn slice_or_empty<'a, T>(ptr: *const T, len: usize) -> &'a [T] {
    if ptr.is_null() || len == 0 { &[] } else { unsafe { std::slice::from_raw_parts(ptr, len) } }
}

/// The patch as the app holds it, numbers as they are: the app has read its
/// stages from the tree's JSON already, so nothing is rounded here.
fn patch_of(p: &CarveGabberPatch) -> dsp::Patch {
    // SAFETY: the caller passes what the header says, live for the call.
    let stages = unsafe { slice_or_empty(p.stages, p.num_stages) };
    dsp::Patch {
        base: p.base,
        sweep: p.sweep,
        pitch_decay: p.pitch_decay,
        attack: p.attack,
        duration: p.duration,
        click: p.click,
        noise: p.noise,
        stages: stages
            .iter()
            .map(|s| dsp::Stage {
                enabled: s.enabled,
                start_freq: s.start_freq,
                end_freq: s.end_freq,
                start_gain: s.start_gain,
                end_gain: s.end_gain,
                q: s.q,
                drive: s.drive,
                mix: s.mix,
                output: s.output,
                shape: usize::try_from(s.shape).ok().and_then(|i| dsp::Shape::ALL.get(i).copied()).unwrap_or(dsp::Shape::SoftClip),
                // SAFETY: as above.
                points: unsafe { slice_or_empty(s.points, s.num_points) }.iter().map(|q| dsp::Point { x: q.x, y: q.y }).collect(),
            })
            .collect(),
        gain: p.gain,
        normalize: p.normalize,
    }
}

/// Copies `render` into the caller's `out` if it fits; how many it has.
fn hand_back(render: &dsp::Render, out: *mut f32, capacity: usize, peak: *mut f64, limited: *mut bool) -> usize {
    let n = render.samples.len();
    if n <= capacity && !out.is_null() {
        // SAFETY: the caller passes room for `capacity` floats.
        unsafe { std::slice::from_raw_parts_mut(out, n) }.copy_from_slice(&render.samples);
    }
    // SAFETY: each is null or the caller's.
    if let Some(p) = unsafe { peak.as_mut() } {
        *p = render.peak;
    }
    if let Some(l) = unsafe { limited.as_mut() } {
        *l = render.limited;
    }
    n
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_gabber_kick_frames(patch: *const CarveGabberPatch, rate: f64) -> usize {
    let Some(p) = (unsafe { patch.as_ref() }) else { return 0 };
    if !(rate > 0.0) {
        return 0;
    }
    catch_unwind(|| dsp::frames(&patch_of(p), rate)).unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_gabber_render(
    patch: *const CarveGabberPatch,
    rate: f64,
    out: *mut f32,
    capacity: usize,
    peak: *mut f64,
    limited: *mut bool,
) -> usize {
    let Some(p) = (unsafe { patch.as_ref() }) else { return 0 };
    if !(rate > 0.0) {
        return 0;
    }
    catch_unwind(|| hand_back(&dsp::render(&patch_of(p), rate), out, capacity, peak, limited)).unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_gabber_render_spec(spec_json: *const c_char, rate: f64, out: *mut f32, capacity: usize) -> usize {
    if !(rate > 0.0) {
        return 0;
    }
    catch_unwind(|| {
        let Ok(text) = read_str(spec_json) else { return 0 };
        let Ok(spec) = dsp::juce_json_parse(text) else { return 0 };
        let Ok(patch) = gabber_kick::patch_from_json(&spec) else { return 0 };
        hand_back(&dsp::render(&patch, rate), out, capacity, std::ptr::null_mut(), std::ptr::null_mut())
    })
    .unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_gabber_json_round_trip(value: f64) -> f64 {
    catch_unwind(|| dsp::juce_json_round_trip(value)).unwrap_or(f64::NAN)
}
