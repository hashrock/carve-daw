//! carve-daw's SF2 player (plugins/SoundFontKernel), ported: TinySoundFont's
//! synthesis (tsf.h, MIT; see carve-daw's NOTICE.md) line for line, as the
//! kernel drives it -- one channel, 128 voices made up front (a note past them
//! takes the voice furthest into its release), the output at unity, rendered
//! in pieces as long as the kernel's scratch between the block's events.
//!
//! What it plays comes from outside, as with the C++: `set_font` hands it a
//! font (font.rs, a view into what the app read with TinySoundFont, or what
//! `font::parse` read here) and a preset. It has no parameters.
//!
//! Played natively (native.rs), the song's patch names the file and the
//! preset (`build`), and the host lends the font as it loaded it (hosted.rs's
//! `lend_font`: one copy in memory, whichever track or window uses it),
//! handed over with `take_built`.
//!
//! The arithmetic is the C's as carve-daw compiles it, in C++: where tsf.h
//! calls `log` or `log10` on a float, C++ picks the float overload, so these
//! are f32 here; `pow` on doubles stays f64. A power of two is `exp2`, as
//! LLVM would make it anyway and as SoundFontKernel.cpp now writes it for
//! every compiler.

pub mod font;

use serde::Deserialize;

use crate::effects::{Built, Context, KernelEffect, MidiMessage, jlimit, round_to_int};
use crate::instruments::hosted::{self, CarveInstrumentHost, Lent};
use crate::native::Exact;
pub use font::{Font, FontView, Preset, Region};
use font::{Envelope, LOOP_NONE, LOOP_SUSTAIN};

pub const NUM_PARAMS: usize = 0;

/// SoundFontKernel's maxVoices.
const MAX_VOICES: usize = 128;
/// TSF_RENDER_EFFECTSAMPLEBLOCK: how often the envelopes and LFOs move.
const EFFECT_BLOCK: i32 = 64;
const FAST_RELEASE_TIME: f32 = 0.01;

const SEG_NONE: u8 = 0;
const SEG_DELAY: u8 = 1;
const SEG_ATTACK: u8 = 2;
const SEG_HOLD: u8 = 3;
const SEG_DECAY: u8 = 4;
const SEG_SUSTAIN: u8 = 5;
const SEG_RELEASE: u8 = 6;
const SEG_DONE: u8 = 7;

fn timecents_to_secs_d(timecents: f64) -> f64 {
    (timecents / 1200.0).exp2()
}

fn timecents_to_secs_f(timecents: f32) -> f32 {
    (timecents / 1200.0).exp2()
}

fn cents_to_hertz(cents: f32) -> f32 {
    8.176 * (cents / 1200.0).exp2()
}

fn decibels_to_gain(db: f32) -> f32 {
    if db > -100.0 { 10.0f32.powf(db * 0.05) } else { 0.0 }
}

fn gain_to_decibels(gain: f32) -> f32 {
    if gain <= 0.00001 { -100.0 } else { (20.0 * f64::from(gain.log10())) as f32 }
}

#[derive(Clone, Copy, Default)]
struct VoiceEnvelope {
    segment: u8,
    exponential: bool,
    amp: bool,
    midi_velocity: i16,
    level: f32,
    slope: f32,
    samples_until_next: i32,
    p: Envelope,
}

impl VoiceEnvelope {
    /// tsf_voice_envelope_release_samples.
    fn release_samples(&self, rate: f32) -> i32 {
        ((if self.p.release <= 0.0 { FAST_RELEASE_TIME } else { self.p.release }) * rate) as i32
    }

    /// tsf_voice_envelope_nextsegment: from `active`, falling through every
    /// segment that would last no time.
    fn next_segment(&mut self, active: u8, rate: f32) {
        let mut s = active;
        if s == SEG_NONE {
            self.samples_until_next = (self.p.delay * rate) as i32;
            if self.samples_until_next > 0 {
                self.segment = SEG_DELAY;
                self.exponential = false;
                self.level = 0.0;
                self.slope = 0.0;
                return;
            }
            s = SEG_DELAY;
        }
        if s == SEG_DELAY {
            self.samples_until_next = (self.p.attack * rate) as i32;
            if self.samples_until_next > 0 {
                if !self.amp {
                    // A mod envelope's attack shortens as velocity rises.
                    self.samples_until_next =
                        (self.p.attack * ((145 - i32::from(self.midi_velocity)) as f32 / 144.0) * rate) as i32;
                }
                self.segment = SEG_ATTACK;
                self.exponential = false;
                self.level = 0.0;
                self.slope = 1.0 / self.samples_until_next as f32;
                return;
            }
            s = SEG_ATTACK;
        }
        if s == SEG_ATTACK {
            self.samples_until_next = (self.p.hold * rate) as i32;
            if self.samples_until_next > 0 {
                self.segment = SEG_HOLD;
                self.exponential = false;
                self.level = 1.0;
                self.slope = 0.0;
                return;
            }
            s = SEG_HOLD;
        }
        if s == SEG_HOLD {
            self.samples_until_next = (self.p.decay * rate) as i32;
            if self.samples_until_next > 0 {
                self.segment = SEG_DECAY;
                self.level = 1.0;
                if self.amp {
                    // LinuxSampler's decay, as TinySoundFont follows it.
                    let mystery_slope = -9.226 / self.samples_until_next as f32;
                    self.slope = mystery_slope.exp();
                    self.exponential = true;
                    if self.p.sustain > 0.0 {
                        self.samples_until_next = (self.p.sustain.ln() / mystery_slope) as i32;
                    }
                } else {
                    self.slope = -1.0 / self.samples_until_next as f32;
                    self.samples_until_next = (self.p.decay * (1.0 - self.p.sustain) * rate) as i32;
                    self.exponential = false;
                }
                return;
            }
            s = SEG_DECAY;
        }
        if s == SEG_DECAY {
            self.segment = SEG_SUSTAIN;
            self.level = self.p.sustain;
            self.slope = 0.0;
            self.samples_until_next = 0x7FFF_FFFF;
            self.exponential = false;
            return;
        }
        if s == SEG_SUSTAIN {
            self.segment = SEG_RELEASE;
            self.samples_until_next = self.release_samples(rate);
            if self.amp {
                let mystery_slope = -9.226 / self.samples_until_next as f32;
                self.slope = mystery_slope.exp();
                self.exponential = true;
            } else {
                self.slope = -self.level / self.samples_until_next as f32;
                self.exponential = false;
            }
            return;
        }
        self.segment = SEG_DONE;
        self.exponential = false;
        self.level = 0.0;
        self.slope = 0.0;
        self.samples_until_next = 0x7FF_FFFF;
    }

    /// tsf_voice_envelope_setup.
    fn setup(&mut self, params: &Envelope, note: i32, velocity: i16, amp: bool, rate: f32) {
        self.p = *params;
        if self.p.keynum_to_hold != 0.0 {
            self.p.hold += self.p.keynum_to_hold * (60.0 - note as f32);
            self.p.hold = if self.p.hold < -10000.0 { 0.0 } else { timecents_to_secs_f(self.p.hold) };
        }
        if self.p.keynum_to_decay != 0.0 {
            self.p.decay += self.p.keynum_to_decay * (60.0 - note as f32);
            self.p.decay = if self.p.decay < -10000.0 { 0.0 } else { timecents_to_secs_f(self.p.decay) };
        }
        self.midi_velocity = velocity;
        self.amp = amp;
        self.next_segment(SEG_NONE, rate);
    }

