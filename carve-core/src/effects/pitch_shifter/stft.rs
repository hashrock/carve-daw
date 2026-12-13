//! The STFT under the Pitch Shifter: Signalsmith Linear 0.6.4's stft.h
//! (MIT, Signalsmith Audio; see THIRD_PARTY_NOTICES.txt), ported line for
//! line for the one shape the stretcher uses: `DynamicSTFT<float,
//! splitComputation = false, STFT_SPECTRUM_MODIFIED>`, round-trip
//! normalisation, a Kaiser window made perfectly reconstructing, no hooks.
//!
//! The input and output are ring buffers; the output is kept multiplied by
//! the sum of window products that has landed on each sample, and divided by
//! it when read, so the result is right whatever the block interval.

use super::fft::{C32, RealFft};
use std::f64::consts::PI;

const ALMOST_ZERO: f32 = 1e-30;

#[derive(Default)]
pub struct Stft {
    fft: RealFft,
    analysis_channels: usize,
    synthesis_channels: usize,
    input_length_samples: usize,
    block_samples: usize,
    fft_samples: usize,
    fft_bins: usize,
    default_interval: usize,

    analysis_window: Vec<f32>,
    synthesis_window: Vec<f32>,
    analysis_offset: usize,
    synthesis_offset: usize,

    spectrum_buffer: Vec<C32>,
    time_buffer: Vec<f32>,

    input_pos: usize,
    input_buffer: Vec<f32>,
    output_pos: usize,
    output_buffer: Vec<f32>,
    window_products: Vec<f32>,
}

impl Stft {
    /// DynamicSTFT::configure (asymmetry 0, the FFT sized to the block).
    ///
    /// The C++ also sets an ACG window here at a quarter-block interval;
    /// the stretcher replaces it straight after (`set_interval_kaiser`)
    /// before anything reads it, so it is not made here.
    pub fn configure(&mut self, in_channels: usize, out_channels: usize, block_samples: usize, extra_input_history: usize) {
        self.analysis_channels = in_channels;
        self.synthesis_channels = out_channels;
        self.block_samples = block_samples;
        let fft_min_size = block_samples;
        self.fft_samples = RealFft::fast_size_above(fft_min_size.div_ceil(2)) * 2;
        self.fft.resize(self.fft_samples);
        self.fft_bins = self.fft_samples / 2;

        self.input_length_samples = self.block_samples + extra_input_history;
        self.input_buffer = vec![0.0; self.input_length_samples * self.analysis_channels];

        self.output_buffer = vec![0.0; self.block_samples * self.synthesis_channels];
        self.window_products = vec![0.0; self.block_samples];
        self.spectrum_buffer = vec![C32::ZERO; self.fft_bins * self.analysis_channels.max(self.synthesis_channels)];
        self.time_buffer = vec![0.0; self.fft_samples.max(self.block_samples)];

        self.analysis_window = vec![0.0; self.block_samples];
        self.synthesis_window = vec![0.0; self.block_samples];
        self.default_interval = block_samples / 4;
        self.analysis_offset = self.block_samples / 2;
        self.synthesis_offset = self.block_samples / 2;
    }

    pub fn block_samples(&self) -> usize {
        self.block_samples
    }
    pub fn fft_samples(&self) -> usize {
        self.fft_samples
    }
    pub fn default_interval(&self) -> usize {
        self.default_interval
    }
    pub fn bands(&self) -> usize {
        self.fft_bins
    }
    pub fn analysis_latency(&self) -> usize {
        self.block_samples - self.analysis_offset
    }
    pub fn synthesis_latency(&self) -> usize {
        self.synthesis_offset
    }

    /// binToFreq, for the modified (half-bin) spectrum.
    pub fn bin_to_freq(&self, b: f32) -> f32 {
        (b + 0.5) / self.fft_samples as f32
    }
    /// freqToBin, for the modified (half-bin) spectrum.
    pub fn freq_to_bin(&self, f: f32) -> f32 {
        f * self.fft_samples as f32 - 0.5
    }

