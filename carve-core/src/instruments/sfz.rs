//! The SFZ Player: carve-daw's kernels::sfz::SfzKernel (src/kernels/sfz/
//! SfzKernel.cpp), line for line. Each note starts every region whose
//! conditions it meets -- key and velocity range, the keyswitch in force, the
//! round robin's turn, the random draw, controller ranges -- each voice a
//! sample repitched from its key centre through the region's amplitude
//! envelope, until the note (or the sample, for a one-shot) ends.
//!
//! The .sfz is read by the host (carve-daw's kernels::sfz::parse) and its
//! samples decoded there; what reaches the player is the instrument laid out
//! flat (`SourceView`, carve_effects.h's CarveFxSfz), the same bytes the C++
//! player reads. The host hands it over in one of two ways:
//!
//! - hosted (kernels::RustPort, the app's windows): `set_sfz`, a view into a
//!   source the kernel's Shared keeps alive while it is handed;
//! - native (a song carve-core plays): the patch names the file, and `build`
//!   has the host lend the view (hosted.rs's `lend_sfz`, CoreRender.cpp's
//!   lendSfz: the one load the window's Shared holds too).
//!
//! After every block it reports the keyswitch in force (`meters`), which the
//! editor shows as the articulation playing.

use serde::Deserialize;

use crate::effects::{Built, Context, KernelEffect, MidiMessage, decibels_to_gain, jlimit, jmax, jmin};
use crate::instruments::hosted::{self, CarveInstrumentHost, Lent};
use crate::libm::sin_cos_f32;
use crate::native::Exact;

pub const LEVEL: usize = 0;
pub const ATTACK: usize = 1;
pub const RELEASE: usize = 2;
pub const VELOCITY: usize = 3;
pub const TUNE: usize = 4;
/// One for each MIDI controller, from here; `UNSET` leaves it to the
/// instrument.
pub const FIRST_CONTROLLER: usize = 5;
pub const NUM_PARAMS: usize = FIRST_CONTROLLER + 128;
const UNSET: f32 = -1.0;

/// The most voices that sound at once; a note past it takes the voice
/// furthest into its release, or else the oldest.
pub const MAX_VOICES: usize = 96;

// Region::loopMode, Region::trigger and Region::offMode, as ints.
const LOOP_CONTINUOUS: i32 = 3;
const LOOP_SUSTAIN: i32 = 4;
const ONE_SHOT: i32 = 2;
const TRIGGER_RELEASE: i32 = 1;
const TRIGGER_FIRST: i32 = 2;
const TRIGGER_LEGATO: i32 = 3;
const OFF_NORMAL: i32 = 1;

// How long a voice cut short (a choke group, a stolen voice, a new source, a
// stop) takes to fade: long enough not to click.
const CUT_SECONDS: f32 = 0.006;
// The shortest release, so a note-off never clicks either.
const MIN_RELEASE_SECONDS: f32 = 0.002;
const SUSTAIN_CONTROLLER: usize = 64;
// How long a sounding voice takes to follow a control.
const RAMP_SECONDS: f32 = 0.005;
// The most the Attack knob, and the Release knob turned up, add.
const MAX_ADDED_SECONDS: f32 = 5.0;

// ModulationView::target (kernels::sfz::ModTarget).
const TARGET_PITCH: i32 = 0;
const TARGET_VOLUME: i32 = 1;
const TARGET_AMPLITUDE: i32 = 2;
const TARGET_PAN: i32 = 3;
const TARGET_WIDTH: i32 = 4;
const TARGET_AMP_DELAY: i32 = 5;
const TARGET_AMP_ATTACK: i32 = 6;
const TARGET_AMP_HOLD: i32 = 7;
const TARGET_AMP_DECAY: i32 = 8;
const TARGET_AMP_SUSTAIN: i32 = 9;
const TARGET_AMP_RELEASE: i32 = 10;

fn percent_of(value: f32, low: f32, high: f32) -> f32 {
    jlimit(low, high, value) / 100.0
}

/// A curve between its steps.
fn curve_at(table: &[f32; 128], value: f32) -> f32 {
    let x = jlimit(0.0f32, 127.0, value);
    let index = (x as usize).min(126);
    table[index] + (x - index as f32) * (table[index + 1] - table[index])
}

/// The Release knob turned up: slowly at first.
fn added_release(amount: f32) -> f32 {
    MAX_ADDED_SECONDS * (amount / 100.0) * (amount / 100.0)
}

/// A region as the player reads it (kernels::sfz::RegionView, carve_effects.h's
/// CarveFxSfzRegion): the parsed numbers, the enums as ints, the sample's
/// audio (`left` null for a sample the host could not read), and the
/// region's controller conditions as a range of `SourceView::controllers`.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct RegionView {
    pub left: *const f32,
    pub right: *const f32,
    pub frames: i64,
    pub sample_rate: f64,
    pub channels: i32,
    pub lo_key: i32,
    pub hi_key: i32,
    pub lo_vel: i32,
    pub hi_vel: i32,
    pub key_center: i32,
    pub key_track: f32,
    pub transpose: i32,
    pub tune: f32,
    pub bend_up: f32,
    pub bend_down: f32,
    pub volume: f32,
    pub amplitude: f32,
    pub pan: f32,
    pub amp_vel_track: f32,
    pub offset: i64,
    pub end: i64,
    pub loop_start: i64,
    pub loop_end: i64,
    pub loop_mode: i32,
    pub trigger: i32,
    pub amp_delay: f32,
    pub amp_attack: f32,
    pub amp_hold: f32,
    pub amp_decay: f32,
    pub amp_sustain: f32,
    pub amp_release: f32,
    pub seq_length: i32,
    pub seq_position: i32,
    pub lo_rand: f32,
    pub hi_rand: f32,
    pub sw_last: i32,
    pub sw_down: i32,
    pub sw_up: i32,
    pub sw_previous: i32,
    pub group: i32,
    pub off_by: i32,
    pub off_mode: i32,
    pub first_controller: u32,
    pub num_controllers: u32,
    pub width: f32,
    pub velocity_curve: i32, // into SourceView::curves; -1 for the square
    pub first_modulation: u32,
    pub num_modulations: u32,
}

