//! The FFTs under the Pitch Shifter's STFT: Signalsmith Linear 0.6.4's
//! fft.h (MIT, Signalsmith Audio; see THIRD_PARTY_NOTICES.txt), ported line
//! for line -- only the path `DynamicSTFT<float, false, MODIFIED>` takes:
//!
//!   RealFFT<float, splitComputation = false, halfBinShift = true>
//!     -> SplitFFT<float, false> (a power of 2 times 1, 3 or 5)
//!       -> Pow2FFT<float> = SimpleFFT<float> (no platform FFT: the C++ is
//!          built without SIGNALSMITH_USE_ACCELERATE and the like)
//!
//! every one of them on split-complex arrays (Pow2FFT::prefersSplit is
//! true, so RealFFT takes its split branch). The arithmetic is the C++'s,
//! in the same order and in f32, so the spectra are the same to the bit.

use carve_dsp::libm::sin_cos_f32;
use std::f64::consts::PI;

/// A complex f32 the way the C++ does arithmetic on std::complex<float>:
/// componentwise for + and -, and by a scalar; products are written out
/// where the C++ writes them out.
#[derive(Clone, Copy, Default, Debug, PartialEq)]
pub struct C32 {
    pub re: f32,
    pub im: f32,
}

impl C32 {
    pub const ZERO: C32 = C32 { re: 0.0, im: 0.0 };

    #[inline]
    pub const fn new(re: f32, im: f32) -> C32 {
        C32 { re, im }
    }

    /// std::polar(1.0f, theta): libc++'s rho * cos and rho * sin, which
    /// clang turns into one sincos call (carve_dsp::libm::sin_cos_f32).
    #[inline]
    pub fn polar(theta: f32) -> C32 {
        let (sin, cos) = sin_cos_f32(theta);
        C32 { re: 1.0 * cos, im: 1.0 * sin }
    }

    #[inline]
    pub fn conj(self) -> C32 {
        C32 { re: self.re, im: -self.im }
    }
}

impl std::ops::Add for C32 {
    type Output = C32;
    #[inline]
    fn add(self, o: C32) -> C32 {
        C32 { re: self.re + o.re, im: self.im + o.im }
    }
}

impl std::ops::Sub for C32 {
    type Output = C32;
    #[inline]
    fn sub(self, o: C32) -> C32 {
        C32 { re: self.re - o.re, im: self.im - o.im }
    }
}

impl std::ops::AddAssign for C32 {
    #[inline]
    fn add_assign(&mut self, o: C32) {
        self.re += o.re;
        self.im += o.im;
    }
}

impl std::ops::Mul<f32> for C32 {
    type Output = C32;
    #[inline]
    fn mul(self, s: f32) -> C32 {
        C32 { re: self.re * s, im: self.im * s }
    }
}

impl std::ops::Div<f32> for C32 {
    type Output = C32;
    #[inline]
    fn div(self, s: f32) -> C32 {
        C32 { re: self.re / s, im: self.im / s }
    }
}

/// SimpleFFT::mul<conjB>.
#[inline]
fn twiddle_mul<const CONJ_B: bool>(a: C32, b: C32) -> C32 {
    if CONJ_B {
        C32 { re: a.re * b.re + a.im * b.im, im: a.im * b.re - a.re * b.im }
    } else {
        C32 { re: a.re * b.re - a.im * b.im, im: a.im * b.re + a.re * b.im }
    }
}

/// SimpleFFT<float>: a radix-4 power-of-2 FFT, on split-complex arrays.
#[derive(Default)]
struct SimpleFft {
    twiddles: Vec<C32>,
    working_r: Vec<f32>,
    working_i: Vec<f32>,
}

impl SimpleFft {
    fn resize(&mut self, size: usize) {
        self.twiddles.clear();
        for i in 0..size * 3 / 4 {
            let twiddle_phase = (-2.0 * PI * i as f64 / size as f64) as f32;
            self.twiddles.push(C32::polar(twiddle_phase));
        }
        self.working_r = vec![0.0; size];
        self.working_i = vec![0.0; size];
    }

    fn size(&self) -> usize {
        self.working_r.len()
    }