    /// DynamicSTFT::reset(productWeight).
    pub fn reset(&mut self, product_weight: f32) {
        self.input_pos = self.block_samples;
        self.output_pos = 0;
        self.input_buffer.fill(0.0);
        self.output_buffer.fill(0.0);
        self.spectrum_buffer.fill(C32::ZERO);
        self.window_products.fill(0.0);
        // Normalisation is roundTrip.
        self.add_window_product();
        let mut i = self.block_samples as isize - self.default_interval as isize - 1;
        while i >= 0 {
            let i_ = i as usize;
            self.window_products[i_] += self.window_products[i_ + self.default_interval];
            i -= 1;
        }
        for v in &mut self.window_products {
            *v = *v * product_weight + ALMOST_ZERO;
        }
        self.move_output(self.default_interval); // ready for first block immediately
    }

    /// writeInput(channel, length, input), at offset 0.
    pub fn write_input(&mut self, channel: usize, input: &[f32]) {
        let length = input.len();
        let len = self.input_length_samples;
        let buffer = &mut self.input_buffer[channel * len..(channel + 1) * len];

        let offset_pos = self.input_pos % len;
        let input_wrap_index = len - offset_pos;
        let chunk1 = length.min(input_wrap_index);
        buffer[offset_pos..offset_pos + chunk1].copy_from_slice(&input[..chunk1]);
        for i in chunk1..length {
            buffer[i + offset_pos - len] = input[i];
        }
    }

    /// moveInput(samples) without clearing.
    pub fn move_input(&mut self, samples: usize) {
        self.input_pos = (self.input_pos + samples) % self.input_length_samples;
    }

    /// readOutput(channel, 0, 1): one sample, divided by its window products.
    pub fn read_output_sample(&self, channel: usize) -> f32 {
        let i2 = self.output_pos % self.block_samples;
        self.output_buffer[channel * self.block_samples + i2] / self.window_products[i2]
    }

    pub fn move_output(&mut self, samples: usize) {
        let block = self.block_samples;
        if samples == 1 {
            // avoid all the loops/chunks if we can
            for c in 0..self.synthesis_channels {
                self.output_buffer[self.output_pos + c * block] = 0.0;
            }
            self.window_products[self.output_pos] = ALMOST_ZERO;
            self.output_pos += 1;
            if self.output_pos >= block {
                self.output_pos = 0;
            }
            return;
        }
        // Zero the output buffer as we cross it
        let output_wrap_index = block - self.output_pos;
        let chunk1 = samples.min(output_wrap_index);
        for c in 0..self.synthesis_channels {
            let buffer = &mut self.output_buffer[c * block..(c + 1) * block];
            for i in 0..chunk1 {
                buffer[self.output_pos + i] = 0.0;
            }
            for i in chunk1..samples {
                buffer[i + self.output_pos - block] = 0.0;
            }
        }
        for i in 0..chunk1 {
            self.window_products[self.output_pos + i] = ALMOST_ZERO;
        }
        for i in chunk1..samples {
            self.window_products[i + self.output_pos - block] = ALMOST_ZERO;
        }
        self.output_pos = (self.output_pos + samples) % block;
    }

    pub fn spectrum(&self, channel: usize) -> &[C32] {
        &self.spectrum_buffer[channel * self.fft_bins..(channel + 1) * self.fft_bins]
    }
    pub fn spectrum_mut(&mut self, channel: usize) -> &mut [C32] {
        &mut self.spectrum_buffer[channel * self.fft_bins..(channel + 1) * self.fft_bins]
    }

    /// setInterval(interval, kaiser) with no asymmetry, for a STFT with
    /// analysis channels.
    pub fn set_interval_kaiser(&mut self, default_interval: usize) {
        self.default_interval = default_interval;

        let window = Kaiser::with_bandwidth(self.block_samples as f64 / default_interval as f64, true);
        window.fill(&mut self.synthesis_window, self.block_samples, 0.0, true);

        self.analysis_offset = self.block_samples / 2;
        self.synthesis_offset = self.block_samples / 2;
        force_perfect_reconstruction(&mut self.synthesis_window, self.block_samples, self.default_interval);
        self.analysis_window.copy_from_slice(&self.synthesis_window);
        // Set offsets to peak's index
        for i in 0..self.block_samples {
            if self.analysis_window[i] > self.analysis_window[self.analysis_offset] {
                self.analysis_offset = i;
            }
            if self.synthesis_window[i] > self.synthesis_window[self.synthesis_offset] {
                self.synthesis_offset = i;
            }
        }
    }

