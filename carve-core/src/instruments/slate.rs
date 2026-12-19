//! Slate, carve-daw's subtractive synth (src/kernels/slate/Slate.cpp), ported
//! line for line: four polyBLEP oscillators with unison, Zavalishin's
//! state-variable filter with its own envelope, an amp envelope, one LFO,
//! and mono / legato / poly voicing. What sets a patch's level follows
//! tracktion's 4OSC, which Slate took over from (see Slate.h).
//!
//! It is played as a ported kernel (effects::PORTS, through ffi_effects and
//! carve-daw's kernels::RustPort), not through `instruments::create`: the
//! app keeps Slate's parameter table, and hands the notes over as MIDI in
//! `Context::midi`. The arithmetic is the C++'s, in the same order and the
//! same precision, so `carve-render --check-rust-ports` finds the two equal
//! to the bit (the C++ is compiled without fused multiply-add).

use crate::effects::{Context, KernelEffect, MidiMessage, jlimit, jmax, jmin, round_to_int};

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

// Slate.cpp's constants; why each is what it is is said there.
const ENVELOPE_SEMITONES: f32 = 137.0;
const LFO_PITCH_SEMITONES: f32 = 0.5;
const LFO_FILTER_SEMITONES: f32 = 33.77;
const LFO_WIDTH: f32 = 0.343;
const BEND_RANGE: f32 = 2.0;
const NOISE_LEVEL: f32 = 0.173_205_08;
const ANALOG_ATTACK_OVERSHOOT: f32 = 0.606_530_66;
const ANALOG_FALL_OVERSHOOT: f32 = 0.006_737_947;
const PLAIN_OVERSHOOT: f32 = 1.584_893_2e-5;
const BUTTERWORTH_Q: f32 = 0.707_106_78;

/// Pitches, cutoffs and the LFO move every this many samples, on a grid
/// counted from the start, as in the C++.
const CHUNK: usize = 16;

fn note_to_hz(note: f32) -> f32 {
    440.0 * ((note - 69.0) * (1.0 / 12.0)).exp2()
}

/// kernels::dbToGain, below -99.5 dB silence.
fn db_to_level(db: f32) -> f32 {
    if db <= -99.5 { 0.0 } else { 10.0f32.powf(db * (1.0 / 20.0)) }
}

/// A note-on's velocity as 4OSC read it (juce::MPEValue::from7BitInt, then
/// asUnsignedFloat).
fn velocity_from(midi_velocity: i32) -> f32 {
    let as_14_bit = if midi_velocity <= 64 {
        midi_velocity << 7
    } else {
        ((midi_velocity - 64) as f32 * 8191.0 / 63.0) as i32 + 8192
    };
    as_14_bit as f32 / 16383.0
}

/// 4OSC's velocity curve, blended towards full level as far as the
/// sensitivity is below 1.
fn velocity_to_gain(velocity: f32, sensitivity: f32) -> f32 {
    let v = velocity * sensitivity + 1.0 - sensitivity;
    jlimit(0.0f32, 1.0, v * 25.0f32.powf(v) * 0.04)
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

fn next_bits(state: &mut u32) -> u32 {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    *state
}

fn next_noise(state: &mut u32) -> f32 {
    next_bits(state) as f32 * (2.0f32 / 4_294_967_295.0) - 1.0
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
        WAVE_NOISE => next_noise(noise) * NOISE_LEVEL,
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
}

impl Envelope {
    fn is_on(&self) -> bool {
        self.stage != Stage::Idle
    }
}

/// The amp envelope's arithmetic for one set of times: one-pole curves.
#[derive(Clone, Copy)]
struct AmpRates {
    attack_coeff: f32,
    attack_offset: f32,
    decay_coeff: f32,
    decay_offset: f32,
    release_coeff: f32,
    release_offset: f32,
    sustain: f32,
}

/// The filter envelope's: straight lines, each segment's step a sample.
#[derive(Clone, Copy)]
struct FilterRates {
    attack: f32,
    decay: f32,
    release: f32,
    sustain: f32,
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
    /// Semitones a sample, while gliding.
    glide_step: f32,

    phase: [[f64; MAX_UNISON]; NUM_OSCILLATORS],
    noise: u32,

    amp: Envelope,
    filter_env: Envelope,
    filter: Filter,

    increment: [[f32; MAX_UNISON]; NUM_OSCILLATORS],
    gain_left: [[f32; MAX_UNISON]; NUM_OSCILLATORS],
    gain_right: [[f32; MAX_UNISON]; NUM_OSCILLATORS],
    /// Per filter stage.
    a1: [f32; 2],
    a2: [f32; 2],
    a3: [f32; 2],
    k: [f32; 2],
    stale: bool,

    /// LFO 1, the voice's own, as 4OSC's was: it starts over with each note
    /// (see `start_voice`).
    lfo_phase: f64,
    /// The random wave's current step.
    lfo_held: f32,
    /// Where it was at the chunk's start, times Depth.
    lfo_value: f32,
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
            glide_step: 0.0,
            phase: [[0.0; MAX_UNISON]; NUM_OSCILLATORS],
            noise: 1,
            amp: Envelope::default(),
            filter_env: Envelope::default(),
            filter: Filter::default(),
            increment: [[0.0; MAX_UNISON]; NUM_OSCILLATORS],
            gain_left: [[0.0; MAX_UNISON]; NUM_OSCILLATORS],
            gain_right: [[0.0; MAX_UNISON]; NUM_OSCILLATORS],
            a1: [0.0; 2],
            a2: [0.0; 2],
            a3: [0.0; 2],
            k: [2.0; 2],
            stale: true,
            lfo_phase: 0.0,
            lfo_held: 0.0,
            lfo_value: 0.0,
        }
    }
}

