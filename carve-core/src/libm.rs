//! Calls into the platform's libm that the optimiser would otherwise choose
//! for us, so a debug build gives the same bits as a release build.

/// `(x.sin(), x.cos())`, computed the way an optimised build computes it.
///
/// With optimisation on, LLVM turns a sin and a cos of the same value into
/// one call to the platform's sincos (`__sincosf_stret` on Apple, `sincosf`
/// on glibc); clang does the same to the C++ this code was ported from.
/// Apple's sincos is not always the same bits as its sin and cos: over
/// [0, pi/2] about one float in 1300 comes out an ulp apart. A debug build
/// makes the two calls separately, so its output drifted from release (and
/// from the C++) by ~1e-7 wherever a pan moved. Calling sincos ourselves
/// makes the result independent of the optimisation level.
#[inline]
pub fn sin_cos_f32(x: f32) -> (f32, f32) {
    imp::sin_cos_f32(x)
}

/// The f64 counterpart of [`sin_cos_f32`].
#[inline]
pub fn sin_cos_f64(x: f64) -> (f64, f64) {
    imp::sin_cos_f64(x)
}

#[cfg(target_vendor = "apple")]
mod imp {
    #[repr(C)]
    struct Pair<T> {
        sin: T,
        cos: T,
    }

    unsafe extern "C" {
        fn __sincosf_stret(x: f32) -> Pair<f32>;
        fn __sincos_stret(x: f64) -> Pair<f64>;
    }

    #[inline]
    pub fn sin_cos_f32(x: f32) -> (f32, f32) {
        // SAFETY: a pure libm function taking and returning plain values.
        let p = unsafe { __sincosf_stret(x) };
        (p.sin, p.cos)
    }

    #[inline]
    pub fn sin_cos_f64(x: f64) -> (f64, f64) {
        // SAFETY: as above.
        let p = unsafe { __sincos_stret(x) };
        (p.sin, p.cos)
    }
}

#[cfg(all(not(target_vendor = "apple"), target_os = "linux", target_env = "gnu"))]
mod imp {
    unsafe extern "C" {
        fn sincosf(x: f32, sin: *mut f32, cos: *mut f32);
        fn sincos(x: f64, sin: *mut f64, cos: *mut f64);
    }

    #[inline]
    pub fn sin_cos_f32(x: f32) -> (f32, f32) {
        let (mut s, mut c) = (0.0, 0.0);
        // SAFETY: glibc writes one value through each pointer, both live locals.
        unsafe { sincosf(x, &mut s, &mut c) };
        (s, c)
    }

    #[inline]
    pub fn sin_cos_f64(x: f64) -> (f64, f64) {
        let (mut s, mut c) = (0.0, 0.0);
        // SAFETY: as above.
        unsafe { sincos(x, &mut s, &mut c) };
        (s, c)
    }
}

// Elsewhere (MSVC's runtime has no sincos) LLVM keeps the two calls apart
// at every optimisation level.
#[cfg(not(any(target_vendor = "apple", all(target_os = "linux", target_env = "gnu"))))]
mod imp {
    #[inline]
    pub fn sin_cos_f32(x: f32) -> (f32, f32) {
        (x.sin(), x.cos())
    }

    #[inline]
    pub fn sin_cos_f64(x: f64) -> (f64, f64) {
        (x.sin(), x.cos())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn close_to_separate_sin_and_cos() {
        for i in 0..10_000 {
            let x = i as f32 * 0.001 - 5.0;
            let (s, c) = sin_cos_f32(x);
            assert!(
                (s - x.sin()).abs() <= 2.0 * f32::EPSILON
                    && (c - x.cos()).abs() <= 2.0 * f32::EPSILON,
                "{x}"
            );
            let (s, c) = sin_cos_f64(f64::from(x));
            assert!(
                (s - f64::from(x).sin()).abs() <= 1e-15 && (c - f64::from(x).cos()).abs() <= 1e-15,
                "{x}"
            );
        }
    }
}
