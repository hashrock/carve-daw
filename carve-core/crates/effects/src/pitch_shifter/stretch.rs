//! Signalsmith Stretch 1.4.0 (MIT, Geraint Luff / Signalsmith Audio; see
//! THIRD_PARTY_NOTICES.txt), ported line for line for what the Pitch
//! Shifter asks of it: `presetDefault`, `reset`, `setTransposeSemitones`
//! and `process` with as many output samples as input samples.
//!
//! Left out because the Pitch Shifter never reaches them: seeking, flushing,
//! split computation (`splitComputation` is false, so the STFT's input is
//! never stashed apart from itself and the output never stashed at all),
//! formant shifting (the formant factor stays 1), a custom frequency map and
//! the tonality limit (0, so the limit is 1, above any frequency).
//!
//! The randomness it keeps for long time-stretches is reached once after a
//! reset: the first block is analysed as if one input sample had passed, a
//! stretch far past 2x, so its phases are spread at random. It is the C++'s
//! `std::default_random_engine` as libc++ has it (minstd_rand, seeded once
//! at construction and never again) through libc++'s
//! `uniform_real_distribution<float>`, so the first block matches too.

use super::fft::C32;
use super::stft::Stft;

const NOISE_FLOOR: f32 = 1e-15;
/// The time-stretch ratio before phases are randomised.
const MAX_CLEAN_STRETCH: f32 = 2.0;
/// The main prediction is split in this many chunks (the C++'s steps).
const SPLIT_MAIN_PREDICTION: usize = 8;

/// stretch::_impl::mul<conjugateSecond>.
#[inline]
fn mul<const CONJUGATE_SECOND: bool>(a: C32, b: C32) -> C32 {
    if CONJUGATE_SECOND {
        C32::new(b.re * a.re + b.im * a.im, b.re * a.im - b.im * a.re)
    } else {
        C32::new(a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re)
    }
}

/// stretch::_impl::norm.
#[inline]
fn norm(a: C32) -> f32 {
    let (r, i) = (a.re, a.im);
    r * r + i * i
}

/// std::max as the C++ calls it: `a < b ? b : a`.
#[inline]
fn max(a: f32, b: f32) -> f32 {
    if a < b { b } else { a }
}

/// libc++'s minstd_rand (`std::default_random_engine` on Apple and every
/// libc++ platform): x = 48271 x mod (2^31 - 1).
struct MinstdRand {
    x: u32,
}

impl MinstdRand {
    const MODULUS: u64 = 2_147_483_647;
    const MIN: u32 = 1;

    fn new(seed: u64) -> MinstdRand {
        let x = (seed % Self::MODULUS) as u32;
        MinstdRand { x: if x == 0 { 1 } else { x } }
    }

    fn next(&mut self) -> u32 {
        self.x = ((u64::from(self.x) * 48_271) % Self::MODULUS) as u32;
        self.x
    }

    /// uniform_real_distribution<float>(a, b): libc++'s
    /// `(b - a) * generate_canonical<float, 24>(g) + a`, where the canonical
    /// value takes one draw (the engine's 30 bits cover a float's 24).
    fn uniform(&mut self, a: f32, b: f32) -> f32 {
        // (max - min) as a float, plus one: 2^31.
        let rp = (2_147_483_646u32 - Self::MIN) as f32 + 1.0;
        let sp = (self.next() - Self::MIN) as f32;
        (b - a) * (sp / rp) + a
    }
}

#[derive(Clone, Copy, Default)]
struct Band {
    input: C32,
    prev_input: C32,
    output: C32,
    input_energy: f32,
}

#[derive(Clone, Copy, Default)]
struct Peak {
    input: f32,
    output: f32,
}

#[derive(Clone, Copy, Default)]
struct PitchMapPoint {
    input_bin: f32,
    freq_grad: f32,
}

#[derive(Clone, Copy, Default)]
struct Prediction {
    energy: f32,
    input: C32,
}

