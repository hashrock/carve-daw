//! The Electric Bass, carve-daw's fingered bass resynthesised from a 400KB
//! analysis of a CC0 recording (src/plugins/ElectricBassKernel.cpp), ported
//! line for line: the voices and the bassist's left hand (hammer-ons,
//! pull-offs, slides and trills, a pluck marked in the piano roll), the
//! decoder that plays a note (decoder.rs) and the amp after it (amp.rs).
//!
//! It is played as a ported kernel (effects::PORTS, through ffi_effects and
//! carve-daw's kernels::RustPort), as Slate is: the app keeps the parameter
//! table and hands the notes over as MIDI in `Context::midi`, with the
//! techniques the piano roll marks as SysEx beside them. The switches that are
//! not parameters come in `Context::inputs`; what the editor reads goes back
//! through `meters`. The arithmetic is the C++'s, in the same order and the
//! same precision, so `carve-render --check-rust-ports` finds the two equal
//! to the bit (the C++ is compiled without fused multiply-add).

pub mod amp;
pub mod decoder;

use std::sync::OnceLock;

use crate::effects::{Context, KernelEffect, MidiMessage, jlimit, jmax, jmin, round_to_int};
use decoder::{Bend, Kit, Options, Spec, Voice};

/// The analysis the app plays, built into the library (the app's own copy
/// is in its BinaryData: assets/instruments/electric-bass.bas).
pub(crate) const KIT_BYTES: &[u8] = include_bytes!("../../../../assets/instruments/electric-bass.bas");

/// The kit, parsed once, the first time a bass is made (off the audio thread).
pub fn kit() -> Option<&'static Kit> {
    static KIT: OnceLock<Option<Kit>> = OnceLock::new();
    KIT.get_or_init(|| Kit::parse(KIT_BYTES)).as_ref()
}

// The parameters, in ElectricBassKernel::Parameter's order.
pub const PICK: usize = 0;
pub const MUTE: usize = 1;
pub const ATTACK: usize = 2;
pub const ATTACK_EQ: usize = 3;
pub const TONE: usize = 4;
pub const BODY: usize = 5;
pub const BUZZ: usize = 6;
pub const SUSTAIN: usize = 7;
pub const SLIDE_TIME: usize = 8;
pub const TAP: usize = 9;
pub const SLIDE_HOLD: usize = 10;
pub const OUT_FRETS: usize = 11;
pub const TUNE: usize = 12;
pub const LEVEL: usize = 13;
pub const AMP_DRIVE: usize = 14;
pub const AMP_BLEND: usize = 15;
pub const AMP_BASS: usize = 16;
pub const AMP_MID: usize = 17;
pub const AMP_MID_FREQ: usize = 18;
pub const AMP_TREBLE: usize = 19;
pub const AMP_LEVEL: usize = 20;
pub const NUM_PARAMS: usize = 21;

// What the host hands over in `Context::inputs` (ElectricBassKernel::PortBridge):
// the Left Hand technique (0 pluck, 1 hammer, 2 slide), Mono, Fretless, Amp.
pub const INPUT_TECHNIQUE: usize = 0;
pub const INPUT_MONO: usize = 1;
pub const INPUT_FRETLESS: usize = 2;
pub const INPUT_AMP_ON: usize = 3;

/// The SysEx id the piano roll's technique marks come with (the
/// non-commercial manufacturer id, then "Cb").
pub const SYSEX_ID: [u8; 3] = [0x7d, 0x43, 0x62];

const MAX_VOICES: usize = 10;
const LOWEST_NOTE: i32 = 12;
const HIGHEST_NOTE: i32 = 96;

// The prototype's timings: the crossfades of a hammer-on, of a slide's start
// and of its landing, and how quickly a plucked note silences the one before
// it on a mono bass.
const HAMMER_FADE: f64 = 0.006;
const SLIDE_IN_FADE: f64 = 0.003;
const ARRIVE_FADE: f64 = 0.025;
const MONO_CUT_SECONDS: f64 = 0.012;
const RELEASE_SECONDS: f64 = 0.03;

/// How close to its end a ringing note still takes a legato move.
const LEGATO_TAIL_SECONDS: f64 = 0.08;

#[derive(Clone, Copy, PartialEq, Eq)]
enum Technique {
    Pluck,
    Hammer,
    Slide,
}

/// What a trigger asked of a note: technique 0 none, else 1 + Technique.
#[derive(Clone, Copy, Default)]
struct Mark {
    technique: i32,
    slide_seconds: f64,
}

/// A trigger waiting for its note-on: the technique (0 none), where it came
/// in samples from the start of this block (negative for an earlier block).
#[derive(Clone, Copy, Default)]
struct PendingTrigger {
    technique: i32,
    position: i32,
    slide_seconds: f64,
}