    fn run<const INVERSE: bool>(&mut self, in_r: &[f32], in_i: &[f32], out_r: &mut [f32], out_i: &mut [f32]) {
        let size = self.size();
        if size <= 1 {
            out_r[0] = in_r[0];
            out_i[0] = in_i[0];
            return;
        }
        fft_pass::<INVERSE>(
            &self.twiddles,
            size,
            size,
            1,
            in_r,
            in_i,
            out_r,
            out_i,
            &mut self.working_r,
            &mut self.working_i,
        );
    }
}

/// SimpleFFT::fftPass, split-complex: a [size]-point FFT of blocks of
/// [stride] values. `full` is the FFT's own size (working.size()).
#[allow(clippy::too_many_arguments)]
fn fft_pass<const INVERSE: bool>(
    twiddles: &[C32],
    full: usize,
    size: usize,
    stride: usize,
    in_r: &[f32],
    in_i: &[f32],
    out_r: &mut [f32],
    out_i: &mut [f32],
    working_r: &mut [f32],
    working_i: &mut [f32],
) {
    if size / 4 > 1 {
        // Four quarter-size FFTs, into the working buffers (whose working
        // buffers are the output), then combined into the output.
        fft_pass::<INVERSE>(twiddles, full, size / 4, stride * 4, in_r, in_i, working_r, working_i, out_r, out_i);
        combine4::<INVERSE>(twiddles, full, size, stride, working_r, working_i, out_r, out_i);
    } else if size == 4 {
        combine4::<INVERSE>(twiddles, full, 4, stride, in_r, in_i, out_r, out_i);
    } else {
        // 2-point FFT
        for s in 0..stride {
            let (ar, ai) = (in_r[s], in_i[s]);
            let (br, bi) = (in_r[s + stride], in_i[s + stride]);
            out_r[s] = ar + br;
            out_i[s] = ai + bi;
            out_r[s + stride] = ar - br;
            out_i[s + stride] = ai - bi;
        }
    }
}

/// `stride` values of `data` from `at`.
#[inline]
fn block(data: &[f32], at: usize, stride: usize) -> &[f32] {
    &data[at..at + stride]
}

/// SimpleFFT::combine4, split-complex.
#[allow(clippy::too_many_arguments)]
fn combine4<const INVERSE: bool>(
    twiddles: &[C32],
    full: usize,
    size: usize,
    stride: usize,
    in_r: &[f32],
    in_i: &[f32],
    out_r: &mut [f32],
    out_i: &mut [f32],
) {
    let twiddle_step = full / size;
    for i in 0..size / 4 {
        let twiddle_b = twiddles[i * twiddle_step];
        let twiddle_c = twiddles[i * 2 * twiddle_step];
        let twiddle_d = twiddles[i * 3 * twiddle_step];

        // Each input and output block as a slice of its own, so the loop
        // below runs without bounds checks (the arithmetic is unchanged).
        let (iar, iai) = (block(in_r, 4 * i * stride, stride), block(in_i, 4 * i * stride, stride));
        let (ibr, ibi) = (block(in_r, (4 * i + 1) * stride, stride), block(in_i, (4 * i + 1) * stride, stride));
        let (icr, ici) = (block(in_r, (4 * i + 2) * stride, stride), block(in_i, (4 * i + 2) * stride, stride));
        let (idr, idi) = (block(in_r, (4 * i + 3) * stride, stride), block(in_i, (4 * i + 3) * stride, stride));
        let quarter = size / 4;
        let (out_ar, rest_r) = out_r.split_at_mut((i + quarter) * stride);
        let (out_br, rest_r) = rest_r.split_at_mut(quarter * stride);
        let (out_cr, out_dr) = rest_r.split_at_mut(quarter * stride);
        let (out_ai, rest_i) = out_i.split_at_mut((i + quarter) * stride);
        let (out_bi, rest_i) = rest_i.split_at_mut(quarter * stride);
        let (out_ci, out_di) = rest_i.split_at_mut(quarter * stride);
        let out_a = i * stride;
        let (oar, oai) = (&mut out_ar[out_a..out_a + stride], &mut out_ai[out_a..out_a + stride]);
        let (obr, obi) = (&mut out_br[..stride], &mut out_bi[..stride]);
        let (ocr, oci) = (&mut out_cr[..stride], &mut out_ci[..stride]);
        let (odr, odi) = (&mut out_dr[..stride], &mut out_di[..stride]);
        for s in 0..stride {
            let a = C32::new(iar[s], iai[s]);
            let b = twiddle_mul::<INVERSE>(C32::new(ibr[s], ibi[s]), twiddle_b);
            let c = twiddle_mul::<INVERSE>(C32::new(icr[s], ici[s]), twiddle_c);
            let d = twiddle_mul::<INVERSE>(C32::new(idr[s], idi[s]), twiddle_d);
            let ac0 = a + c;
            let ac1 = a - c;
            let bd0 = b + d;
            let bd1 = if INVERSE { b - d } else { d - b };
            let bd1i = C32::new(-bd1.im, bd1.re);
            oar[s] = ac0.re + bd0.re;
            oai[s] = ac0.im + bd0.im;
            obr[s] = ac1.re + bd1i.re;
            obi[s] = ac1.im + bd1i.im;
            ocr[s] = ac0.re - bd0.re;
            oci[s] = ac0.im - bd0.im;
            odr[s] = ac1.re - bd1i.re;
            odi[s] = ac1.im - bd1i.im;
        }
    }
}