impl Prediction {
    fn make_output(&self, mut phase: C32) -> C32 {
        let mut phase_norm = norm(phase);
        if phase_norm <= NOISE_FLOOR {
            phase = self.input; // prediction is too weak, fall back to the input
            phase_norm = norm(self.input) + NOISE_FLOOR;
        }
        phase * (self.energy / phase_norm).sqrt()
    }
}

/// The stretcher's `blockProcess`, less what only split computation reads.
#[derive(Clone, Copy)]
struct BlockProcess {
    samples_since_last: usize,
    time_factor: f32,
}

impl Default for BlockProcess {
    fn default() -> Self {
        BlockProcess { samples_since_last: usize::MAX, time_factor: 0.0 }
    }
}

pub struct Stretch {
    block_process: BlockProcess,
    silence_counter: usize,
    silence_first: bool,

    freq_multiplier: f32,
    freq_tonality_limit: f32,

    stft: Stft,
    tmp_process_buffer: Vec<f32>,

    channels: usize,
    bands: usize,
    prev_input_offset: i32,

    channel_bands: Vec<Band>,
    peaks: Vec<Peak>,
    energy: Vec<f32>,
    smoothed_energy: Vec<f32>,
    output_map: Vec<PitchMapPoint>,
    channel_predictions: Vec<Prediction>,
    smooth_energy_state: f32,

    random_engine: MinstdRand,
}

impl Stretch {
    /// SignalsmithStretch(long seed).
    pub fn new(seed: u64) -> Stretch {
        Stretch {
            block_process: BlockProcess::default(),
            silence_counter: 0,
            silence_first: true,
            freq_multiplier: 1.0,
            freq_tonality_limit: 0.5,
            stft: Stft::default(),
            tmp_process_buffer: Vec::new(),
            channels: 0,
            bands: 0,
            prev_input_offset: -1,
            channel_bands: Vec::new(),
            peaks: Vec::new(),
            energy: Vec::new(),
            smoothed_energy: Vec::new(),
            output_map: Vec::new(),
            channel_predictions: Vec::new(),
            smooth_energy_state: 0.0,
            random_engine: MinstdRand::new(seed),
        }
    }

    /// The difference between the internal position (centre of a block) and
    /// the input samples being supplied.
    pub fn input_latency(&self) -> i32 {
        self.stft.analysis_latency() as i32
    }

    pub fn output_latency(&self) -> i32 {
        self.stft.synthesis_latency() as i32
    }

    pub fn reset(&mut self) {
        self.stft.reset(0.1);
        self.prev_input_offset = -1;
        self.channel_bands.fill(Band::default());
        self.silence_counter = 0;
        self.block_process = BlockProcess::default();
    }

    /// presetDefault: blocks of 120 ms every 30 ms. The rate is a float in
    /// the C++ and the products are taken in f64.
    pub fn preset_default(&mut self, n_channels: usize, sample_rate: f32) {
        let block = (f64::from(sample_rate) * 0.12) as i32;
        let interval = (f64::from(sample_rate) * 0.03) as i32;
        self.configure(n_channels, block.max(0) as usize, interval.max(0) as usize);
    }

    /// configure, without split computation.
    fn configure(&mut self, n_channels: usize, block_samples: usize, interval_samples: usize) {
        self.channels = n_channels;
        self.stft.configure(n_channels, n_channels, block_samples, interval_samples + 1);
        self.stft.set_interval_kaiser(interval_samples);
        self.stft.reset(0.1);

        self.bands = self.stft.bands();
        self.channel_bands = vec![Band::default(); self.bands * self.channels];

        // At most one peak in every other band, and one more.
        self.peaks = Vec::with_capacity(self.bands / 2 + 1);
        self.energy = vec![0.0; self.bands];
        self.smoothed_energy = vec![0.0; self.bands];
        self.output_map = vec![PitchMapPoint::default(); self.bands];
        self.channel_predictions = vec![Prediction::default(); self.channels * self.bands];

        self.block_process = BlockProcess::default();
        self.tmp_process_buffer = vec![0.0; block_samples + interval_samples];
    }

    /// setTransposeFactor(multiplier) with no tonality limit.
    fn set_transpose_factor(&mut self, multiplier: f32) {
        self.freq_multiplier = multiplier;
        self.freq_tonality_limit = 1.0;
    }

