//! What every C interface here shares: errors into the caller's buffer,
//! strings from it, and panics kept from unwinding into C.

use std::ffi::{CStr, c_char};
use std::panic::{AssertUnwindSafe, catch_unwind};

pub(crate) fn write_error(msg: &str, err: *mut c_char, err_len: usize) {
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