    /// The analyse steps: every channel, `samples_in_past` back from the
    /// newest input.
    pub fn analyse(&mut self, samples_in_past: usize) {
        for channel in 0..self.analysis_channels {
            self.analyse_channel(channel, samples_in_past);
        }
    }

    /// analyseStep for one channel: the windowed input, centred on the
    /// window's peak, into the time buffer; then its FFT.
    fn analyse_channel(&mut self, channel: usize, samples_in_past: usize) {
        let len = self.input_length_samples;
        let block = self.block_samples;
        let off = self.analysis_offset;
        let offset_pos = (len * 2 + self.input_pos - block - samples_in_past) % len;
        let input_wrap_index = len - offset_pos;
        let chunk1 = off.min(input_wrap_index);
        let chunk2 = off.max(block.min(input_wrap_index));

        let buffer_size = self.time_buffer.len(); // rather than the FFT size, for an undersized FFT
        let buffer = &self.input_buffer[channel * len..(channel + 1) * len];
        let time = &mut self.time_buffer;
        let window = &self.analysis_window;
        for i in 0..chunk1 {
            let w = -window[i];
            time[i + (buffer_size - off)] = buffer[offset_pos + i] * w;
        }
        for i in chunk1..off {
            let w = -window[i];
            time[i + (buffer_size - off)] = buffer[i + offset_pos - len] * w;
        }
        for i in off..chunk2 {
            let w = window[i];
            time[i - off] = buffer[offset_pos + i] * w;
        }
        for i in chunk2..block {
            let w = window[i];
            time[i - off] = buffer[i + offset_pos - len] * w;
        }
        let fft_samples = self.fft_samples;
        if fft_samples >= block {
            for v in &mut time[block - off..fft_samples - off] {
                *v = 0.0;
            }
        } else {
            // undersized FFT - move first part of analysis window forwards in the buffer
            let delta = block - fft_samples;
            for i in fft_samples - off..block - off {
                time[i] += time[delta + i];
            }
            for i in block - off..fft_samples {
                time[i] = time[delta + i];
            }
        }

        let bins = self.fft_bins;
        self.fft.fft(&self.time_buffer, &mut self.spectrum_buffer[channel * bins..(channel + 1) * bins]);
    }

    /// The synthesise steps: the window products for one more block, then
    /// each channel's inverse FFT added in.
    pub fn synthesise(&mut self) {
        self.add_window_product();
        for channel in 0..self.synthesis_channels {
            self.synthesise_channel(channel);
        }
    }

    fn synthesise_channel(&mut self, channel: usize) {
        let bins = self.fft_bins;
        self.fft.ifft(&self.spectrum_buffer[channel * bins..(channel + 1) * bins], &mut self.time_buffer);

        let block = self.block_samples;
        let off = self.synthesis_offset;
        let pos = self.output_pos;
        let buffer = &mut self.output_buffer[channel * block..(channel + 1) * block];
        let output_wrap_index = block - pos;
        let chunk1 = off.min(output_wrap_index);
        let chunk2 = block.min(off.max(output_wrap_index));

        // The FFT size (rather than the time buffer's) for an undersized FFT.
        let fft_samples = self.fft_samples;
        let time = &self.time_buffer;
        let window = &self.synthesis_window;
        for i in 0..chunk1 {
            let w = -window[i];
            buffer[pos + i] += time[i + (fft_samples - off)] * w;
        }
        for i in chunk1..off {
            let w = -window[i];
            buffer[i + pos - block] += time[i + (fft_samples - off)] * w;
        }
        for i in off..chunk2 {
            let w = window[i];
            buffer[pos + i] += time[i - off] * w;
        }
        for i in chunk2..block {
            let w = window[i];
            buffer[i + pos - block] += time[i - off] * w;
        }
    }

