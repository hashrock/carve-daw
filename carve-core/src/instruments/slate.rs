//! Slate, carve-daw's subtractive synth (src/kernels/slate/Slate.cpp), ported
//! line for line: four polyBLEP oscillators with unison, Zavalishin's
//! state-variable filter with its own envelope, an amp envelope, one LFO,
//! and mono / legato / poly voicing.
//!
//! It is played as a ported kernel (effects::PORTS, through ffi_effects and
//! carve-daw's kernels::RustPort), not through `instruments::create`: the
//! app keeps Slate's parameter table, and hands the notes over as MIDI in
//! `Context::midi`. The arithmetic is the C++'s, in the same order and the
//! same precision, so `carve-render --check-rust-ports` finds the two equal
//! to the bit (the C++ is compiled without fused multiply-add).

use crate::effects::{Context, KernelEffect, MidiMessage, jlimit, jmax, jmin, round_to_int};
use crate::libm::sin_cos_f32;

pub const NUM_OSCILLATORS: usize = 4;
pub const MAX_UNISON: usize = 8;
pub const MAX_VOICES: usize = 32;

// Per oscillator, in this order, from `oscillator(i, p)`.
pub const WAVE_SHAPE: usize = 0;
pub const TUNE: usize = 1;
pub const FINE_TUNE: usize = 2;
pub const LEVEL: usize = 3;
pub const PULSE_WIDTH: usize = 4;
pub const UNISON: usize = 5;
pub const DETUNE: usize = 6;
pub const SPREAD: usize = 7;
pub const PAN: usize = 8;
const NUM_OSC_PARAMS: usize = 9;

pub const fn oscillator(index: usize, p: usize) -> usize {
    index * NUM_OSC_PARAMS + p
}

// The rest of the table, in Slate::Parameter's order.
pub const AMP_ATTACK: usize = NUM_OSCILLATORS * NUM_OSC_PARAMS;
pub const AMP_DECAY: usize = AMP_ATTACK + 1;
pub const AMP_SUSTAIN: usize = AMP_ATTACK + 2;
pub const AMP_RELEASE: usize = AMP_ATTACK + 3;
pub const AMP_VELOCITY: usize = AMP_ATTACK + 4;
pub const AMP_ANALOG: usize = AMP_ATTACK + 5;
pub const FILTER_TYPE: usize = AMP_ATTACK + 6;
pub const FILTER_SLOPE: usize = AMP_ATTACK + 7;
pub const FILTER_FREQ: usize = AMP_ATTACK + 8;
pub const FILTER_RESONANCE: usize = AMP_ATTACK + 9;
pub const FILTER_AMOUNT: usize = AMP_ATTACK + 10;
pub const FILTER_KEY: usize = AMP_ATTACK + 11;
pub const FILTER_VELOCITY: usize = AMP_ATTACK + 12;
pub const FILTER_ATTACK: usize = AMP_ATTACK + 13;
pub const FILTER_DECAY: usize = AMP_ATTACK + 14;
pub const FILTER_SUSTAIN: usize = AMP_ATTACK + 15;
pub const FILTER_RELEASE: usize = AMP_ATTACK + 16;
pub const VOICE_MODE: usize = AMP_ATTACK + 17;
pub const POLY_VOICES: usize = AMP_ATTACK + 18;
pub const GLIDE: usize = AMP_ATTACK + 19;
pub const MASTER_LEVEL: usize = AMP_ATTACK + 20;
pub const LFO_WAVE_SHAPE: usize = AMP_ATTACK + 21;
pub const LFO_SYNC: usize = AMP_ATTACK + 22;
pub const LFO_RATE: usize = AMP_ATTACK + 23;
pub const LFO_DEPTH: usize = AMP_ATTACK + 24;
pub const LFO_BEAT: usize = AMP_ATTACK + 25;
pub const LFO_DESTINATION: usize = AMP_ATTACK + 26;
pub const NUM_PARAMS: usize = AMP_ATTACK + 27;

// The values behind the choice parameters, as 4OSC stored them.
const WAVE_OFF: i32 = 0;
const WAVE_SINE: i32 = 1;
const WAVE_SQUARE: i32 = 2;
const WAVE_SAW: i32 = 3;
const WAVE_TRIANGLE: i32 = 4;
const WAVE_NOISE: i32 = 5;

const FILTER_OFF: i32 = 0;
const LOW_PASS: i32 = 1;
const HIGH_PASS: i32 = 2;
const BAND_PASS: i32 = 3;

const LEGATO: i32 = 1;
const POLY: i32 = 2;