/// SplitFFT<float, false>: an inner power-of-2 FFT, `outer` times, then a
/// small DFT across them. Without split computation the inner size takes
/// every factor of 2, so `outer` is odd: 1, 3 or 5 for the sizes
/// `fast_size_above` gives (7 is rounded up to 8).
#[derive(Default)]
struct SplitFft {
    inner: SimpleFft,
    inner_size: usize,
    outer_size: usize,
    tmp_r: Vec<f32>,
    tmp_i: Vec<f32>,
    outer_twiddles_r: Vec<f32>,
    outer_twiddles_i: Vec<f32>,
    dft_twists: Vec<C32>,
    dft_tmp_r: Vec<f32>,
    dft_tmp_i: Vec<f32>,
}

impl SplitFft {
    /// SplitFFT::fastSizeAbove.
    fn fast_size_above(size: usize) -> usize {
        let mut pow2 = 1;
        while pow2 < 16 && pow2 < size {
            pow2 *= 2;
        }
        while pow2 * 8 < size {
            pow2 *= 2;
        }
        let mut multiple = size.div_ceil(pow2); // will be 1-8
        if multiple == 7 {
            multiple += 1;
        }
        multiple * pow2
    }

    fn resize(&mut self, size: usize) {
        // maxSplit is 1 and minInnerSize 32 without split computation.
        const MAX_SPLIT: usize = 1;
        const MIN_INNER_SIZE: usize = 32;
        self.inner_size = 1;
        self.outer_size = size;
        self.dft_twists.clear();
        self.dft_tmp_r.clear();
        self.dft_tmp_i.clear();
        if size == 0 {
            return;
        }
        while self.outer_size & 1 == 0 && (self.outer_size > MAX_SPLIT || self.inner_size < MIN_INNER_SIZE) {
            self.inner_size *= 2;
            self.outer_size /= 2;
        }
        self.tmp_r = vec![0.0; size];
        self.tmp_i = vec![0.0; size];
        self.inner.resize(self.inner_size);

        let n = self.inner_size * (self.outer_size - 1);
        self.outer_twiddles_r = vec![0.0; n];
        self.outer_twiddles_i = vec![0.0; n];
        for i in 0..self.inner_size {
            for s in 1..self.outer_size {
                let twiddle_phase =
                    (-2.0 * PI * i as f64 / self.inner_size as f64 * s as f64 / self.outer_size as f64) as f32;
                let t = C32::polar(twiddle_phase);
                self.outer_twiddles_r[i + (s - 1) * self.inner_size] = t.re;
                self.outer_twiddles_i[i + (s - 1) * self.inner_size] = t.im;
            }
        }

        if self.outer_size > 5 {
            self.dft_tmp_r = vec![0.0; self.outer_size];
            self.dft_tmp_i = vec![0.0; self.outer_size];
            for s in 0..self.outer_size {
                let dft_phase = (-2.0 * PI * s as f64 / self.outer_size as f64) as f32;
                self.dft_twists.push(C32::polar(dft_phase));
            }
        }
    }

