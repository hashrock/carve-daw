//! The Pitch Shifter: src/kernels/pitchshifter/PitchShifter.cpp, ported
//! line for line, with the Signalsmith Stretch phase vocoder it wraps
//! (`stretch`) and the parts of Signalsmith Linear that one uses (`stft`,
//! `fft`), so the app and the web page play the same arithmetic as the C++.
//!
//! It moves a sound up or down by semitones without changing how long it
//! lasts. It works in overlapping blocks of 120 ms every 30 ms, so it is
//! late by a block (0.12 s) whatever the shift; that latency is reported.
//!
//! `stretch`, `stft` and `fft` are translations of Signalsmith Stretch and
//! Signalsmith Linear, under their licence:
//!
//! > MIT License
//! >
//! > Copyright (c) 2022 Geraint Luff / Signalsmith Audio Ltd.
//! > Copyright (c) 2025 Signalsmith Audio (Signalsmith Linear)
//! >
//! > Permission is hereby granted, free of charge, to any person obtaining a
//! > copy of this software and associated documentation files (the
//! > "Software"), to deal in the Software without restriction, including
//! > without limitation the rights to use, copy, modify, merge, publish,
//! > distribute, sublicense, and/or sell copies of the Software, and to
//! > permit persons to whom the Software is furnished to do so, subject to
//! > the following conditions:
//! >
//! > The above copyright notice and this permission notice shall be included
//! > in all copies or substantial portions of the Software.
//! >
//! > THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
//! > OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
//! > MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
//! > IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
//! > CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
//! > TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
//! > SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

mod fft;
mod stft;
mod stretch;

use super::KernelEffect;
use stretch::Stretch;

pub const NUM_PARAMS: usize = 1;
const SEMITONES: usize = 0;

/// The stretcher is always stereo.
const MAX_CHANNELS: usize = 2;

/// The seed for the noise the stretcher uses when asked to stretch time a
/// long way (only the first block after a reset). Fixed, so two renders of a
/// song are the same.
const RANDOM_SEED: u64 = 1;

pub struct PitchShifter {
    stretch: Box<Stretch>,
    /// process() reads its input after it has started writing its output,
    /// so it cannot work in place: the block is copied here first.
    input: [Vec<f32>; MAX_CHANNELS],
    /// Where the right side of a mono buffer's output goes: nowhere.
    sink: Vec<f32>,
    latency: f64,
}

impl Default for PitchShifter {
    fn default() -> Self {
        PitchShifter {
            stretch: Box::new(Stretch::new(RANDOM_SEED)),
            input: [Vec::new(), Vec::new()],
            sink: Vec::new(),
            latency: 0.0,
        }
    }
}

impl KernelEffect for PitchShifter {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        // Every allocation the stretcher makes happens in here.
        self.stretch.preset_default(MAX_CHANNELS, sample_rate as f32);
        self.stretch.reset();
        let capacity = max_block.max(1);
        for channel in &mut self.input {
            *channel = vec![0.0; capacity];
        }
        self.sink = vec![0.0; capacity];

        self.latency = f64::from(self.stretch.input_latency() + self.stretch.output_latency());
    }

    fn process(&mut self, channels: &mut [&mut [f32]], p: &[f32]) {
        let num_channels = channels.len().min(MAX_CHANNELS);
        let capacity = self.input[0].len();
        if num_channels == 0 || capacity == 0 {
            return;
        }
        let num_samples = channels[0].len();

        // Not bypassed at zero: the latency has to stay what was reported,
        // and the stretcher at a factor of one is a plain delay near enough.
        self.stretch.set_transpose_semitones(p[SEMITONES]);

        let mut start = 0;
        while start < num_samples {
            let n = capacity.min(num_samples - start);

            // A mono buffer feeds both sides.
            for channel in 0..MAX_CHANNELS {
                let source = channel.min(num_channels - 1);
                self.input[channel][..n].copy_from_slice(&channels[source][start..start + n]);
            }
            let inputs = [&self.input[0][..n], &self.input[1][..n]];

            if num_channels > 1 {
                let (left, rest) = channels.split_at_mut(1);
                let mut outputs = [&mut left[0][start..start + n], &mut rest[0][start..start + n]];
                self.stretch.process(&inputs, &mut outputs, n);
            } else {
                // ...and has nowhere for the right side to go.
                let mut outputs = [&mut channels[0][start..start + n], &mut self.sink[..n]];
                self.stretch.process(&inputs, &mut outputs, n);
            }
            start += n;
        }

        for channel in channels.iter_mut().skip(MAX_CHANNELS) {
            channel.fill(0.0);
        }
    }

    fn latency_samples(&self) -> f64 {
        self.latency
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Latency is a block and a bit, the same for a mono buffer, and a shift
    /// of nothing passes a sine through, late by that latency.
    #[test]
    fn zero_shift_is_a_delay() {
        let mut fx = PitchShifter::default();
        fx.prepare(44_100.0, 256);
        let latency = fx.latency_samples() as usize;
        assert!(latency > 5000 && latency < 8000, "{latency}");

        let n = 44_100;
        let input: Vec<f32> = (0..n).map(|i| (i as f32 * 0.05).sin() * 0.5).collect();
        let mut buffer = input.clone();
        for block in buffer.chunks_mut(256) {
            fx.process(&mut [block], &[0.0]);
        }
        let worst = (latency + 2000..n).map(|i| (buffer[i] - input[i - latency]).abs()).fold(0.0f32, f32::max);
        assert!(worst < 0.02, "{worst}");
    }
}