    /// addWindowProduct, round-trip normalisation.
    fn add_window_product(&mut self) {
        let block = self.block_samples;
        let window_shift = self.synthesis_offset as isize - self.analysis_offset as isize;
        let w_min = window_shift.max(0) as usize;
        let w_max = (block as isize).min(block as isize + window_shift) as usize;

        let output_wrap_index = block - self.output_pos;
        let chunk1 = w_max.min(w_min.max(output_wrap_index));
        let scaling = self.fft_samples as f32;
        for i in w_min..chunk1 {
            let wa = self.analysis_window[(i as isize - window_shift) as usize];
            let ws = self.synthesis_window[i];
            self.window_products[self.output_pos + i] += wa * ws * scaling;
        }
        for i in chunk1..w_max {
            let wa = self.analysis_window[(i as isize - window_shift) as usize];
            let ws = self.synthesis_window[i];
            self.window_products[i + self.output_pos - block] += wa * ws * scaling;
        }
    }
}

/// The Kaiser window, as stft.h has it (copied there from Signalsmith's DSP
/// library), in f64.
struct Kaiser {
    beta: f64,
    inv_b0: f64,
}

impl Kaiser {
    fn bessel0(x: f64) -> f64 {
        const SIGNIFICANCE_LIMIT: f64 = 1e-4;
        let mut result = 0.0;
        let mut term = 1.0;
        let mut m = 0.0;
        while term > SIGNIFICANCE_LIMIT {
            result += term;
            m += 1.0;
            term *= (x * x) / (4.0 * m * m);
        }
        result
    }

    fn heuristic_bandwidth(bandwidth: f64) -> f64 {
        let below = 3.0 - bandwidth;
        bandwidth + 8.0 / ((bandwidth + 3.0) * (bandwidth + 3.0)) + 0.25 * if below < 0.0 { 0.0 } else { below }
    }

    fn new(beta: f64) -> Kaiser {
        Kaiser { beta, inv_b0: 1.0 / Self::bessel0(beta) }
    }

    fn with_bandwidth(bandwidth: f64, heuristic_optimal: bool) -> Kaiser {
        Kaiser::new(Self::bandwidth_to_beta(bandwidth, heuristic_optimal))
    }

    fn bandwidth_to_beta(mut bandwidth: f64, heuristic_optimal: bool) -> f64 {
        if heuristic_optimal {
            bandwidth = Self::heuristic_bandwidth(bandwidth);
        }
        if bandwidth < 2.0 {
            bandwidth = 2.0;
        }
        let alpha = (bandwidth * bandwidth * 0.25 - 1.0).sqrt();
        alpha * PI
    }

    fn fill(&self, data: &mut [f32], size: usize, warp: f64, is_for_synthesis: bool) {
        let inv_size = 1.0 / size as f64;
        let offset_i = if size & 1 != 0 { 1 } else if is_for_synthesis { 0 } else { 2 };
        for (i, d) in data.iter_mut().enumerate().take(size) {
            let mut r = (2 * i + offset_i) as f64 * inv_size - 1.0;
            r = (r + warp) / (1.0 + r * warp);
            let arg = (1.0 - r * r).sqrt();
            *d = (Self::bessel0(self.beta * arg) * self.inv_b0) as f32;
        }
        if warp != 0.0 {
            // Warp window vertically as well, to restore some width
            for d in data.iter_mut().take(size) {
                *d = (f64::from(*d) * ((warp + 1.0) / (1.0 + warp * (2.0 * f64::from(*d) - 1.0))).sqrt()) as f32;
            }
        }
    }
}

/// forcePerfectReconstruction: scales the window so the squares of the
/// samples an interval apart sum to 1. The squares are f32 products, summed
/// in f64, as the C++ does it.
fn force_perfect_reconstruction(data: &mut [f32], window_length: usize, interval: usize) {
    for i in 0..interval {
        let mut sum2 = 0.0f64;
        let mut index = i;
        while index < window_length {
            sum2 += f64::from(data[index] * data[index]);
            index += interval;
        }
        let factor = 1.0 / sum2.sqrt();
        let mut index = i;
        while index < window_length {
            data[index] = (f64::from(data[index]) * factor) as f32;
            index += interval;
        }
    }
}