/// One voice, with the gain moves the prototype made with Web Audio ramps.
#[derive(Default)]
struct PlayVoice {
    voice: Voice,
    active: bool,
    note: i32,
    velocity: f32,

    gv: f64,
    gain: f64,
    ramp_target: f64,
    ramp_step: f64,
    ramp_left: i32,
    die_after_ramp: bool,

    releasing: bool,
    release_coef: f64,

    delay: i32,
    arrival_fade: f64,

    boost: f64,
    boost_coefficient: f64,
    boost_left: i32,

    tap_only: bool,
    next: Option<usize>,
    slide_from: Option<usize>,
    age: u64,
}

impl PlayVoice {
    fn new() -> Self {
        PlayVoice { note: -1, gv: 1.0, release_coef: 1.0, boost: 1.0, boost_coefficient: 1.0, ..PlayVoice::default() }
    }

    fn ramp_to(&mut self, target: f64, seconds: f64, fs: f64, die: bool) {
        self.ramp_target = target;
        self.ramp_left = jmax(1, round_to_int(seconds * fs));
        self.ramp_step = (target - self.gain) / self.ramp_left as f64;
        self.die_after_ramp = die;
        self.releasing = false;
    }

    fn tau(&self) -> f64 {
        self.voice.position() as f64 / self.voice.sample_rate()
    }

    /// The level for the next sample, false once the voice is over.
    fn step_gain(&mut self) -> bool {
        if self.boost_left > 0 {
            self.boost *= self.boost_coefficient;
            self.boost_left -= 1;
        }
        if self.ramp_left > 0 {
            self.gain += self.ramp_step;
            self.ramp_left -= 1;
            if self.ramp_left == 0 {
                self.gain = self.ramp_target;
                if self.die_after_ramp {
                    return false;
                }
            }
        } else if self.releasing {
            self.gain *= self.release_coef;
            if self.gain < 1.0e-4 {
                return false;
            }
        }
        true
    }
}

/// Two different voices, both mutable.
fn two(voices: &mut [PlayVoice], a: usize, b: usize) -> (&mut PlayVoice, &mut PlayVoice) {
    debug_assert_ne!(a, b);
    if a < b {
        let (x, y) = voices.split_at_mut(b);
        (&mut x[a], &mut y[0])
    } else {
        let (x, y) = voices.split_at_mut(a);
        (&mut y[0], &mut x[b])
    }
}

/// The kernel's knobs as the decoder takes them.
fn make_options(p: &[f32]) -> Options {
    let pk = p[PICK];
    Options {
        pick: if pk < 0.03 { 0.0 } else { pk as f64 },
        mute: p[MUTE] as f64,
        attack: p[ATTACK] as f64,
        attack_eq: p[ATTACK_EQ] as f64,
        bright: p[TONE] as f64,
        body: p[BODY] as f64,
        buzz: p[BUZZ] as f64,
        decay: p[SUSTAIN] as f64,
        gain: p[LEVEL] as f64,
        ..Options::default()
    }
}

fn make_amp_settings(p: &[f32]) -> amp::Settings {
    amp::Settings {
        drive: p[AMP_DRIVE],
        blend: p[AMP_BLEND],
        bass_db: p[AMP_BASS],
        mid_db: p[AMP_MID],
        mid_hz: p[AMP_MID_FREQ],
        treble_db: p[AMP_TREBLE],
        level_db: p[AMP_LEVEL],
    }
}

pub struct ElectricBass {
    sample_rate: f64,
    amp: amp::BassAmp,
    voices: Vec<PlayVoice>,
    spec: Spec,
    lead: Option<usize>,
    held: [i32; 128],
    triggers: [PendingTrigger; 128],
    num_held: usize,
    age: u64,
    scratch: Vec<f32>,

    // The switches for the block being processed.
    technique: Technique,
    mono: bool,
    fretless: bool,

    // What the editor reads: the last note started in the block, its
    // velocity and how many started (ElectricBassKernel::publishMeters).
    meters: [f32; 3],
    num_meters: usize,
}

impl Default for ElectricBass {
    fn default() -> Self {
        let mut bass = ElectricBass {
            sample_rate: 44100.0,
            amp: amp::BassAmp::default(),
            voices: Vec::new(),
            spec: Spec::default(),
            lead: None,
            held: [0; 128],
            triggers: [PendingTrigger::default(); 128],
            num_held: 0,
            age: 0,
            scratch: Vec::new(),
            technique: Technique::Hammer,
            mono: true,
            fretless: false,
            meters: [0.0; 3],
            num_meters: 0,
        };
        if let Some(k) = kit() {
            bass.spec.reserve(k);
            for _ in 0..MAX_VOICES {
                let mut v = PlayVoice::new();
                v.voice.reserve(k);
                bass.voices.push(v);
            }
        }
        bass
    }
}

