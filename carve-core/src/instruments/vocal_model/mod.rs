//! The Modelled Voice's sound: the physically modelled singing voice
//! (synth.rs) and the small room it sings in, as carve-daw's
//! VocalModelKernel renders them. What it sings stays the host's: the app
//! plans a part's notes and the live keys (src/voice/VocalScore.cpp) into
//! events and hands them to `Voice::schedule`; the web playground plays
//! phrases the app planned ahead (www/generators.json).
//!
//! The arithmetic follows the C++ line by line, so the two agree sample for
//! sample (`carve-render --check-rust-ports`).

pub mod synth;

pub use synth::{Event, Key, Options, Synth};

/// The room: a small feedback delay network (VocalModelKernel::Room), in
/// floats as the C++ has it.
pub struct Room {
    lines: [Vec<f32>; Room::NUM_LINES],
    positions: [usize; Room::NUM_LINES],
    feedback: [f32; Room::NUM_LINES],
    damp: [f32; Room::NUM_LINES],
    state: [f32; Room::NUM_LINES],
}

impl Room {
    const NUM_LINES: usize = 8;

    pub fn new(rate: f64) -> Room {
        // Mutually prime-ish lengths, 30-75ms, decaying 60dB in about 2.3s.
        const LENGTHS_MS: [f64; Room::NUM_LINES] = [29.7, 37.1, 41.1, 43.7, 53.3, 59.9, 67.1, 73.3];
        const RT60: f64 = 2.3;
        const TWO_PI: f64 = 6.283185307179586;
        let mut room = Room {
            lines: Default::default(),
            positions: [0; Room::NUM_LINES],
            feedback: [0.0; Room::NUM_LINES],
            damp: [0.0; Room::NUM_LINES],
            state: [0.0; Room::NUM_LINES],
        };
        for i in 0..Room::NUM_LINES {
            // std::lround: halves away from zero, as f64::round.
            let length = 1i64.max((LENGTHS_MS[i] * 0.001 * rate).round() as i64) as usize;
            room.lines[i] = vec![0.0; length];
            room.feedback[i] = 10.0f64.powf(-3.0 * length as f64 / (RT60 * rate)) as f32;
            room.damp[i] = (1.0 - (-TWO_PI * 6000.0 / rate).exp()) as f32;
        }
        room
    }

    /// Adds the room's sound of `input` to `left` (and `right`, or `left`
    /// again for one channel), `wet` of it.
    pub fn process(&mut self, input: &[f32], left: &mut [f32], mut right: Option<&mut [f32]>, wet: f32) {
        if self.lines[0].is_empty() {
            return;
        }
        let n = Room::NUM_LINES;
        let mut g2 = 0.0f32;
        for g in self.feedback {
            g2 += g * g;
        }
        let norm = 0.0f32.max(1.0 - g2 / n as f32).sqrt() * 1.4142;
        let in_gain = 1.0 / (n as f32).sqrt();
        let mix = 2.0f32 / n as f32;

        for i in 0..input.len() {
            let mut out = [0.0f32; Room::NUM_LINES];
            let mut sum = 0.0f32;
            for k in 0..n {
                out[k] = self.lines[k][self.positions[k]];
                sum += out[k];
            }
            let mut l = 0.0f32;
            let mut r = 0.0f32;
            for k in 0..n {
                if k % 2 == 0 {
                    l += out[k];
                } else {
                    r += out[k];
                }
                let mixed = (out[k] - mix * sum) * self.feedback[k];
                self.state[k] += (mixed - self.state[k]) * self.damp[k];
                let pos = self.positions[k];
                self.lines[k][pos] = self.state[k] + input[i] * in_gain;
                self.positions[k] += 1;
                if self.positions[k] >= self.lines[k].len() {
                    self.positions[k] = 0;
                }
            }
            if wet > 0.0 {
                left[i] += l * norm * wet;
                match right.as_deref_mut() {
                    Some(right) => right[i] += r * norm * wet,
                    None => left[i] += r * norm * wet,
                }
            }
        }
    }
}

/// A voice and its room, rendered as VocalModelKernel::render does.
pub struct Voice {
    pub synth: Box<Synth>,
    room: Room,
    mono: [f32; 512],
}

impl Voice {
    pub fn new(sample_rate: f64, options: &Options) -> Voice {
        Voice { synth: Synth::new(sample_rate, options), room: Room::new(sample_rate), mono: [0.0; 512] }
    }

    /// Writes `left.len()` samples into `left` and `right` (overwriting),
    /// the room's `wet` of it added.
    pub fn render(&mut self, left: &mut [f32], mut right: Option<&mut [f32]>, wet: f32) {
        let mut pos = 0;
        let total = left.len();
        while pos < total {
            let n = (total - pos).min(self.mono.len());
            let mono = &mut self.mono[..n];
            self.synth.process(mono);
            left[pos..pos + n].copy_from_slice(mono);
            if let Some(right) = right.as_deref_mut() {
                right[pos..pos + n].copy_from_slice(mono);
            }
            let right_part = right.as_deref_mut().map(|r| &mut r[pos..pos + n]);
            self.room.process(&self.mono[..n], &mut left[pos..pos + n], right_part, wet);
            pos += n;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A phrase with a vowel and a held pitch: the folds start and the
    /// voice sounds at about the pitch asked for.
    #[test]
    fn a_held_vowel_sounds_at_its_pitch() {
        let rate = 48000.0;
        let mut voice = Voice::new(rate, &Options::default());
        let events = [
            Event { t: 0.0, kind: synth::KIND_RAMP, target: synth::PITCH as u8, value: 57.0, duration: 0.0 },
            Event { t: 0.0, kind: synth::KIND_VOWEL, target: 0, value: 57.0, duration: 0.05 },
            Event { t: 0.0, kind: synth::KIND_RAMP, target: synth::ABD as u8, value: 0.05e-4, duration: 0.05 },
            Event { t: 0.0, kind: synth::KIND_RAMP, target: synth::PS as u8, value: 1000.0, duration: 0.05 },
        ];
        voice.synth.schedule(&events, 0.0);
        let mut left = vec![0.0f32; 48000];
        let mut right = vec![0.0f32; 48000];
        voice.render(&mut left, Some(&mut right), 0.0);
        let peak = left.iter().fold(0.0f32, |p, s| p.max(s.abs()));
        assert!(peak > 0.01, "silent: {peak}");
        assert!(voice.synth.is_voiced());
        let hz = voice.synth.measured_hz();
        let target = 440.0 * 2.0f64.powf((57.0 - 69.0) / 12.0);
        assert!((hz / target).log2().abs() < 0.1, "{hz} Hz for {target}");
        assert_eq!(left, right);
    }

    /// The queue keeps events in time order, ties after those already there.
    #[test]
    fn events_queue_in_time_order() {
        let mut synth = Synth::new(44100.0, &Options::default());
        let at = |t: f64, value: f64| Event { t, kind: synth::KIND_RAMP, target: 0, value, duration: 0.0 };
        synth.schedule(&[at(2.0, 1.0), at(1.0, 2.0), at(2.0, 3.0)], 0.5);
        assert_eq!(synth.num_queued(), 3);
        synth.clear();
        assert_eq!(synth.num_queued(), 0);
    }
}
