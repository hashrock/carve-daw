//! The bits of JUCE the kernel leans on, with JUCE's exact semantics.

/// `juce::MathConstants<float>`: the double constant rounded to float.
pub const F32_PI: f32 = std::f64::consts::PI as f32;
pub const F32_TWO_PI: f32 = std::f64::consts::TAU as f32;
pub const F32_SQRT2: f32 = std::f64::consts::SQRT_2 as f32;

/// `juce::jlimit (lo, hi, v)`: `v < lo ? lo : (hi < v ? hi : v)`.
#[inline]
pub fn jlimit<T: PartialOrd>(lo: T, hi: T, v: T) -> T {
    if v < lo {
        lo
    } else if hi < v {
        hi
    } else {
        v
    }
}

/// `std::max`: `a < b ? b : a`. `f32::max` is not the same at (+0, -0).
#[inline]
pub fn max<T: PartialOrd>(a: T, b: T) -> T {
    if a < b { b } else { a }
}

/// `std::min`: `b < a ? b : a`.
#[inline]
pub fn min<T: PartialOrd>(a: T, b: T) -> T {
    if b < a { b } else { a }
}

/// `std::pow` as the C++ calls it: libm's powf, whatever the arguments.
///
/// LLVM rewrites pow with a constant argument: pow (2^n, y) becomes
/// exp2 (n * y), pow (x, -1) becomes 1 / x, and so on. Both compilers do it,
/// but where it applies depends on what got inlined and peeled: rustc peels
/// the last pass of `for h in 1..=512`, making h a constant 512 = 2^9 there,
/// and Apple's exp2f (9 * y) is a few ulps from its powf (512, y) -- one
/// harmonic of the "Hiss" table came out different. And rustc inlined
/// `random_spectrum` where clang did not, so "Spectra A"'s pow (h, -1) was
/// folded to 1 / h on the Rust side only (an ulp apart at h = 255 and 510
/// with Apple's powf). Hiding the arguments
/// from the optimiser keeps every call a call. Only for building tables:
/// none of this is on the audio path.
#[inline]
pub fn powf(x: f32, y: f32) -> f32 {
    std::hint::black_box(x).powf(std::hint::black_box(y))
}

/// `powf` for doubles.
#[inline]
pub fn powf64(x: f64, y: f64) -> f64 {
    std::hint::black_box(x).powf(std::hint::black_box(y))
}