/// A region sounds only while controller `cc` sits inside [lo, hi].
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct ControllerView {
    pub cc: i32,
    pub lo: i32,
    pub hi: i32,
}

/// A controller moving something of a region: at full, by `depth`, through
/// the curve at `curve` in `SourceView::curves`.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct ModulationView {
    pub target: i32,
    pub cc: i32,
    pub depth: f32,
    pub curve: i32,
}

/// A whole instrument as the player reads it (kernels::sfz::SourceView,
/// carve_effects.h's CarveFxSfz). The pointers are the host's and must stay
/// valid while the player holds the view (until another is handed, or the
/// lent handle goes).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct SourceView {
    pub regions: *const RegionView,
    pub num_regions: usize,
    pub controllers: *const ControllerView,
    pub num_controllers: usize,
    pub initial_controllers: [f32; 128],
    pub switch_keys: [u8; 128],
    pub release_keys: [u8; 128],
    pub initial_switch: i32,
    pub modulations: *const ModulationView,
    pub num_modulations: usize,
    pub curves: *const [f32; 128],
    pub num_curves: usize,
}

// SAFETY: it only borrows what the host keeps alive and never writes to it.
unsafe impl Send for SourceView {}
unsafe impl Send for RegionView {}

impl SourceView {
    /// An instrument with nothing in it (what a host's lend fills in first).
    pub const EMPTY: SourceView = SourceView {
        regions: std::ptr::null(),
        num_regions: 0,
        controllers: std::ptr::null(),
        num_controllers: 0,
        initial_controllers: [0.0; 128],
        switch_keys: [0; 128],
        release_keys: [0; 128],
        initial_switch: -1,
        modulations: std::ptr::null(),
        num_modulations: 0,
        curves: std::ptr::null(),
        num_curves: 0,
    };

    // The views' slices, for as long as the host keeps them (the caller's
    // promise: see the type).
    fn regions<'a>(&self) -> &'a [RegionView] {
        if self.regions.is_null() || self.num_regions == 0 {
            return &[];
        }
        // SAFETY: the host's array of `num_regions`, live while held.
        unsafe { std::slice::from_raw_parts(self.regions, self.num_regions) }
    }

    fn controllers<'a>(&self) -> &'a [ControllerView] {
        if self.controllers.is_null() || self.num_controllers == 0 {
            return &[];
        }
        // SAFETY: as `regions`.
        unsafe { std::slice::from_raw_parts(self.controllers, self.num_controllers) }
    }

    fn curves<'a>(&self) -> &'a [[f32; 128]] {
        if self.curves.is_null() || self.num_curves == 0 {
            return &[];
        }
        // SAFETY: as `regions`.
        unsafe { std::slice::from_raw_parts(self.curves, self.num_curves) }
    }