impl ElectricBass {
    fn tune_semitones(p: &[f32]) -> f64 {
        p[TUNE] as f64 / 100.0
    }

    fn kill_all(&mut self) {
        for v in &mut self.voices {
            v.active = false;
            v.next = None;
            v.slide_from = None;
        }
        self.lead = None;
        self.num_held = 0;
        for t in &mut self.triggers {
            t.technique = 0;
        }
    }

    fn allocate(&mut self, keep: &[usize]) -> usize {
        let fresh = |v: &mut PlayVoice| {
            v.boost = 1.0;
            v.boost_coefficient = 1.0;
            v.boost_left = 0;
        };

        if let Some(i) = self.voices.iter().position(|v| !v.active) {
            fresh(&mut self.voices[i]);
            return i;
        }

        // All busy: the oldest voice that is neither the one being played nor
        // one the caller is in the middle of using.
        let mut oldest: Option<usize> = None;
        for i in 0..self.voices.len() {
            if Some(i) != self.lead
                && !keep.contains(&i)
                && oldest.is_none_or(|o| self.voices[i].age < self.voices[o].age)
            {
                oldest = Some(i);
            }
        }
        let oldest = oldest.unwrap_or(0);
        self.kill(oldest);
        fresh(&mut self.voices[oldest]);
        oldest
    }

    fn kill(&mut self, v: usize) {
        self.voices[v].active = false;

        // Nothing may point at a voice that is about to be reused.
        for other in &mut self.voices {
            if other.next == Some(v) {
                other.next = None;
            }
            if other.slide_from == Some(v) {
                other.slide_from = None;
            }
        }

        if let Some(pending) = self.voices[v].next.take() {
            self.kill(pending);
        }

        self.voices[v].slide_from = None;
        if self.lead == Some(v) {
            self.lead = None;
        }
    }

    /// Mid-slide, what can be heard is the bent voice, not the landing.
    fn sounding(&self, v: usize) -> usize {
        let pv = &self.voices[v];
        if let Some(from) = pv.slide_from
            && self.voices[from].active
            && (pv.delay > 0 || pv.ramp_left > 0)
        {
            return from;
        }
        v
    }

    fn crossfade(&mut self, from: usize, to: usize, seconds: f64) {
        if let Some(pending) = self.voices[from].next
            && pending != to
        {
            // A slide's landing that will not happen now.
            self.voices[from].next = None;
            self.kill(pending);
        }
        let fs = self.sample_rate;
        self.voices[from].ramp_to(0.0, seconds, fs, true);
        let t = &mut self.voices[to];
        t.gain = 0.0;
        let gv = t.gv;
        t.ramp_to(gv, seconds, fs, false);
    }

    fn release(&mut self, v: usize, seconds: f64) {
        let fs = self.sample_rate;
        if let Some(from) = self.voices[v].slide_from
            && self.voices[from].active
            && self.voices[v].delay > 0
        {
            // Let go before the slide landed: stop where it has got to.
            let f = &mut self.voices[from];
            f.releasing = true;
            f.ramp_left = 0;
            f.release_coef = (-1.0 / (seconds * fs)).exp();
        }

        if self.voices[v].delay > 0 {
            self.kill(v);
            return;
        }

        let pv = &mut self.voices[v];
        if pv.ramp_left > 0 && pv.die_after_ramp {
            return; // already on its way out
        }
        pv.releasing = true;
        pv.ramp_left = 0;
        pv.release_coef = (-1.0 / (seconds * fs)).exp();
    }

    fn pluck(&mut self, note: i32, velocity: f32, p: &[f32]) -> Option<usize> {
        let k = kit()?;
        if self.voices.is_empty() {
            return None;
        }

        if self.mono {
            for i in 0..self.voices.len() {
                if self.voices[i].active && !self.voices[i].tap_only {
                    self.release(i, MONO_CUT_SECONDS);
                }
            }
        }

        decoder::make_spec(k, note as f64, velocity as f64, Self::tune_semitones(p), &mut self.spec);

        let i = self.allocate(&[]);
        self.age += 1;
        let age = self.age;
        let fs = self.sample_rate;
        let options = make_options(p);
        let v = &mut self.voices[i];
        v.voice.start(k, &self.spec, fs, &options);
        v.active = true;
        v.note = note;
        v.velocity = velocity;
        v.gv = 1.0;
        v.gain = 1.0;
        v.ramp_left = 0;
        v.releasing = false;
        v.delay = 0;
        v.tap_only = false;
        v.next = None;
        v.slide_from = None;
        v.age = age;
        Some(i)
    }

