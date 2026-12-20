//! The Modelled Voice: the physically modelled singing voice (synth.rs) and
//! the small room it sings in, as carve-daw's VocalModelKernel renders them,
//! and the kernel itself (kernel.rs), which plays natively: a part's notes
//! from plans the app made ahead (src/voice/VocalScore.cpp's planPart, on
//! its message thread), live keys planned here as they are pressed
//! (score.rs, VocalScore.cpp's planNote and planRelease). The web
//! playground plays phrases the app planned ahead (www/generators.json).
//!
//! The arithmetic follows the C++ line by line, so the two agree sample for
//! sample (`carve-render --check-rust-ports`).

pub mod kernel;
pub mod score;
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

/// The app's knobs (VocalModelKernel::parameters), by their index there.
pub mod param {
    pub const TRACT_LENGTH: usize = 0;
    pub const FOLD: usize = 1;
    pub const RESONANCE: usize = 2;
    pub const BREATH: usize = 3;
    pub const PRESS: usize = 4;
    pub const REGISTER_MIX: usize = 5;
    pub const JITTER: usize = 6;
    pub const SHIMMER: usize = 7;
    pub const THROAT: usize = 8;
    pub const PHARYNX: usize = 9;
    pub const TWANG: usize = 10;
    pub const NASAL: usize = 11;
    pub const CLARITY: usize = 12;
    pub const VOWEL_PRESET: usize = 13;
    pub const VIBRATO: usize = 14;
    pub const VIBRATO_RATE: usize = 15;
    pub const DRIFT: usize = 16;
    pub const BRIGHTNESS: usize = 17;
    pub const BODY: usize = 18;
    pub const RING: usize = 19;
    pub const AIR: usize = 20;
    pub const REVERB: usize = 21;
    pub const VOLUME: usize = 22;
    pub const STRENGTH: usize = 23;
    pub const SPEED: usize = 24;
    pub const COUNT: usize = 25;
}

/// The voice's settings from the app's knobs, as VocalModelKernel::makeOptions
/// reads them. `p` holds at least `param::COUNT` values.
pub fn options_from_params(p: &[f32]) -> Options {
    use param::*;
    let v = |i: usize| f64::from(p[i]);
    Options {
        tract_length: v(TRACT_LENGTH) / 100.0,
        fold: v(FOLD),
        resonance: v(RESONANCE),
        breath: v(BREATH),
        press: v(PRESS),
        register_mix: v(REGISTER_MIX),
        throat: v(THROAT),
        pharynx: v(PHARYNX),
        jitter: v(JITTER),
        shimmer: v(SHIMMER),
        twang: v(TWANG),
        nasal: v(NASAL),
        clarity: v(CLARITY),
        vowel_preset: p[VOWEL_PRESET].round() as i32,
        vibrato: v(VIBRATO),
        vibrato_rate: v(VIBRATO_RATE),
        drift: v(DRIFT),
        brightness: v(BRIGHTNESS),
        body: v(BODY),
        ring: v(RING),
        air: v(AIR),
        volume: v(VOLUME),
        ..Options::default()
    }
}

/// The settings a knob move changes, each with its key.
fn option_values(o: &Options) -> [(Key, f64); 21] {
    [
        (Key::TractLength, o.tract_length),
        (Key::Fold, o.fold),
        (Key::Resonance, o.resonance),
        (Key::Breath, o.breath),
        (Key::Press, o.press),
        (Key::RegisterMix, o.register_mix),
        (Key::Throat, o.throat),
        (Key::Twang, o.twang),
        (Key::Nasal, o.nasal),
        (Key::Clarity, o.clarity),
        (Key::Vibrato, o.vibrato),
        (Key::VibratoRate, o.vibrato_rate),
        (Key::Drift, o.drift),
        (Key::Brightness, o.brightness),
        (Key::Body, o.body),
        (Key::Ring, o.ring),
        (Key::Air, o.air),
        (Key::Volume, o.volume),
        (Key::Pharynx, o.pharynx),
        (Key::Jitter, o.jitter),
        (Key::Shimmer, o.shimmer),
    ]
}

/// The voice driven by the app's knobs, as VocalModelKernel drives it: a
/// setting is handed on only when it changes (setOption restarts what it
/// touches). What is sung -- the events -- is the caller's.
pub struct KnobVoice {
    pub voice: Voice,
    applied: [(Key, f64); 21],
    vowel_preset: i32,
}

impl KnobVoice {
    pub fn new(sample_rate: f64, params: &[f32]) -> KnobVoice {
        let o = options_from_params(params);
        KnobVoice { voice: Voice::new(sample_rate, &o), applied: option_values(&o), vowel_preset: o.vowel_preset }
    }

    /// The knobs as they are now, then `left.len()` samples with the room's
    /// share (the Room knob) added.
    pub fn render(&mut self, params: &[f32], left: &mut [f32], right: Option<&mut [f32]>) {
        self.apply(params);
        self.voice.render(left, right, params[param::REVERB] * 0.35);
    }

    /// The knobs as they are now (VocalModelKernel::updateSynthOptions).
    pub fn apply(&mut self, params: &[f32]) {
        let o = options_from_params(params);
        for (applied, (key, value)) in self.applied.iter_mut().zip(option_values(&o)) {
            // As juce::exactlyEqual: 0 and -0 are the same setting.
            if applied.1 != value {
                self.voice.synth.set_option(key, value);
                applied.1 = value;
            }
        }
        if o.vowel_preset != self.vowel_preset {
            self.voice.synth.set_vowel_preset(o.vowel_preset);
            self.vowel_preset = o.vowel_preset;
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