    /// What the controllers move of region `r`.
    fn modulations<'a>(&self, r: &RegionView) -> &'a [ModulationView] {
        if self.modulations.is_null() || self.num_modulations == 0 {
            return &[];
        }
        // SAFETY: as `regions`.
        let all: &'a [ModulationView] = unsafe { std::slice::from_raw_parts(self.modulations, self.num_modulations) };
        let first = r.first_modulation as usize;
        all.get(first..first + r.num_modulations as usize).unwrap_or(&[])
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Stage {
    Delay,
    Attack,
    Hold,
    Decay,
    Sustain,
    Release,
    Done,
}

#[derive(Clone, Copy)]
struct Voice {
    region: usize,
    note: i32, // -1 for a release trigger's, which no note-off ends
    key: i32,  // what started it
    velocity: i32,
    age: u32,
    position: f64,
    base_step: f64,
    step: f64,
    end: i64, // one past the last frame played
    loop_start: i64,
    loop_end: i64, // 0: no loop
    loops: bool,
    one_shot: bool,
    sustained: bool,
    gain_left: f32,
    gain_right: f32,
    width: f32,
    // Where the four above that a control moves are headed, and the samples
    // left to get there (ramp_left 0: they are there).
    to_base_step: f64,
    base_step_rate: f64,
    bend_factor: f64,
    to_left: f32,
    to_right: f32,
    to_width: f32,
    left_rate: f32,
    right_rate: f32,
    width_rate: f32,
    ramp_left: i32,
    // The envelope as the controllers had it when the note began.
    delay: f32,
    attack: f32,
    hold: f32,
    decay: f32,
    release: f32,
    stage: Stage,
    level: f32,
    rate: f32,
    stage_left: i32,
    sustain_level: f32,
}

impl Voice {
    const IDLE: Voice = Voice {
        region: 0,
        note: -1,
        key: 0,
        velocity: 0,
        age: 0,
        position: 0.0,
        base_step: 1.0,
        step: 1.0,
        end: 0,
        loop_start: 0,
        loop_end: 0,
        loops: false,
        one_shot: false,
        sustained: false,
        gain_left: 0.0,
        gain_right: 0.0,
        width: 1.0,
        to_base_step: 1.0,
        base_step_rate: 0.0,
        bend_factor: 1.0,
        to_left: 0.0,
        to_right: 0.0,
        to_width: 1.0,
        left_rate: 0.0,
        right_rate: 0.0,
        width_rate: 0.0,
        ramp_left: 0,
        delay: 0.0,
        attack: 0.0,
        hold: 0.0,
        decay: 0.0,
        release: 0.0,
        stage: Stage::Done,
        level: 0.0,
        rate: 0.0,
        stage_left: 0,
        sustain_level: 1.0,
    };

    fn active(&self) -> bool {
        self.stage != Stage::Done
    }
}

/// A native player's instrument, from its patch: the view the host lent,
/// or none (no file, or one the host could not read: silence).
pub struct SfzChoice {
    lent: Option<(Lent, SourceView)>,
}

impl SfzChoice {
    fn view(&self) -> Option<SourceView> {
        self.lent.as_ref().map(|(_, v)| *v)
    }
}

/// What `build` makes, for `Sfz::take_built`: the new choice, and in its
/// place afterwards the one it replaced, which leaves the audio thread here.
struct BuiltSfz {
    choice: Option<Box<SfzChoice>>,
}

pub struct Sfz {
    view: Option<SourceView>,
    voices: Box<[Voice; MAX_VOICES]>,

    sample_rate: f64,
    next_age: u32,
    level_gain: f32,

    // The parameters as last read; a controller's UNSET until it is set.
    attack_added: f32,
    release_amount: f32,
    velocity_amount: f32,
    tune_cents: f32,
    controller_parameters: [f32; 128],

    // The channel: held keys (with each one's velocity, for its release
    // trigger), the sustain pedal, the controllers, the bend.
    held: [bool; 128],
    num_held: i32,
    held_velocity: [i32; 128],
    round_robin: [u32; 128],
    release_robin: [u32; 128],
    controllers: [f32; 128],
    pedal: bool,
    bend: f32,
    current_switch: i32,
    previous_note: i32,
    random_state: u32,

    scratch: Vec<f32>,
    meters: [f32; 1],

    // Played natively: the instrument held, handed again after a prepare.
    held_choice: Option<Box<SfzChoice>>,
}

impl Default for Sfz {
    fn default() -> Sfz {
        Sfz {
            view: None,
            voices: Box::new([Voice::IDLE; MAX_VOICES]),
            sample_rate: 44100.0,
            next_age: 1,
            level_gain: 1.0,
            attack_added: 0.0,
            release_amount: 0.0,
            velocity_amount: 1.0,
            tune_cents: 0.0,
            controller_parameters: [UNSET; 128],
            held: [false; 128],
            num_held: 0,
            held_velocity: [0; 128],
            round_robin: [0; 128],
            release_robin: [0; 128],
            controllers: [0.0; 128],
            pedal: false,
            bend: 0.0,
            current_switch: -1,
            previous_note: -1,
            random_state: 0x5f2,
            scratch: Vec::new(),
            meters: [-1.0],
            held_choice: None,
        }
    }
}

// The patch: the generator's file (carve-daw's Generator::getSfzFile).
// `modified` is the file's time, so a file rewritten makes another patch, and
// the host lends what it reads afresh.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct PatchSpec {
    path: String,
    #[serde(default, rename = "modified")]
    _modified: Exact,
}

/// The port's `effects::Port::build`: the instrument the patch names, lent
/// by the host. No file (or one the host cannot read) plays silence. Nothing
/// when the patch is the one built already.
pub fn build(
    patch: &serde_json::Value,
    old: Option<&serde_json::Value>,
    _sample_rate: f64,
    host: Option<&CarveInstrumentHost>,
) -> Result<Option<Built>, String> {
    if old == Some(patch) {
        return Ok(None);
    }
    let spec: PatchSpec = serde_json::from_value(patch.clone()).map_err(|e| format!("SFZ patch: {e}"))?;
    let lent = if spec.path.is_empty() { None } else { hosted::lend_sfz(host, &spec.path) };
    Ok(Some(Box::new(BuiltSfz { choice: Some(Box::new(SfzChoice { lent })) })))
}

impl Sfz {
    fn next_random(&mut self) -> f32 {
        let mut s = self.random_state;
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        self.random_state = s;
        (s >> 8) as f32 * (1.0 / 16_777_216.0)
    }

    fn samples_for(&self, seconds: f32) -> i32 {
        jlimit(0.0, 2_147_483_647.0, (f64::from(seconds) * self.sample_rate).round()) as i32
    }

    fn meets_conditions(&self, view: &SourceView, r: &RegionView, note: i32, velocity: i32) -> bool {
        if note < r.lo_key || note > r.hi_key || velocity < r.lo_vel || velocity > r.hi_vel {
            return false;
        }
        if r.sw_last >= 0 && r.sw_last != self.current_switch {
            return false;
        }
        if r.sw_down >= 0 && !self.held[r.sw_down as usize & 127] {
            return false;
        }
        if r.sw_up >= 0 && self.held[r.sw_up as usize & 127] {
            return false;
        }
        if r.sw_previous >= 0 && r.sw_previous != self.previous_note {
            return false;
        }
        let controllers = view.controllers();
        for i in 0..r.num_controllers as usize {
            let Some(c) = controllers.get(r.first_controller as usize + i) else { return false };
            // Whole steps, so that no value falls between two ranges.
            let value = self.controllers[c.cc as usize & 127] as i32;
            if value < c.lo || value > c.hi {
                return false;
            }
        }
        true
    }

    fn start_regions(&mut self, note: i32, velocity: i32, release_trigger: bool) {
        let Some(view) = self.view else { return };

        // One draw and one round-robin turn per note, shared by every region
        // it starts, so layers stay together.
        let draw = self.next_random();
        let robin = if release_trigger { &mut self.release_robin } else { &mut self.round_robin };
        let turn = robin[note as usize];
        robin[note as usize] = turn.wrapping_add(1);
        let others_held = self.num_held - i32::from(self.held[note as usize]) > 0;

        for (index, r) in view.regions().iter().enumerate() {
            if (r.trigger == TRIGGER_RELEASE) != release_trigger {
                continue;
            }
            if !self.meets_conditions(&view, r, note, velocity) {
                continue;
            }
            if draw < r.lo_rand || draw >= r.hi_rand {
                continue;
            }
            if r.seq_length > 1 && (turn % r.seq_length as u32) as i32 != r.seq_position - 1 {
                continue;
            }
            if r.trigger == TRIGGER_FIRST && others_held {
                continue;
            }
            if r.trigger == TRIGGER_LEGATO && !others_held {
                continue;
            }
            self.start_voice(&view, index, note, velocity, release_trigger);
        }
    }

    fn note_on(&mut self, note: i32, velocity: i32) {
        let Some(view) = self.view else { return };
        if view.switch_keys[note as usize] != 0 {
            self.current_switch = note;
        }
        if !self.held[note as usize] {
            self.num_held += 1;
        }
        self.held[note as usize] = true;
        self.held_velocity[note as usize] = velocity;
        self.start_regions(note, velocity, false);
        self.previous_note = note;
    }