/// Where voice `u` of a unison stack of `count` sits: its pitch, -1 (lowest)
/// to 1 (highest), and its side, -1 (left) to 1 (right).
///
/// The pitches are unevenly spaced, closer together around the middle:
/// evenly spaced, every neighbouring pair beats at the same rate and the
/// whole stack pulses with it. An odd stack keeps one voice on the note, in
/// the middle. The rest sit on both sides in pairs, the two as far from the
/// note on opposite sides, so neither side is louder or sharper.
fn unison_place(u: usize, count: usize) -> (f32, f32) {
    if count < 2 {
        return (0.0, 0.0);
    }
    let t = 2.0 * u as f32 / (count - 1) as f32 - 1.0;
    let within = 1.0 - t * t;
    let pitch = t - 0.55 * t * within + 0.12 * t * t * within;

    let pair = u.min(count - 1 - u);
    let right = (pair % 2 == 0) == (t < 0.0);
    let side = if t == 0.0 { 0.0 } else { 0.5 + 0.5 * t.abs() };
    (pitch, if right { side } else { -side })
}

pub struct Slate {
    chunk_position: usize,

    sample_rate: f64,
    voices: Box<[Voice; MAX_VOICES]>,
    next_age: u32,

    /// The keys held, last pressed last: what mono and legato go back to.
    /// Kept in poly too, for a switch of Voice mode with keys down.
    held_notes: [i32; 32],
    num_held: usize,

    /// The voice mode as of the last block, and the voice mono and legato
    /// play: the newest note's when they were switched to (follow_voice_mode).
    monophonic: bool,
    mono_voice: usize,

    pedal_down: bool,
    bend_semitones: f32,

    lfo_noise: u32,
    /// Where each note's oscillators start.
    phase_noise: u32,

    /// Smoothed towards masterLevel; negative until the first block.
    master_gain: f32,
}

impl Default for Slate {
    fn default() -> Self {
        // Each voice's noise starts somewhere of its own, the same every time.
        let mut voices = Box::new([Voice::default(); MAX_VOICES]);
        let mut seed: u32 = 0x9e37_79b9;
        for voice in voices.iter_mut() {
            seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            voice.noise = seed | 1;
        }
        Slate {
            chunk_position: 0,
            sample_rate: 44100.0,
            voices,
            next_age: 1,
            held_notes: [0; 32],
            num_held: 0,
            monophonic: false,
            mono_voice: 0,
            pedal_down: false,
            bend_semitones: 0.0,
            lfo_noise: 0x2545_f491,
            phase_noise: 0x6c8e_9cf5,
            master_gain: -1.0,
        }
    }
}

impl Slate {
    fn is_monophonic(p: &[f32]) -> bool {
        round_f32(p[VOICE_MODE]) != POLY
    }

    fn amp_rates_for(&self, attack_seconds: f32, decay_seconds: f32, sustain_level: f32, release_seconds: f32, analog: bool) -> AmpRates {
        let sr = self.sample_rate as f32;
        let samples = |s: f32| jmax(1.0f32, s * sr);
        let attack_overshoot = if analog { ANALOG_ATTACK_OVERSHOOT } else { PLAIN_OVERSHOOT };
        let fall_overshoot = if analog { ANALOG_FALL_OVERSHOOT } else { PLAIN_OVERSHOOT };
        let coefficient = |overshoot: f32, seconds: f32| (-((1.0 + overshoot) / overshoot).ln() / samples(seconds)).exp();

        let attack_coeff = coefficient(attack_overshoot, attack_seconds);
        let decay_coeff = coefficient(fall_overshoot, decay_seconds);
        let release_coeff = coefficient(fall_overshoot, release_seconds);
        AmpRates {
            sustain: sustain_level,
            attack_coeff,
            attack_offset: (1.0 + attack_overshoot) * (1.0 - attack_coeff),
            decay_coeff,
            decay_offset: (sustain_level - fall_overshoot) * (1.0 - decay_coeff),
            release_coeff,
            release_offset: -fall_overshoot * (1.0 - release_coeff),
        }
    }

    fn filter_rates_for(&self, p: &[f32]) -> FilterRates {
        let sr = self.sample_rate;
        let per_sample = |seconds: f32| if seconds > 0.0 { (1.0 / (f64::from(seconds) * sr)) as f32 } else { 0.0 };
        FilterRates {
            attack: per_sample(p[FILTER_ATTACK]),
            decay: per_sample(p[FILTER_DECAY]),
            release: per_sample(p[FILTER_RELEASE]),
            sustain: p[FILTER_SUSTAIN] * 0.01,
        }
    }

