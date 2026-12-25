//! A C interface to a character drawn in layers (psd/), for carve-daw's
//! src/visual. Declared in include/carve_psd.h; keep the two in step.
//! Every function catches panics, and then answers as for nothing.

#![allow(clippy::not_unsafe_ptr_arg_deref, clippy::too_many_arguments)]

use std::ffi::{c_char, c_int};
use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::ffi_util::{fill, guard};
use crate::psd::{Area, Psd};

/// `f` of the file, or nothing for a null one.
fn with<T: Default>(psd: *const Psd, f: impl FnOnce(&Psd) -> T) -> T {
    // SAFETY: the caller passes one carve_psd_open made, not freed yet.
    unsafe { psd.as_ref() }.and_then(|psd| catch_unwind(AssertUnwindSafe(|| f(psd))).ok()).unwrap_or_default()
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_open(bytes: *const u8, len: usize, err: *mut c_char, err_len: usize) -> *mut Psd {
    guard(
        || {
            if bytes.is_null() {
                return Err("nothing to read".into());
            }
            // SAFETY: the caller passes `len` bytes.
            Psd::read(unsafe { std::slice::from_raw_parts(bytes, len) }.to_vec())
        },
        err,
        err_len,
    )
    .map_or(std::ptr::null_mut(), |psd| Box::into_raw(Box::new(psd)))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_free(psd: *mut Psd) {
    if !psd.is_null() {
        // SAFETY: carve_psd_open made it, and the caller is done with it.
        drop(unsafe { Box::from_raw(psd) });
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_width(psd: *const Psd) -> c_int {
    with(psd, |p| p.width as c_int)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_height(psd: *const Psd) -> c_int {
    with(psd, |p| p.height as c_int)
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_layers(psd: *const Psd) -> c_int {
    with(psd, |p| p.layers.len() as c_int)
}

/// A layer, as include/carve_psd.h lays it out.
#[repr(C)]
pub struct CarvePsdLayer {
    pub name: *const u8,
    pub name_len: usize,
    pub parent: c_int,
    pub left: c_int,
    pub top: c_int,
    pub width: c_int,
    pub height: c_int,
    pub unsupported: u32,
    pub name_is_utf8: bool,
    pub is_group: bool,
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_layer(psd: *const Psd, i: c_int, out: *mut CarvePsdLayer) -> bool {
    with(psd, |p| {
        let Some(layer) = usize::try_from(i).ok().and_then(|i| p.layers.get(i)) else { return false };
        if out.is_null() {
            return false;
        }
        let side = |n: usize| c_int::try_from(n).unwrap_or(c_int::MAX);
        let made = CarvePsdLayer {
            name: layer.name.as_ptr(),
            name_len: layer.name.len(),
            parent: layer.parent.map_or(-1, |g| g as c_int),
            left: layer.rect.left,
            top: layer.rect.top,
            width: side(layer.rect.width()),
            height: side(layer.rect.height()),
            unsupported: layer.unsupported,
            name_is_utf8: layer.name_is_utf8,
            is_group: layer.is_group,
        };
        // SAFETY: the caller has room for one.
        unsafe { out.write(made) };
        true
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_shown_at_first(psd: *const Psd, shown: *mut bool) {
    with(psd, |p| {
        // SAFETY: the caller has room for one a layer.
        unsafe { fill(&p.shown_at_first(), shown, p.layers.len() as c_int) };
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_choose(psd: *const Psd, shown: *mut bool, layer: c_int) {
    with(psd, |p| {
        if let (false, Ok(layer)) = (shown.is_null(), usize::try_from(layer)) {
            // SAFETY: the caller passes one a layer.
            p.choose(unsafe { std::slice::from_raw_parts_mut(shown, p.layers.len()) }, layer);
        }
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_psd_paint(psd: *const Psd, shown: *const bool, left: c_int, top: c_int, width: c_int, height: c_int,
                                  out: *mut u32, stride: c_int) -> bool {
    with(psd, |p| {
        let sides = [left, top, width, height, stride].map(usize::try_from);
        let [Ok(left), Ok(top), Ok(width), Ok(height), Ok(stride)] = sides else { return false };
        let inside = left + width <= p.width as usize && top + height <= p.height as usize;
        if shown.is_null() || out.is_null() || !inside || stride < width {
            return false;
        }
        // SAFETY: the caller passes one a layer.
        let shown = unsafe { std::slice::from_raw_parts(shown, p.layers.len()) };
        let made = p.paint(shown, Area { left, top, width, height });
        for y in 0..height {
            // SAFETY: the caller has room for `height` rows, `stride` apart.
            unsafe { std::ptr::copy_nonoverlapping(made.as_ptr().add(y * width), out.add(y * stride), width) };
        }
        true
    })
}