    fn note_off(&mut self, note: i32) {
        let Some(view) = self.view else { return };
        let was_held = self.held[note as usize];
        if was_held {
            self.num_held -= 1;
        }
        self.held[note as usize] = false;

        for i in 0..MAX_VOICES {
            let v = self.voices[i];
            if v.active() && v.note == note && v.stage != Stage::Release && !v.one_shot {
                if self.pedal {
                    self.voices[i].sustained = true;
                } else {
                    self.release(i);
                }
            }
        }

        if was_held && view.release_keys[note as usize] != 0 {
            self.start_regions(note, self.held_velocity[note as usize], true);
        }
    }

    fn start_voice(&mut self, view: &SourceView, index: usize, note: i32, velocity: i32, release_trigger: bool) {
        let regions = view.regions();
        let r = &regions[index];
        // A choke group: what this region's group switches off goes first,
        // whether or not the region has a sound of its own (*silence has none).
        if r.group != 0 {
            for i in 0..MAX_VOICES {
                let v = self.voices[i];
                if v.active() && regions[v.region].off_by == r.group {
                    if regions[v.region].off_mode == OFF_NORMAL {
                        self.release(i);
                    } else {
                        self.cut(i, CUT_SECONDS);
                    }
                }
            }
        }

        if r.left.is_null() || r.frames <= 0 {
            return;
        }

        // A free voice, or the one furthest gone: releasing before playing,
        // then the oldest.
        let slot = match self.voices.iter().position(|v| !v.active()) {
            Some(i) => i,
            None => {
                let mut best = 0usize;
                for i in 0..MAX_VOICES {
                    let (v, b) = (&self.voices[i], &self.voices[best]);
                    let v_releasing = v.stage == Stage::Release;
                    let best_releasing = b.stage == Stage::Release;
                    if (v_releasing && !best_releasing) || (v_releasing == best_releasing && v.age < b.age) {
                        best = i;
                    }
                }
                best
            }
        };

        let frames = r.frames;
        let mut v = Voice::IDLE;
        v.region = index;
        v.note = if release_trigger { -1 } else { note };
        v.key = note;
        v.velocity = velocity;
        v.age = self.next_age;
        self.next_age = self.next_age.wrapping_add(1);
        v.position = r.offset.clamp(0, frames - 1) as f64;
        v.end = if r.end >= 0 { (r.end + 1).clamp(1, frames) } else { frames };

        let mode = r.loop_mode;
        let has_loop = r.loop_end > r.loop_start && r.loop_start >= 0 && r.loop_end < frames;
        v.loops = has_loop && (mode == LOOP_CONTINUOUS || mode == LOOP_SUSTAIN);
        v.loop_start = r.loop_start;
        v.loop_end = if has_loop { r.loop_end + 1 } else { 0 };
        v.one_shot = mode == ONE_SHOT || release_trigger;

        // Where the controls have it now, with nowhere to come from.
        self.aim(view, r, &mut v);
        v.base_step = v.to_base_step;
        v.gain_left = v.to_left;
        v.gain_right = v.to_right;
        v.width = v.to_width;
        self.update_pitch(r, &mut v);

        v.delay = self.modulated(view, r, TARGET_AMP_DELAY, r.amp_delay);
        v.attack = self.modulated(view, r, TARGET_AMP_ATTACK, r.amp_attack) + self.attack_added;
        v.hold = self.modulated(view, r, TARGET_AMP_HOLD, r.amp_hold);
        v.decay = self.modulated(view, r, TARGET_AMP_DECAY, r.amp_decay);
        v.release = self.modulated(view, r, TARGET_AMP_RELEASE, r.amp_release);
        v.sustain_level = jlimit(0.0f32, 1.0, self.modulated(view, r, TARGET_AMP_SUSTAIN, r.amp_sustain) / 100.0);
        self.enter_stage(&mut v, Stage::Delay);
        self.voices[slot] = v;
    }

    /// Where controller modulation `m` has its curve now, 0 to 1 for most.
    fn curve_of(&self, view: &SourceView, m: &ModulationView) -> f32 {
        let value = self.controllers[m.cc as usize & 127];
        view.curves().get(m.curve as usize).map_or(0.0, |table| curve_at(table, value))
    }

    /// `base` with what the region's controllers add to it.
    fn modulated(&self, view: &SourceView, r: &RegionView, target: i32, base: f32) -> f32 {
        let mut value = base;
        for m in view.modulations(r) {
            if m.target == target {
                value += m.depth * self.curve_of(view, m);
            }
        }
        value
    }

    /// The pitch, level and width the voice should have, from its region, its
    /// note and the controls as they are now.
    fn aim(&self, view: &SourceView, r: &RegionView, v: &mut Voice) {
        // Pitch: the key's distance from the centre, scaled by the key
        // track, with the fixed offsets, at the sample's own rate.
        let written = (v.key - r.key_center) as f32 * r.key_track + r.transpose as f32 * 100.0 + r.tune;
        let cents = jlimit(-12000.0f32, 12000.0, self.modulated(view, r, TARGET_PITCH, written) + self.tune_cents);
        v.to_base_step = (f64::from(cents) / 1200.0).exp2() * r.sample_rate / self.sample_rate;

        // Level: the region's, and the velocity's through amp_veltrack (on
        // the region's own curve, or the format's: the velocity's square).
        let normal = v.velocity as f32 / 127.0;
        let track = percent_of(r.amp_vel_track, -100.0, 100.0);
        let own = usize::try_from(r.velocity_curve).ok().and_then(|i| view.curves().get(i));
        let curve = match own {
            Some(table) => {
                let at = table[v.velocity as usize & 127];
                if track >= 0.0 { at } else { 1.0 - at }
            }
            None if track >= 0.0 => normal * normal,
            None => (1.0 - normal) * (1.0 - normal),
        };
        let mut velocity_gain = 1.0 + track.abs() * (curve - 1.0);
        // The Velocity knob: so many times the decibels.
        if self.velocity_amount != 1.0 {
            velocity_gain = jmax(0.0f32, velocity_gain).powf(self.velocity_amount);
        }

        // A controller on the amplitude multiplies it.
        let mut amplitude = r.amplitude;
        for m in view.modulations(r) {
            if m.target == TARGET_AMPLITUDE {
                amplitude *= jmax(0.0f32, m.depth * self.curve_of(view, m) / 100.0);
            }
        }

        let volume = jlimit(-144.0f32, 48.0, self.modulated(view, r, TARGET_VOLUME, r.volume));
        let gain = decibels_to_gain(volume) * jlimit(0.0f32, 1000.0, amplitude) / 100.0 * velocity_gain;

        // Pan: a balance for a stereo sample, equal power for a mono one.
        let pan = percent_of(self.modulated(view, r, TARGET_PAN, r.pan), -100.0, 100.0);
        if r.channels > 1 {
            v.to_left = gain * jmin(1.0f32, 1.0 - pan);
            v.to_right = gain * jmin(1.0f32, 1.0 + pan);
        } else {
            let angle = (pan + 1.0) * std::f32::consts::PI * 0.25;
            let (sin, cos) = sin_cos_f32(angle);
            v.to_left = gain * cos * std::f32::consts::SQRT_2;
            v.to_right = gain * sin * std::f32::consts::SQRT_2;
        }

        v.to_width = percent_of(self.modulated(view, r, TARGET_WIDTH, r.width), -100.0, 100.0);
    }