    /// What `a` sounds at now, its slide's hold included, over `b`'s level.
    fn match_gain(a: &PlayVoice, tau_a: f64, b: &PlayVoice, tau_b: f64, loss_db: f64) -> f64 {
        let la = a.voice.level_at(tau_a) * a.gv * a.boost;
        let lb = b.voice.level_at(tau_b);
        if lb > 0.0 { la / lb * 10.0f64.powf(loss_db / 20.0) } else { 0.0 }
    }

    fn next_age(&mut self) -> u64 {
        self.age += 1;
        self.age
    }

    fn legato(&mut self, from: usize, note: i32, tech: Technique, slide_seconds: f64, p: &[f32]) -> Option<usize> {
        let fs = self.sample_rate;
        let tau = self.voices[from].tau();
        let Some(k) = kit() else {
            return self.pluck(note, self.voices[from].velocity, p);
        };
        if tau > self.voices[from].voice.length() as f64 / fs - LEGATO_TAIL_SECONDS {
            return self.pluck(note, self.voices[from].velocity, p);
        }

        decoder::make_spec(k, note as f64, self.voices[from].velocity as f64, Self::tune_semitones(p), &mut self.spec);

        if tech == Technique::Slide {
            let glide = if slide_seconds > 0.0 { jlimit(0.01, 4.0, slide_seconds) } else { p[SLIDE_TIME] as f64 };
            let r_now = self.voices[from].voice.bend_at(tau);
            let r_to = self.spec.f0 / self.voices[from].voice.spec().f0;

            // The ringing note carried on, bent: a voice that matches it sample
            // for sample, plus the bend.
            let cont = self.allocate(&[from]);
            let age = self.next_age();
            let fretless = self.fretless;
            {
                let (f, c) = two(&mut self.voices, from, cont);
                let mut cont_options = *f.voice.options();
                cont_options.start = tau;
                cont_options.add_bend(Bend { at: tau, dur: glide, from: r_now, ratio: r_to, fretted: !fretless });
                c.voice.start(k, f.voice.spec(), fs, &cont_options);
                c.active = true;
                c.note = note;
                c.velocity = f.velocity;
                c.gv = f.gv;
                c.delay = 0;
                c.tap_only = false;
                c.next = None;
                c.slide_from = None;
                c.age = age;
            }
            self.crossfade(from, cont, SLIDE_IN_FADE);

            // A finger held down along the string keeps it ringing: the slide
            // gives back Slide Hold's share of what the note would lose on the
            // way, as a gain rising evenly (in dB) over the slide.
            let mut held_boost = 1.0f64;
            {
                let c = &mut self.voices[cont];
                let before = c.voice.level_at(tau);
                let after = c.voice.level_at(tau + glide);
                if before > 0.0 && after > 0.0 && after < before {
                    held_boost = (before / after).powf(p[SLIDE_HOLD] as f64);
                    c.boost_left = jmax(1, round_to_int(glide * fs));
                    c.boost_coefficient = held_boost.powf(1.0 / c.boost_left as f64);
                }
            }

            // Where it lands, as the landing note's own sound (no attack).
            let arrive = self.allocate(&[from, cont]);
            let age = self.next_age();
            let mut options = make_options(p);
            options.transient = false;
            options.start = tau + glide;
            self.voices[arrive].voice.start(k, &self.spec, fs, &options);
            let gv = {
                let (c, a) = two(&mut self.voices, cont, arrive);
                Self::match_gain(c, tau + glide, a, tau + glide, 0.0) * held_boost
            };
            let velocity = self.voices[from].velocity;
            let a = &mut self.voices[arrive];
            a.active = true;
            a.note = note;
            a.velocity = velocity;
            a.gv = gv;
            a.gain = 0.0;
            a.ramp_left = 0;
            a.releasing = false;
            a.delay = jmax(1, round_to_int(glide * fs));
            a.arrival_fade = ARRIVE_FADE;
            a.tap_only = false;
            a.next = None;
            a.slide_from = Some(cont);
            a.age = age;
            self.voices[cont].next = Some(arrive);
            return Some(arrive);
        }

        // Hammer-on going up, pull-off going down.
        let up = note > self.voices[from].note;

        let nv = self.allocate(&[from]);
        let age = self.next_age();
        let mut options = make_options(p);
        options.transient = false;
        options.start = tau;
        self.voices[nv].voice.start(k, &self.spec, fs, &options);
        {
            let (f, n) = two(&mut self.voices, from, nv);
            n.active = true;
            n.note = note;
            n.velocity = f.velocity;
            n.gv = Self::match_gain(f, tau, n, tau, if up { -1.5 } else { -0.5 });
            n.delay = 0;
            n.tap_only = false;
            n.next = None;
            n.slide_from = None;
            n.age = age;
        }
        self.crossfade(from, nv, HAMMER_FADE);

        // The finger landing on the fret (or plucking the string on a
        // pull-off): the new note's recorded attack, quietly.
        let tap_db = p[TAP] as f64 + if up { 0.0 } else { 6.0 };
        if tap_db > -40.0 {
            let tv = self.allocate(&[from, nv]);
            let age = self.next_age();
            let mut tap_options = make_options(p);
            tap_options.harmonics = false;
            tap_options.attack += tap_db;
            tap_options.dur = k.notes[self.spec.prim].ta + 0.02;
            self.voices[tv].voice.start(k, &self.spec, fs, &tap_options);
            let velocity = self.voices[from].velocity;
            let gv = self.voices[nv].gv;
            let t = &mut self.voices[tv];
            t.active = true;
            t.note = -1;
            t.velocity = velocity;
            t.gv = gv;
            t.gain = gv;
            t.ramp_left = 0;
            t.releasing = false;
            t.delay = 0;
            t.tap_only = true;
            t.next = None;
            t.slide_from = None;
            t.age = age;
        }

        Some(nv)
    }