    fn step_amp(e: &mut Envelope, r: &AmpRates) -> f32 {
        match e.stage {
            Stage::Idle => return 0.0,
            Stage::Attack => {
                e.level = r.attack_offset + e.level * r.attack_coeff;
                if e.level >= 1.0 {
                    e.level = 1.0;
                    e.stage = Stage::Decay;
                }
            }
            Stage::Decay => {
                e.level = r.decay_offset + e.level * r.decay_coeff;
                if e.level <= r.sustain {
                    e.level = r.sustain;
                    e.stage = Stage::Sustain;
                }
            }
            Stage::Sustain => e.level = r.sustain,
            Stage::Release => {
                e.level = r.release_offset + e.level * r.release_coeff;
                if e.level <= 0.0 {
                    e.level = 0.0;
                    e.stage = Stage::Idle;
                }
            }
        }
        e.level
    }

    fn step_filter(e: &mut Envelope, r: &FilterRates) -> f32 {
        match e.stage {
            Stage::Idle => return 0.0,
            Stage::Attack => {
                e.level += r.attack;
                if e.level >= 1.0 {
                    e.level = 1.0;
                    e.stage = if r.decay > 0.0 { Stage::Decay } else { Stage::Sustain };
                }
            }
            Stage::Decay => {
                e.level -= r.decay;
                if e.level <= r.sustain {
                    e.level = r.sustain;
                    e.stage = Stage::Sustain;
                }
            }
            Stage::Sustain => e.level = r.sustain,
            Stage::Release => {
                e.level -= r.release;
                if e.level <= 0.0 {
                    e.level = 0.0;
                    e.stage = Stage::Idle;
                }
            }
        }
        e.level
    }

    /// A segment of no time is skipped, from wherever the envelope is.
    fn start_filter(e: &mut Envelope, r: &FilterRates) {
        if r.attack > 0.0 {
            e.stage = Stage::Attack;
        } else if r.decay > 0.0 {
            e.stage = Stage::Decay;
            e.level = 1.0;
        } else if r.sustain > 0.0 {
            e.stage = Stage::Sustain;
            e.level = r.sustain;
        } else if r.release > 0.0 {
            e.stage = Stage::Release;
        } else {
            *e = Envelope::default();
        }
    }

    fn stop_voice(voice: &mut Voice, filter_rates: &FilterRates) {
        // A silent amp envelope has nothing to release.
        voice.amp.stage = if voice.amp.level > 0.0 { Stage::Release } else { Stage::Idle };
        if filter_rates.release > 0.0 {
            voice.filter_env.stage = Stage::Release;
        } else {
            voice.filter_env = Envelope::default();
        }
    }

    /// Glide as 4OSC's: a straight line in pitch, in the Glide time.
    fn glide_to(voice: &mut Voice, note: i32, slide: bool, p: &[f32], sample_rate: f64) {
        voice.target_pitch = note as f32;
        let glide_ms = p[GLIDE];
        if slide && glide_ms > 0.0 {
            voice.glide_step = (voice.target_pitch - voice.pitch) / jmax(1.0f32, glide_ms * 0.001 * sample_rate as f32);
        } else {
            voice.pitch = voice.target_pitch;
            voice.glide_step = 0.0;
        }
    }

    fn start_voice(&mut self, index: usize, note: i32, velocity: f32, glide_from_current: bool, p: &[f32]) {
        let filter_rates = self.filter_rates_for(p);
        let sample_rate = self.sample_rate;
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
        Self::glide_to(voice, note, glide_from_current && was_sounding, p, sample_rate);

        // A note from silence starts its oscillators at random phases, as 4OSC's did.
        if !was_sounding {
            for phase in voice.phase.iter_mut().flatten() {
                *phase = f64::from(next_bits(&mut self.phase_noise)) / 4_294_967_296.0;
            }
        }

        // The LFO starts over with each note, as 4OSC's per-voice LFO did,
        // but for a mono voice's next note while it still sounds (4OSC's
        // legato). Running on through the song instead, a slow LFO on the
        // pitch left every note wherever it had got to: up to half a
        // semitone out.
        if !was_sounding || !glide_from_current {
            voice.lfo_phase = 0.0;
            voice.lfo_value = Self::lfo_at(voice, p);
        }

        // From wherever the envelopes are: a stolen or retriggered voice
        // picks up where it was.
        voice.amp.stage = Stage::Attack;
        Self::start_filter(&mut voice.filter_env, &filter_rates);
        voice.active = true;
        voice.stale = true;
    }

