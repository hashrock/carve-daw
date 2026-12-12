//! A C interface to carve-core's ported effects (effects/), for carve-daw's
//! kernels::RustPort under CARVE_RUST_WAVETABLE: the app keeps its plugin
//! shell, parameters and editor, and only the sound (and the editor's graphs)
//! come from here. Declared in include/carve_effects.h; keep the two in step.
//!
//! Every function catches panics: unwinding into C is undefined behaviour.
//! An effect that panicked passes its input through from then on.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::{c_char, c_int};
use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::effects::{self, KernelEffect};
use crate::ffi_util::read_str;

pub struct CarveFx {
    effect: Box<dyn KernelEffect>,
    num_params: usize,
    poisoned: bool,
}

/// A new effect of a ported type (its PLUGIN type name), or null for a type
/// that is not ported. Not on the audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_new(type_name: *const c_char) -> *mut CarveFx {
    catch_unwind(|| {
        let name = read_str(type_name).ok()?;
        let port = effects::port(name)?;
        Some(Box::into_raw(Box::new(CarveFx { effect: (port.make)(), num_params: port.num_params, poisoned: false })))
    })
    .ok()
    .flatten()
    .unwrap_or(std::ptr::null_mut())
}

/// Not on the audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_free(fx: *mut CarveFx) {
    if !fx.is_null() {
        // SAFETY: from carve_fx_new, freed once.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(fx) })));
    }
}

/// Not on the audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_prepare(fx: *mut CarveFx, sample_rate: f64, max_block: c_int) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if catch_unwind(AssertUnwindSafe(|| fx.effect.prepare(sample_rate, usize::try_from(max_block).unwrap_or(0)))).is_err() {
        fx.poisoned = true;
    }
}

/// Processes `num_samples` of `num_channels` channels in place (the first two
/// are used, as the C++ kernels use them). `params` has one value per
/// parameter, in the C++ table's order. Audio thread: no allocation.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_process(
    fx: *mut CarveFx,
    params: *const f32,
    num_params: usize,
    channels: *const *mut f32,
    num_channels: c_int,
    num_samples: c_int,
) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    let (Ok(n_ch), Ok(n)) = (usize::try_from(num_channels), usize::try_from(num_samples)) else { return };
    if fx.poisoned || params.is_null() || channels.is_null() || num_params < fx.num_params || n == 0 {
        return;
    }
    // SAFETY: the caller passes num_params floats and num_channels channels
    // of num_samples floats each, distinct and live for the call.
    let params = unsafe { std::slice::from_raw_parts(params, num_params) };
    let pointers = unsafe { std::slice::from_raw_parts(channels, n_ch) };
    let mut slices: [&mut [f32]; 2] = [&mut [], &mut []];
    let used = n_ch.min(2);
    for (slot, &p) in slices.iter_mut().zip(pointers.iter()).take(used) {
        if p.is_null() {
            return;
        }
        *slot = unsafe { std::slice::from_raw_parts_mut(p, n) };
    }
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.process(&mut slices[..used], params))).is_err() {
        fx.poisoned = true;
    }
}

/// carve_fx_process_block's block, as include/carve_effects.h lays it out.
#[repr(C)]
pub struct CarveFxBlock {
    params: *const f32,
    num_params: usize,
    channels: *const *mut f32,
    num_channels: c_int,
    num_samples: c_int,
    playing: bool,
    time: f64,
    bpm: f64,
    inputs: *const f32,
    num_inputs: usize,
    outputs: *mut f32,
    num_outputs: usize,
    events: *const f64,
    num_events: usize,
}

/// The most channels a block hands an effect: the audio pair and what the
/// host adds after it (a sidechain).
const MAX_CHANNELS: usize = 8;

/// # Safety
/// `ptr` is null or points at `len` values live for the returned borrow.
unsafe fn slice_or_empty<'a, T>(ptr: *const T, len: usize) -> &'a [T] {
    if ptr.is_null() || len == 0 { &[] } else { unsafe { std::slice::from_raw_parts(ptr, len) } }
}

/// One block with its surroundings (see carve_fx_process): every channel
/// given, up to eight, the transport, inputs, outputs and events. Audio
/// thread: no allocation.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_process_block(fx: *mut CarveFx, block: *const CarveFxBlock) {
    let (Some(fx), Some(b)) = (unsafe { fx.as_mut() }, unsafe { block.as_ref() }) else { return };
    let (Ok(n_ch), Ok(n)) = (usize::try_from(b.num_channels), usize::try_from(b.num_samples)) else { return };
    if fx.poisoned || b.params.is_null() || b.channels.is_null() || b.num_params < fx.num_params || n == 0 {
        return;
    }
    // SAFETY: the caller passes what the header says, live for the call,
    // with the channels distinct.
    let params = unsafe { std::slice::from_raw_parts(b.params, b.num_params) };
    let pointers = unsafe { std::slice::from_raw_parts(b.channels, n_ch) };
    let inputs = unsafe { slice_or_empty(b.inputs, b.num_inputs) };
    let events = unsafe { slice_or_empty(b.events, b.num_events) };
    let outputs: &mut [f32] =
        if b.outputs.is_null() || b.num_outputs == 0 { &mut [] } else { unsafe { std::slice::from_raw_parts_mut(b.outputs, b.num_outputs) } };

    let mut slices: [&mut [f32]; MAX_CHANNELS] = Default::default();
    let used = n_ch.min(MAX_CHANNELS);
    for (slot, &p) in slices.iter_mut().zip(pointers.iter()).take(used) {
        if p.is_null() {
            return;
        }
        *slot = unsafe { std::slice::from_raw_parts_mut(p, n) };
    }

    let mut ctx = effects::Context { playing: b.playing, time: b.time, bpm: b.bpm, inputs, outputs, events };
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.process_with(&mut slices[..used], params, &mut ctx))).is_err() {
        fx.poisoned = true;
    }
}

/// The delay the effect adds, in samples, after carve_fx_prepare.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_latency(fx: *const CarveFx) -> f64 {
    unsafe { fx.as_ref() }.map_or(0.0, |fx| catch_unwind(AssertUnwindSafe(|| fx.effect.latency_samples())).unwrap_or(0.0))
}

/// One of a ported type's editor graphs: `ys[i]` for `xs[i]`, from the
/// parameters (one per parameter, in the C++ table's order). False for a type
/// or graph there is none of. Any thread; allocates nothing.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_graph(
    type_name: *const c_char,
    graph: *const c_char,
    params: *const f32,
    num_params: usize,
    sample_rate: f64,
    xs: *const f32,
    ys: *mut f32,
    count: usize,
) -> bool {
    catch_unwind(|| {
        let (Ok(t), Ok(g)) = (read_str(type_name), read_str(graph)) else { return false };
        if params.is_null() || xs.is_null() || ys.is_null() {
            return false;
        }
        // SAFETY: the caller passes num_params params and count xs and ys.
        let params = unsafe { std::slice::from_raw_parts(params, num_params) };
        let xs = unsafe { std::slice::from_raw_parts(xs, count) };
        let ys = unsafe { std::slice::from_raw_parts_mut(ys, count) };
        effects::graph(t, g, params, sample_rate, xs, ys)
    })
    .unwrap_or(false)
}