    /// Every step of the plan, in order (fftStep, split-complex).
    fn run<const INVERSE: bool>(&mut self, in_r: &[f32], in_i: &[f32], out_r: &mut [f32], out_i: &mut [f32]) {
        let (inner, outer) = (self.inner_size, self.outer_size);
        if outer <= 1 {
            // passthrough
            self.inner.run::<INVERSE>(in_r, in_i, out_r, out_i);
            return;
        }

        // interleave: tmp[ai*inner + bi] = in[bi*outer + ai]
        for bi in 0..inner {
            for ai in 0..outer {
                self.tmp_r[ai * inner + bi] = in_r[bi * outer + ai];
                self.tmp_i[ai * inner + bi] = in_i[bi * outer + ai];
            }
        }

        // firstFFT, then middleFFT for each other outer index
        for s in 0..outer {
            let o = s * inner;
            self.inner.run::<INVERSE>(
                &self.tmp_r[o..o + inner],
                &self.tmp_i[o..o + inner],
                &mut out_r[o..o + inner],
                &mut out_i[o..o + inner],
            );
        }

        // twiddles
        let n = inner * (outer - 1);
        for i in 0..n {
            let (br, bi) = (out_r[inner + i], out_i[inner + i]);
            let (cr, ci) = (self.outer_twiddles_r[i], self.outer_twiddles_i[i]);
            let (rr, ri) = if INVERSE {
                (cr * br + ci * bi, cr * bi - ci * br)
            } else {
                (br * cr - bi * ci, br * ci + bi * cr)
            };
            out_r[inner + i] = rr;
            out_i[inner + i] = ri;
        }

        match outer {
            3 => self.final_pass3::<INVERSE>(out_r, out_i),
            5 => self.final_pass5::<INVERSE>(out_r, out_i),
            _ => self.final_pass_n::<INVERSE>(out_r, out_i),
        }
    }

    fn final_pass3<const INVERSE: bool>(&self, r: &mut [f32], im: &mut [f32]) {
        let n = self.inner_size;
        let tw1r: f32 = -0.5;
        let tw1i: f32 = (-(0.75f64.sqrt()) * if INVERSE { -1.0 } else { 1.0 }) as f32;
        for i in 0..n {
            let (ar, ai, br, bi, cr, ci) = (r[i], im[i], r[n + i], im[n + i], r[2 * n + i], im[2 * n + i]);
            r[i] = ar + br + cr;
            im[i] = ai + bi + ci;
            r[n + i] = ar + br * tw1r - bi * tw1i + cr * tw1r + ci * tw1i;
            im[n + i] = ai + bi * tw1r + br * tw1i - cr * tw1i + ci * tw1r;
            r[2 * n + i] = ar + br * tw1r + bi * tw1i + cr * tw1r - ci * tw1i;
            im[2 * n + i] = ai + bi * tw1r - br * tw1i + cr * tw1i + ci * tw1r;
        }
    }

    fn final_pass5<const INVERSE: bool>(&self, r: &mut [f32], im: &mut [f32]) {
        let n = self.inner_size;
        let sign = if INVERSE { -1.0 } else { 1.0 };
        let tw1r = 0.30901699437494745f64 as f32;
        let tw1i = (-0.9510565162951535f64 * sign) as f32;
        let tw2r = -0.8090169943749473f64 as f32;
        let tw2i = (-0.5877852522924732f64 * sign) as f32;
        for i in 0..n {
            let (ar, ai) = (r[i], im[i]);
            let (br, bi) = (r[n + i], im[n + i]);
            let (cr, ci) = (r[2 * n + i], im[2 * n + i]);
            let (dr, di) = (r[3 * n + i], im[3 * n + i]);
            let (er, ei) = (r[4 * n + i], im[4 * n + i]);

            let (be0r, be0i) = (br + er, bi + ei);
            let (be1r, be1i) = (ei - bi, br - er);
            let (cd0r, cd0i) = (cr + dr, ci + di);
            let (cd1r, cd1i) = (di - ci, cr - dr);

            let (bcde01r, bcde01i) = (be0r * tw1r + cd0r * tw2r, be0i * tw1r + cd0i * tw2r);
            let (bcde02r, bcde02i) = (be0r * tw2r + cd0r * tw1r, be0i * tw2r + cd0i * tw1r);
            let (bcde11r, bcde11i) = (be1r * tw1i + cd1r * tw2i, be1i * tw1i + cd1i * tw2i);
            let (bcde12r, bcde12i) = (be1r * tw2i - cd1r * tw1i, be1i * tw2i - cd1i * tw1i);

            r[i] = ar + be0r + cd0r;
            im[i] = ai + be0i + cd0i;
            r[n + i] = ar + bcde01r + bcde11r;
            im[n + i] = ai + bcde01i + bcde11i;
            r[2 * n + i] = ar + bcde02r + bcde12r;
            im[2 * n + i] = ai + bcde02i + bcde12i;
            r[3 * n + i] = ar + bcde02r - bcde12r;
            im[3 * n + i] = ai + bcde02i - bcde12i;
            r[4 * n + i] = ar + bcde01r - bcde11r;
            im[4 * n + i] = ai + bcde01i - bcde11i;
        }
    }