    /// setTransposeSemitones: `std::pow (2, semitones/12)`, which is the
    /// double overload (an int and a float promote to double).
    pub fn set_transpose_semitones(&mut self, semitones: f32) {
        self.set_transpose_factor(2.0f64.powf(f64::from(semitones / 12.0)) as f32);
    }

    /// The C++'s `copyInput` lambda: the input up to `to_index` (at most a
    /// block and an interval of it) into the STFT.
    fn copy_input(&mut self, inputs: &[&[f32]], prev_copied_input: &mut i32, to_index: i32) {
        let length = ((self.stft.block_samples() + self.stft.default_interval()) as i32).min(to_index - *prev_copied_input);
        let length = length.max(0) as usize;
        let offset = to_index as usize - length;
        for (c, input_buffer) in inputs.iter().enumerate().take(self.channels) {
            self.tmp_process_buffer[..length].copy_from_slice(&input_buffer[offset..offset + length]);
            self.stft.write_input(c, &self.tmp_process_buffer[..length]);
        }
        self.stft.move_input(length);
        *prev_copied_input = to_index;
    }

    /// process(inputs, n, outputs, n): as many samples out as in. Each of
    /// `inputs` and `outputs` (one per channel) holds at least `samples`.
    pub fn process(&mut self, inputs: &[&[f32]], outputs: &mut [&mut [f32]], samples: usize) {
        let input_samples = samples as i32;
        let output_samples = samples as i32;
        let mut prev_copied_input = 0;

        let mut total_energy = 0.0f32;
        for input_channel in inputs.iter().take(self.channels) {
            for &s in &input_channel[..samples] {
                total_energy += s * s;
            }
        }

        if total_energy < NOISE_FLOOR {
            if self.silence_counter >= 2 * self.stft.block_samples() {
                if self.silence_first {
                    // first block of silence processing
                    self.silence_first = false;
                    self.block_process = BlockProcess::default();
                    for b in &mut self.channel_bands {
                        b.input = C32::ZERO;
                        b.prev_input = C32::ZERO;
                        b.output = C32::ZERO;
                        b.input_energy = 0.0;
                    }
                }

                if input_samples > 0 {
                    // copy from the input, wrapping around if needed
                    for output_index in 0..output_samples {
                        let input_index = output_index % input_samples;
                        for c in 0..self.channels {
                            outputs[c][output_index as usize] = inputs[c][input_index as usize];
                        }
                    }
                } else {
                    for output_channel in outputs.iter_mut().take(self.channels) {
                        output_channel[..samples].fill(0.0);
                    }
                }

                // Store input in history buffer
                self.copy_input(inputs, &mut prev_copied_input, input_samples);
                return;
            } else {
                self.silence_counter += samples;
            }
        } else {
            self.silence_counter = 0;
            self.silence_first = true;
        }

        let interval = self.stft.default_interval();
        for output_index in 0..output_samples {
            let new_block = self.block_process.samples_since_last >= interval;
            if new_block {
                self.block_process.samples_since_last = 0;

                // Time to process a spectrum! Where should it come from in the input?
                let input_offset = (output_index as f32 * input_samples as f32 / output_samples as f32).round() as i32;
                let input_interval = input_offset - self.prev_input_offset;
                self.prev_input_offset = input_offset;

                self.copy_input(inputs, &mut prev_copied_input, input_offset);

                let new_spectrum = input_interval > 0;
                let mapped_frequencies = self.freq_multiplier != 1.0;
                let reanalyse_prev = new_spectrum && (input_interval - interval as i32).abs() > 1;
                self.block_process.time_factor = interval as f32 / input_interval.max(1) as f32;

                // The C++'s steps, in their order, all at once (no split
                // computation). The input it analyses is its stash of the
                // STFT's input, taken just now and the same as it.
                if new_spectrum {
                    if reanalyse_prev {
                        // analyse past input
                        self.stft.analyse(interval);
                        // Copy previous analysis to our band objects
                        for c in 0..self.channels {
                            let spectrum = self.stft.spectrum(c);
                            for (band, &s) in self.channel_bands[c * self.bands..(c + 1) * self.bands].iter_mut().zip(spectrum) {
                                band.prev_input = s;
                            }
                        }
                    }

                    // Analyse latest (stashed) input
                    self.stft.analyse(0);
                    // Copy analysed spectrum into our band objects
                    for c in 0..self.channels {
                        let spectrum = self.stft.spectrum(c);
                        for (band, &s) in self.channel_bands[c * self.bands..(c + 1) * self.bands].iter_mut().zip(spectrum) {
                            band.input = s;
                        }
                    }
                }

                self.process_spectrum(new_spectrum, mapped_frequencies);

                // Copy band objects into spectrum
                for c in 0..self.channels {
                    let bands = self.bands;
                    let (stft, channel_bands) = (&mut self.stft, &self.channel_bands);
                    for (s, band) in stft.spectrum_mut(c).iter_mut().zip(&channel_bands[c * bands..(c + 1) * bands]) {
                        *s = band.output;
                    }
                }

                self.stft.synthesise();
            }

            self.block_process.samples_since_last += 1;
            for (c, output_channel) in outputs.iter_mut().enumerate().take(self.channels) {
                output_channel[output_index as usize] = self.stft.read_output_sample(c);
            }
            self.stft.move_output(1);
        }

        self.copy_input(inputs, &mut prev_copied_input, input_samples);
        self.prev_input_offset -= input_samples;
    }