const LFO_SINE: i32 = 1;
const LFO_TRIANGLE: i32 = 2;
const LFO_SAW_UP: i32 = 3;
const LFO_SAW_DOWN: i32 = 4;
const LFO_SQUARE: i32 = 5;
const LFO_RANDOM: i32 = 6;

const TO_PITCH: i32 = 1;
const TO_FILTER: i32 = 2;
const TO_WIDTH: i32 = 3;

const TWO_PI: f32 = std::f32::consts::TAU;
const PI: f32 = std::f32::consts::PI;
const SQRT2: f32 = std::f32::consts::SQRT_2;

// Slate.cpp's constants; why each is what it is is said there.
const OUTPUT_TRIM: f32 = 0.6;
const ENVELOPE_SEMITONES: f32 = 72.0;
const LFO_PITCH_SEMITONES: f32 = 0.5;
const LFO_FILTER_SEMITONES: f32 = 33.77;
const LFO_WIDTH: f32 = 0.343;
const BEND_RANGE: f32 = 2.0;
const OVERSHOOT: f32 = 1.3;

/// Pitches, cutoffs and the LFO move every this many samples, on a grid
/// counted from the start, as in the C++.
const CHUNK: usize = 16;

fn unison_position(index: usize, count: usize) -> f32 {
    if count <= 1 { 0.0 } else { 2.0 * index as f32 / (count - 1) as f32 - 1.0 }
}

fn start_phase(oscillator: usize, index: usize) -> f64 {
    let x = index as f64 * 0.618_033_988_749_894_9 + oscillator as f64 * 0.1376;
    x - x.floor()
}

fn note_to_hz(note: f32) -> f32 {
    440.0 * ((note - 69.0) * (1.0 / 12.0)).exp2()
}

/// kernels::dbToGain, below -99.5 dB silence.
fn db_to_level(db: f32) -> f32 {
    if db <= -99.5 { 0.0 } else { 10.0f32.powf(db * (1.0 / 20.0)) }
}

/// The correction a polyBLEP adds around a step of 2 at phase 0.
fn blep(mut t: f32, dt: f32) -> f32 {
    if t < dt {
        t /= dt;
        return t + t - t * t - 1.0;
    }
    if t > 1.0 - dt {
        t = (t - 1.0) / dt;
        return t * t + t + t + 1.0;
    }
    0.0
}

fn next_noise(state: &mut u32) -> f32 {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    *state as f32 * (2.0f32 / 4_294_967_295.0) - 1.0
}

fn oscillate(wave: i32, phase: f32, dt: f32, width: f32, noise: &mut u32) -> f32 {
    match wave {
        WAVE_SINE => (TWO_PI * phase).sin(),
        WAVE_SQUARE => {
            let mut shifted = phase - width;
            if shifted < 0.0 {
                shifted += 1.0;
            }
            (if phase < width { 1.0 } else { -1.0 }) + blep(phase, dt) - blep(shifted, dt) - (2.0 * width - 1.0)
        }
        WAVE_SAW => 2.0 * phase - 1.0 - blep(phase, dt),
        WAVE_TRIANGLE => 1.0 - 4.0 * (phase - 0.5).abs(),
        WAVE_NOISE => next_noise(noise),
        _ => 0.0,
    }
}

fn round_f32(v: f32) -> i32 {
    round_to_int(f64::from(v))
}

#[derive(Clone, Copy, PartialEq, Eq, Default)]
enum Stage {
    #[default]
    Idle,
    Attack,
    Decay,
    Sustain,
    Release,
}

#[derive(Clone, Copy, Default)]
struct Envelope {
    stage: Stage,
    level: f32,
    /// The level a linear release falls from.
    release_from: f32,
}

impl Envelope {
    fn start(&mut self) {
        self.stage = Stage::Attack;
    }

    fn stop(&mut self) {
        if self.stage != Stage::Idle {
            self.stage = Stage::Release;
            self.release_from = self.level;
        }
    }

    fn is_on(&self) -> bool {
        self.stage != Stage::Idle
    }
}

/// One time's worth of envelope arithmetic, worked out once a chunk.
#[derive(Clone, Copy)]
struct EnvelopeRates {
    attack_coeff: f32,
    attack_step: f32,
    decay_coeff: f32,
    decay_step: f32,
    release_coeff: f32,
    release_step: f32,
    sustain: f32,
    analog: bool,
}

#[derive(Clone, Copy, Default)]
struct Filter {
    /// [stage][channel]
    ic1: [[f32; 2]; 2],
    ic2: [[f32; 2]; 2],
}