    /// tsf_voice_envelope_process.
    fn process(&mut self, num_samples: i32, rate: f32) {
        if self.slope != 0.0 {
            if self.exponential {
                self.level *= self.slope.powf(num_samples as f32);
            } else {
                self.level += self.slope * num_samples as f32;
            }
        }
        self.samples_until_next -= num_samples;
        if self.samples_until_next <= 0 {
            self.next_segment(self.segment, rate);
        }
    }
}

#[derive(Clone, Copy, Default)]
struct Lowpass {
    q_inv: f64,
    a0: f64,
    a1: f64,
    b1: f64,
    b2: f64,
    z1: f64,
    z2: f64,
    active: bool,
}

impl Lowpass {
    /// tsf_voice_lowpass_setup (earlevel.com's biquad).
    fn setup(&mut self, fc: f32) {
        let k = (std::f64::consts::PI * f64::from(fc)).tan();
        let kk = k * k;
        let norm = 1.0 / (1.0 + k * self.q_inv + kk);
        self.a0 = kk * norm;
        self.a1 = 2.0 * self.a0;
        self.b1 = 2.0 * (kk - 1.0) * norm;
        self.b2 = (1.0 - k * self.q_inv + kk) * norm;
    }

    fn process(&mut self, input: f64) -> f32 {
        let out = input * self.a0 + self.z1;
        self.z1 = input * self.a1 + self.z2 - self.b1 * out;
        self.z2 = input * self.a0 - self.b2 * out;
        out as f32
    }
}

#[derive(Clone, Copy, Default)]
struct Lfo {
    samples_until: i32,
    level: f32,
    delta: f32,
}

impl Lfo {
    fn setup(&mut self, delay: f32, freq_cents: i32, rate: f32) {
        self.samples_until = (delay * rate) as i32;
        self.delta = 4.0 * cents_to_hertz(freq_cents as f32) / rate;
        self.level = 0.0;
    }

    fn process(&mut self, block: i32) {
        if self.samples_until > block {
            self.samples_until -= block;
            return;
        }
        self.level += self.delta * block as f32;
        if self.level > 1.0 {
            self.delta = -self.delta;
            self.level = 2.0 - self.level;
        } else if self.level < -1.0 {
            self.delta = -self.delta;
            self.level = -2.0 - self.level;
        }
    }
}

#[derive(Clone, Copy)]
struct Voice {
    playing_preset: i32,
    playing_key: i32,
    playing_channel: i32,
    held_sustain: i32,
    region: *const Region,
    pitch_input_timecents: f64,
    pitch_output_factor: f64,
    source_sample_position: f64,
    note_gain_db: f32,
    pan_left: f32,
    pan_right: f32,
    play_index: u32,
    loop_start: u32,
    loop_end: u32,
    ampenv: VoiceEnvelope,
    modenv: VoiceEnvelope,
    lowpass: Lowpass,
    modlfo: Lfo,
    viblfo: Lfo,
}

impl Default for Voice {
    fn default() -> Voice {
        Voice {
            playing_preset: -1,
            playing_key: 0,
            playing_channel: 0,
            held_sustain: 0,
            region: std::ptr::null(),
            pitch_input_timecents: 0.0,
            pitch_output_factor: 0.0,
            source_sample_position: 0.0,
            note_gain_db: 0.0,
            pan_left: 0.0,
            pan_right: 0.0,
            play_index: 0,
            loop_start: 0,
            loop_end: 0,
            ampenv: VoiceEnvelope::default(),
            modenv: VoiceEnvelope::default(),
            lowpass: Lowpass::default(),
            modlfo: Lfo::default(),
            viblfo: Lfo::default(),
        }
    }
}

impl Voice {
    fn region(&self) -> &Region {
        // SAFETY: a voice plays (playing_preset != -1) only from a region of
        // the font it was started on, which outlives it (set_font).
        unsafe { &*self.region }
    }

    /// tsf_voice_calcpitchratio.
    fn calc_pitch_ratio(&mut self, pitch_shift: f32, rate: f32) {
        let r = *self.region();
        let note = f64::from(self.playing_key.wrapping_add(r.transpose)) + f64::from(r.tune) / 100.0;
        let mut adjusted = f64::from(r.pitch_keycenter)
            + (note - f64::from(r.pitch_keycenter)) * (f64::from(r.pitch_keytrack) / 100.0);
        if pitch_shift != 0.0 {
            adjusted += f64::from(pitch_shift);
        }
        self.pitch_input_timecents = adjusted * 100.0;
        self.pitch_output_factor =
            f64::from(r.sample_rate) / (timecents_to_secs_d(f64::from(r.pitch_keycenter) * 100.0) * f64::from(rate));
    }
}

/// struct tsf_channel.
#[derive(Clone, Copy)]
struct Channel {
    preset_index: u16,
    bank: u16,
    pitch_wheel: u16,
    midi_pan: u16,
    midi_volume: u16,
    midi_expression: u16,
    midi_rpn: u16,
    midi_data: u16, // 14 bits, as the C's bitfield
    sustain: bool,
    pan_offset: f32,
    gain_db: f32,
    pitch_range: f32,
    tuning: f32,
}

impl Channel {
    /// tsf_channel_init's fresh channel.
    const FRESH: Channel = Channel {
        preset_index: 0,
        bank: 0,
        pitch_wheel: 8192,
        midi_pan: 8192,
        midi_volume: 16383,
        midi_expression: 16383,
        midi_rpn: 0xFFFF,
        midi_data: 0,
        sustain: false,
        pan_offset: 0.0,
        gain_db: 0.0,
        pitch_range: 2.0,
        tuning: 0.0,
    };

    fn pitch_shift(&self) -> f32 {
        if self.pitch_wheel == 8192 {
            self.tuning
        } else {
            (f32::from(self.pitch_wheel) / 16383.0 * self.pitch_range * 2.0) - self.pitch_range + self.tuning
        }
    }
}

/// The player: SoundFontKernel's synth (its own copy of the font, `tsf`)
/// and its channel 0.
pub struct SoundFont {
    font: Option<FontView>,
    /// Played natively, what `font` came from: it keeps the font lent, and
    /// is handed again after a prepare.
    held: Option<Box<FontChoice>>,
    voices: Vec<Voice>,
    voice_play_index: u32,
    out_rate: f32,
    channel: Channel,
    sample_rate: f64,
    // One piece's output, left then right (TinySoundFont's "unweaved").
    scratch: Vec<f32>,
    scratch_samples: usize,
}

// SAFETY: the voices' region pointers point into the font, which the host
// keeps alive and unchanged for as long as it is handed (set_font); the
// player moves to the audio thread with them.
unsafe impl Send for SoundFont {}

