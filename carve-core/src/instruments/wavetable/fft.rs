//! The real-only FFT the tables are built with, as `juce::dsp::FFT` does it,
//! so a table comes out with the same bits as carve-daw's.
//!
//! JUCE picks its engine per platform: Apple's vDSP on macOS / iOS, its own
//! radix-4 "fallback" FFT elsewhere. The two disagree in the last bits, and
//! the tables (hence every sample the synth plays) follow. So this does the
//! same: vDSP through FFI on macOS, a port of `FFTFallback` everywhere else.
//! The `portable-fft` feature forces the fallback on macOS too, to compare it
//! with a C++ build made with `JUCE_USE_VDSP_FRAMEWORK=0`.
//!
//! Only the two calls the tables use are here, with JUCE's layouts:
//! - `forward_real(data)`: `data` is 2 * size floats, the first `size` the
//!   signal; out come bins 0 ..= size / 2 as (re, im) pairs. (vDSP leaves
//!   the upper half alone; the fallback fills it with the mirrored bins.)
//! - `inverse_real(data)`: bins in, the signal in the first `size` floats.
//!
//! Not on the audio path: tables are built before playing.

pub struct RealFft {
    imp: Imp,
}

#[cfg(all(target_os = "macos", not(feature = "portable-fft")))]
type Imp = vdsp::AppleFft;
#[cfg(not(all(target_os = "macos", not(feature = "portable-fft"))))]
type Imp = fallback::FallbackFft;

impl RealFft {
    pub fn new(order: u32) -> Self {
        RealFft { imp: Imp::new(order) }
    }

    pub fn forward_real(&self, data: &mut [f32]) {
        self.imp.forward_real(data);
    }

    pub fn inverse_real(&self, data: &mut [f32]) {
        self.imp.inverse_real(data);
    }
}

/// Which engine this build uses, for reports.
pub const ENGINE: &str = if cfg!(all(target_os = "macos", not(feature = "portable-fft"))) { "vDSP" } else { "JUCE fallback" };

#[cfg(all(target_os = "macos", not(feature = "portable-fft")))]
mod vdsp {
    //! `AppleFFT` from juce_FFT.cpp, call for call.
    use std::ffi::c_void;

    #[repr(C)]
    struct DspSplitComplex {
        realp: *mut f32,
        imagp: *mut f32,
    }

    // vDSP_Length is unsigned long, vDSP_Stride long, FFTRadix and
    // FFTDirection int.
    #[link(name = "Accelerate", kind = "framework")]
    unsafe extern "C" {
        fn vDSP_create_fftsetup(log2n: usize, radix: i32) -> *mut c_void;
        fn vDSP_destroy_fftsetup(setup: *mut c_void);
        fn vDSP_fft_zrip(setup: *mut c_void, c: *const DspSplitComplex, stride: isize, log2n: usize, direction: i32);
        fn vDSP_vsmul(a: *const f32, ia: isize, b: *const f32, c: *mut f32, ic: isize, n: usize);
        fn vDSP_vclr(c: *mut f32, ic: isize, n: usize);
    }

    const FORWARD: i32 = 1;
    const INVERSE: i32 = -1;

    pub struct AppleFft {
        order: usize,
        setup: *mut c_void,
        forward_normalisation: f32,
        inverse_normalisation: f32,
    }

    // The setup is read-only once made; vDSP allows using it from any thread.
    unsafe impl Send for AppleFft {}
    unsafe impl Sync for AppleFft {}

    impl AppleFft {
        pub fn new(order: u32) -> Self {
            let order = order as usize;
            // JUCE passes 2 as the radix, which is kFFTRadix5 (kFFTRadix2 is
            // 0). vDSP takes it for a power of two all the same; kept as is
            // in case the setup it makes differs.
            let setup = unsafe { vDSP_create_fftsetup(order, 2) };
            assert!(!setup.is_null(), "vDSP_create_fftsetup failed");
            AppleFft { order, setup, forward_normalisation: 0.5, inverse_normalisation: 1.0 / (1u32 << order) as f32 }
        }

        fn size(&self) -> usize {
            1 << self.order
        }

        /// Interleaved (re, im) pairs as vDSP's split form, stride 2.
        fn split(data: &mut [f32]) -> DspSplitComplex {
            let p = data.as_mut_ptr();
            DspSplitComplex { realp: p, imagp: unsafe { p.add(1) } }
        }

        pub fn forward_real(&self, data: &mut [f32]) {
            let size = self.size();
            assert!(data.len() >= 2 * size);
            data[size] = 0.0;
            let split = Self::split(data);
            unsafe {
                vDSP_fft_zrip(self.setup, &split, 2, self.order, FORWARD);
                vDSP_vsmul(data.as_ptr(), 1, &self.forward_normalisation, data.as_mut_ptr(), 1, size << 1);
            }
            // mirrorResult with ignoreNegativeFreqs: vDSP packs the Nyquist
            // bin's real part into the DC bin's imaginary part.
            let half = size >> 1;
            data[2 * half] = data[1];
            data[2 * half + 1] = 0.0;
            data[1] = 0.0;
        }