    /// A control moved under sounding voice `i`: it goes there over a moment,
    /// from wherever it is.
    fn retarget(&mut self, view: &SourceView, i: usize) {
        let mut v = self.voices[i];
        self.aim(view, &view.regions()[v.region], &mut v);
        v.ramp_left = jmax(1, self.samples_for(RAMP_SECONDS));
        let samples = v.ramp_left as f32;
        v.base_step_rate = (v.to_base_step - v.base_step) / f64::from(v.ramp_left);
        v.left_rate = (v.to_left - v.gain_left) / samples;
        v.right_rate = (v.to_right - v.gain_right) / samples;
        v.width_rate = (v.to_width - v.width) / samples;
        self.voices[i] = v;
    }

    fn advance_ramp(v: &mut Voice) {
        v.ramp_left -= 1;
        if v.ramp_left > 0 {
            v.base_step += v.base_step_rate;
            v.gain_left += v.left_rate;
            v.gain_right += v.right_rate;
            v.width += v.width_rate;
        } else {
            v.base_step = v.to_base_step;
            v.gain_left = v.to_left;
            v.gain_right = v.to_right;
            v.width = v.to_width;
        }
        v.step = v.base_step * v.bend_factor;
    }

    fn update_pitch(&self, r: &RegionView, v: &mut Voice) {
        let range = if self.bend >= 0.0 { r.bend_up } else { -r.bend_down };
        v.bend_factor = (f64::from(self.bend * range) / 1200.0).exp2();
        v.step = v.base_step * v.bend_factor;
    }

    fn set_controller(&mut self, cc: usize, value: f32) {
        let moved = self.controllers[cc] != value;
        self.controllers[cc] = value;

        if cc == SUSTAIN_CONTROLLER {
            let down = value >= 64.0;
            if self.pedal && !down {
                for i in 0..MAX_VOICES {
                    if self.voices[i].active() && self.voices[i].sustained {
                        self.voices[i].sustained = false;
                        self.release(i);
                    }
                }
            }
            self.pedal = down;
        }

        let Some(view) = self.view else { return };
        if !moved {
            return;
        }
        for i in 0..MAX_VOICES {
            let v = &self.voices[i];
            if v.active() && view.modulations(&view.regions()[v.region]).iter().any(|m| m.cc as usize == cc) {
                self.retarget(&view, i);
            }
        }
    }

    fn apply_parameters(&mut self, params: &[f32]) {
        let value_of = |index: usize, otherwise: f32| params.get(index).copied().unwrap_or(otherwise);

        let level = value_of(LEVEL, 0.0);
        self.level_gain = if level > -60.0 { 10.0f32.powf(level * 0.05) } else { 0.0 };
        self.attack_added = jlimit(0.0f32, MAX_ADDED_SECONDS, value_of(ATTACK, 0.0));
        self.release_amount = jlimit(-100.0f32, 100.0, value_of(RELEASE, 0.0));

        let velocity = jlimit(0.0f32, 200.0, value_of(VELOCITY, 100.0)) / 100.0;
        let tune = jlimit(-1200.0f32, 1200.0, value_of(TUNE, 0.0));
        if velocity != self.velocity_amount || tune != self.tune_cents {
            self.velocity_amount = velocity;
            self.tune_cents = tune;
            if let Some(view) = self.view {
                for i in 0..MAX_VOICES {
                    if self.voices[i].active() {
                        self.retarget(&view, i);
                    }
                }
            }
        }

        // A controller's parameter speaks when it changes, so that a
        // controller message between two changes is heard; back at UNSET (an
        // undo), the controller goes back to where the instrument starts it.
        for cc in 0..128 {
            let value = jlimit(UNSET, 127.0, value_of(FIRST_CONTROLLER + cc, UNSET));
            if value == self.controller_parameters[cc] {
                continue;
            }
            self.controller_parameters[cc] = value;
            let initial = self.view.map_or(0.0, |view| view.initial_controllers[cc]);
            self.set_controller(cc, if value >= 0.0 { value } else { initial });
        }
    }

