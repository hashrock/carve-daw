//! A C interface to carve-core's ported effects (effects/), for carve-daw's
//! kernels::RustPort: the app keeps its plugin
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

/// `carve_fx_prepare` with the parameters' values as they are when it is
/// prepared (`count` of them). Not on the audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_prepare_with(fx: *mut CarveFx, sample_rate: f64, max_block: c_int, params: *const f32, count: usize) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    let params = if params.is_null() || count == 0 {
        &[][..]
    } else {
        // SAFETY: the caller passes `count` floats.
        unsafe { std::slice::from_raw_parts(params, count) }
    };
    let max_block = usize::try_from(max_block).unwrap_or(0);
    if catch_unwind(AssertUnwindSafe(|| fx.effect.prepare_with(sample_rate, max_block, params))).is_err() {
        fx.poisoned = true;
    }
}

/// Where the Modelled Voice's plans and live lyric are, as carve-core binds
/// them natively; live until bound to another or null. Not on the audio
/// thread. Other types ignore it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_bind_plans(fx: *mut CarveFx, table: *const crate::instruments::vocal_model::kernel::PlanTable) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if catch_unwind(AssertUnwindSafe(|| fx.effect.bind_plans(table))).is_err() {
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
/// right after `carve_fx_process_block`: no allocation.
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
    events: *const f64,
    num_events: usize,
    midi: *const effects::MidiMessage,
    num_midi: usize,
    all_notes_off: bool,
    rendering: bool,
}

/// The most channels a block hands an effect: the audio pair and what the
/// host adds after it (a sidechain).
const MAX_CHANNELS: usize = 8;

/// # Safety
/// `ptr` is null or points at `len` values live for the returned borrow.
unsafe fn slice_or_empty<'a, T>(ptr: *const T, len: usize) -> &'a [T] {
    if ptr.is_null() || len == 0 { &[] } else { unsafe { std::slice::from_raw_parts(ptr, len) } }
}

/// Processes one block in place, with what the host knows besides audio and
/// parameters (effects::Context): every channel given, up to eight (the
/// audio pair first, then what the host adds, as the C++ kernels take them),
/// the transport and tempo, inputs and events. `params` has one value per
/// parameter, in the C++ table's order. What the effect reports back is
/// carve_fx_meters. Audio thread: no allocation.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_process_block(fx: *mut CarveFx, block: *const CarveFxBlock) {
    let (Some(fx), Some(b)) = (unsafe { fx.as_mut() }, unsafe { block.as_ref() }) else { return };
    let (Ok(n_ch), Ok(n)) = (usize::try_from(b.num_channels), usize::try_from(b.num_samples)) else { return };
    // A type without parameters (the SF2 player) may be handed none at all.
    if fx.poisoned || (b.params.is_null() && fx.num_params > 0) || b.channels.is_null() || b.num_params < fx.num_params || n == 0 {
        return;
    }
    // SAFETY: the caller passes what the header says, live for the call,
    // with the channels distinct.
    let params = unsafe { slice_or_empty(b.params, b.num_params) };
    let pointers = unsafe { std::slice::from_raw_parts(b.channels, n_ch) };
    let inputs = unsafe { slice_or_empty(b.inputs, b.num_inputs) };
    let events = unsafe { slice_or_empty(b.events, b.num_events) };
    let midi = unsafe { slice_or_empty(b.midi, b.num_midi) };

    let mut slices: [&mut [f32]; MAX_CHANNELS] = Default::default();
    let used = n_ch.min(MAX_CHANNELS);
    for (slot, &p) in slices.iter_mut().zip(pointers.iter()).take(used) {
        if p.is_null() {
            return;
        }
        *slot = unsafe { std::slice::from_raw_parts_mut(p, n) };
    }

    let ctx = effects::Context {
        playing: b.playing,
        time: b.time,
        bpm: b.bpm,
        inputs,
        events,
        midi,
        all_notes_off: b.all_notes_off,
        rendering: b.rendering,
    };
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.process_with(&mut slices[..used], params, &ctx))).is_err() {
        fx.poisoned = true;
    }
}

/// A sampler's new set of sounds, before the block that plays it (see
/// effects::Sound for how long the pointers must live). Audio thread: no
/// allocation. A type without sounds ignores it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_set_sounds(fx: *mut CarveFx, sounds: *const effects::Sound, count: usize) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if fx.poisoned {
        return;
    }
    // SAFETY: the caller passes `count` sounds, live for the call.
    let sounds = unsafe { slice_or_empty(sounds, count) };
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.set_sounds(sounds))).is_err() {
        fx.poisoned = true;
    }
}

/// An SF2 player's font and preset, before the block that plays them: a
/// null `font` is none (silence). The views stay the caller's and must live
/// until a later call hands another font. Audio thread: no allocation. A
/// type without a font ignores it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_set_font(fx: *mut CarveFx, font: *const crate::instruments::soundfont::FontView, bank: i32, preset: i32) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if fx.poisoned {
        return;
    }
    // SAFETY: the caller passes a font that is live for the call, or null.
    let font = unsafe { font.as_ref() }.copied();
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.set_font(font, bank, preset))).is_err() {
        fx.poisoned = true;
    }
}