    /// finalPassN: a plain DFT across the outer index. Not reached by the
    /// sizes the STFT asks for (see the struct), kept so no size panics.
    fn final_pass_n<const INVERSE: bool>(&mut self, r: &mut [f32], im: &mut [f32]) {
        let (inner, outer) = (self.inner_size, self.outer_size);
        if self.dft_twists.len() != outer {
            return;
        }
        for i in 0..inner {
            let (mut sum_r, mut sum_i) = (0.0f32, 0.0f32);
            for i2 in 0..outer {
                self.dft_tmp_r[i2] = r[i + i2 * inner];
                self.dft_tmp_i[i2] = im[i + i2 * inner];
                sum_r += self.dft_tmp_r[i2];
                sum_i += self.dft_tmp_i[i2];
            }
            r[i] = sum_r;
            im[i] = sum_i;

            for f in 1..outer {
                let (mut sum_r, mut sum_i) = (self.dft_tmp_r[0], self.dft_tmp_i[0]);
                for i2 in 1..outer {
                    let twist_index = (i2 * f) % outer;
                    let twist = if INVERSE { self.dft_twists[twist_index].conj() } else { self.dft_twists[twist_index] };
                    sum_r += self.dft_tmp_r[i2] * twist.re - self.dft_tmp_i[i2] * twist.im;
                    sum_i += self.dft_tmp_i[i2] * twist.re + self.dft_tmp_r[i2] * twist.im;
                }
                r[i + f * inner] = sum_r;
                im[i + f * inner] = sum_i;
            }
        }
    }
}

/// RealFFT<float, false, halfBinShift = true> (ModifiedRealFFT): a real
/// FFT whose bins sit half a bin up, from a complex FFT of half the size.
/// `size()/2` bins, none of them packed.
#[derive(Default)]
pub struct RealFft {
    complex: SplitFft,
    h_size: usize,
    tmp_time_r: Vec<f32>,
    tmp_time_i: Vec<f32>,
    tmp_freq_r: Vec<f32>,
    tmp_freq_i: Vec<f32>,
    twiddles: Vec<C32>,
    half_bin_twists: Vec<C32>,
}

impl RealFft {
    /// RealFFT::fastSizeAbove.
    pub fn fast_size_above(size: usize) -> usize {
        SplitFft::fast_size_above(size.div_ceil(2)) * 2
    }

    pub fn resize(&mut self, size: usize) {
        let h_size = size / 2;
        self.h_size = h_size;
        self.complex.resize(h_size);
        self.tmp_freq_r = vec![0.0; h_size];
        self.tmp_freq_i = vec![0.0; h_size];
        self.tmp_time_r = vec![0.0; h_size];
        self.tmp_time_i = vec![0.0; h_size];

        self.twiddles.clear();
        for i in 0..h_size / 2 + 1 {
            let rot_phase = ((i as f64 + 0.5) * (-2.0 * PI / size as f64) - PI / 2.0) as f32;
            self.twiddles.push(C32::polar(rot_phase));
        }
        self.half_bin_twists.clear();
        for i in 0..h_size {
            let twist_phase = (-2.0 * PI * i as f64 / size as f64) as f32;
            self.half_bin_twists.push(C32::polar(twist_phase));
        }
    }