impl Default for SoundFont {
    fn default() -> SoundFont {
        SoundFont {
            font: None,
            held: None,
            voices: vec![Voice::default(); MAX_VOICES],
            voice_play_index: 0,
            out_rate: 44100.0,
            channel: Channel::FRESH,
            sample_rate: 44100.0,
            scratch: Vec::new(),
            scratch_samples: 0,
        }
    }
}

impl SoundFont {
    fn view(&self) -> FontView {
        self.font.expect("a voice plays only with a font")
    }

    /// tsf_voice_end: into the release (twice, as TinySoundFont does with
    /// a voice limit, against a render on another thread).
    fn voice_end(v: &mut Voice, rate: f32) {
        for _ in 0..2 {
            v.ampenv.next_segment(SEG_SUSTAIN, rate);
            v.modenv.next_segment(SEG_SUSTAIN, rate);
            if v.region().loop_mode == LOOP_SUSTAIN {
                v.loop_end = v.loop_start;
            }
        }
    }

    /// tsf_voice_endquick.
    fn voice_end_quick(v: &mut Voice, rate: f32) {
        for _ in 0..2 {
            v.ampenv.p.release = 0.0;
            v.ampenv.next_segment(SEG_SUSTAIN, rate);
            v.modenv.p.release = 0.0;
            v.modenv.next_segment(SEG_SUSTAIN, rate);
        }
    }

    /// tsf_channel_set_bank_preset on channel 0.
    fn set_bank_preset(&mut self, bank: i32, preset: i32) {
        let Some(font) = self.font else { return };
        let index = font.preset_index(bank, preset);
        if index == -1 {
            return;
        }
        self.channel.preset_index = index as u16;
        self.channel.bank = bank as u16;
    }

    /// tsf_note_on, with the channel's voice setup.
    fn note_on(&mut self, preset_index: i32, key: i32, vel: f32) {
        let Some(font) = self.font else { return };
        let midi_velocity = (vel * 127.0) as i16;
        let presets = font.presets();
        if preset_index < 0 || preset_index as usize >= presets.len() {
            return;
        }
        if vel <= 0.0 {
            // TinySoundFont's tsf_note_off here, which the kernel never
            // reaches: a note-on it passes on has a velocity.
            return;
        }
        let rate = self.out_rate;
        let play_index = self.voice_play_index;
        self.voice_play_index = self.voice_play_index.wrapping_add(1);

        for region in presets[preset_index as usize].regions() {
            if key < i32::from(region.lokey)
                || key > i32::from(region.hikey)
                || midi_velocity < i16::from(region.lovel)
                || midi_velocity > i16::from(region.hivel)
            {
                continue;
            }

            let mut voice: Option<usize> = None;
            if region.group != 0 {
                for i in 0..self.voices.len() {
                    let v = &mut self.voices[i];
                    if v.playing_preset == preset_index && v.region().group == region.group {
                        Self::voice_end_quick(v, rate);
                    } else if v.playing_preset == -1 && voice.is_none() {
                        voice = Some(i);
                    }
                }
            } else {
                voice = self.voices.iter().position(|v| v.playing_preset == -1);
            }

            if voice.is_none() {
                // The voices are made up front: take the one furthest into
                // its release, or play nothing.
                let mut best = -999_999_999;
                for (i, v) in self.voices.iter().enumerate() {
                    if v.ampenv.segment == SEG_RELEASE {
                        let done = v.ampenv.release_samples(rate) - v.ampenv.samples_until_next;
                        if done > best {
                            best = done;
                            voice = Some(i);
                        }
                    }
                }
                let Some(i) = voice else { continue };
                self.voices[i].playing_preset = -1;
            }

            let channel = self.channel;
            let v = &mut self.voices[voice.expect("found above")];
            v.region = region;
            v.playing_preset = preset_index;
            v.playing_key = key;
            v.play_index = play_index;
            v.held_sustain = 0;
            v.note_gain_db = 0.0 - region.attenuation - gain_to_decibels(1.0 / vel);

            // tsf_channel_setup_voice.
            let newpan = region.pan + channel.pan_offset;
            v.playing_channel = 0;
            v.note_gain_db += channel.gain_db;
            v.calc_pitch_ratio(channel.pitch_shift(), rate);
            if newpan <= -0.5 {
                v.pan_left = 1.0;
                v.pan_right = 0.0;
            } else if newpan >= 0.5 {
                v.pan_left = 0.0;
                v.pan_right = 1.0;
            } else {
                v.pan_left = (0.5 - newpan).sqrt();
                v.pan_right = (0.5 + newpan).sqrt();
            }

            v.source_sample_position = f64::from(region.offset);

            let do_loop = region.loop_mode != LOOP_NONE && region.loop_start < region.loop_end;
            v.loop_start = if do_loop { region.loop_start } else { 0 };
            v.loop_end = if do_loop { region.loop_end } else { 0 };

            v.ampenv.setup(&region.ampenv, key, midi_velocity, true, rate);
            v.modenv.setup(&region.modenv, key, midi_velocity, false, rate);

            let lowpass_fc = if region.initial_filter_fc <= 13500 {
                cents_to_hertz(region.initial_filter_fc as f32) / rate
            } else {
                1.0
            };
            let q_db = region.initial_filter_q as f32 / 10.0;
            v.lowpass.q_inv = 1.0 / 10.0f64.powf(f64::from(q_db) / 20.0);
            v.lowpass.z1 = 0.0;
            v.lowpass.z2 = 0.0;
            v.lowpass.active = lowpass_fc < 0.499;
            if v.lowpass.active {
                v.lowpass.setup(lowpass_fc);
            }

            v.modlfo.setup(region.delay_mod_lfo, region.freq_mod_lfo, rate);
            v.viblfo.setup(region.delay_vib_lfo, region.freq_vib_lfo, rate);
        }
    }

    /// tsf_channel_note_off on channel 0.
    fn note_off(&mut self, key: i32) {
        let rate = self.out_rate;
        let (mut first, mut last): (Option<usize>, usize) = (None, 0);
        for (i, v) in self.voices.iter().enumerate() {
            if v.playing_preset == -1
                || v.playing_channel != 0
                || v.playing_key != key
                || v.ampenv.segment >= SEG_RELEASE
                || v.held_sustain != 0
            {
                continue;
            }
            match first {
                Some(f) if v.play_index >= self.voices[f].play_index => {
                    if v.play_index == self.voices[f].play_index {
                        last = i;
                    }
                }
                _ => {
                    first = Some(i);
                    last = i;
                }
            }
        }
        let Some(first) = first else { return };
        let first_index = self.voices[first].play_index;
        let sustain = self.channel.sustain;
        for i in first..=last {
            let v = &mut self.voices[i];
            if i != first
                && i != last
                && (v.play_index != first_index
                    || v.playing_preset == -1
                    || v.playing_channel != 0
                    || v.playing_key != key
                    || v.ampenv.segment >= SEG_RELEASE)
            {
                continue;
            }
            if sustain {
                v.held_sustain = 1;
            } else {
                Self::voice_end(v, rate);
            }
        }
    }