/// The SFZ Player's instrument, before the block that plays it: a null
/// `view` is none (silence). The views stay the caller's and must live until
/// a later call hands another. Audio thread: no allocation. A type without
/// one ignores it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_set_sfz(fx: *mut CarveFx, view: *const crate::instruments::sfz::SourceView) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if fx.poisoned {
        return;
    }
    // SAFETY: the caller passes a view that is live for the call, or null.
    let view = unsafe { view.as_ref() }.copied();
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.set_sfz(view))).is_err() {
        fx.poisoned = true;
    }
}

/// The break slicer's loop and cuts, before the block that plays them: a
/// null `source` is none (silence). The views stay the caller's and must live
/// until a later call hands another loop. Audio thread: no allocation. A type
/// without a loop ignores it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_set_loop(fx: *mut CarveFx, source: *const effects::LoopView) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if fx.poisoned {
        return;
    }
    // SAFETY: the caller passes a loop that is live for the call, or null.
    let source = unsafe { source.as_ref() }.copied();
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.set_loop(source))).is_err() {
        fx.poisoned = true;
    }
}

/// The UTAU singer's snippets for the next block (the ones its triggers name
/// that are ready, `count` of them) and its live-note recording (null for
/// none), before the block. The views stay the caller's: it keeps each alive
/// while carve_fx_held reports its handle. Audio thread: no allocation. A
/// type without snippets ignores them.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_set_snippets(
    fx: *mut CarveFx,
    snippets: *const effects::SnippetView,
    count: usize,
    live: *const effects::SnippetView,
) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if fx.poisoned {
        return;
    }
    let snippets = if snippets.is_null() || count == 0 {
        &[][..]
    } else {
        // SAFETY: the caller passes `count` views, live for the call.
        unsafe { std::slice::from_raw_parts(snippets, count) }
    };
    // SAFETY: as above, or null.
    let live = unsafe { live.as_ref() }.copied();
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.set_snippets(snippets, live))).is_err() {
        fx.poisoned = true;
    }
}

/// The Kick Designer's newest kick, before the block that may play it: a
/// null `kick` is none yet. The view stays the caller's: it keeps the kick
/// alive while carve_fx_held reports its handle, and the newest until it
/// hands another. Audio thread: no allocation. A type without a kick
/// ignores it.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_set_kick(fx: *mut CarveFx, kick: *const effects::KickView) {
    let Some(fx) = (unsafe { fx.as_mut() }) else { return };
    if fx.poisoned {
        return;
    }
    // SAFETY: the caller passes a kick that is live for the call, or null.
    let kick = unsafe { kick.as_ref() }.copied();
    let effect = &mut fx.effect;
    if catch_unwind(AssertUnwindSafe(|| effect.set_kick(kick))).is_err() {
        fx.poisoned = true;
    }
}

/// After a block: the handles of the views the voices still read (one per
/// voice), at most `capacity` of them into `out`; how many. None for an
/// effect that panicked, or a type without such views. Audio thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_fx_held(fx: *const CarveFx, out: *mut *const std::ffi::c_void, capacity: usize) -> usize {
    let Some(fx) = (unsafe { fx.as_ref() }) else { return 0 };
    if fx.poisoned || out.is_null() || capacity == 0 {
        return 0;
    }
    // SAFETY: the caller passes room for `capacity` pointers.
    let out = unsafe { std::slice::from_raw_parts_mut(out, capacity) };
    catch_unwind(AssertUnwindSafe(|| fx.effect.held(out))).unwrap_or(0)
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

/// An SF2 file read by carve-core's own reader (instruments::soundfont::font),
/// for `--check-rust-ports` to hold against TinySoundFont's: null if it is
/// not one. Free with `carve_sf2_free`.
pub struct CarveSf2(crate::instruments::soundfont::Font);

#[unsafe(no_mangle)]
pub extern "C" fn carve_sf2_parse(bytes: *const u8, length: usize) -> *mut CarveSf2 {
    // SAFETY: the caller passes `length` readable bytes, or null.
    let data = unsafe { slice_or_empty(bytes, length) };
    match catch_unwind(|| crate::instruments::soundfont::font::parse(data)) {
        Ok(Some(font)) => Box::into_raw(Box::new(CarveSf2(font))),
        _ => std::ptr::null_mut(),
    }
}

/// Views into a read font, living as long as it does; empty for null.
#[unsafe(no_mangle)]
pub extern "C" fn carve_sf2_view(font: *const CarveSf2) -> crate::instruments::soundfont::FontView {
    match unsafe { font.as_ref() } {
        Some(f) => f.0.view(),
        None => crate::instruments::soundfont::FontView {
            presets: std::ptr::null(),
            preset_count: 0,
            samples: std::ptr::null(),
            sample_count: 0,
        },
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_sf2_free(font: *mut CarveSf2) {
    if !font.is_null() {
        // SAFETY: made by carve_sf2_parse, freed once.
        drop(unsafe { Box::from_raw(font) });
    }
}