    fn read_trigger(&mut self, m: &MidiMessage, position: i32) {
        let Some(data) = m.sysex_data() else {
            return;
        };
        let size = data.len();
        // 5 bytes before slides had lengths of their own.
        if (size != 5 && size != 8) || data[..3] != SYSEX_ID {
            return;
        }
        let kind = (data[3] & 0x7f) as i32;
        let note = (data[4] & 0x7f) as usize;
        let ms = if size == 8 {
            (((data[5] & 0x7f) as i32) << 14) | (((data[6] & 0x7f) as i32) << 7) | (data[7] & 0x7f) as i32
        } else {
            0
        };
        if (1..=3).contains(&kind) {
            self.triggers[note] = PendingTrigger { technique: kind, position, slide_seconds: ms as f64 / 1000.0 };
        }
    }

    fn take_trigger(&mut self, note: i32, position: i32) -> Mark {
        // The trigger for this note-on is the one beside it: within a few
        // milliseconds either way. Anything older belonged to another note.
        let window = round_to_int(0.005 * self.sample_rate);
        let t = &mut self.triggers[jlimit(0, 127, note) as usize];
        let mine = t.technique != 0 && (t.position - position).abs() <= window;
        let mark = Mark {
            technique: if mine { t.technique } else { 0 },
            slide_seconds: if mine { t.slide_seconds } else { 0.0 },
        };
        t.technique = 0;
        mark
    }

    fn slide_off(&mut self, m: &MidiMessage, p: &[f32]) {
        let Some(data) = m.sysex_data() else {
            return;
        };
        if data.len() != 9 || data[..3] != SYSEX_ID || data[3] != 4 {
            return;
        }
        let note = jlimit(LOWEST_NOTE, HIGHEST_NOTE, (data[4] & 0x7f) as i32);
        let up = (data[5] & 0x7f) != 0;
        let ms = (((data[6] & 0x7f) as i32) << 14) | (((data[7] & 0x7f) as i32) << 7) | (data[8] & 0x7f) as i32;
        let seconds = jmax(0.01, ms as f64 / 1000.0);

        // The voice playing the note: the one being played if it is this
        // note, else the newest voice on it still held.
        let mut from: Option<usize> = None;
        if let Some(lead) = self.lead
            && self.voices[lead].active
            && self.voices[lead].note == note
        {
            from = Some(self.sounding(lead));
        } else {
            for (i, v) in self.voices.iter().enumerate() {
                if v.active
                    && !v.tap_only
                    && v.note == note
                    && !v.releasing
                    && v.delay == 0
                    && from.is_none_or(|f| v.age > self.voices[f].age)
                {
                    from = Some(i);
                }
            }
        }

        let (Some(k), Some(from)) = (kit(), from) else {
            return;
        };
        let fs = self.sample_rate;
        let tau = self.voices[from].tau();
        if tau > self.voices[from].voice.length() as f64 / fs - 0.05 {
            return;
        }

        // The string carried on from where it is, bent away by Out Frets...
        let cont = self.allocate(&[from]);
        let age = self.next_age();
        let fretless = self.fretless;
        {
            let (f, c) = two(&mut self.voices, from, cont);
            let mut options = *f.voice.options();
            options.start = tau;
            let r_now = f.voice.bend_at(tau);
            let frets = p[OUT_FRETS].round() as f64;
            options.add_bend(Bend {
                at: tau,
                dur: seconds,
                from: r_now,
                ratio: r_now * 2.0f64.powf((if up { frets } else { -frets }) / 12.0),
                fretted: !fretless,
            });
            c.voice.start(k, f.voice.spec(), fs, &options);
            c.active = true;
            c.note = f.note;
            c.velocity = f.velocity;
            c.gv = f.gv;
            c.delay = 0;
            c.tap_only = false;
            c.next = None;
            c.slide_from = None;
            c.age = age;
            c.boost = f.boost;
        }
        self.crossfade(from, cont, SLIDE_IN_FADE);

        // ...and let go of as it travels: down 30 dB by the time it gets
        // there, which is where the note ends.
        let c = &mut self.voices[cont];
        c.boost_left = jmax(1, round_to_int(seconds * fs));
        c.boost_coefficient = 10.0f64.powf(-30.0 * 0.05).powf(1.0 / c.boost_left as f64);

        if self.lead == Some(from) || self.lead.is_some_and(|l| self.voices[l].slide_from == Some(from)) {
            self.lead = Some(cont);
        }
    }