    /// Band `index` of a channel's `member`, or 0 outside the spectrum.
    #[inline]
    fn band_at(&self, channel: usize, index: i32) -> Option<&Band> {
        if index < 0 || index >= self.bands as i32 {
            return None;
        }
        Some(&self.channel_bands[index as usize + channel * self.bands])
    }

    #[inline]
    fn fractional_c(&self, channel: usize, low_index: i32, fractional: f32, member: fn(&Band) -> C32) -> C32 {
        let low = self.band_at(channel, low_index).map_or(C32::ZERO, member);
        let high = self.band_at(channel, low_index + 1).map_or(C32::ZERO, member);
        low + (high - low) * fractional
    }

    #[inline]
    fn fractional_c_at(&self, channel: usize, input_index: f32, member: fn(&Band) -> C32) -> C32 {
        let low_index = input_index.floor() as i32;
        let frac_index = input_index - low_index as f32;
        self.fractional_c(channel, low_index, frac_index, member)
    }

    #[inline]
    fn fractional_energy(&self, channel: usize, low_index: i32, fractional: f32) -> f32 {
        let low = self.band_at(channel, low_index).map_or(0.0, |b| b.input_energy);
        let high = self.band_at(channel, low_index + 1).map_or(0.0, |b| b.input_energy);
        low + (high - low) * fractional
    }