    /// tsf_channel_note_off_all.
    fn note_off_all(&mut self) {
        let rate = self.out_rate;
        for v in self.voices.iter_mut() {
            if v.playing_preset != -1 && v.playing_channel == 0 && v.ampenv.segment < SEG_RELEASE {
                Self::voice_end(v, rate);
            }
        }
    }

    /// tsf_channel_sounds_off_all.
    fn sounds_off_all(&mut self) {
        let rate = self.out_rate;
        for v in self.voices.iter_mut() {
            if v.playing_preset != -1
                && v.playing_channel == 0
                && (v.ampenv.segment < SEG_RELEASE || v.ampenv.p.release != 0.0)
            {
                Self::voice_end_quick(v, rate);
            }
        }
    }

    /// tsf_channel_applypitch.
    fn apply_pitch(&mut self) {
        let shift = self.channel.pitch_shift();
        let rate = self.out_rate;
        for v in self.voices.iter_mut() {
            if v.playing_preset != -1 && v.playing_channel == 0 {
                v.calc_pitch_ratio(shift, rate);
            }
        }
    }

    fn set_pitch_wheel(&mut self, value: i32) {
        if i32::from(self.channel.pitch_wheel) == value {
            return;
        }
        self.channel.pitch_wheel = value as u16;
        self.apply_pitch();
    }

    fn set_pitch_range(&mut self, range: f32) {
        if self.channel.pitch_range == range {
            return;
        }
        self.channel.pitch_range = range;
        if self.channel.pitch_wheel != 8192 {
            self.apply_pitch();
        }
    }

    fn set_tuning(&mut self, tuning: f32) {
        if self.channel.tuning == tuning {
            return;
        }
        self.channel.tuning = tuning;
        self.apply_pitch();
    }

    fn set_pan(&mut self, pan: f32) {
        for v in self.voices.iter_mut() {
            if v.playing_preset != -1 && v.playing_channel == 0 {
                let newpan = v.region().pan + pan - 0.5;
                if newpan <= -0.5 {
                    v.pan_left = 1.0;
                    v.pan_right = 0.0;
                } else if newpan >= 0.5 {
                    v.pan_left = 0.0;
                    v.pan_right = 1.0;
                } else {
                    v.pan_left = (0.5 - newpan).sqrt();
                    v.pan_right = (0.5 + newpan).sqrt();
                }
            }
        }
        self.channel.pan_offset = pan - 0.5;
    }

    fn set_volume(&mut self, volume: f32) {
        let gain_db = gain_to_decibels(volume);
        if gain_db == self.channel.gain_db {
            return;
        }
        let change = gain_db - self.channel.gain_db;
        for v in self.voices.iter_mut() {
            if v.playing_preset != -1 && v.playing_channel == 0 {
                v.note_gain_db += change;
            }
        }
        self.channel.gain_db = gain_db;
    }

    fn set_sustain(&mut self, on: bool) {
        if self.channel.sustain == on {
            return;
        }
        self.channel.sustain = on;
        if on {
            return;
        }
        let rate = self.out_rate;
        for v in self.voices.iter_mut() {
            if v.playing_preset != -1 && v.playing_channel == 0 && v.ampenv.segment < SEG_RELEASE && v.held_sustain != 0 {
                Self::voice_end(v, rate);
            }
        }
    }

    /// tsf_channel_midi_control on channel 0.
    fn midi_control(&mut self, controller: i32, value: i32) {
        let c = &mut self.channel;
        enum Then {
            Volume,
            Pan,
            Data,
        }
        let then = match controller {
            7 => {
                c.midi_volume = ((i32::from(c.midi_volume) & 0x7F) | (value << 7)) as u16;
                Then::Volume
            }
            39 => {
                c.midi_volume = ((i32::from(c.midi_volume) & 0x3F80) | value) as u16;
                Then::Volume
            }
            11 => {
                c.midi_expression = ((i32::from(c.midi_expression) & 0x7F) | (value << 7)) as u16;
                Then::Volume
            }
            43 => {
                c.midi_expression = ((i32::from(c.midi_expression) & 0x3F80) | value) as u16;
                Then::Volume
            }
            10 => {
                c.midi_pan = ((i32::from(c.midi_pan) & 0x7F) | (value << 7)) as u16;
                Then::Pan
            }
            42 => {
                c.midi_pan = ((i32::from(c.midi_pan) & 0x3F80) | value) as u16;
                Then::Pan
            }
            6 => {
                c.midi_data = (((i32::from(c.midi_data) & 0x7F) | (value << 7)) as u16) & 0x3FFF;
                Then::Data
            }
            38 => {
                c.midi_data = (((i32::from(c.midi_data) & 0x3F80) | value) as u16) & 0x3FFF;
                Then::Data
            }
            0 => {
                c.bank = (0x8000 | value) as u16;
                return;
            }
            32 => {
                let high = if c.bank & 0x8000 != 0 { (i32::from(c.bank) & 0x7F) << 7 } else { 0 };
                c.bank = (high | value) as u16;
                return;
            }
            101 => {
                let rpn = if c.midi_rpn == 0xFFFF { 0 } else { i32::from(c.midi_rpn) };
                c.midi_rpn = ((rpn & 0x7F) | (value << 7)) as u16;
                return;
            }
            100 => {
                let rpn = if c.midi_rpn == 0xFFFF { 0 } else { i32::from(c.midi_rpn) };
                c.midi_rpn = ((rpn & 0x3F80) | value) as u16;
                return;
            }
            98 | 99 => {
                c.midi_rpn = 0xFFFF;
                return;
            }
            64 => {
                self.set_sustain(value >= 64);
                return;
            }
            120 => {
                self.sounds_off_all();
                return;
            }
            123 => {
                self.note_off_all();
                return;
            }
            121 => {
                c.midi_volume = 16383;
                c.midi_expression = 16383;
                c.midi_pan = 8192;
                c.bank = 0;
                c.midi_rpn = 0xFFFF;
                c.midi_data = 0;
                self.set_volume(1.0);
                self.set_pan(0.5);
                self.set_pitch_range(2.0);
                self.set_tuning(0.0);
                return;
            }
            _ => return,
        };
        match then {
            Then::Volume => {
                let c = self.channel;
                // Cubed: TinySoundFont's MIDI volume curve.
                self.set_volume(((f32::from(c.midi_volume) / 16383.0) * (f32::from(c.midi_expression) / 16383.0)).powf(3.0));
            }
            Then::Pan => {
                let pan = f32::from(self.channel.midi_pan) / 16383.0;
                self.set_pan(pan);
            }
            Then::Data => {
                let c = self.channel;
                if c.midi_rpn == 0 {
                    self.set_pitch_range(f32::from(c.midi_data >> 7) + 0.01 * f32::from(c.midi_data & 0x7F));
                } else if c.midi_rpn == 1 {
                    self.set_tuning((c.tuning as i32) as f32 + (f32::from(c.midi_data) - 8192.0) / 8192.0);
                } else if c.midi_rpn == 2 && controller == 6 {
                    self.set_tuning((value as f32 - 64.0) + (c.tuning - (c.tuning as i32) as f32));
                }
            }
        }
    }

