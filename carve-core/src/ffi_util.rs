//! What every C interface here shares: errors into the caller's buffer,
//! strings from it, and panics kept from unwinding into C.

use std::ffi::{CStr, c_char, c_int};
use std::panic::{AssertUnwindSafe, catch_unwind};

pub(crate) fn write_error(msg: &str, err: *mut c_char, err_len: usize) {
    write_str(msg, err, err_len);
}

/// `msg` into the caller's buffer, cut to fit, a 0 at its end.
pub(crate) fn write_str(msg: &str, err: *mut c_char, err_len: usize) {
    if err.is_null() || err_len == 0 {
        return;
    }
    let bytes = msg.as_bytes();
    let n = bytes.len().min(err_len - 1);
    // SAFETY: the caller promises `err` points at `err_len` writable bytes.
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), err.cast::<u8>(), n);
        *err.add(n) = 0;
    }
}

pub(crate) fn read_str<'a>(s: *const c_char) -> Result<&'a str, String> {
    if s.is_null() {
        return Err("null string".into());
    }
    // SAFETY: the caller promises a NUL-terminated string that outlives the call.
    unsafe { CStr::from_ptr(s) }.to_str().map_err(|_| "song is not UTF-8".into())
}

pub(crate) fn guard<T>(f: impl FnOnce() -> Result<T, String>, err: *mut c_char, err_len: usize) -> Option<T> {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(v)) => Some(v),
        Ok(Err(e)) => {
            write_error(&e, err, err_len);
            None
        }
        Err(_) => {
            write_error("internal error (panic)", err, err_len);
            None
        }
    }
}


/// Text by where it is and how long: what is not UTF-8 in it reads as U+FFFD.
///
/// # Safety
/// `text` points at `len` bytes, or is null.
pub(crate) unsafe fn text<'a>(text: *const c_char, len: usize) -> std::borrow::Cow<'a, str> {
    if text.is_null() {
        return "".into();
    }
    String::from_utf8_lossy(unsafe { std::slice::from_raw_parts(text.cast::<u8>(), len) })
}

/// As much of `items` as `out` has room for: how many there are.
///
/// # Safety
/// `out` points at room for `capacity` values, or is null.
pub(crate) unsafe fn fill<T: Copy>(items: &[T], out: *mut T, capacity: c_int) -> c_int {
    let room = usize::try_from(capacity).unwrap_or(0).min(items.len());
    if !out.is_null() {
        unsafe { std::ptr::copy_nonoverlapping(items.as_ptr(), out, room) };
    }
    items.len() as c_int
}