    /// Voice mode turned with notes sounding. Into Mono or Legato, the newest
    /// note (of those held, else on the pedal, else fading) is the one voice
    /// from here on, and the rest are let go: no note-off would look for them
    /// again. Into Poly there is nothing to do, the one voice ends with its key.
    fn follow_voice_mode(&mut self, p: &[f32]) {
        let monophonic = Self::is_monophonic(p);
        if monophonic == self.monophonic {
            return;
        }
        self.monophonic = monophonic;
        if !monophonic {
            return;
        }

        let rank = |v: &Voice| (v.held, v.sustained, v.age);
        let mut newest: Option<usize> = None;
        for (i, v) in self.voices.iter().enumerate() {
            if v.active && newest.is_none_or(|n| rank(v) > rank(&self.voices[n])) {
                newest = Some(i);
            }
        }

        if let Some(newest) = newest {
            self.mono_voice = newest;
            let filter_rates = self.filter_rates_for(p);
            for (i, voice) in self.voices.iter_mut().enumerate() {
                if i != newest && voice.active && (voice.held || voice.sustained) {
                    voice.held = false;
                    voice.sustained = false;
                    Self::stop_voice(voice, &filter_rates);
                }
            }
        }
    }

    fn note_on(&mut self, note: i32, velocity: f32, p: &[f32]) {
        // The keys held are kept in every mode, for a switch between them.
        if self.num_held == self.held_notes.len() {
            self.held_notes.copy_within(1.., 0);
            self.num_held -= 1;
        }
        self.held_notes[self.num_held] = note;
        self.num_held += 1;

        if Self::is_monophonic(p) {
            // A new key: glide, and the envelopes again from where they are,
            // at the new velocity, as 4OSC's legato did.
            self.start_voice(self.mono_voice, note, velocity, true, p);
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
        if let Some(found) = self.held_notes[..self.num_held].iter().position(|&n| n == note) {
            self.held_notes.copy_within(found + 1..self.num_held, found);
            self.num_held -= 1;
        }

        if Self::is_monophonic(p) {
            let still_held = self.held_notes[..self.num_held].contains(&note);
            let voice = &self.voices[self.mono_voice];
            if !voice.active || !voice.held || voice.note != note || still_held {
                return;
            }

            if self.num_held > 0 {
                // Back to the key still held, as a monosynth does.
                let previous = self.held_notes[self.num_held - 1];
                if round_f32(p[VOICE_MODE]) == LEGATO {
                    let sample_rate = self.sample_rate;
                    let voice = &mut self.voices[self.mono_voice];
                    voice.note = previous;
                    Self::glide_to(voice, previous, true, p, sample_rate);
                    voice.stale = true;
                } else {
                    let velocity = self.voices[self.mono_voice].velocity;
                    self.start_voice(self.mono_voice, previous, velocity, true, p);
                }
                return;
            }

            let pedal = self.pedal_down;
            let filter_rates = self.filter_rates_for(p);
            let voice = &mut self.voices[self.mono_voice];
            voice.held = false;
            if pedal {
                voice.sustained = true;
            } else {
                Self::stop_voice(voice, &filter_rates);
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
            let filter_rates = self.filter_rates_for(p);
            let voice = &mut self.voices[i];
            voice.held = false;
            if pedal {
                voice.sustained = true;
            } else {
                Self::stop_voice(voice, &filter_rates);
            }
        }
    }

    fn release_all(&mut self, quickly: bool, p: &[f32]) {
        self.num_held = 0;
        self.pedal_down = false;
        let filter_rates = self.filter_rates_for(p);
        for voice in self.voices.iter_mut().filter(|v| v.active) {
            voice.cut = voice.cut || quickly;
            voice.held = false;
            voice.sustained = false;
            Self::stop_voice(voice, &filter_rates);
        }
    }

    /// One message, decoded as juce::MidiMessage's predicates decode it.
    fn handle(&mut self, m: &MidiMessage, p: &[f32]) {
        let [d0, d1, d2] = [m.data[0], m.data[1], m.data[2]];
        let kind = d0 & 0xf0;
        if kind == 0x90 && d2 != 0 {
            self.note_on(i32::from(d1), velocity_from(i32::from(d2)), p);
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
            let filter_rates = self.filter_rates_for(p);
            for voice in self.voices.iter_mut().filter(|v| v.active && v.sustained) {
                voice.sustained = false;
                Self::stop_voice(voice, &filter_rates);
            }
        } else if kind == 0xb0 && (d1 == 123 || d1 == 120) {
            self.release_all(d1 == 120, p);
        }
    }

    fn lfo_at(voice: &Voice, p: &[f32]) -> f32 {
        let shape = round_f32(p[LFO_WAVE_SHAPE]);
        let phase = voice.lfo_phase as f32;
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
            LFO_RANDOM => voice.lfo_held,
            _ => 0.0,
        };

        value * p[LFO_DEPTH]
    }

    fn advance_lfo(voice: &mut Voice, lfo_noise: &mut u32, p: &[f32], bpm: f64, sample_rate: f64, num_samples: usize) {
        let synced = p[LFO_SYNC] >= 0.5;
        let hz = if synced { bpm / 60.0 / jmax(0.0625, f64::from(p[LFO_BEAT])) } else { f64::from(p[LFO_RATE]) };

        voice.lfo_phase += hz * num_samples as f64 / sample_rate;
        if voice.lfo_phase >= 1.0 {
            voice.lfo_phase -= voice.lfo_phase.floor();
            voice.lfo_held = next_noise(lfo_noise);
        }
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

            // The stack is as loud as one voice, however many it has and
            // however far they are spread: detuned voices add up by their
            // power, and the pan law below makes one `x` off the centre
            // 1 + x^2 the power. 4OSC divided by the count, which left seven
            // voices 8.5 dB down.
            let mut power = 0.0f32;
            for u in 0..count {
                let side = spread_amount * unison_place(u, count).1;
                power += 1.0 + side * side;
            }
            let gain = db_to_level(p[oscillator(o, LEVEL)]) / power.sqrt();

            for u in 0..MAX_UNISON {
                if u >= count {
                    voice.increment[o][u] = 0.0;
                    voice.gain_left[o][u] = 0.0;
                    voice.gain_right[o][u] = 0.0;
                    continue;
                }

                // Detune semitones from the lowest voice to the highest.
                let (pitch, side) = unison_place(u, count);
                let note = base + detune_semis * 0.5 * pitch;
                voice.increment[o][u] = jmin(0.45f32, note_to_hz(note) / sr);

                // 4OSC's pan law: straight lines, unity in the middle.
                let panned = jlimit(-1.0f32, 1.0, centre + spread_amount * side);
                voice.gain_left[o][u] = gain * (1.0 - panned);
                voice.gain_right[o][u] = gain * (1.0 + panned);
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
        let hz = jlimit(8.0f32, sr * 0.45, note_to_hz(cutoff_note));

        // Zavalishin's state-variable filter, k = 1 / Q with 4OSC's Q.
        let g = (PI * hz / sr).tan();
        voice.k[0] = (1.0 - jlimit(0.0f32, 1.0, p[FILTER_RESONANCE] * 0.01) * 0.99) / BUTTERWORTH_Q;
        voice.k[1] = 1.0 / BUTTERWORTH_Q;
        for st in 0..2 {
            voice.a1[st] = 1.0 / (1.0 + g * (g + voice.k[st]));
            voice.a2[st] = g * voice.a1[st];
            voice.a3[st] = g * voice.a2[st];
        }
    }

    fn render(&mut self, left: &mut [f32], right: &mut [f32], p: &[f32], bpm: f64) {
        let num_samples = left.len();
        let analog = p[AMP_ANALOG] >= 0.5;
        let amp_rates = self.amp_rates_for(p[AMP_ATTACK], p[AMP_DECAY], p[AMP_SUSTAIN] * 0.01, p[AMP_RELEASE], analog);
        let cut_rates = self.amp_rates_for(p[AMP_ATTACK], p[AMP_DECAY], p[AMP_SUSTAIN] * 0.01, 0.005, analog);
        let filter_rates = self.filter_rates_for(p);

        let kind = round_f32(p[FILTER_TYPE]);
        let stages = if round_f32(p[FILTER_SLOPE]) >= 24 { 2 } else { 1 };
        let velocity_share = p[AMP_VELOCITY] * 0.01;
        let target = round_f32(p[LFO_DESTINATION]);


        let mut waves = [0i32; NUM_OSCILLATORS];
        let mut widths = [0.0f32; NUM_OSCILLATORS];

        for o in 0..NUM_OSCILLATORS {
            waves[o] = round_f32(p[oscillator(o, WAVE_SHAPE)]);
        }

        let mut done = 0;
        while done < num_samples {
            let n = jmin(CHUNK - self.chunk_position, num_samples - done);
            let chunk_starts = self.chunk_position == 0;

            let bend = self.bend_semitones;
            let sample_rate = self.sample_rate;
            let lfo_noise = &mut self.lfo_noise;

            for voice in self.voices.iter_mut() {
                if !voice.active {
                    continue;
                }

                if chunk_starts {
                    voice.lfo_value = Self::lfo_at(voice, p);
                    Self::advance_lfo(voice, lfo_noise, p, bpm, sample_rate, CHUNK);

                    if voice.glide_step != 0.0 {
                        voice.pitch += voice.glide_step * CHUNK as f32;
                        if if voice.glide_step > 0.0 { voice.pitch >= voice.target_pitch } else { voice.pitch <= voice.target_pitch } {
                            voice.pitch = voice.target_pitch;
                            voice.glide_step = 0.0;
                        }
                    }
                    voice.stale = true;
                }

                if voice.stale {
                    Self::refresh(voice, p, voice.lfo_value, bend, sample_rate);
                    voice.stale = false;
                }

                for o in 0..NUM_OSCILLATORS {
                    widths[o] = jlimit(
                        0.01f32,
                        0.99,
                        p[oscillator(o, PULSE_WIDTH)] + if target == TO_WIDTH { voice.lfo_value * LFO_WIDTH } else { 0.0 },
                    );
                }

                let velocity_gain = velocity_to_gain(voice.velocity, velocity_share);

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

                    // Velocity before the filter, as in 4OSC.
                    l *= velocity_gain;
                    r *= velocity_gain;

                    if kind != FILTER_OFF {
                        let mut io = [l, r];
                        for (c, sample) in io.iter_mut().enumerate() {
                            for st in 0..stages {
                                // Between the two of a 24 dB pair, 4OSC clipped at full scale.
                                if st > 0 {
                                    *sample = jlimit(-1.0f32, 1.0, *sample);
                                }

                                let ic1 = voice.filter.ic1[st][c];
                                let ic2 = voice.filter.ic2[st][c];
                                let x = *sample;
                                let v3 = x - ic2;
                                let v1 = voice.a1[st] * ic1 + voice.a2[st] * v3;
                                let v2 = ic2 + voice.a2[st] * ic1 + voice.a3[st] * v3;
                                voice.filter.ic1[st][c] = 2.0 * v1 - ic1;
                                voice.filter.ic2[st][c] = 2.0 * v2 - ic2;

                                *sample = match kind {
                                    LOW_PASS => v2,
                                    HIGH_PASS => x - voice.k[st] * v1 - v2,
                                    BAND_PASS => voice.k[st] * v1,
                                    _ => x - voice.k[st] * v1,
                                };
                            }
                        }
                        [l, r] = io;
                    }

                    Self::step_filter(&mut voice.filter_env, &filter_rates);
                    let gain = Self::step_amp(&mut voice.amp, if voice.cut { &cut_rates } else { &amp_rates });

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
            self.release_all(true, p);
        }
        self.follow_voice_mode(p);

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
        let target_gain = db_to_level(p[MASTER_LEVEL]);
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
        let on = MidiMessage::short(0.0, [0x90, 69, 100]);
        let (l, _) = play(&mut slate, &p, &[on], 4096);
        assert!(l.iter().any(|x| x.abs() > 0.01));

        let off = MidiMessage::short(0.0, [0x80, 69, 0]);
        play(&mut slate, &p, &[off], 48000);
        let (l, r) = play(&mut slate, &p, &[], 1024);
        assert!(l.iter().chain(&r).all(|x| *x == 0.0));
    }

    #[test]
    fn the_same_notes_render_the_same() {
        let p = defaults();
        let notes = [MidiMessage::short(0.0, [0x90, 60, 90]), MidiMessage::short(0.001, [0x90, 64, 90])];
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
        play(&mut slate, &p, &[MidiMessage::short(0.0, [0x90, 60, 127])], 4096);
        let (mut l, mut r) = (vec![0.0; 4096], vec![0.0; 4096]);
        let ctx = Context { all_notes_off: true, ..Context::IDLE };
        slate.process_with(&mut [&mut l, &mut r], &p, &ctx);
        // The cut release is 5 ms: well within the block.
        assert!(l[4000..].iter().all(|x| *x == 0.0));
    }

    /// The strongest frequency within 60 cents of `expected`, in cents from
    /// it: a Hann-windowed DFT scanned half a cent at a time.
    fn cents_off(x: &[f32], rate: f64, expected: f64) -> f64 {
        let n = x.len() as f64;
        let (mut best, mut best_power) = (0.0, -1.0);
        for step in -120..=120 {
            let cents = f64::from(step) * 0.5;
            let w = std::f64::consts::TAU * expected * (cents / 1200.0).exp2() / rate;
            let (mut re, mut im) = (0.0, 0.0);
            for (i, s) in x.iter().enumerate() {
                let hann = 0.5 - 0.5 * (std::f64::consts::TAU * i as f64 / n).cos();
                let (sin, cos) = (w * i as f64).sin_cos();
                re += hann * f64::from(*s) * cos;
                im += hann * f64::from(*s) * sin;
            }
            if re * re + im * im > best_power {
                best_power = re * re + im * im;
                best = cents;
            }
        }
        best
    }

    /// A slow LFO on the pitch bends each note from where it starts, as
    /// 4OSC's per-voice LFO did. It once ran on through the song instead, so
    /// an old 4OSC patch's 0.016 Hz LFO had every chord up to half a
    /// semitone sharp by the song's middle.
    #[test]
    fn a_slow_pitch_lfo_starts_over_with_each_note() {
        let rate = 48000.0;
        let mut p = defaults();
        p[AMP_ATTACK] = 0.001;
        p[AMP_SUSTAIN] = 100.0;
        p[AMP_RELEASE] = 0.01;
        p[LFO_DESTINATION] = TO_PITCH as f32;
        p[LFO_RATE] = 0.05; // a quarter of a cycle by the second note: +50 cents, run on

        let mut slate = Slate::default();
        slate.prepare(rate, 4096);
        let second = |s: f64| (s * rate) as usize;

        let take = |slate: &mut Slate, midi: &[MidiMessage], seconds: f64| play(slate, &p, midi, second(seconds)).0;
        let first = take(&mut slate, &[MidiMessage::short(0.0, [0x90, 69, 100])], 0.6);
        take(&mut slate, &[MidiMessage::short(0.0, [0x80, 69, 0])], 4.4);
        let again = take(&mut slate, &[MidiMessage::short(0.0, [0x90, 69, 100])], 0.6);

        let window = second(0.1)..second(0.6);
        let a = cents_off(&first[window.clone()], rate, 440.0);
        let b = cents_off(&again[window], rate, 440.0);

        // Over its first 0.6 s the LFO climbs to +9 cents.
        assert!((0.0..10.0).contains(&a), "the first note is {a} cents off");
        assert!((a - b).abs() <= 0.5, "the first note is {a} cents off, the same note 5 s on {b}");
    }

    const ON: u8 = 0x90;
    const OFF: u8 = 0x80;
    const PEDAL: [u8; 3] = [0xb0, 64, 127];
    const PEDAL_UP: [u8; 3] = [0xb0, 64, 0];
    const MONO: i32 = 0;
    const MODES: [i32; 3] = [MONO, LEGATO, POLY];

    /// A plain sine with short segments: a click or a left-over voice stands out.
    fn sine_patch(mode: i32) -> Vec<f32> {
        let mut p = defaults();
        p[AMP_ATTACK] = 0.01;
        p[AMP_SUSTAIN] = 100.0;
        p[AMP_RELEASE] = 0.05;
        p[LFO_DEPTH] = 0.0;
        p[VOICE_MODE] = mode as f32;
        p
    }

    /// Plays `steps` 0.1 s apart, each in its voice mode, then 0.5 s more.
    /// All of the left channel.
    fn play_steps(steps: &[(i32, &[[u8; 3]])]) -> Vec<f32> {
        let mut slate = Slate::default();
        slate.prepare(48000.0, 4800);
        let mut out = Vec::new();
        for (mode, messages) in steps {
            let midi: Vec<_> = messages.iter().map(|m| MidiMessage::short(0.0, *m)).collect();
            out.extend(play(&mut slate, &sine_patch(*mode), &midi, 4800).0);
        }
        let last = steps.last().unwrap().0;
        out.extend(play(&mut slate, &sine_patch(last), &[], 24000).0);
        out
    }

    fn peak(x: &[f32]) -> f32 {
        x.iter().fold(0.0, |a, b| a.max(b.abs()))
    }

    fn ends_silent(out: &[f32]) -> bool {
        peak(&out[out.len() - 4800..]) == 0.0
    }

    /// The report: a chord held in Poly, Voice mode turned to Legato, the keys
    /// let go. Only the first voice's note ended; the rest hung for good.
    #[test]
    fn a_chord_held_across_a_switch_to_legato_ends_with_its_keys() {
        let out = play_steps(&[
            (POLY, &[[ON, 60, 100], [ON, 64, 100], [ON, 67, 100]]),
            (LEGATO, &[]),
            (LEGATO, &[[OFF, 60, 0], [OFF, 64, 0], [OFF, 67, 0]]),
        ]);
        assert!(ends_silent(&out));
    }

    /// Every switch between two modes and back again, with the keys let go in
    /// every order on either side of it, a key struck after it or not, and
    /// the pedal up or down: once every key and the pedal are up, silence.
    #[test]
    fn no_switch_of_voice_mode_leaves_a_note_hanging() {
        let orders = [[60, 64, 67], [60, 67, 64], [64, 60, 67], [64, 67, 60], [67, 60, 64], [67, 64, 60]];
        let mut hung = Vec::new();

        for from in MODES {
            for to in MODES {
                for back in MODES {
                    for order in orders {
                        for let_go_first in 0..=3 {
                            for (pedal, strike) in [(false, false), (false, true), (true, false), (true, true)] {
                                let offs = order.map(|n| [OFF, n, 0]);
                                let mut first = vec![[ON, 60, 100], [ON, 64, 100], [ON, 67, 100]];
                                if pedal {
                                    first.insert(0, PEDAL);
                                }
                                let mut second = Vec::new();
                                if strike {
                                    second.extend([[ON, 72, 100], [OFF, 72, 0]]);
                                }
                                let rest = &offs[let_go_first..];
                                let (one, others) = rest.split_at(rest.len().min(1));
                                let mut end = others.to_vec();
                                if pedal {
                                    end.push(PEDAL_UP);
                                }
                                second.extend(one);

                                let out =
                                    play_steps(&[(from, &first), (from, &offs[..let_go_first]), (to, &second), (back, &end)]);
                                if !ends_silent(&out) {
                                    hung.push((from, to, back, order, let_go_first, pedal, strike));
                                }
                            }
                        }
                    }
                }
            }
        }
        assert!(hung.is_empty(), "{} hung, the first {:?}", hung.len(), hung[0]);
    }

    /// Turning a chord mono keeps its newest note, as if the keys had been
    /// played in that mode: the others fade, and a key let go goes back.
    #[test]
    fn a_chord_turned_mono_keeps_its_newest_note() {
        for mode in [MONO, LEGATO] {
            let chord: &[[u8; 3]] = &[[ON, 57, 100], [ON, 64, 100], [ON, 69, 100]];
            let held = play_steps(&[(POLY, chord), (mode, &[]), (mode, &[])]);
            assert!(cents_off(&held[14400..19200], 48000.0, 440.0).abs() < 2.0);
            let alone = play_steps(&[(mode, &[[ON, 69, 100]]), (mode, &[]), (mode, &[])]);
            assert!(peak(&held[14400..19200]) < peak(&alone[14400..19200]) * 1.01);
            let back = play_steps(&[(POLY, chord), (mode, &[[OFF, 69, 0], [OFF, 64, 0]]), (mode, &[])]);
            assert!(cents_off(&back[14400..19200], 48000.0, 220.0).abs() < 2.0);
            assert!(peak(&back[14400..19200]) > 0.05);
        }
    }

    /// The switch itself is no louder a step than the notes' own: held,
    /// on the pedal, or already fading.
    #[test]
    fn a_switch_of_voice_mode_does_not_click() {
        let step = |x: &[f32]| x.windows(2).fold(0.0f32, |a, w| a.max((w[1] - w[0]).abs()));
        let chord = [[ON, 60, 100], [ON, 64, 100], [ON, 67, 100]];
        let offs = [[OFF, 60, 0], [OFF, 64, 0], [OFF, 67, 0]];
        let pedalled = [PEDAL, chord[0], chord[1], chord[2]];
        for from in MODES {
            for to in MODES {
                for (what, first, second) in
                    [("held", &chord[..], &[][..]), ("pedal", &pedalled[..], &offs[..]), ("release", &chord[..], &offs[..])]
                {
                    // In release, the switch comes 20 ms into the fade.
                    let mut slate = Slate::default();
                    slate.prepare(48000.0, 4800);
                    let midi = |m: &[[u8; 3]]| m.iter().map(|m| MidiMessage::short(0.0, *m)).collect::<Vec<_>>();
                    let mut out = play(&mut slate, &sine_patch(from), &midi(first), 4800).0;
                    out.extend(play(&mut slate, &sine_patch(from), &midi(second), 960).0);
                    let before = step(&out[2400..4800]);
                    let at = out.len();
                    out.extend(play(&mut slate, &sine_patch(to), &[], 4800).0);
                    let after = step(&out[at - 1..]);
                    assert!(after <= before * 1.1, "{from} to {to}, {what}: {after} after {before}");
                }
            }
        }
    }

    /// Stereo power a channel, the mono sum's power, and the peak, over
    /// `notes` one-second notes of a saw stack.
    fn stack(voices: i32, detune: f32, spread: f32, notes: usize) -> (f64, f64, f32) {
        let mut p = sine_patch(POLY);
        p[oscillator(0, WAVE_SHAPE)] = WAVE_SAW as f32;
        p[oscillator(0, UNISON)] = voices as f32;
        p[oscillator(0, DETUNE)] = detune;
        p[oscillator(0, SPREAD)] = spread;
        let mut slate = Slate::default();
        slate.prepare(48000.0, 48000);
        let (mut stereo, mut mono, mut top, mut n) = (0.0, 0.0, 0.0f32, 0.0);
        for note in 0..notes {
            let key = 45 + (note * 7 % 24) as u8;
            let midi = [MidiMessage::short(0.0, [ON, key, 127]), MidiMessage::short(0.9, [OFF, key, 0])];
            let (l, r) = play(&mut slate, &p, &midi, 48000);
            top = top.max(peak(&l)).max(peak(&r));
            for (l, r) in l[4800..43200].iter().zip(&r[4800..43200]) {
                let (l, r) = (f64::from(*l), f64::from(*r));
                stereo += (l * l + r * r) / 2.0;
                mono += ((l + r) / 2.0).powi(2);
                n += 1.0;
            }
        }
        (10.0 * f64::log10(stereo / n), 10.0 * f64::log10(mono / n), top)
    }

    /// A unison stack was 8.5 dB quieter at seven voices than at one.
    #[test]
    fn a_unison_stack_is_as_loud_as_one_voice() {
        let (one, _, _) = stack(1, 0.0, 0.0, 4);
        for detune in [0.1, 0.4, 1.0] {
            for spread in [0.0, 50.0, 100.0, -100.0] {
                for voices in 2..=MAX_UNISON as i32 {
                    let (stereo, mono, top) = stack(voices, detune, spread, 24);
                    let what = format!("{voices} voices, detune {detune}, spread {spread}: {stereo:.2} dB, mono {mono:.2}, one {one:.2}");
                    assert!((stereo - one).abs() < 1.0, "{what}");
                    // All the way out, a stack gives up at most half its power in mono.
                    assert!(mono > one - 3.5, "{what}");
                    // No higher than every voice at its top at once.
                    assert!(top <= (voices as f32).sqrt() * 1.45, "{what}, peak {top}");
                }
            }
        }
    }

    #[test]
    fn a_unison_stack_is_balanced_and_unevenly_tuned() {
        for count in 2..=MAX_UNISON {
            let places: Vec<_> = (0..count).map(|u| unison_place(u, count)).collect();
            assert_eq!((places[0].0, places[count - 1].0), (-1.0, 1.0));
            assert!(places.iter().map(|p| p.1).sum::<f32>().abs() < 1e-6, "{places:?}");
            if count % 2 == 1 {
                assert_eq!(places[count / 2], (0.0, 0.0));
            }
            // No two neighbours the same distance apart: they would beat as one.
            let gaps: Vec<_> = places.windows(2).map(|w| w[1].0 - w[0].0).collect();
            for (i, a) in gaps.iter().enumerate() {
                assert!(*a > 0.0);
                assert!(count == 3 || gaps[i + 1..].iter().all(|b| (a - b).abs() > 0.01), "{count}: {gaps:?}");
            }
        }
    }
}