#[derive(Clone, Copy)]
struct Voice {
    active: bool,
    note: i32,
    velocity: f32,
    age: u32,
    held: bool,
    sustained: bool,
    /// Let go by an all-notes-off: a quick release, whatever the knob says.
    cut: bool,

    pitch: f32,
    target_pitch: f32,

    phase: [[f64; MAX_UNISON]; NUM_OSCILLATORS],
    noise: u32,

    amp: Envelope,
    filter_env: Envelope,
    filter: Filter,

    increment: [[f32; MAX_UNISON]; NUM_OSCILLATORS],
    gain_left: [[f32; MAX_UNISON]; NUM_OSCILLATORS],
    gain_right: [[f32; MAX_UNISON]; NUM_OSCILLATORS],
    a1: f32,
    a2: f32,
    a3: f32,
    k: f32,
    stale: bool,
}

impl Default for Voice {
    fn default() -> Self {
        Voice {
            active: false,
            note: 60,
            velocity: 1.0,
            age: 0,
            held: false,
            sustained: false,
            cut: false,
            pitch: 60.0,
            target_pitch: 60.0,
            phase: [[0.0; MAX_UNISON]; NUM_OSCILLATORS],
            noise: 1,
            amp: Envelope::default(),
            filter_env: Envelope::default(),
            filter: Filter::default(),
            increment: [[0.0; MAX_UNISON]; NUM_OSCILLATORS],
            gain_left: [[0.0; MAX_UNISON]; NUM_OSCILLATORS],
            gain_right: [[0.0; MAX_UNISON]; NUM_OSCILLATORS],
            a1: 0.0,
            a2: 0.0,
            a3: 0.0,
            k: 2.0,
            stale: true,
        }
    }
}

pub struct Slate {
    chunk_position: usize,
    lfo_value: f32,

    sample_rate: f64,
    voices: Box<[Voice; MAX_VOICES]>,
    next_age: u32,

    /// Mono and legato: the keys held, last pressed last.
    held_notes: [i32; 32],
    num_held: usize,

    pedal_down: bool,
    bend_semitones: f32,

    lfo_phase: f64,
    /// The random wave's current step.
    lfo_held: f32,
    lfo_noise: u32,

    /// Smoothed towards masterLevel; negative until the first block.
    master_gain: f32,
}

impl Default for Slate {
    fn default() -> Self {
        // Phases run on from note to note; where they start is fixed, so a
        // render is the same every time.
        let mut voices = Box::new([Voice::default(); MAX_VOICES]);
        let mut seed: u32 = 0x9e37_79b9;
        for voice in voices.iter_mut() {
            for (o, phases) in voice.phase.iter_mut().enumerate() {
                for (u, p) in phases.iter_mut().enumerate() {
                    *p = start_phase(o, u);
                }
            }
            seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            voice.noise = seed | 1;
        }
        Slate {
            chunk_position: 0,
            lfo_value: 0.0,
            sample_rate: 44100.0,
            voices,
            next_age: 1,
            held_notes: [0; 32],
            num_held: 0,
            pedal_down: false,
            bend_semitones: 0.0,
            lfo_phase: 0.0,
            lfo_held: 0.0,
            lfo_noise: 0x2545_f491,
            master_gain: -1.0,
        }
    }
}

impl Slate {
    fn is_monophonic(p: &[f32]) -> bool {
        round_f32(p[VOICE_MODE]) != POLY
    }

    fn rates_for(&self, attack_seconds: f32, decay_seconds: f32, sustain_level: f32, release_seconds: f32, analog: bool) -> EnvelopeRates {
        let sr = self.sample_rate as f32;
        let samples = |s: f32| jmax(1.0f32, s * sr);
        let attack_rate = (OVERSHOOT / (OVERSHOOT - 1.0)).ln() / samples(attack_seconds);
        EnvelopeRates {
            analog,
            sustain: sustain_level,
            attack_coeff: (-attack_rate).exp(),
            decay_coeff: (-6.9 / samples(decay_seconds)).exp(),
            release_coeff: (-6.9 / samples(release_seconds)).exp(),
            attack_step: 1.0 / samples(attack_seconds),
            decay_step: (1.0 - sustain_level) / samples(decay_seconds),
            release_step: 1.0 / samples(release_seconds),
        }
    }