    /// tsf_voice_render, unweaved: `out` holds `n` samples left, then `n`
    /// right.
    fn voice_render(v: &mut Voice, input: &[f32], rate: f32, out: &mut [f32], n: usize) {
        let region = *v.region();
        let at = |i: u32| input.get(i as usize).copied().unwrap_or(0.0);

        let update_mod_env = region.mod_env_to_pitch != 0 || region.mod_env_to_filter_fc != 0;
        let update_mod_lfo = v.modlfo.delta != 0.0
            && (region.mod_lfo_to_pitch != 0 || region.mod_lfo_to_filter_fc != 0 || region.mod_lfo_to_volume != 0);
        let update_vib_lfo = v.viblfo.delta != 0.0 && region.vib_lfo_to_pitch != 0;
        let is_looping = v.loop_start < v.loop_end;
        let (loop_start, loop_end) = (v.loop_start, v.loop_end);
        let sample_end = f64::from(region.end);
        let loop_end_d = f64::from(loop_end) + 1.0;
        let mut position = v.source_sample_position;
        let mut lowpass = v.lowpass;

        let dynamic_lowpass = region.mod_lfo_to_filter_fc != 0 || region.mod_env_to_filter_fc != 0;
        let (initial_fc, mod_lfo_to_fc, mod_env_to_fc) = if dynamic_lowpass {
            (region.initial_filter_fc as f32, region.mod_lfo_to_filter_fc as f32, region.mod_env_to_filter_fc as f32)
        } else {
            (0.0, 0.0, 0.0)
        };

        let dynamic_pitch = region.mod_lfo_to_pitch != 0 || region.mod_env_to_pitch != 0 || region.vib_lfo_to_pitch != 0;
        let (mut pitch_ratio, mod_lfo_to_pitch, vib_lfo_to_pitch, mod_env_to_pitch) = if dynamic_pitch {
            (0.0, region.mod_lfo_to_pitch as f32, region.vib_lfo_to_pitch as f32, region.mod_env_to_pitch as f32)
        } else {
            (timecents_to_secs_d(v.pitch_input_timecents) * v.pitch_output_factor, 0.0, 0.0, 0.0)
        };

        let dynamic_gain = region.mod_lfo_to_volume != 0;
        let (mut note_gain, mod_lfo_to_volume) = if dynamic_gain {
            (0.0f32, region.mod_lfo_to_volume as f32 * 0.1)
        } else {
            (decibels_to_gain(v.note_gain_db), 0.0)
        };

        let (left, right) = out.split_at_mut(n);
        let mut o = 0usize;
        let mut remaining = n as i32;
        while remaining != 0 {
            let mut block = remaining.min(EFFECT_BLOCK);
            remaining -= block;

            if dynamic_lowpass {
                let fres = initial_fc + v.modlfo.level * mod_lfo_to_fc + v.modenv.level * mod_env_to_fc;
                let fc = if fres <= 13500.0 { cents_to_hertz(fres) / rate } else { 1.0 };
                lowpass.active = fc < 0.499;
                if lowpass.active {
                    lowpass.setup(fc);
                }
            }

            if dynamic_pitch {
                pitch_ratio = timecents_to_secs_d(
                    v.pitch_input_timecents
                        + f64::from(
                            v.modlfo.level * mod_lfo_to_pitch + v.viblfo.level * vib_lfo_to_pitch + v.modenv.level * mod_env_to_pitch,
                        ),
                ) * v.pitch_output_factor;
            }

            if dynamic_gain {
                note_gain = decibels_to_gain(v.note_gain_db + (v.modlfo.level * mod_lfo_to_volume));
            }

            let gain_mono = note_gain * v.ampenv.level;

            v.ampenv.process(block, rate);
            if update_mod_env {
                v.modenv.process(block, rate);
            }
            if update_mod_lfo {
                v.modlfo.process(block);
            }
            if update_vib_lfo {
                v.viblfo.process(block);
            }

            let gain_left = gain_mono * v.pan_left;
            let gain_right = gain_mono * v.pan_right;
            while block > 0 && position < sample_end {
                block -= 1;
                let pos = position as u32;
                let next = if pos >= loop_end && is_looping { loop_start } else { pos.wrapping_add(1) };

                let alpha = (position - f64::from(pos)) as f32;
                let mut val = at(pos) * (1.0 - alpha) + at(next) * alpha;

                if lowpass.active {
                    val = lowpass.process(f64::from(val));
                }

                left[o] += val * gain_left;
                right[o] += val * gain_right;
                o += 1;

                position += pitch_ratio;
                if position >= loop_end_d && is_looping {
                    position -= f64::from(loop_end - loop_start) + 1.0;
                }
            }

            if position >= sample_end || v.ampenv.segment == SEG_DONE {
                v.playing_preset = -1;
                return;
            }
        }

        v.source_sample_position = position;
        if lowpass.active || dynamic_lowpass {
            v.lowpass = lowpass;
        }
    }

    /// SoundFontKernel::renderSegment: TinySoundFont's render in pieces of
    /// at most the scratch, copied out (folded to one channel for a mono
    /// output).
    fn render_segment(&mut self, channels: &mut [&mut [f32]], mut start: usize, mut num: usize) {
        let font = self.view();
        let input = font.samples();
        let rate = self.out_rate;
        while num > 0 {
            let chunk = num.min(self.scratch_samples);
            let out = &mut self.scratch[..2 * chunk];
            out.fill(0.0);
            for v in self.voices.iter_mut() {
                if v.playing_preset != -1 {
                    Self::voice_render(v, input, rate, out, chunk);
                }
            }
            channels[0][start..start + chunk].copy_from_slice(&out[..chunk]);
            if channels.len() > 1 {
                channels[1][start..start + chunk].copy_from_slice(&out[chunk..2 * chunk]);
            } else {
                for (d, s) in channels[0][start..start + chunk].iter_mut().zip(&out[chunk..2 * chunk]) {
                    *d += *s;
                }
            }
            start += chunk;
            num -= chunk;
        }
    }

    /// SoundFontKernel::handleMidi, decoded as juce::MidiMessage's
    /// predicates decode it. Every message lands on channel 0.
    fn handle(&mut self, m: &MidiMessage) {
        let [d0, d1, d2] = [m.data[0], m.data[1], m.data[2]];
        let kind = d0 & 0xf0;
        if kind == 0x90 && d2 != 0 {
            let preset = i32::from(self.channel.preset_index);
            self.note_on(preset, i32::from(d1), f32::from(d2) * (1.0f32 / 127.0));
        } else if kind == 0x80 || (kind == 0x90 && d2 == 0) {
            self.note_off(i32::from(d1));
        } else if kind == 0xb0 && d1 == 120 {
            self.sounds_off_all();
        } else if kind == 0xb0 && d1 == 123 {
            self.note_off_all();
        } else if kind == 0xe0 {
            self.set_pitch_wheel(i32::from(d1) | (i32::from(d2) << 7));
        } else if kind == 0xb0 {
            // Bank select stays the model's, as in the C++.
            if d1 != 0 && d1 != 32 {
                self.midi_control(i32::from(d1), i32::from(d2));
            }
        }
    }

