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

/// The delay the effect adds, in samples, after `carve_fx_prepare`. Any
/// thread the effect is not processing on.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_latency(fx: *const CarveFx) -> f64 {
    let Some(fx) = (unsafe { fx.as_ref() }) else { return 0.0 };
    catch_unwind(AssertUnwindSafe(|| fx.effect.latency_samples())).unwrap_or(0.0)
}

/// Copies what the effect publishes for its editor after a block (at most
/// `capacity` values into `out`) and returns how many it has. Audio thread,
/// right after `carve_fx_process`: no allocation.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_meters(fx: *const CarveFx, out: *mut f32, capacity: usize) -> usize {
    let Some(fx) = (unsafe { fx.as_ref() }) else { return 0 };
    if fx.poisoned {
        return 0;
    }
    catch_unwind(AssertUnwindSafe(|| {
        let meters = fx.effect.meters();
        let n = meters.len().min(capacity);
        if n > 0 && !out.is_null() {
            // SAFETY: the caller passes room for `capacity` floats.
            unsafe { std::slice::from_raw_parts_mut(out, n) }.copy_from_slice(&meters[..n]);
        }
        meters.len()
    }))
    .unwrap_or(0)
}

/// The song's tempo where the next block starts, for a kernel that reads it
/// (PluginInfo::readsTempo). Audio thread: before carve_fx_process.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_set_tempo(fx: *mut CarveFx, bpm: f64) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if fx.poisoned {
        return;
    }
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.set_tempo(bpm))).is_err() {
        fx.poisoned = true;
    }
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