    fn step(e: &mut Envelope, r: &EnvelopeRates) -> f32 {
        match e.stage {
            Stage::Idle => return 0.0,
            Stage::Attack => {
                e.level = if r.analog { OVERSHOOT + (e.level - OVERSHOOT) * r.attack_coeff } else { e.level + r.attack_step };
                if e.level >= 1.0 {
                    e.level = 1.0;
                    e.stage = Stage::Decay;
                }
            }
            Stage::Decay => {
                if r.analog {
                    e.level = r.sustain + (e.level - r.sustain) * r.decay_coeff;
                    if e.level - r.sustain < 1.0e-4 {
                        e.stage = Stage::Sustain;
                    }
                } else {
                    e.level -= r.decay_step;
                    if e.level <= r.sustain {
                        e.level = r.sustain;
                        e.stage = Stage::Sustain;
                    }
                }
            }
            Stage::Sustain => e.level = r.sustain,
            Stage::Release => {
                e.level = if r.analog { e.level * r.release_coeff } else { e.level - r.release_step * e.release_from };
                if e.level <= 1.0e-4 {
                    e.level = 0.0;
                    e.stage = Stage::Idle;
                }
            }
        }
        e.level
    }

    fn start_voice(&mut self, index: usize, note: i32, velocity: f32, glide_from_current: bool, p: &[f32]) {
        let age = self.next_age;
        self.next_age = self.next_age.wrapping_add(1);
        let voice = &mut self.voices[index];
        let was_sounding = voice.active && voice.amp.is_on();

        voice.note = note;
        voice.velocity = velocity;
        voice.age = age;
        voice.held = true;
        voice.sustained = false;
        voice.cut = false;
        voice.target_pitch = note as f32;

        if !(glide_from_current && was_sounding && p[GLIDE] > 0.0) {
            voice.pitch = note as f32;
        }

        // From wherever the envelopes are: a stolen or retriggered voice
        // picks up where it was.
        voice.amp.start();
        voice.filter_env.start();
        voice.active = true;
        voice.stale = true;
    }

    fn note_on(&mut self, note: i32, velocity: f32, p: &[f32]) {
        if Self::is_monophonic(p) {
            if self.num_held == self.held_notes.len() {
                self.held_notes.copy_within(1.., 0);
                self.num_held -= 1;
            }
            self.held_notes[self.num_held] = note;
            self.num_held += 1;

            let voice = &mut self.voices[0];
            let overlapping = voice.active && voice.held;

            if overlapping && round_f32(p[VOICE_MODE]) == LEGATO {
                voice.note = note;
                voice.target_pitch = note as f32;
                if p[GLIDE] <= 0.0 {
                    voice.pitch = note as f32;
                }
                voice.stale = true;
                return;
            }

            self.start_voice(0, note, velocity, true, p);
            return;
        }

        // Poly: a free voice, else the quietest of those let go, else the oldest.
        let limit = jlimit(1, MAX_VOICES as i32, round_f32(p[POLY_VOICES]));
        let sounding = self.voices.iter().filter(|v| v.active).count() as i32;
        let mut chosen: Option<usize> = None;

        if sounding < limit {
            chosen = self.voices.iter().position(|v| !v.active);
        }

        if chosen.is_none() {
            for (i, v) in self.voices.iter().enumerate() {
                if v.active && !v.held && !v.sustained && chosen.is_none_or(|c| v.amp.level < self.voices[c].amp.level) {
                    chosen = Some(i);
                }
            }
            if chosen.is_none() {
                for (i, v) in self.voices.iter().enumerate() {
                    if v.active && chosen.is_none_or(|c| v.age < self.voices[c].age) {
                        chosen = Some(i);
                    }
                }
            }
        }

        if let Some(i) = chosen {
            self.start_voice(i, note, velocity, false, p);
        }
    }

    fn note_off(&mut self, note: i32, p: &[f32]) {
        if Self::is_monophonic(p) {
            if let Some(found) = self.held_notes[..self.num_held].iter().position(|&n| n == note) {
                self.held_notes.copy_within(found + 1..self.num_held, found);
                self.num_held -= 1;
            }

            let still_held = self.held_notes[..self.num_held].contains(&note);
            let voice = &self.voices[0];
            if !voice.active || voice.note != note || still_held {
                return;
            }

            if self.num_held > 0 {
                // Back to the key still held, as a monosynth does.
                let previous = self.held_notes[self.num_held - 1];
                if round_f32(p[VOICE_MODE]) == LEGATO {
                    let voice = &mut self.voices[0];
                    voice.note = previous;
                    voice.target_pitch = previous as f32;
                    if p[GLIDE] <= 0.0 {
                        voice.pitch = previous as f32;
                    }
                    voice.stale = true;
                } else {
                    let velocity = self.voices[0].velocity;
                    self.start_voice(0, previous, velocity, true, p);
                }
                return;
            }

            let pedal = self.pedal_down;
            let voice = &mut self.voices[0];
            voice.held = false;
            if pedal {
                voice.sustained = true;
            } else {
                voice.amp.stop();
                voice.filter_env.stop();
            }
            return;
        }

        // One note-off ends one note: the oldest still held on this key.
        let mut oldest: Option<usize> = None;
        for (i, v) in self.voices.iter().enumerate() {
            if v.active && v.held && v.note == note && oldest.is_none_or(|o| v.age < self.voices[o].age) {
                oldest = Some(i);
            }
        }

        if let Some(i) = oldest {
            let pedal = self.pedal_down;
            let voice = &mut self.voices[i];
            voice.held = false;
            if pedal {
                voice.sustained = true;
            } else {
                voice.amp.stop();
                voice.filter_env.stop();
            }
        }
    }