    /// All the steps of RealFFT::fft (its split-complex branch).
    pub fn fft(&mut self, time: &[f32], freq: &mut [C32]) {
        let h_size = self.h_size;
        for i in 0..h_size {
            let (tr, ti) = (time[2 * i], time[2 * i + 1]);
            let twist = self.half_bin_twists[i];
            self.tmp_time_r[i] = tr * twist.re - ti * twist.im;
            self.tmp_time_i[i] = ti * twist.re + tr * twist.im;
        }

        self.complex.run::<false>(&self.tmp_time_r, &self.tmp_time_i, &mut self.tmp_freq_r, &mut self.tmp_freq_i);

        let (fr, fi) = (&self.tmp_freq_r, &self.tmp_freq_i);
        for i in 0..h_size / 2 + 1 {
            let conj_i = h_size - 1 - i;
            let twiddle = self.twiddles[i];

            let odd_r = (fr[i] + fr[conj_i]) * 0.5;
            let odd_i = (fi[i] - fi[conj_i]) * 0.5;
            let even_ir = (fr[i] - fr[conj_i]) * 0.5;
            let even_ii = (fi[i] + fi[conj_i]) * 0.5;
            let even_rot_minus_ir = even_ir * twiddle.re - even_ii * twiddle.im;
            let even_rot_minus_ii = even_ii * twiddle.re + even_ir * twiddle.im;

            freq[i] = C32::new(odd_r + even_rot_minus_ir, odd_i + even_rot_minus_ii);
            freq[conj_i] = C32::new(odd_r - even_rot_minus_ir, even_rot_minus_ii - odd_i);
        }
    }

    /// All the steps of RealFFT::ifft (its split-complex branch).
    pub fn ifft(&mut self, freq: &[C32], time: &mut [f32]) {
        let h_size = self.h_size;
        for i in 0..h_size / 2 + 1 {
            let conj_i = h_size - 1 - i;
            let twiddle = self.twiddles[i];

            let odd = freq[i] + freq[conj_i].conj();
            let even_rot_minus_i = freq[i] - freq[conj_i].conj();
            let even_i = C32::new(
                even_rot_minus_i.re * twiddle.re + even_rot_minus_i.im * twiddle.im,
                even_rot_minus_i.im * twiddle.re - even_rot_minus_i.re * twiddle.im,
            );

            self.tmp_freq_r[i] = odd.re + even_i.re;
            self.tmp_freq_i[i] = odd.im + even_i.im;
            self.tmp_freq_r[conj_i] = odd.re - even_i.re;
            self.tmp_freq_i[conj_i] = even_i.im - odd.im;
        }

        self.complex.run::<true>(&self.tmp_freq_r, &self.tmp_freq_i, &mut self.tmp_time_r, &mut self.tmp_time_i);

        for i in 0..h_size {
            let (tr, ti) = (self.tmp_time_r[i], self.tmp_time_i[i]);
            let twist = self.half_bin_twists[i];
            time[2 * i] = tr * twist.re + ti * twist.im;
            time[2 * i + 1] = ti * twist.re - tr * twist.im;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The real FFT and its inverse round-trip (scaled by the size, as the
    /// C++'s are), for sizes with each outer factor.
    #[test]
    fn round_trip() {
        for size in [64usize, 192, 320, 6144, 1024] {
            let mut fft = RealFft::default();
            fft.resize(size);
            let time: Vec<f32> = (0..size).map(|i| ((i * 7 % 13) as f32 - 6.0) * 0.1).collect();
            let mut freq = vec![C32::ZERO; size / 2];
            fft.fft(&time, &mut freq);
            let mut back = vec![0.0f32; size];
            fft.ifft(&freq, &mut back);
            for i in 0..size {
                assert!((back[i] / size as f32 - time[i]).abs() < 1e-4, "{size} {i}");
            }
        }
    }

    #[test]
    fn fast_sizes_have_small_odd_factors() {
        for size in 1..20_000 {
            let mut n = RealFft::fast_size_above(size) / 2;
            assert!(n * 2 >= size);
            while n % 2 == 0 {
                n /= 2;
            }
            assert!(n == 1 || n == 3 || n == 5, "{size}");
        }
    }
}