    fn remove_held(&mut self, note: i32) {
        if let Some(i) = self.held[..self.num_held].iter().position(|&h| h == note) {
            self.held.copy_within(i + 1..self.num_held, i);
            self.num_held -= 1;
        }
    }

    fn note_on(&mut self, note: i32, velocity: f32, mark: Mark, p: &[f32]) {
        let marked = mark.technique;
        let note = jlimit(LOWEST_NOTE, HIGHEST_NOTE, note);

        // Marked, the note says how to get to it; unmarked, overlapping notes
        // go the way the Left Hand setting says.
        let tech = match marked {
            1 => Technique::Pluck,
            2 => Technique::Hammer,
            3 => Technique::Slide,
            _ => self.technique,
        };

        // A marked hammer or slide moves from the last note even once its key
        // is up, as long as it still rings: the finger never left the string.
        let lead = self.lead.filter(|&l| self.voices[l].active && !self.voices[l].tap_only);
        let can_legato = tech != Technique::Pluck
            && lead.is_some_and(|l| marked != 0 || (!self.voices[l].releasing && self.num_held > 0));

        if can_legato && let Some(l) = lead {
            let v = &mut self.voices[l];
            if v.releasing {
                v.releasing = false;
                v.gain = v.gv;
            }
        }

        let v = match lead {
            Some(l) if can_legato => {
                let from = self.sounding(l);
                self.legato(from, note, tech, mark.slide_seconds, p)
            }
            _ => self.pluck(note, velocity, p),
        };

        // Held, newest last.
        self.remove_held(note);
        if self.num_held < self.held.len() {
            self.held[self.num_held] = note;
            self.num_held += 1;
        }

        if v.is_some() {
            self.lead = v;
        }

        self.meters[0] = note as f32;
        self.meters[1] = velocity;
        self.meters[2] += 1.0;
        self.num_meters = 3;
    }

    fn note_off(&mut self, note: i32, p: &[f32]) {
        let note = jlimit(LOWEST_NOTE, HIGHEST_NOTE, note);
        self.remove_held(note);

        // Letting go of the sounding note with others still held goes back to
        // the most recent of them -- a trill.
        if let Some(l) = self.lead
            && self.voices[l].active
            && self.voices[l].note == note
            && !self.voices[l].releasing
            && self.technique != Technique::Pluck
            && self.num_held > 0
        {
            let from = self.sounding(l);

            // The same note on another string, plucked before Left Hand was
            // turned: its key is up too, and nothing else would stop it.
            for i in 0..self.voices.len() {
                let v = &self.voices[i];
                if i != l && i != from && v.active && !v.tap_only && v.note == note && !v.releasing {
                    self.release(i, RELEASE_SECONDS);
                }
            }

            let to = self.held[self.num_held - 1];
            let tech = self.technique;
            if let Some(v) = self.legato(from, to, tech, 0.0, p) {
                self.lead = Some(v);
            }
            return;
        }

        for i in 0..self.voices.len() {
            let v = &self.voices[i];
            if v.active && !v.tap_only && v.note == note && !v.releasing {
                self.release(i, RELEASE_SECONDS);
            }
        }
    }