    /// processSpectrum, every step in order (formants never processed).
    fn process_spectrum(&mut self, new_spectrum: bool, mapped_frequencies: bool) {
        let bands = self.bands;
        let channels = self.channels;
        let mut time_factor = self.block_process.time_factor;

        let smoothing_bins = self.stft.fft_samples() as f32 / self.stft.default_interval() as f32;
        let long_vertical_step = smoothing_bins.round() as i32;
        time_factor = max(time_factor, 1.0 / MAX_CLEAN_STRETCH);
        let random_time_factor = time_factor > MAX_CLEAN_STRETCH;
        let (dist_a, dist_b) = (MAX_CLEAN_STRETCH * 2.0 * f32::from(u8::from(random_time_factor)) - time_factor, time_factor);

        if new_spectrum {
            for c in 0..channels {
                let interval = self.stft.default_interval() as f32;
                let two_pi = (2.0 * std::f64::consts::PI) as f32;
                let mut rot = C32::polar(self.stft.bin_to_freq(0.0) * interval * two_pi);
                let freq_step = self.stft.bin_to_freq(1.0) - self.stft.bin_to_freq(0.0);
                let rot_step = C32::polar(freq_step * interval * two_pi);

                for bin in &mut self.channel_bands[c * bands..(c + 1) * bands] {
                    bin.output = mul::<false>(bin.output, rot);
                    bin.prev_input = mul::<false>(bin.prev_input, rot);
                    rot = mul::<false>(rot, rot_step);
                }
            }
        }

        if mapped_frequencies {
            self.smooth_energy(smoothing_bins);
            self.find_peaks();
            self.update_output_map();
        } else {
            // we're not pitch-shifting, so no need to find peaks etc.
            for bin in &mut self.channel_bands {
                bin.input_energy = norm(bin.input);
            }
            for (b, point) in self.output_map.iter_mut().enumerate() {
                *point = PitchMapPoint { input_bin: b as f32, freq_grad: 1.0 };
            }
        }

        // Preliminary output prediction from phase-vocoder
        for c in 0..channels {
            for b in 0..bands {
                let map_point = self.output_map[b];
                let low_index = map_point.input_bin.floor() as i32;
                let frac_index = map_point.input_bin - low_index as f32;

                let prev_energy = self.channel_predictions[c * bands + b].energy;
                let mut energy = self.fractional_energy(c, low_index, frac_index);
                energy *= max(0.0, map_point.freq_grad); // scale the energy according to local stretch factor
                let input = self.fractional_c(c, low_index, frac_index, |b| b.input);
                let prev_input = self.fractional_c(c, low_index, frac_index, |b| b.prev_input);

                let prediction = &mut self.channel_predictions[c * bands + b];
                prediction.energy = energy;
                prediction.input = input;

                let output_bin = &mut self.channel_bands[c * bands + b];
                let freq_twist = mul::<true>(input, prev_input);
                let phase = mul::<false>(output_bin.output, freq_twist);
                output_bin.output = phase / (max(prev_energy, energy) + NOISE_FLOOR);
            }
        }

        // Re-predict using phase differences between frequencies
        for chunk in 0..SPLIT_MAIN_PREDICTION {
            let start_b = bands * chunk / SPLIT_MAIN_PREDICTION;
            let end_b = bands * (chunk + 1) / SPLIT_MAIN_PREDICTION;
            for b in start_b..end_b {
                // Find maximum-energy channel and calculate that
                let mut max_channel = 0;
                let mut max_energy = self.channel_predictions[b].energy;
                for c in 1..channels {
                    let e = self.channel_predictions[c * bands + b].energy;
                    if e > max_energy {
                        max_channel = c;
                        max_energy = e;
                    }
                }

                let prediction = self.channel_predictions[max_channel * bands + b];
                let bins = max_channel * bands;
                let mut phase = C32::ZERO;
                let map_point = self.output_map[b];
                let lvs = long_vertical_step;

                // Upwards vertical steps
                if b > 0 {
                    let bin_time_factor =
                        if random_time_factor { self.random_engine.uniform(dist_a, dist_b) } else { time_factor };
                    let down_input = self.fractional_c_at(max_channel, map_point.input_bin - bin_time_factor, |b| b.input);
                    let short_vertical_twist = mul::<true>(prediction.input, down_input);

                    let down_bin = self.channel_bands[bins + b - 1];
                    phase += mul::<false>(down_bin.output, short_vertical_twist);

                    if b as i32 >= lvs {
                        let long_down_input = self.fractional_c_at(
                            max_channel,
                            map_point.input_bin - lvs as f32 * bin_time_factor,
                            |b| b.input,
                        );
                        let long_vertical_twist = mul::<true>(prediction.input, long_down_input);

                        let long_down_bin = self.channel_bands[bins + b - lvs as usize];
                        phase += mul::<false>(long_down_bin.output, long_vertical_twist);
                    }
                }
                // Downwards vertical steps
                if b + 1 < bands {
                    let up_prediction = self.channel_predictions[max_channel * bands + b + 1];
                    let up_map_point = self.output_map[b + 1];

                    let bin_time_factor =
                        if random_time_factor { self.random_engine.uniform(dist_a, dist_b) } else { time_factor };
                    let down_input = self.fractional_c_at(max_channel, up_map_point.input_bin - bin_time_factor, |b| b.input);
                    let short_vertical_twist = mul::<true>(up_prediction.input, down_input);

                    let up_bin = self.channel_bands[bins + b + 1];
                    phase += mul::<true>(up_bin.output, short_vertical_twist);

                    if (b as i32) < bands as i32 - lvs {
                        let long_up_prediction = self.channel_predictions[max_channel * bands + b + lvs as usize];
                        let long_up_map_point = self.output_map[b + lvs as usize];

                        let long_down_input = self.fractional_c_at(
                            max_channel,
                            long_up_map_point.input_bin - lvs as f32 * bin_time_factor,
                            |b| b.input,
                        );
                        let long_vertical_twist = mul::<true>(long_up_prediction.input, long_down_input);

                        let long_up_bin = self.channel_bands[bins + b + lvs as usize];
                        phase += mul::<true>(long_up_bin.output, long_vertical_twist);
                    }
                }

                let output = prediction.make_output(phase);
                self.channel_bands[bins + b].output = output;

                // All other bins are locked in phase
                for c in 0..channels {
                    if c != max_channel {
                        let channel_prediction = self.channel_predictions[c * bands + b];
                        let channel_twist = mul::<true>(channel_prediction.input, prediction.input);
                        let channel_phase = mul::<false>(output, channel_twist);
                        self.channel_bands[c * bands + b].output = channel_prediction.make_output(channel_phase);
                    }
                }
            }
        }

        if new_spectrum {
            for bin in &mut self.channel_bands {
                bin.prev_input = bin.input;
            }
        }
    }