    /// The font playing now (for the web page's preset list).
    pub fn font(&self) -> Option<FontView> {
        self.font
    }
}

/// A native player's font and preset, from its patch: the font lent by the
/// host (none: silence), the preset already fallen back to the font's first
/// if it lacks the one asked for.
pub struct FontChoice {
    font: Option<(Lent, FontView)>,
    bank: i32,
    program: i32,
}

/// What `build` makes, for `SoundFont::take_built`: the new choice, and in
/// its place afterwards the one it replaced, which leaves the audio thread
/// here.
struct BuiltFont {
    choice: Option<Box<FontChoice>>,
}

// The patch: the generator's file and preset (carve-daw's
// Generator::getSoundFontFile). `modified` is the file's time, so a file
// rewritten makes another patch, and the host lends what it loads afresh.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct PatchSpec {
    path: String,
    // Only to tell a rewritten file's patch from the last.
    #[serde(default, rename = "modified")]
    _modified: Exact,
    bank: i32,
    program: i32,
}

/// The port's `effects::Port::build`: the font the patch names, lent by the
/// host, and its preset -- or, as carve-daw's setSoundFontSource has it, the
/// font's first (by bank, then program) when it has no such preset. No font
/// (no file, or one the host cannot read) plays silence. Nothing when the
/// patch is the one built already.
pub fn build(
    patch: &serde_json::Value,
    old: Option<&serde_json::Value>,
    _sample_rate: f64,
    host: Option<&CarveInstrumentHost>,
) -> Result<Option<Built>, String> {
    if old == Some(patch) {
        return Ok(None);
    }
    let spec: PatchSpec = serde_json::from_value(patch.clone()).map_err(|e| format!("SF2 patch: {e}"))?;
    let font = if spec.path.is_empty() { None } else { hosted::lend_font(host, &spec.path) };
    let (mut bank, mut program) = (spec.bank, spec.program);
    if let Some((_, view)) = &font {
        let presets = view.presets();
        let key = |p: &Preset| (i32::from(p.bank), i32::from(p.preset));
        if !presets.iter().any(|p| key(p) == (bank, program))
            && let Some(first) = presets.iter().map(key).min()
        {
            (bank, program) = first;
        }
    }
    Ok(Some(Box::new(BuiltFont { choice: Some(Box::new(FontChoice { font, bank, program })) })))
}

impl FontChoice {
    fn view(&self) -> Option<FontView> {
        self.font.as_ref().map(|(_, v)| *v)
    }
}

impl KernelEffect for SoundFont {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        self.sample_rate = sample_rate;
        self.scratch_samples = max_block.max(512);
        self.scratch = vec![0.0; self.scratch_samples * 2];
        // Silence until the host hands the font again (it does, before the
        // next block): a prepared kernel starts from fresh voices.
        self.font = None;
        for v in self.voices.iter_mut() {
            *v = Voice::default();
        }
        // Played natively, the font held is handed again, as the kernel's
        // bridge hands its source after a prepare.
        if let Some(held) = self.held.take() {
            self.set_font(held.view(), held.bank, held.program);
            self.held = Some(held);
        }
    }

    fn take_built(&mut self, built: &mut Built) {
        let Some(b) = built.downcast_mut::<BuiltFont>() else { return };
        let Some(new) = b.choice.as_deref() else { return };
        // The same font changes only the preset; the voices of another stop
        // here, before the old font goes back to the host with `built`.
        self.set_font(new.view(), new.bank, new.program);
        std::mem::swap(&mut self.held, &mut b.choice);
    }

    /// A font and preset, as the kernel takes a new Source. The same font
    /// changes only the channel's preset and what sounds goes on; another
    /// (or the first after a prepare) starts fresh voices and a fresh
    /// channel at this rate, as the kernel's new copy of a font does. The
    /// views must stay valid until a later call hands another font.
    fn set_font(&mut self, font: Option<FontView>, bank: i32, preset: i32) {
        let same = matches!((self.font, font), (Some(a), Some(b)) if a.presets == b.presets);
        if same {
            self.set_bank_preset(bank, preset);
            return;
        }
        for v in self.voices.iter_mut() {
            *v = Voice::default();
        }
        self.voice_play_index = 0;
        self.channel = Channel::FRESH;
        self.font = font;
        self.out_rate = {
            let rate = round_to_int(self.sample_rate);
            if rate >= 1 { rate as f32 } else { 44100.0 }
        };
        self.set_bank_preset(bank, preset);
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], _params: &[f32], ctx: &Context) {
        for c in channels.iter_mut() {
            c.fill(0.0);
        }
        if channels.is_empty() || self.font.is_none() || self.scratch_samples == 0 {
            return;
        }
        let num_samples = channels[0].len();

        if ctx.all_notes_off {
            self.sounds_off_all();
        }

        let mut pos = 0usize;
        for m in ctx.midi {
            let at = jlimit(0, num_samples as i32, round_to_int(m.time * self.sample_rate)) as usize;
            if at > pos {
                self.render_segment(channels, pos, at - pos);
                pos = at;
            }
            self.handle(m);
        }
        if pos < num_samples {
            self.render_segment(channels, pos, num_samples - pos);
        }
    }
}

/// A tiny font made here, for the web page (which has no file until one is
/// dropped on it): one-cycle waves at 441 Hz (a sine, a saw, a square, each
/// summed from its partials and looped), as four presets -- a sine, a plucked
/// saw through a closing filter, an organ, and a slow pad with vibrato.
pub fn built_in() -> Font {
    const CYCLE: usize = 100; // 441 Hz at 44.1 kHz
    const CYCLES: usize = 8;
    let wave = |partial: &dyn Fn(usize) -> f64| -> Vec<i16> {
        (0..CYCLE * CYCLES)
            .map(|i| {
                let phase = (i % CYCLE) as f64 / CYCLE as f64 * std::f64::consts::TAU;
                let v: f64 = (1..=24).map(|k| partial(k) * (phase * k as f64).sin()).sum();
                (v * 0.5 * 32767.0).round().clamp(-32768.0, 32767.0) as i16
            })
            .collect()
    };
    let waves = [
        wave(&|k| if k == 1 { 1.0 } else { 0.0 }),
        wave(&|k| 0.55 / k as f64),
        wave(&|k| if k % 2 == 1 { 0.75 / k as f64 } else { 0.0 }),
    ];
    let mut samples = Vec::new();
    let mut headers = Vec::new();
    for w in &waves {
        let start = samples.len() as u32;
        samples.extend_from_slice(w);
        let end = samples.len() as u32;
        // 69 is 440 Hz: the 441 Hz cycle plays sharp by four cents, which
        // the sample header's correction takes back.
        headers.push((start, end, start, end, 44100, 69, -4));
        samples.extend(std::iter::repeat_n(0, 46));
    }
    // Seconds as SF2 timecents.
    let tc = |seconds: f64| ((1200.0 * seconds.log2()).round() as i16) as u16;
    let bytes = write_sf2(
        &[
            ("Sine", 0, 0, vec![vec![(54, 1), (34, tc(0.01)), (38, tc(0.25)), (53, 0)]]),
            (
                "Pluck",
                0,
                1,
                vec![vec![
                    (54, 1),
                    (36, tc(1.2)),
                    (37, 1000),
                    (38, tc(0.3)),
                    (8, 5000),
                    (11, 5000),
                    (28, tc(0.4)),
                    (29, 1000),
                    (53, 1),
                ]],
            ),
            ("Organ", 0, 2, vec![vec![(54, 1), (34, tc(0.01)), (38, tc(0.1)), (48, 30), (53, 2)]]),
            (
                "Pad",
                0,
                3,
                vec![vec![
                    (54, 1),
                    (34, tc(0.6)),
                    (38, tc(1.5)),
                    (8, 7500),
                    (6, 12),
                    (24, ((1200.0 * (5.0f64 / 8.176).log2()).round() as i16) as u16),
                    (23, tc(0.1)),
                    (53, 1),
                ]],
            ),
        ],
        &samples,
        &headers,
    );
    font::parse(&bytes).expect("the built-in font reads")
}