        pub fn inverse_real(&self, data: &mut [f32]) {
            let size = self.size();
            assert!(data.len() >= 2 * size);
            if size != 1 {
                data[1] = data[2 * (size >> 1)];
            }
            let split = Self::split(data);
            unsafe {
                vDSP_fft_zrip(self.setup, &split, 2, self.order, INVERSE);
                vDSP_vsmul(data.as_ptr(), 1, &self.inverse_normalisation, data.as_mut_ptr(), 1, size << 1);
                vDSP_vclr(data.as_mut_ptr().add(size), 1, size);
            }
        }
    }

    impl Drop for AppleFft {
        fn drop(&mut self) {
            unsafe { vDSP_destroy_fftsetup(self.setup) };
        }
    }
}

#[cfg_attr(all(target_os = "macos", not(feature = "portable-fft")), allow(dead_code))]
pub(crate) mod fallback {
    //! `FFTFallback` from juce_FFT.cpp: a mixed-radix (here 4s and a 2)
    //! decimation-in-time FFT with a twiddle table. Same recursion, same
    //! butterflies, same order of float operations.

    #[derive(Clone, Copy, Default)]
    pub struct C {
        re: f32,
        im: f32,
    }

    impl C {
        fn new(re: f32, im: f32) -> C {
            C { re, im }
        }
        // libc++'s complex<float> multiply (a builtin _Complex multiply):
        // (ac - bd, ad + bc), the NaN recovery aside.
        fn mul(self, o: C) -> C {
            C::new(self.re * o.re - self.im * o.im, self.re * o.im + self.im * o.re)
        }
        fn add(self, o: C) -> C {
            C::new(self.re + o.re, self.im + o.im)
        }
        fn sub(self, o: C) -> C {
            C::new(self.re - o.re, self.im - o.im)
        }
        fn conj(self) -> C {
            C::new(self.re, -self.im)
        }
    }

    #[derive(Clone, Copy, Default)]
    struct Factor {
        radix: usize,
        length: usize,
    }

    struct Config {
        inverse: bool,
        factors: [Factor; 32],
        twiddle: Vec<C>,
    }

    impl Config {
        fn new(size: usize, inverse: bool) -> Config {
            let mut twiddle = vec![C::default(); size];
            let inverse_factor = (if inverse { 2.0 } else { -2.0 }) * std::f64::consts::PI / size as f64;

            if size <= 4 {
                for (i, t) in twiddle.iter_mut().enumerate() {
                    let (sin, cos) = crate::libm::sin_cos_f64(i as f64 * inverse_factor);
                    *t = C::new(cos as f32, sin as f32);
                }
            } else {
                for i in 0..size / 4 {
                    let (sin, cos) = crate::libm::sin_cos_f64(i as f64 * inverse_factor);
                    twiddle[i] = C::new(cos as f32, sin as f32);
                }
                for i in size / 4..size / 2 {
                    let other = twiddle[i - size / 4];
                    twiddle[i] = C::new(if inverse { -other.im } else { other.im }, if inverse { other.re } else { -other.re });
                }
                twiddle[size / 2] = C::new(-1.0, 0.0);
                for i in size / 2..size {
                    let index = size / 2 - (i - size / 2);
                    twiddle[i] = twiddle[index].conj();
                }
            }

            let root = (size as f64).sqrt() as usize;
            let (mut divisor, mut n) = (4usize, size);
            let mut factors = [Factor::default(); 32];
            for f in factors.iter_mut() {
                while n % divisor != 0 {
                    divisor = match divisor {
                        2 => 3,
                        4 => 2,
                        d => d + 2,
                    };
                    if divisor > root {
                        divisor = n;
                    }
                }
                n /= divisor;
                debug_assert!(divisor == 1 || divisor == 2 || divisor == 4);
                *f = Factor { radix: divisor, length: n };
            }

            Config { inverse, factors, twiddle }
        }

        fn perform(&self, input: &[C], output: &mut [C]) {
            self.perform_at(input, 0, output, 0, 1, 1, 0);
        }

        // Pointers in the C++ are offsets here: `inp` into `input`, `out`
        // into `output`.
        #[allow(clippy::too_many_arguments)]
        fn perform_at(&self, input: &[C], mut inp: usize, output: &mut [C], mut out: usize, stride: usize, stride_in: usize, fac: usize) {
            let factor = self.factors[fac];
            let original = out;
            let out_end = out + factor.radix * factor.length;

            if stride == 1 && factor.radix <= 5 {
                for i in 0..factor.radix {
                    self.perform_at(input, inp + stride * stride_in * i, output, out + i * factor.length, stride * factor.radix, stride_in, fac + 1);
                }
                self.butterfly(factor, output, out, stride);
                return;
            }

            if factor.length == 1 {
                loop {
                    output[out] = input[inp];
                    out += 1;
                    inp += stride * stride_in;
                    if out >= out_end {
                        break;
                    }
                }
            } else {
                loop {
                    self.perform_at(input, inp, output, out, stride * factor.radix, stride_in, fac + 1);
                    inp += stride * stride_in;
                    out += factor.length;
                    if out >= out_end {
                        break;
                    }
                }
            }

            self.butterfly(factor, output, original, stride);
        }