    fn release_all(&mut self, quickly: bool) {
        self.num_held = 0;
        self.pedal_down = false;
        for voice in self.voices.iter_mut().filter(|v| v.active) {
            voice.cut = voice.cut || quickly;
            voice.held = false;
            voice.sustained = false;
            voice.amp.stop();
            voice.filter_env.stop();
        }
    }

    /// One message, decoded as juce::MidiMessage's predicates decode it.
    fn handle(&mut self, m: &MidiMessage, p: &[f32]) {
        let [d0, d1, d2] = m.data;
        let kind = d0 & 0xf0;
        if kind == 0x90 && d2 != 0 {
            self.note_on(i32::from(d1), f32::from(d2) * (1.0f32 / 127.0), p);
        } else if kind == 0x80 || (kind == 0x90 && d2 == 0) {
            self.note_off(i32::from(d1), p);
        } else if kind == 0xe0 {
            let value = i32::from(d1) | (i32::from(d2) << 7);
            self.bend_semitones = (value - 8192) as f32 / 8192.0 * BEND_RANGE;
            for voice in self.voices.iter_mut() {
                voice.stale = true;
            }
        } else if kind == 0xb0 && d1 == 0x40 && d2 >= 64 {
            self.pedal_down = true;
        } else if kind == 0xb0 && d1 == 0x40 {
            self.pedal_down = false;
            for voice in self.voices.iter_mut().filter(|v| v.active && v.sustained) {
                voice.sustained = false;
                voice.amp.stop();
                voice.filter_env.stop();
            }
        } else if kind == 0xb0 && (d1 == 123 || d1 == 120) {
            self.release_all(d1 == 120);
        }
    }

    fn advance_lfo(&mut self, p: &[f32], bpm: f64, num_samples: usize) -> f32 {
        let shape = round_f32(p[LFO_WAVE_SHAPE]);
        let synced = p[LFO_SYNC] >= 0.5;
        let hz = if synced { bpm / 60.0 / jmax(0.0625, f64::from(p[LFO_BEAT])) } else { f64::from(p[LFO_RATE]) };

        let phase = self.lfo_phase as f32;
        let value = match shape {
            LFO_SINE => (TWO_PI * phase).sin(),
            LFO_TRIANGLE => 1.0 - 4.0 * (phase - 0.5).abs(),
            LFO_SAW_UP => 2.0 * phase - 1.0,
            LFO_SAW_DOWN => 1.0 - 2.0 * phase,
            LFO_SQUARE => {
                if phase < 0.5 {
                    1.0
                } else {
                    -1.0
                }
            }
            LFO_RANDOM => self.lfo_held,
            _ => 0.0,
        };

        self.lfo_phase += hz * num_samples as f64 / self.sample_rate;
        if self.lfo_phase >= 1.0 {
            self.lfo_phase -= self.lfo_phase.floor();
            self.lfo_held = next_noise(&mut self.lfo_noise);
        }

        value * p[LFO_DEPTH]
    }