    fn enter_stage(&self, v: &mut Voice, mut stage: Stage) {
        loop {
            v.stage = stage;
            match stage {
                Stage::Delay => {
                    v.level = 0.0;
                    v.rate = 0.0;
                    v.stage_left = self.samples_for(v.delay);
                    if v.stage_left > 0 {
                        return;
                    }
                    stage = Stage::Attack;
                }
                Stage::Attack => {
                    v.stage_left = self.samples_for(v.attack);
                    if v.stage_left > 0 {
                        v.rate = (1.0 - v.level) / v.stage_left as f32;
                        return;
                    }
                    v.level = 1.0;
                    stage = Stage::Hold;
                }
                Stage::Hold => {
                    v.rate = 0.0;
                    v.stage_left = self.samples_for(v.hold);
                    if v.stage_left > 0 {
                        return;
                    }
                    stage = Stage::Decay;
                }
                Stage::Decay => {
                    v.stage_left = self.samples_for(v.decay);
                    if v.stage_left > 0 {
                        v.rate = (v.sustain_level - v.level) / v.stage_left as f32;
                        return;
                    }
                    v.level = v.sustain_level;
                    stage = Stage::Sustain;
                }
                Stage::Sustain => {
                    v.rate = 0.0;
                    v.stage_left = 0;
                    if v.level <= 0.0 && !v.one_shot {
                        v.stage = Stage::Done;
                    }
                    return;
                }
                Stage::Release => {
                    // The Release knob as it is now, not as the note began.
                    let seconds = if self.release_amount < 0.0 {
                        v.release * (1.0 + self.release_amount / 100.0)
                    } else if self.release_amount > 0.0 {
                        v.release + added_release(self.release_amount)
                    } else {
                        v.release
                    };
                    v.stage_left = jmax(1, self.samples_for(jmax(MIN_RELEASE_SECONDS, seconds)));
                    v.rate = -v.level / v.stage_left as f32;
                    return;
                }
                Stage::Done => return,
            }
        }
    }

    fn release(&mut self, i: usize) {
        let mut v = self.voices[i];
        if v.active() && v.stage != Stage::Release {
            self.enter_stage(&mut v, Stage::Release);
            self.voices[i] = v;
        }
    }

    fn cut(&mut self, i: usize, seconds: f32) {
        let left = jmax(1, self.samples_for(seconds));
        let v = &mut self.voices[i];
        if !v.active() {
            return;
        }
        v.stage = Stage::Release;
        v.stage_left = left;
        v.rate = -v.level / v.stage_left as f32;
    }

    fn advance_envelope(&self, v: &mut Voice) {
        if v.stage == Stage::Sustain || v.stage == Stage::Done {
            return;
        }
        v.level += v.rate;
        v.stage_left -= 1;
        if v.stage_left > 0 {
            return;
        }
        match v.stage {
            Stage::Delay => self.enter_stage(v, Stage::Attack),
            Stage::Attack => {
                v.level = 1.0;
                self.enter_stage(v, Stage::Hold);
            }
            Stage::Hold => self.enter_stage(v, Stage::Decay),
            Stage::Decay => {
                v.level = v.sustain_level;
                self.enter_stage(v, Stage::Sustain);
            }
            Stage::Release => {
                v.level = 0.0;
                v.stage = Stage::Done;
            }
            Stage::Sustain | Stage::Done => {}
        }
    }

    /// One message, as juce::MidiMessage's predicates read it.
    fn handle(&mut self, m: &MidiMessage) {
        let status = m.data[0] & 0xf0;
        let (d1, d2) = (i32::from(m.data[1]), i32::from(m.data[2]));
        if status == 0x90 && d2 != 0 {
            self.note_on(d1 & 127, jlimit(1, 127, d2));
        } else if status == 0x80 || (status == 0x90 && d2 == 0) {
            self.note_off(d1 & 127);
        } else if status == 0xb0 && d1 == 120 {
            for i in 0..MAX_VOICES {
                self.cut(i, CUT_SECONDS);
            }
            self.held = [false; 128];
            self.num_held = 0;
        } else if status == 0xb0 && d1 == 123 {
            for note in 0..128 {
                if self.held[note as usize] {
                    self.note_off(note);
                }
            }
        } else if status == 0xe0 {
            self.bend = jlimit(-1.0f32, 1.0, ((d1 | (d2 << 7)) - 8192) as f32 / 8192.0);
            if let Some(view) = self.view {
                let regions = view.regions();
                for i in 0..MAX_VOICES {
                    let mut v = self.voices[i];
                    if v.active() {
                        self.update_pitch(&regions[v.region], &mut v);
                        self.voices[i] = v;
                    }
                }
            }
        } else if status == 0xb0 {
            self.set_controller((d1 & 127) as usize, d2 as f32);
        }
    }

    fn render_voice(&self, regions: &[RegionView], v: &mut Voice, left: &mut [f32], right: &mut [f32]) {
        let r = &regions[v.region];
        // SAFETY: the host's `frames` samples per channel, live while held.
        let (in_left, in_right) = unsafe {
            (std::slice::from_raw_parts(r.left, r.frames as usize), std::slice::from_raw_parts(r.right, r.frames as usize))
        };

        // Loop while the note holds a loop_sustain region; after its
        // note-off it plays on through the loop's end.
        let looping = v.loops && (r.loop_mode == LOOP_CONTINUOUS || v.stage != Stage::Release);

        for i in 0..left.len() {
            if !v.active() {
                return;
            }
            let mut index = v.position as i64;
            if looping && index >= v.loop_end {
                v.position -= (v.loop_end - v.loop_start) as f64;
                index = v.position as i64;
            }
            // The loop's last frame leads to its first, not to the one after
            // it in the file, where there may be none.
            let at_seam = looping && index + 1 == v.loop_end && index < v.end;
            if !at_seam && index + 1 >= v.end {
                v.stage = Stage::Done;
                return;
            }
            let at = index as usize;
            let next = if at_seam { v.loop_start as usize } else { at + 1 };
            let frac = (v.position - index as f64) as f32;
            let mut l = in_left[at] + frac * (in_left[next] - in_left[at]);
            let mut rr = in_right[at] + frac * (in_right[next] - in_right[at]);
            if v.width != 1.0 {
                let (middle, side) = ((l + rr) * 0.5, (l - rr) * 0.5 * v.width);
                l = middle + side;
                rr = middle - side;
            }
            left[i] += l * v.gain_left * v.level;
            right[i] += rr * v.gain_right * v.level;
            v.position += v.step;
            if v.ramp_left > 0 {
                Self::advance_ramp(v);
            }
            self.advance_envelope(v);
        }
    }