    fn render(&mut self, out: &mut [f32]) {
        let num_samples = out.len() as i32;
        out.fill(0.0);
        let fs = self.sample_rate;

        for i in 0..self.voices.len() {
            if !self.voices[i].active {
                continue;
            }
            let mut offset = 0i32;

            if self.voices[i].delay > 0 {
                if self.voices[i].delay >= num_samples {
                    self.voices[i].delay -= num_samples;
                    continue;
                }
                offset = self.voices[i].delay;
                self.voices[i].delay = 0;

                // Landed: take over from the bent voice.
                if let Some(from) = self.voices[i].slide_from
                    && self.voices[from].active
                {
                    let fade = self.voices[i].arrival_fade;
                    let f = &mut self.voices[from];
                    f.ramp_to(0.0, fade, fs, true);
                    f.next = None;
                }
                let v = &mut self.voices[i];
                v.slide_from = None;
                v.gain = 0.0;
                let (gv, fade) = (v.gv, v.arrival_fade);
                v.ramp_to(gv, fade, fs, false);
            }

            let count = (num_samples - offset) as usize;
            let v = &mut self.voices[i];
            let written = v.voice.render(&mut self.scratch[..count]);

            for s in 0..written {
                if !v.step_gain() {
                    v.active = false;
                    break;
                }
                out[offset as usize + s] += (self.scratch[s] as f64 * v.gain * v.boost) as f32;
            }

            if written < count || v.voice.is_done() {
                v.active = false;
            }
            if !v.active {
                self.kill(i);
            }
        }
    }

    fn render_to(&mut self, out: &mut [f32], mut from: usize, to: usize) {
        // In pieces the scratch buffer holds.
        while from < to {
            let n = jmin(to - from, self.scratch.len());
            self.render(&mut out[from..from + n]);
            from += n;
        }
    }
}

impl KernelEffect for ElectricBass {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        self.sample_rate = sample_rate;
        self.scratch = vec![0.0; jmax(max_block, 512)];
        self.amp.prepare(sample_rate, jmax(max_block, 512));
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        self.num_meters = 0;
        self.meters = [0.0; 3];
        if channels.is_empty() || p.len() < NUM_PARAMS {
            return;
        }
        let input = |i: usize, default: f32| ctx.inputs.get(i).copied().unwrap_or(default);
        self.technique = match input(INPUT_TECHNIQUE, 1.0) as i32 {
            0 => Technique::Pluck,
            2 => Technique::Slide,
            _ => Technique::Hammer,
        };
        self.mono = input(INPUT_MONO, 1.0) >= 0.5;
        self.fretless = input(INPUT_FRETLESS, 0.0) >= 0.5;
        let amp_on = input(INPUT_AMP_ON, 0.0) >= 0.5;

        let num_samples = channels[0].len();
        for c in channels.iter_mut() {
            c.fill(0.0);
        }

        if ctx.all_notes_off {
            self.kill_all();
        }

        // Triggers from the last block are a block further back now.
        for t in &mut self.triggers {
            t.position = jmax(-(1 << 24), t.position - num_samples as i32);
        }

        let sample_rate = self.sample_rate;
        let position_of =
            |m: &MidiMessage| jlimit(0, num_samples as i32, round_to_int(m.time * sample_rate));

        // Every trigger in the block first, so a note-on finds its own
        // whichever of the two the list put first.
        for m in ctx.midi {
            if m.is_sysex() {
                self.read_trigger(m, position_of(m));
            }
        }

        let (first, rest) = channels.split_at_mut(1);
        let out: &mut [f32] = &mut first[0][..];
        let mut pos = 0usize;

        for m in ctx.midi {
            let status = m.data[0] & 0xf0;
            let is_note_on_or_off = status == 0x90 || status == 0x80;
            if !is_note_on_or_off && !m.is_sysex() {
                continue;
            }
            let at = position_of(m) as usize;
            if at > pos {
                self.render_to(out, pos, at);
                pos = at;
            }
            if m.is_sysex() {
                self.slide_off(m, p);
            } else if status == 0x90 && m.data[2] != 0 {
                let note = m.data[1] as i32;
                let velocity = m.data[2] as f32 * (1.0 / 127.0);
                let mark = self.take_trigger(note, at as i32);
                self.note_on(note, velocity, mark, p);
            } else {
                self.note_off(m.data[1] as i32, p);
            }
        }

        if pos < num_samples {
            self.render_to(out, pos, num_samples);
        }

        if amp_on {
            self.amp.process(out, &make_amp_settings(p));
        }