    fn refresh(voice: &mut Voice, p: &[f32], lfo: f32, bend_semitones: f32, sample_rate: f64) {
        let target = round_f32(p[LFO_DESTINATION]);
        let pitch_mod = bend_semitones + if target == TO_PITCH { lfo * LFO_PITCH_SEMITONES } else { 0.0 };
        let sr = sample_rate as f32;

        for o in 0..NUM_OSCILLATORS {
            let count = jlimit(1, MAX_UNISON as i32, round_f32(p[oscillator(o, UNISON)])) as usize;
            let base = voice.pitch + p[oscillator(o, TUNE)].round() + p[oscillator(o, FINE_TUNE)] * 0.01 + pitch_mod;
            let detune_semis = p[oscillator(o, DETUNE)];
            let spread_amount = p[oscillator(o, SPREAD)] * 0.01;
            let centre = p[oscillator(o, PAN)];
            // The stack shares the oscillator's level: wider, not louder.
            let gain = db_to_level(p[oscillator(o, LEVEL)]) / count as f32;

            for u in 0..MAX_UNISON {
                if u >= count {
                    voice.increment[o][u] = 0.0;
                    voice.gain_left[o][u] = 0.0;
                    voice.gain_right[o][u] = 0.0;
                    continue;
                }

                let position = unison_position(u, count);
                voice.increment[o][u] = jmin(0.45f32, note_to_hz(base + detune_semis * position) / sr);

                // Equal power. The C++ compiler turns the cos and sin of
                // one angle into one sincos call: so does this.
                let panned = jlimit(-1.0f32, 1.0, centre + spread_amount * position);
                let angle = (panned + 1.0) * 0.25 * PI;
                let (sin, cos) = sin_cos_f32(angle);
                voice.gain_left[o][u] = gain * cos * SQRT2;
                voice.gain_right[o][u] = gain * sin * SQRT2;
            }
        }

        // The cutoff, as a note number: the knob, the envelope (scaled by
        // velocity as far as Velocity says), key tracking from middle C, the LFO.
        let velocity_share = p[FILTER_VELOCITY] * 0.01;
        let envelope_depth = p[FILTER_AMOUNT] * ENVELOPE_SEMITONES * (1.0 - velocity_share + velocity_share * voice.velocity);
        let cutoff_note = p[FILTER_FREQ]
            + envelope_depth * voice.filter_env.level
            + p[FILTER_KEY] * 0.01 * (voice.pitch - 60.0)
            + if target == TO_FILTER { lfo * LFO_FILTER_SEMITONES } else { 0.0 };
        let hz = jlimit(16.0f32, sr * 0.45, note_to_hz(cutoff_note));

        // Zavalishin's state-variable filter.
        let g = (PI * hz / sr).tan();
        voice.k = 2.0 - 1.96 * jlimit(0.0f32, 1.0, p[FILTER_RESONANCE] * 0.01);
        voice.a1 = 1.0 / (1.0 + g * (g + voice.k));
        voice.a2 = g * voice.a1;
        voice.a3 = g * voice.a2;
    }