    fn render(&mut self, left: &mut [f32], right: &mut [f32]) {
        let Some(view) = self.view else { return };
        let regions = view.regions();
        for i in 0..MAX_VOICES {
            if self.voices[i].active() {
                let mut v = self.voices[i];
                self.render_voice(regions, &mut v, left, right);
                self.voices[i] = v;
            }
        }
    }

    fn render_to(&mut self, channels: &mut [&mut [f32]], mut start: usize, mut count: usize) {
        let max_chunk = self.scratch.len() / 2;
        let mut scratch = std::mem::take(&mut self.scratch);
        while count > 0 {
            let chunk = count.min(max_chunk);
            let (left, right) = scratch.split_at_mut(max_chunk);
            let (left, right) = (&mut left[..chunk], &mut right[..chunk]);
            left.fill(0.0);
            right.fill(0.0);
            self.render(left, right);

            let gain = self.level_gain;
            for (o, l) in channels[0][start..start + chunk].iter_mut().zip(left.iter()) {
                *o += *l * gain;
            }
            let out_right = if channels.len() > 1 { 1 } else { 0 };
            for (o, r) in channels[out_right][start..start + chunk].iter_mut().zip(right.iter()) {
                *o += *r * gain;
            }
            start += chunk;
            count -= chunk;
        }
        self.scratch = scratch;
    }

    /// A new instrument, as the kernel takes a new Source: every voice goes,
    /// the controllers and the switch start from the instrument's. The views
    /// must stay valid until a later call hands another. None after a
    /// prepare, when the host has none: silence.
    pub fn set_sfz(&mut self, view: Option<SourceView>) {
        for v in self.voices.iter_mut() {
            *v = Voice::IDLE;
        }
        self.view = view;
        // The new instrument's controllers, then the parameters' again.
        self.controller_parameters = [UNSET; 128];
        if let Some(view) = view {
            self.controllers = view.initial_controllers;
            self.current_switch = view.initial_switch;
        }
        self.meters[0] = self.current_switch as f32;
    }
}

impl KernelEffect for Sfz {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        self.sample_rate = if sample_rate > 0.0 { sample_rate } else { 44100.0 };
        self.scratch = vec![0.0; max_block.max(512) * 2];
        // Silence until the host hands the instrument again (it does,
        // before the next block): a prepared kernel starts from fresh voices
        // and a fresh channel. The draw and the voices' ages go on.
        self.view = None;
        for v in self.voices.iter_mut() {
            *v = Voice::IDLE;
        }
        self.held = [false; 128];
        self.num_held = 0;
        self.round_robin = [0; 128];
        self.release_robin = [0; 128];
        self.controllers = [0.0; 128];
        self.controller_parameters = [UNSET; 128];
        self.pedal = false;
        self.bend = 0.0;
        self.previous_note = -1;
        self.current_switch = -1;
        self.meters[0] = -1.0;
        // Played natively, the instrument held is handed again, as the
        // kernel's bridge hands its source after a prepare.
        if let Some(held) = self.held_choice.take() {
            self.set_sfz(held.view());
            self.held_choice = Some(held);
        }
    }

    fn take_built(&mut self, built: &mut Built) {
        let Some(b) = built.downcast_mut::<BuiltSfz>() else { return };
        let Some(new) = b.choice.as_deref() else { return };
        // The voices of the old instrument stop here, before it goes back
        // to the host with `built`.
        self.set_sfz(new.view());
        std::mem::swap(&mut self.held_choice, &mut b.choice);
    }