/// A preset to write: its name, bank, program and zones, each zone its
/// instrument generators as (operator, amount).
pub type PresetSpec<'a> = (&'a str, u16, u16, Vec<Vec<(u16, u16)>>);

/// An SF2 file's bytes: presets of (name, bank, program, zones), each zone
/// its instrument generators as (operator, amount), a sample id (53) among
/// them; samples as shorts, each sample header (start, end, loop start, loop
/// end, rate, root key, pitch correction in cents). One instrument per preset. For the tests and the
/// web page's built-in sound; the 46 zeros the format wants after the
/// samples are added here.
pub fn write_sf2(
    presets: &[PresetSpec],
    samples: &[i16],
    shdrs: &[(u32, u32, u32, u32, u32, u8, i8)],
) -> Vec<u8> {
    fn chunk(id: &[u8; 4], body: &[u8]) -> Vec<u8> {
        let mut out = id.to_vec();
        out.extend_from_slice(&(body.len() as u32).to_le_bytes());
        out.extend_from_slice(body);
        if body.len() % 2 == 1 {
            out.push(0);
        }
        out
    }
    fn list(kind: &[u8; 4], chunks: &[Vec<u8>]) -> Vec<u8> {
        let mut body = kind.to_vec();
        for c in chunks {
            body.extend_from_slice(c);
        }
        chunk(b"LIST", &body)
    }
    fn name(n: &str) -> [u8; 20] {
        let mut out = [0u8; 20];
        for (i, b) in n.bytes().take(19).enumerate() {
            out[i] = b;
        }
        out
    }

    let (mut phdr, mut pbag, mut pgen, mut inst, mut ibag, mut igen) = (vec![], vec![], vec![], vec![], vec![], vec![]);
    let (mut pgen_n, mut ibag_n, mut igen_n) = (0u16, 0u16, 0u16);
    for (i, (n, bank, program, zones)) in presets.iter().enumerate() {
        phdr.extend_from_slice(&name(n));
        phdr.extend_from_slice(&program.to_le_bytes());
        phdr.extend_from_slice(&bank.to_le_bytes());
        phdr.extend_from_slice(&(i as u16).to_le_bytes());
        phdr.extend_from_slice(&[0u8; 12]);
        pbag.extend_from_slice(&pgen_n.to_le_bytes());
        pbag.extend_from_slice(&0u16.to_le_bytes());
        pgen.extend_from_slice(&41u16.to_le_bytes());
        pgen.extend_from_slice(&(i as u16).to_le_bytes());
        pgen_n += 1;

        inst.extend_from_slice(&name(n));
        inst.extend_from_slice(&ibag_n.to_le_bytes());
        for zone in zones {
            ibag.extend_from_slice(&igen_n.to_le_bytes());
            ibag.extend_from_slice(&0u16.to_le_bytes());
            ibag_n += 1;
            for (oper, amount) in zone {
                igen.extend_from_slice(&oper.to_le_bytes());
                igen.extend_from_slice(&amount.to_le_bytes());
                igen_n += 1;
            }
        }
    }
    // The terminal records.
    phdr.extend_from_slice(&name("EOP"));
    phdr.extend_from_slice(&[0u8; 4]);
    phdr.extend_from_slice(&(presets.len() as u16).to_le_bytes());
    phdr.extend_from_slice(&[0u8; 12]);
    pbag.extend_from_slice(&pgen_n.to_le_bytes());
    pbag.extend_from_slice(&0u16.to_le_bytes());
    pgen.extend_from_slice(&[0u8; 4]);
    inst.extend_from_slice(&name("EOI"));
    inst.extend_from_slice(&ibag_n.to_le_bytes());
    ibag.extend_from_slice(&igen_n.to_le_bytes());
    ibag.extend_from_slice(&0u16.to_le_bytes());
    igen.extend_from_slice(&[0u8; 4]);

    let mut shdr = vec![];
    for (i, (start, end, ls, le, rate, root, correction)) in shdrs.iter().enumerate() {
        shdr.extend_from_slice(&name(&format!("s{i}")));
        for v in [start, end, ls, le, rate] {
            shdr.extend_from_slice(&v.to_le_bytes());
        }
        shdr.extend_from_slice(&[*root, *correction as u8, 0, 0, 1, 0]);
    }
    shdr.extend_from_slice(&name("EOS"));
    shdr.extend_from_slice(&[0u8; 26]);

    let mut smpl = Vec::with_capacity(samples.len() * 2 + 92);
    for s in samples.iter().chain(std::iter::repeat_n(&0i16, 46)) {
        smpl.extend_from_slice(&s.to_le_bytes());
    }

    let ifil = chunk(b"ifil", &[2, 0, 1, 0]);
    let body = [
        b"sfbk".to_vec(),
        list(b"INFO", &[ifil]),
        list(b"sdta", &[chunk(b"smpl", &smpl)]),
        list(
            b"pdta",
            &[
                chunk(b"phdr", &phdr),
                chunk(b"pbag", &pbag),
                chunk(b"pmod", &[0u8; 10]),
                chunk(b"pgen", &pgen),
                chunk(b"inst", &inst),
                chunk(b"ibag", &ibag),
                chunk(b"imod", &[0u8; 10]),
                chunk(b"igen", &igen),
                chunk(b"shdr", &shdr),
            ],
        ),
    ]
    .concat();
    chunk(b"RIFF", &body)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sine_font() -> Font {
        let samples: Vec<i16> = (0..4410).map(|i| ((i as f32 * 2.0 * std::f32::consts::PI / 100.0).sin() * 20000.0) as i16).collect();
        let bytes = write_sf2(
            &[("Sine", 0, 0, vec![vec![(54, 1), (38, (-2000i16) as u16), (53, 0)]])],
            &samples,
            &[(0, 4400, 100, 4300, 44100, 69, 0)],
        );
        font::parse(&bytes).expect("parses")
    }

    fn play(s: &mut SoundFont, midi: &[MidiMessage], n: usize) -> (Vec<f32>, Vec<f32>) {
        let (mut l, mut r) = (vec![0.0; n], vec![0.0; n]);
        let ctx = Context { midi, ..Context::IDLE };
        s.process_with(&mut [&mut l, &mut r], &[], &ctx);
        (l, r)
    }

    // A font of two presets whose first in the file is not the first by
    // bank and program, as a fake host lends it.
    fn two_preset_font() -> Font {
        let samples: Vec<i16> = (0..4410).map(|i| ((i as f32 * 2.0 * std::f32::consts::PI / 100.0).sin() * 20000.0) as i16).collect();
        let zone = || vec![vec![(54, 1), (53, 0)]];
        let bytes = write_sf2(&[("High", 1, 5, zone()), ("Low", 0, 7, zone())], &samples, &[(0, 4400, 100, 4300, 44100, 69, 0)]);
        font::parse(&bytes).expect("parses")
    }

    unsafe extern "C" fn lend(context: *mut std::ffi::c_void, path: *const std::ffi::c_char, out: *mut FontView) -> *mut std::ffi::c_void {
        let path = unsafe { std::ffi::CStr::from_ptr(path) }.to_str().unwrap();
        if path != "/font.sf2" {
            return std::ptr::null_mut();
        }
        unsafe { *out = (*context.cast::<Font>()).view() };
        context
    }

    unsafe extern "C" fn release(_: *mut std::ffi::c_void) {}

    #[test]
    fn a_native_patch_plays_the_lent_font_and_falls_back_to_its_first_preset() {
        let font = two_preset_font();
        let host = hosted::lending_host((&font as *const Font).cast_mut().cast(), None, Some(lend), release);
        let patch = |path: &str, bank: i32, program: i32| serde_json::json!({ "path": path, "modified": "7", "bank": bank, "program": program });
        let choice = |p: &serde_json::Value| {
            let built = build(p, None, 44100.0, Some(&host)).unwrap().unwrap();
            let c = built.downcast_ref::<BuiltFont>().unwrap().choice.as_ref().unwrap();
            (c.font.is_some(), c.bank, c.program)
        };
        assert_eq!(choice(&patch("/font.sf2", 1, 5)), (true, 1, 5), "a preset it has");
        assert_eq!(choice(&patch("/font.sf2", 0, 99)), (true, 0, 7), "the first by bank, then program");
        assert_eq!(choice(&patch("/gone.sf2", 0, 99)), (false, 0, 99), "no font: silence");
        assert_eq!(choice(&patch("", 2, 3)), (false, 2, 3));
        let p = patch("/font.sf2", 0, 99);
        assert!(build(&p, Some(&p), 44100.0, Some(&host)).unwrap().is_none(), "nothing new");

        // Played: as the kernel handed the fallen-back preset, and again so
        // after a prepare (the font held is handed again).
        let mut native = SoundFont::default();
        native.prepare(44100.0, 512);
        let mut built = build(&p, None, 44100.0, Some(&host)).unwrap().unwrap();
        native.take_built(&mut built);
        let mut reference = SoundFont::default();
        reference.prepare(44100.0, 512);
        reference.set_font(Some(font.view()), 0, 7);
        let note = [MidiMessage::short(0.0, [0x90, 69, 100])];
        let played = play(&mut native, &note, 2048);
        assert!(played.0.iter().any(|x| x.abs() > 0.1));
        assert_eq!(played, play(&mut reference, &note, 2048));
        native.prepare(44100.0, 512);
        reference.prepare(44100.0, 512);
        reference.set_font(Some(font.view()), 0, 7);
        assert_eq!(play(&mut native, &note, 2048), play(&mut reference, &note, 2048));
    }

    #[test]
    fn plays_a_looped_note_and_lets_it_go() {
        let font = sine_font();
        let mut s = SoundFont::default();
        s.prepare(44100.0, 512);
        s.set_font(Some(font.view()), 0, 0);
        let (l, r) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 69, 100])], 8192);
        assert!(l.iter().any(|x| x.abs() > 0.1) && r.iter().any(|x| x.abs() > 0.1));
        // Looped: still sounding past the sample's length.
        let (l, _) = play(&mut s, &[], 8192);
        assert!(l.iter().any(|x| x.abs() > 0.1));
        // Let go, the release runs out.
        play(&mut s, &[MidiMessage::short(0.0, [0x80, 69, 0])], 44100);
        let (l, _) = play(&mut s, &[], 512);
        assert!(l.iter().all(|x| x.abs() < 1e-4));
    }

    #[test]
    fn the_built_in_font_plays_each_preset() {
        let font = built_in();
        assert_eq!(font.presets().iter().map(|p| p.name()).collect::<Vec<_>>(), ["Sine", "Pluck", "Organ", "Pad"]);
        for p in font.presets() {
            let mut s = SoundFont::default();
            s.prepare(48000.0, 512);
            s.set_font(Some(font.view()), i32::from(p.bank), i32::from(p.preset));
            let mut peak = 0.0f32;
            for b in 0..40 {
                let midi = if b == 0 { vec![MidiMessage::short(0.0, [0x90, 60, 110])] } else { vec![] };
                let (l, _) = play(&mut s, &midi, 512);
                peak = l.iter().fold(peak, |m, x| m.max(x.abs()));
            }
            assert!(peak > 0.05 && peak < 1.5, "{}: peak {peak}", p.name());
        }
    }

    #[test]
    fn a_broken_font_reads_and_plays_without_panicking() {
        // The page reads whatever is dropped on it: bytes of the built-in
        // font's file, overwritten and cut at random, must read as a font
        // or as none, and a font read must play.
        let samples: Vec<i16> = (0..2000).map(|i| ((i as f32 * 0.07).sin() * 9000.0) as i16).collect();
        let good = write_sf2(
            &[("A", 0, 0, vec![vec![(43, 0x7f00), (54, 1), (8, 6000), (5, 300), (22, 100), (53, 0)], vec![(53, 1)]])],
            &samples,
            &[(0, 1500, 200, 1400, 44100, 60, 0), (1500, 2000, 1600, 1900, 22050, 72, 5)],
        );
        let mut seed = 0x2545_f491u32;
        let mut next = move || {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            seed
        };
        for _ in 0..3000 {
            let mut bytes = good.clone();
            for _ in 0..1 + next() % 8 {
                let at = next() as usize % bytes.len();
                bytes[at] = next() as u8;
            }
            if next() % 4 == 0 {
                bytes.truncate(next() as usize % bytes.len());
            }
            if let Some(font) = font::parse(&bytes) {
                let mut s = SoundFont::default();
                s.prepare(44100.0, 256);
                let first = font.presets().first().map_or((0, 0), |p| (i32::from(p.bank), i32::from(p.preset)));
                s.set_font(Some(font.view()), first.0, first.1);
                play(&mut s, &[MidiMessage::short(0.0, [0x90, 60, 100]), MidiMessage::short(0.0, [0x90, 90, 30])], 256);
                play(&mut s, &[MidiMessage::short(0.0, [0x80, 60, 0])], 256);
            }
        }
    }

    #[test]
    fn silent_without_a_font_and_after_a_prepare() {
        let mut s = SoundFont::default();
        s.prepare(48000.0, 256);
        let (l, _) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 60, 100])], 256);
        assert!(l.iter().all(|&x| x == 0.0));
    }
}