    fn render(&mut self, left: &mut [f32], right: &mut [f32], p: &[f32], bpm: f64) {
        let num_samples = left.len();
        let analog = p[AMP_ANALOG] >= 0.5;
        let amp_rates = self.rates_for(p[AMP_ATTACK], p[AMP_DECAY], p[AMP_SUSTAIN] * 0.01, p[AMP_RELEASE], analog);
        let cut_rates = self.rates_for(p[AMP_ATTACK], p[AMP_DECAY], p[AMP_SUSTAIN] * 0.01, 0.005, analog);
        let filter_rates = self.rates_for(
            jmax(0.001f32, p[FILTER_ATTACK]),
            jmax(0.001f32, p[FILTER_DECAY]),
            p[FILTER_SUSTAIN] * 0.01,
            jmax(0.001f32, p[FILTER_RELEASE]),
            true,
        );

        let kind = round_f32(p[FILTER_TYPE]);
        let stages = if round_f32(p[FILTER_SLOPE]) >= 24 { 2 } else { 1 };
        let velocity_share = p[AMP_VELOCITY] * 0.01;
        let target = round_f32(p[LFO_DESTINATION]);

        // Glide: a one-pole slide whose time constant is the Glide setting.
        let glide_ms = p[GLIDE];
        let glide_coeff = if glide_ms > 0.0 { (-1.0 / (glide_ms * 0.001 * self.sample_rate as f32)).exp() } else { 0.0 };

        let mut waves = [0i32; NUM_OSCILLATORS];
        let mut widths = [0.0f32; NUM_OSCILLATORS];

        let mut done = 0;
        while done < num_samples {
            let n = jmin(CHUNK - self.chunk_position, num_samples - done);
            let chunk_starts = self.chunk_position == 0;

            if chunk_starts {
                self.lfo_value = self.advance_lfo(p, bpm, CHUNK);
            }

            for o in 0..NUM_OSCILLATORS {
                waves[o] = round_f32(p[oscillator(o, WAVE_SHAPE)]);
                widths[o] = jlimit(
                    0.01f32,
                    0.99,
                    p[oscillator(o, PULSE_WIDTH)] + if target == TO_WIDTH { self.lfo_value * LFO_WIDTH } else { 0.0 },
                );
            }

            let lfo_value = self.lfo_value;
            let bend = self.bend_semitones;
            let sample_rate = self.sample_rate;

            for voice in self.voices.iter_mut() {
                if !voice.active {
                    continue;
                }

                if chunk_starts {
                    voice.pitch = voice.target_pitch + (voice.pitch - voice.target_pitch) * glide_coeff.powf(CHUNK as f32);
                    voice.stale = true;
                }

                if voice.stale {
                    Self::refresh(voice, p, lfo_value, bend, sample_rate);
                    voice.stale = false;
                }

                let velocity_gain = 1.0 - velocity_share + velocity_share * voice.velocity;

                for s in 0..n {
                    let mut l = 0.0f32;
                    let mut r = 0.0f32;

                    for o in 0..NUM_OSCILLATORS {
                        if waves[o] == WAVE_OFF {
                            continue;
                        }

                        for u in 0..MAX_UNISON {
                            let dt = voice.increment[o][u];
                            if dt <= 0.0 {
                                break;
                            }

                            let phase = &mut voice.phase[o][u];
                            let x = oscillate(waves[o], *phase as f32, dt, widths[o], &mut voice.noise);
                            *phase += f64::from(dt);
                            if *phase >= 1.0 {
                                *phase -= 1.0;
                            }

                            l += x * voice.gain_left[o][u];
                            r += x * voice.gain_right[o][u];
                        }
                    }

                    if kind != FILTER_OFF {
                        let mut io = [l, r];
                        for (c, sample) in io.iter_mut().enumerate() {
                            for st in 0..stages {
                                let ic1 = voice.filter.ic1[st][c];
                                let ic2 = voice.filter.ic2[st][c];
                                let x = *sample;
                                let v3 = x - ic2;
                                let v1 = voice.a1 * ic1 + voice.a2 * v3;
                                let v2 = ic2 + voice.a2 * ic1 + voice.a3 * v3;
                                voice.filter.ic1[st][c] = 2.0 * v1 - ic1;
                                voice.filter.ic2[st][c] = 2.0 * v2 - ic2;

                                *sample = match kind {
                                    LOW_PASS => v2,
                                    HIGH_PASS => x - voice.k * v1 - v2,
                                    BAND_PASS => v1,
                                    _ => x - voice.k * v1,
                                };
                            }
                        }
                        [l, r] = io;
                    }

                    Self::step(&mut voice.filter_env, &filter_rates);
                    let gain = Self::step(&mut voice.amp, if voice.cut { &cut_rates } else { &amp_rates }) * velocity_gain;

                    left[done + s] += l * gain;
                    right[done + s] += r * gain;
                }

                if !voice.amp.is_on() {
                    voice.active = false;
                    voice.filter_env = Envelope::default();
                    voice.filter = Filter::default();
                }
            }

            done += n;
            self.chunk_position = (self.chunk_position + n) % CHUNK;
        }
    }

    /// `render` into one channel: both sides summed, a piece at a time
    /// through a scratch buffer, as the C++ does for a mono output.
    fn render_mono(&mut self, out: &mut [f32], p: &[f32], bpm: f64) {
        let mut scratch = [0.0f32; 256];
        let mut from = 0;
        while from < out.len() {
            let n = (out.len() - from).min(scratch.len());
            scratch[..n].fill(0.0);
            self.render(&mut out[from..from + n], &mut scratch[..n], p, bpm);
            for (o, s) in out[from..from + n].iter_mut().zip(&scratch[..n]) {
                *o += *s;
            }
            from += n;
        }
    }

    fn render_span(&mut self, channels: &mut [&mut [f32]], from: usize, to: usize, p: &[f32], bpm: f64) {
        if to <= from {
            return;
        }
        if channels.len() > 1 {
            let (first, rest) = channels.split_at_mut(1);
            self.render(&mut first[0][from..to], &mut rest[0][from..to], p, bpm);
        } else {
            self.render_mono(&mut channels[0][from..to], p, bpm);
        }
    }
}

impl KernelEffect for Slate {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        if channels.is_empty() || p.len() < NUM_PARAMS {
            return;
        }
        let num_samples = channels[0].len();
        for c in channels.iter_mut() {
            c.fill(0.0);
        }

        if ctx.all_notes_off {
            self.release_all(true);
        }

        // Up to each event, then the event.
        let mut done = 0usize;
        for message in ctx.midi {
            let at = jlimit(done as i32, num_samples as i32, round_to_int(message.time * self.sample_rate)) as usize;
            self.render_span(channels, done, at, p, ctx.bpm);
            done = at;
            self.handle(message, p);
        }
        self.render_span(channels, done, num_samples, p, ctx.bpm);