    /// smoothEnergy: the energy across all channels, then smoothed down and
    /// up (its three steps).
    fn smooth_energy(&mut self, smoothing_bins: f32) {
        let bands = self.bands;
        let smoothing_slew = 1.0 / (1.0 + smoothing_bins * 0.5);

        self.energy.fill(0.0);
        for c in 0..self.channels {
            for b in 0..bands {
                let bin = &mut self.channel_bands[c * bands + b];
                let e = norm(bin.input);
                bin.input_energy = e; // Used for interpolating prediction energy
                self.energy[b] += e;
            }
        }
        self.smoothed_energy.copy_from_slice(&self.energy);
        self.smooth_energy_state = 0.0;

        // The two other steps are repeated smoothing passes, down and up
        for _ in 0..2 {
            let mut e = self.smooth_energy_state;
            for b in (0..bands).rev() {
                e += (self.smoothed_energy[b] - e) * smoothing_slew;
                self.smoothed_energy[b] = e;
            }
            for b in 0..bands {
                e += (self.smoothed_energy[b] - e) * smoothing_slew;
                self.smoothed_energy[b] = e;
            }
            self.smooth_energy_state = e;
        }
    }

    /// mapFreq, with no custom map.
    fn map_freq(&self, freq: f32) -> f32 {
        if freq > self.freq_tonality_limit {
            return freq + (self.freq_multiplier - 1.0) * self.freq_tonality_limit;
        }
        freq * self.freq_multiplier
    }

    /// findPeaks: spectral peaks, using energy across all channels.
    fn find_peaks(&mut self) {
        self.peaks.clear();
        let bands = self.bands;

        let mut start = 0;
        while start < bands {
            if self.energy[start] > self.smoothed_energy[start] {
                let mut end = start;
                let mut band_sum = 0.0f32;
                let mut energy_sum = 0.0f32;
                while end < bands && self.energy[end] > self.smoothed_energy[end] {
                    band_sum += end as f32 * self.energy[end];
                    energy_sum += self.energy[end];
                    end += 1;
                }
                let avg_band = band_sum / energy_sum;
                let avg_freq = self.stft.bin_to_freq(avg_band);
                let output = self.stft.freq_to_bin(self.map_freq(avg_freq));
                self.peaks.push(Peak { input: avg_band, output });

                start = end;
            }
            start += 1;
        }
    }