    fn set_sfz(&mut self, view: Option<SourceView>) {
        Sfz::set_sfz(self, view);
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], params: &[f32], ctx: &Context) {
        for c in channels.iter_mut() {
            c.fill(0.0);
        }
        if channels.is_empty() || channels[0].is_empty() || self.scratch.is_empty() {
            self.meters[0] = self.current_switch as f32;
            return;
        }
        let num_samples = channels[0].len();

        if ctx.all_notes_off {
            for i in 0..MAX_VOICES {
                self.cut(i, CUT_SECONDS);
            }
            self.held = [false; 128];
            self.num_held = 0;
            self.pedal = false;
        }

        self.apply_parameters(params);

        let mut pos = 0usize;
        for m in ctx.midi {
            let at = jlimit(0.0, num_samples as f64, (m.time * self.sample_rate).round()) as usize;
            if at > pos {
                self.render_to(channels, pos, at - pos);
                pos = at;
            }
            self.handle(m);
        }
        if pos < num_samples {
            self.render_to(channels, pos, num_samples - pos);
        }
        self.meters[0] = self.current_switch as f32;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const _: () = assert!(std::mem::size_of::<RegionView>() == 232);
    const _: () = assert!(std::mem::size_of::<SourceView>() == 32 + 512 + 256 + 4 + 4 + 32);

    fn region(left: &[f32]) -> RegionView {
        RegionView {
            left: left.as_ptr(),
            right: left.as_ptr(),
            frames: left.len() as i64,
            sample_rate: 48000.0,
            channels: 1,
            lo_key: 0,
            hi_key: 127,
            lo_vel: 1,
            hi_vel: 127,
            key_center: 60,
            key_track: 100.0,
            transpose: 0,
            tune: 0.0,
            bend_up: 200.0,
            bend_down: -200.0,
            volume: 0.0,
            amplitude: 100.0,
            pan: 0.0,
            amp_vel_track: 100.0,
            offset: 0,
            end: -1,
            loop_start: -1,
            loop_end: -1,
            loop_mode: 0,
            trigger: 0,
            amp_delay: 0.0,
            amp_attack: 0.0,
            amp_hold: 0.0,
            amp_decay: 0.0,
            amp_sustain: 100.0,
            amp_release: 0.001,
            seq_length: 1,
            seq_position: 1,
            lo_rand: 0.0,
            hi_rand: 1.0,
            sw_last: -1,
            sw_down: -1,
            sw_up: -1,
            sw_previous: -1,
            group: 0,
            off_by: 0,
            off_mode: 0,
            first_controller: 0,
            num_controllers: 0,
            width: 100.0,
            velocity_curve: -1,
            first_modulation: 0,
            num_modulations: 0,
        }
    }

    fn view_of(regions: &[RegionView]) -> SourceView {
        SourceView { regions: regions.as_ptr(), num_regions: regions.len(), ..SourceView::EMPTY }
    }

    fn play(s: &mut Sfz, midi: &[MidiMessage], n: usize) -> Vec<f32> {
        let (mut l, mut r) = (vec![0.0; n], vec![0.0; n]);
        let ctx = Context { midi, ..Context::IDLE };
        s.process_with(&mut [&mut l, &mut r], &[0.0], &ctx);
        l
    }

    #[test]
    fn plays_a_note_until_it_ends_and_a_switch_key_is_silent() {
        let sample = vec![0.5f32; 48000];
        let mut loud = region(&sample);
        loud.sw_last = 24;
        loud.lo_key = 36;
        let mut soft = loud;
        soft.sw_last = 26;
        soft.volume = -12.0;
        let regions = [loud, soft];
        let mut view = view_of(&regions);
        view.switch_keys[24] = 1;
        view.switch_keys[26] = 1;
        view.initial_switch = 24;

        let mut s = Sfz::default();
        s.prepare(48000.0, 512);
        s.set_sfz(Some(view));
        let a = play(&mut s, &[MidiMessage::short(0.0, [0x90, 60, 127])], 256);
        assert!(a[100] > 0.4, "{}", a[100]);
        assert_eq!(s.meters(), &[24.0]);

        // Off, then the soft articulation: the switch key itself sounds no
        // region (none covers it).
        play(&mut s, &[MidiMessage::short(0.0, [0x80, 60, 0])], 2048);
        let b = play(&mut s, &[MidiMessage::short(0.0, [0x90, 26, 100]), MidiMessage::short(0.0, [0x90, 60, 127])], 256);
        assert_eq!(s.meters(), &[26.0]);
        assert!(b[100] > 0.05 && b[100] < 0.2, "{}", b[100]);
    }

    #[test]
    fn a_controller_moves_the_level_and_its_parameter_can_let_go_of_it() {
        let sample = vec![0.5f32; 48000];
        let mut r = region(&sample);
        r.channels = 2;
        r.num_modulations = 1;
        let regions = [r];
        let modulations = [ModulationView { target: TARGET_AMPLITUDE, cc: 105, depth: 100.0, curve: 0 }];
        let curves = [std::array::from_fn::<f32, 128, _>(|i| i as f32 / 127.0)];
        let mut view = view_of(&regions);
        view.modulations = modulations.as_ptr();
        view.num_modulations = 1;
        view.curves = curves.as_ptr();
        view.num_curves = 1;
        view.initial_controllers[105] = 63.5;

        let mut s = Sfz::default();
        s.prepare(48000.0, 512);
        s.set_sfz(Some(view));
        let mut params = [UNSET; NUM_PARAMS];
        params[..FIRST_CONTROLLER].copy_from_slice(&[0.0, 0.0, 0.0, 100.0, 0.0]);
        let mut level = |params: &[f32], midi: &[MidiMessage]| {
            let (mut l, mut r) = (vec![0.0; 512], vec![0.0; 512]);
            let ctx = Context { midi, ..Context::IDLE };
            s.process_with(&mut [&mut l, &mut r], params, &ctx);
            l[511]
        };
        let near = |a: f32, b: f32| (a - b).abs() < 1.0e-4;

        assert!(near(level(&params, &[MidiMessage::short(0.0, [0x90, 60, 127])]), 0.25));
        params[FIRST_CONTROLLER + 105] = 127.0;
        assert!(near(level(&params, &[]), 0.5));
        // A message moves it past the parameter, which speaks again when it
        // changes: here to UNSET, the instrument's own.
        assert!(near(level(&params, &[MidiMessage::short(0.0, [0xb0, 105, 0])]), 0.0));
        assert!(near(level(&params, &[]), 0.0));
        params[FIRST_CONTROLLER + 105] = UNSET;
        assert!(near(level(&params, &[]), 0.25));
    }

    #[test]
    fn a_loop_to_the_last_frame_goes_on_and_a_silent_region_chokes_it() {
        let sample = vec![0.5f32; 100];
        let mut open = region(&sample);
        open.lo_key = 46;
        open.hi_key = 46;
        open.key_center = 46;
        open.off_by = 2;
        open.loop_mode = LOOP_CONTINUOUS;
        open.loop_start = 20;
        open.loop_end = 99;
        // As the host hands *silence: a region with no audio.
        let mut silence = region(&sample);
        silence.left = std::ptr::null();
        silence.right = std::ptr::null();
        silence.frames = 0;
        silence.lo_key = 42;
        silence.hi_key = 42;
        silence.group = 2;
        let regions = [open, silence];

        let mut s = Sfz::default();
        s.prepare(48000.0, 512);
        s.set_sfz(Some(view_of(&regions)));
        let a = play(&mut s, &[MidiMessage::short(0.0, [0x90, 46, 127])], 512);
        assert!((a[511] - 0.5).abs() < 1.0e-4, "{}", a[511]);
        play(&mut s, &[MidiMessage::short(0.0, [0x90, 42, 127])], 512);
        assert_eq!(play(&mut s, &[], 512)[511], 0.0);
    }

    #[test]
    fn silent_without_an_instrument_and_after_a_prepare() {
        let mut s = Sfz::default();
        s.prepare(44100.0, 128);
        let a = play(&mut s, &[MidiMessage::short(0.0, [0x90, 60, 100])], 128);
        assert!(a.iter().all(|x| *x == 0.0));
        assert_eq!(s.meters(), &[-1.0]);
    }

    #[test]
    fn a_patch_without_a_host_builds_silence() {
        let patch = serde_json::json!({ "path": "/nowhere.sfz", "modified": "0" });
        let mut built = build(&patch, None, 48000.0, None).unwrap().unwrap();
        let mut s = Sfz::default();
        s.prepare(48000.0, 64);
        s.take_built(&mut built);
        assert!(s.view.is_none());
        assert!(build(&patch, Some(&patch), 48000.0, None).unwrap().is_none());
    }
}