        if let Some(right) = rest.first_mut() {
            right.copy_from_slice(out);
        }
    }

    fn meters(&self) -> &[f32] {
        &self.meters[..self.num_meters]
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn defaults() -> Vec<f32> {
        // ElectricBassKernel::parameters' defaults.
        vec![
            0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0, 1.0, 0.12, -14.0, 0.8, 7.0, 0.0, 0.0, 0.3, 0.6, 0.0, 0.0, 700.0, 0.0, 0.0,
        ]
    }

    fn play(bass: &mut ElectricBass, p: &[f32], midi: &[MidiMessage], n: usize) -> Vec<f32> {
        let mut l = vec![0.0f32; n];
        let mut r = vec![0.0f32; n];
        let inputs = [1.0, 1.0, 0.0, 0.0];
        let ctx = Context { midi, inputs: &inputs, ..Context::IDLE };
        bass.process_with(&mut [&mut l, &mut r], p, &ctx);
        assert_eq!(l, r);
        l
    }

    #[test]
    fn a_note_sounds_and_reports_itself() {
        let mut bass = ElectricBass::default();
        bass.prepare(48000.0, 512);
        let p = defaults();
        let out = play(&mut bass, &p, &[MidiMessage::short(0.0, [0x90, 40, 100])], 512);
        assert!(out.iter().any(|x| x.abs() > 1e-3));
        assert_eq!(bass.meters(), &[40.0, 100.0 / 127.0, 1.0]);
        let _ = play(&mut bass, &p, &[], 512);
        assert!(bass.meters().is_empty());
    }

    #[test]
    fn a_marked_slide_moves_from_the_note_before() {
        let mut bass = ElectricBass::default();
        bass.prepare(48000.0, 512);
        let p = defaults();
        let _ = play(&mut bass, &p, &[MidiMessage::short(0.0, [0x90, 40, 100])], 512);
        // A slide mark (3) for note 45, 100 ms, beside its note-on.
        let mark = MidiMessage::from_bytes(0.0, &[0xf0, 0x7d, 0x43, 0x62, 3, 45, 0, 0, 100, 0xf7]);
        let _ = play(&mut bass, &p, &[MidiMessage::short(0.0, [0x80, 40, 0]), mark, MidiMessage::short(0.0, [0x90, 45, 100])], 512);
        // The ringing voice carried on, bent, and its landing waiting for it
        // (the voice it took over from has faded out).
        assert_eq!(bass.voices.iter().filter(|v| v.active).count(), 2);
        assert!(bass.voices.iter().any(|v| v.active && v.delay > 0 && v.slide_from.is_some()));
    }

    /// Left Hand (pluck, hammer, slide) and Mono.
    const MODES: [(f32, f32); 4] = [(0.0, 0.0), (0.0, 1.0), (1.0, 0.0), (2.0, 0.0)];

    fn turned(bass: &mut ElectricBass, (technique, mono): (f32, f32), midi: &[MidiMessage], samples: usize) {
        let (mut l, mut r) = (vec![0.0f32; samples], vec![0.0f32; samples]);
        let inputs = [technique, mono, 0.0, 0.0];
        bass.process_with(&mut [&mut l, &mut r], &defaults(), &Context { midi, inputs: &inputs, ..Context::IDLE });
    }

    /// The Left Hand or Mono setting turned and turned back with keys held, the keys let go in
    /// every order on either side of each turn: none is left sounding.
    #[test]
    fn no_turn_of_technique_leaves_a_note_held() {
        let orders = [[0, 1, 2], [0, 2, 1], [1, 0, 2], [1, 2, 0], [2, 0, 1], [2, 1, 0]];
        let mut hung = Vec::new();
        let mut bass = ElectricBass::default();
        bass.prepare(12000.0, 4096); // a low rate, for speed
        // Far apart (a string each), and near (one string).
        for keys in [[33u8, 45, 55], [45, 47, 49], [40, 40, 42]] {
            for from in MODES {
                for to in MODES {
                    for back in MODES {
                        for order in orders {
                            for (first, second) in [(0, 0), (0, 1), (0, 2), (1, 2), (1, 3)] {
                                let offs: Vec<_> = order.iter().map(|&i| [0x80, keys[i], 0]).collect();
                                let mut step = |mode, events: &[[u8; 3]], samples| {
                                    let midi: Vec<_> = events.iter().map(|m| MidiMessage::short(0.0, *m)).collect();
                                    turned(&mut bass, mode, &midi, samples);
                                };
                                step(from, &[[0xb0, 120, 0]], 16);
                                for key in keys {
                                    step(from, &[[0x90, key, 100]], 16);
                                }
                                step(from, &offs[..first], 16);
                                step(to, &offs[first..second], 16);
                                step(back, &offs[second..], 16);
                                step(back, &[], 750);
                                if bass.voices.iter().any(|v| v.active && !v.releasing && !v.tap_only) {
                                    hung.push((keys, from, to, back, order, first, second));
                                }
                            }
                        }
                    }
                }
            }
        }
        assert!(hung.is_empty(), "{} hung, {:?}", hung.len(), &hung[..hung.len().min(6)]);
    }
}