        // Master level, slid across the block so a moving knob does not step.
        let target_gain = db_to_level(p[MASTER_LEVEL]) * OUTPUT_TRIM;
        let start_gain = if self.master_gain < 0.0 { target_gain } else { self.master_gain };
        let slope = (target_gain - start_gain) / jmax(1, num_samples as i32) as f32;
        for c in channels.iter_mut().take(2) {
            for (s, x) in c.iter_mut().enumerate() {
                *x *= start_gain + slope * (s + 1) as f32;
            }
        }
        self.master_gain = target_gain;

        // Any further channels follow the first two.
        for c in 2..channels.len() {
            let (src, dst) = channels.split_at_mut(c);
            dst[0].copy_from_slice(src[c % 2]);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn defaults() -> Vec<f32> {
        let mut p = vec![0.0f32; NUM_PARAMS];
        for o in 0..NUM_OSCILLATORS {
            p[oscillator(o, WAVE_SHAPE)] = if o == 0 { 1.0 } else { 0.0 };
            p[oscillator(o, PULSE_WIDTH)] = 0.5;
            p[oscillator(o, UNISON)] = 1.0;
        }
        p[AMP_ATTACK] = 0.1;
        p[AMP_DECAY] = 0.1;
        p[AMP_SUSTAIN] = 80.0;
        p[AMP_RELEASE] = 0.1;
        p[AMP_VELOCITY] = 100.0;
        p[AMP_ANALOG] = 1.0;
        p[FILTER_SLOPE] = 12.0;
        p[FILTER_FREQ] = 69.0;
        p[FILTER_RESONANCE] = 0.5;
        p[FILTER_ATTACK] = 0.1;
        p[FILTER_DECAY] = 0.1;
        p[FILTER_SUSTAIN] = 80.0;
        p[FILTER_RELEASE] = 0.1;
        p[VOICE_MODE] = 2.0;
        p[POLY_VOICES] = 32.0;
        p[LFO_WAVE_SHAPE] = 1.0;
        p[LFO_RATE] = 1.0;
        p[LFO_DEPTH] = 1.0;
        p[LFO_BEAT] = 1.0;
        p
    }

    fn play(slate: &mut Slate, p: &[f32], midi: &[MidiMessage], n: usize) -> (Vec<f32>, Vec<f32>) {
        let (mut l, mut r) = (vec![0.0; n], vec![0.0; n]);
        let ctx = Context { midi, ..Context::IDLE };
        slate.process_with(&mut [&mut l, &mut r], p, &ctx);
        (l, r)
    }

    #[test]
    fn a_note_sounds_and_stops() {
        let p = defaults();
        let mut slate = Slate::default();
        slate.prepare(48000.0, 4096);
        let on = MidiMessage { time: 0.0, data: [0x90, 69, 100] };
        let (l, _) = play(&mut slate, &p, &[on], 4096);
        assert!(l.iter().any(|x| x.abs() > 0.01));

        let off = MidiMessage { time: 0.0, data: [0x80, 69, 0] };
        play(&mut slate, &p, &[off], 48000);
        let (l, r) = play(&mut slate, &p, &[], 1024);
        assert!(l.iter().chain(&r).all(|x| *x == 0.0));
    }

    #[test]
    fn the_same_notes_render_the_same() {
        let p = defaults();
        let notes = [MidiMessage { time: 0.0, data: [0x90, 60, 90] }, MidiMessage { time: 0.001, data: [0x90, 64, 90] }];
        let mut a = Slate::default();
        let mut b = Slate::default();
        a.prepare(44100.0, 2048);
        b.prepare(44100.0, 2048);
        assert_eq!(play(&mut a, &p, &notes, 2048), play(&mut b, &p, &notes, 2048));
    }

    #[test]
    fn all_notes_off_lets_go_quickly() {
        let p = defaults();
        let mut slate = Slate::default();
        slate.prepare(48000.0, 4096);
        play(&mut slate, &p, &[MidiMessage { time: 0.0, data: [0x90, 60, 127] }], 4096);
        let (mut l, mut r) = (vec![0.0; 4096], vec![0.0; 4096]);
        let ctx = Context { all_notes_off: true, ..Context::IDLE };
        slate.process_with(&mut [&mut l, &mut r], &p, &ctx);
        // The cut release is 5 ms: well within the block.
        assert!(l[4000..].iter().all(|x| *x == 0.0));
    }
}