    fn update_output_map(&mut self) {
        let bands = self.bands as i32;
        if self.peaks.is_empty() {
            for (b, point) in self.output_map.iter_mut().enumerate() {
                *point = PitchMapPoint { input_bin: b as f32, freq_grad: 1.0 };
            }
            return;
        }
        let bottom_offset = self.peaks[0].input - self.peaks[0].output;
        for b in 0..bands.min(self.peaks[0].output.ceil() as i32) {
            self.output_map[b as usize] = PitchMapPoint { input_bin: b as f32 + bottom_offset, freq_grad: 1.0 };
        }
        // Interpolate between points
        for p in 1..self.peaks.len() {
            let (prev, next) = (self.peaks[p - 1], self.peaks[p]);
            let range_scale = 1.0 / (next.output - prev.output);
            let out_offset = prev.input - prev.output;
            let out_scale = next.input - next.output - prev.input + prev.output;
            let grad_scale = out_scale * range_scale;
            let start_bin = 0.max(prev.output.ceil() as i32);
            let end_bin = bands.min(next.output.ceil() as i32);
            for b in start_bin..end_bin {
                let r = (b as f32 - prev.output) * range_scale;
                let h = r * r * (3.0 - 2.0 * r);
                let out_b = b as f32 + out_offset + h * out_scale;

                let grad_h = 6.0 * r * (1.0 - r);
                let grad_b = 1.0 + grad_h * grad_scale;

                self.output_map[b as usize] = PitchMapPoint { input_bin: out_b, freq_grad: grad_b };
            }
        }
        let last = self.peaks[self.peaks.len() - 1];
        let top_offset = last.input - last.output;
        for b in 0.max(last.output as i32)..bands {
            self.output_map[b as usize] = PitchMapPoint { input_bin: b as f32 + top_offset, freq_grad: 1.0 };
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// libc++'s minstd_rand from seed 1: 48271, then 182605794, ...
    #[test]
    fn minstd_rand_sequence() {
        let mut r = MinstdRand::new(1);
        assert_eq!(r.next(), 48_271);
        assert_eq!(r.next(), 182_605_794);
        assert_eq!(MinstdRand::new(0).x, 1);
    }

    /// uniform_real_distribution<float>(4 - 1323, 1323) on
    /// std::default_random_engine(1), as a libc++ build prints them: the
    /// first block's spread. (--check-rust-ports cannot see these: the
    /// spectra they would twist are silent then.)
    #[test]
    fn uniform_matches_libcxx() {
        let mut r = MinstdRand::new(1);
        let expected = [0xc4a4_de1a_u32, 0xc488_cb04, 0x4386_e308, 0x4481_9462, 0x449a_cad8, 0xc44c_75bc];
        for e in expected {
            assert_eq!(r.uniform(4.0 - 1323.0, 1323.0).to_bits(), e);
        }
    }

    /// A sine moved up an octave comes out an octave up, at about its level.
    #[test]
    fn shifts_a_sine_up_an_octave() {
        let rate = 48_000.0;
        let mut stretch = Stretch::new(1);
        stretch.preset_default(2, rate);
        stretch.reset();
        stretch.set_transpose_semitones(12.0);

        let n = 48_000;
        let hz = 440.0f32;
        let input: Vec<f32> = (0..n).map(|i| (std::f32::consts::TAU * hz * i as f32 / rate).sin() * 0.5).collect();
        let (mut left, mut right) = (vec![0.0f32; n], vec![0.0f32; n]);
        for start in (0..n).step_by(512) {
            let end = (start + 512).min(n);
            let ins = [&input[start..end], &input[start..end]];
            let mut outs = [&mut left[start..end], &mut right[start..end]];
            stretch.process(&ins, &mut outs, end - start);
        }

        // Count zero crossings over the last half second: 880 Hz has 880.
        let tail = &left[n / 2..];
        let crossings = tail.windows(2).filter(|w| (w[0] < 0.0) != (w[1] < 0.0)).count();
        assert!((860..=900).contains(&crossings), "{crossings}");
        let peak = tail.iter().fold(0.0f32, |m, v| m.max(v.abs()));
        assert!(peak > 0.3 && peak < 0.8, "{peak}");
    }
}