        fn butterfly(&self, factor: Factor, data: &mut [C], at: usize, stride: usize) {
            match factor.radix {
                1 => {}
                2 => self.butterfly2(data, at, stride, factor.length),
                4 => self.butterfly4(data, at, stride, factor.length),
                // The generic radix path never runs for a power of two.
                _ => unreachable!("radix {}", factor.radix),
            }
        }

        fn butterfly2(&self, data: &mut [C], at: usize, stride: usize, length: usize) {
            let mut tw = 0;
            for i in 0..length {
                let (d, e) = (at + i, at + length + i);
                let s = data[e].mul(self.twiddle[tw]);
                tw += stride;
                data[e] = data[d].sub(s);
                data[d] = data[d].add(s);
            }
        }

        fn butterfly4(&self, data: &mut [C], at: usize, stride: usize, length: usize) {
            let (l2, l3) = (length * 2, length * 3);
            let (mut t1, mut t2, mut t3) = (0, 0, 0);
            for i in 0..length {
                let d = at + i;
                let s0 = data[d + length].mul(self.twiddle[t1]);
                let s1 = data[d + l2].mul(self.twiddle[t2]);
                let s2 = data[d + l3].mul(self.twiddle[t3]);
                let s3 = s0.add(s2);
                let s4 = s0.sub(s2);
                let s5 = data[d].sub(s1);

                data[d] = data[d].add(s1);
                data[d + l2] = data[d].sub(s3);
                t1 += stride;
                t2 += stride * 2;
                t3 += stride * 3;
                data[d] = data[d].add(s3);

                if self.inverse {
                    data[d + length] = C::new(s5.re - s4.im, s5.im + s4.re);
                    data[d + l3] = C::new(s5.re + s4.im, s5.im - s4.re);
                } else {
                    data[d + length] = C::new(s5.re + s4.im, s5.im - s4.re);
                    data[d + l3] = C::new(s5.re - s4.im, s5.im + s4.re);
                }
            }
        }
    }

    pub struct FallbackFft {
        forward: Config,
        inverse: Config,
        size: usize,
    }

    impl FallbackFft {
        pub fn new(order: u32) -> Self {
            let size = 1usize << order;
            FallbackFft { forward: Config::new(size, false), inverse: Config::new(size, true), size }
        }

        fn as_complex(data: &[f32], n: usize) -> Vec<C> {
            (0..n).map(|i| C::new(data[2 * i], data[2 * i + 1])).collect()
        }

        pub fn forward_real(&self, d: &mut [f32]) {
            let size = self.size;
            if size == 1 {
                return;
            }
            let scratch: Vec<C> = (0..size).map(|i| C::new(d[i], 0.0)).collect();
            let mut out = vec![C::default(); size];
            self.forward.perform(&scratch, &mut out);
            for (i, c) in out.iter().enumerate() {
                d[2 * i] = c.re;
                d[2 * i + 1] = c.im;
            }
        }

        pub fn inverse_real(&self, d: &mut [f32]) {
            let size = self.size;
            if size == 1 {
                return;
            }
            let mut input = Self::as_complex(d, size);
            for i in size >> 1..size {
                input[i] = input[size - i].conj();
            }
            let mut scratch = vec![C::default(); size];
            self.inverse.perform(&input, &mut scratch);
            let scale = 1.0 / size as f32;
            for (i, c) in scratch.iter().enumerate() {
                d[i] = c.re * scale;
                d[i + size] = c.im * scale;
            }
        }
    }

    #[cfg(test)]
    impl FallbackFft {
        pub fn size(&self) -> usize {
            self.size
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The engine in use and the fallback agree to float precision: a
    /// sanity check on both ports (they are not expected to agree in bits).
    #[test]
    fn engines_agree_roughly() {
        let fft = RealFft::new(11);
        let fb = fallback::FallbackFft::new(11);
        let n = fb.size();
        let mut a = vec![0.0f32; 2 * n];
        for (i, x) in a.iter_mut().take(n).enumerate() {
            *x = ((i * 7919) % 1000) as f32 / 500.0 - 1.0;
        }
        let mut b = a.clone();
        fft.forward_real(&mut a);
        fb.forward_real(&mut b);
        for i in 0..n + 2 {
            assert!((a[i] - b[i]).abs() < 1e-2, "bin {i}: {} vs {}", a[i], b[i]);
        }
        fft.inverse_real(&mut a);
        for x in a.iter_mut().skip(n) {
            *x = 0.0;
        }
        fb.inverse_real(&mut b);
        for i in 0..n {
            assert!((a[i] - b[i]).abs() < 1e-4, "sample {i}: {} vs {}", a[i], b[i]);
        }
    }
}
