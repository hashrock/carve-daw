//! Acoustic Drums, carve-daw's recorded kit without the samples
//! (src/plugins/AcousticDrumsKernel.cpp), ported line for line: 28 pads on
//! the General MIDI kit's notes, the hats choking each other, velocity picking
//! a layer and a gain that runs smoothly across the layers, and the kit's bus
//! compressor after it all. A hit is played by the decoder (decoder.rs); the
//! kit runs at its own 48kHz and reaches any other rate through JUCE's
//! Lagrange interpolator, as the C++ does.
//!
//! It is played as a ported kernel (effects::PORTS, through ffi_effects and
//! carve-daw's kernels::RustPort), as the Electric Bass is: the app keeps the
//! parameter table (the compressor's six knobs) and hands the notes over as
//! MIDI in `Context::midi`. The drums' own knobs (seven per pad) are not
//! parameters but plain properties of the plugin; they come in
//! `Context::inputs`, with the compressor's switch after them. What the
//! editor reads goes back through `meters`. The arithmetic is the C++'s, in
//! the same order and the same precision, so `carve-render --check-rust-ports`
//! finds the two equal to the bit (the C++ is compiled without fused
//! multiply-add).

pub mod decoder;

use std::sync::OnceLock;

use crate::audio_clip::Lagrange;
use crate::effects::bus_compressor::BusCompressor;
use crate::effects::{Context, KernelEffect, jlimit, round_to_int};
use decoder::{Alias, HitVoice, Instrument, Kit, Quality, RenderOptions, with_alias};

/// The analysis the app plays, built into the library (the app's own copy is
/// in its BinaryData: assets/instruments/acoustic-drums.ctd).
pub(crate) const KIT_BYTES: &[u8] =
    include_bytes!("../../../../assets/instruments/acoustic-drums.ctd");

/// The kit, parsed once, the first time a kit is made (off the audio thread).
pub fn kit() -> Option<&'static Kit> {
    static KIT: OnceLock<Option<Kit>> = OnceLock::new();
    KIT.get_or_init(|| Kit::parse(KIT_BYTES).ok()).as_ref()
}

// The parameters, in AcousticDrumsKernel::Parameter's order: the kit's bus
// compressor, after everything.
pub const COMP_THRESHOLD: usize = 0;
pub const COMP_MIX: usize = 5;
pub const NUM_PARAMS: usize = 6;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Group {
    KickSnare,
    Hats,
    Toms,
    Cymbals,
    Percussion,
}

#[derive(Clone, Copy, Debug)]
pub struct Pad {
    /// The kit's instrument id (or alias id).
    pub id: &'static str,
    pub name: &'static str,
    /// What fits on a pad.
    pub short_name: &'static str,
    /// The second is 0 when there is only one.
    pub notes: [i32; 2],
    /// The kit's balance against itself.
    pub mix: f32,
    pub group: Group,
}

const fn pad(
    id: &'static str,
    name: &'static str,
    short_name: &'static str,
    notes: [i32; 2],
    mix: f32,
    group: Group,
) -> Pad {
    Pad {
        id,
        name,
        short_name,
        notes,
        mix,
        group,
    }
}

pub const NUM_PADS: usize = 28;

pub const PADS: [Pad; NUM_PADS] = [
    pad("kick", "Kick", "Kick", [36, 35], 1.0, Group::KickSnare),
    pad("snare", "Snare", "Snare", [38, 0], 0.8, Group::KickSnare),
    pad("rim", "Rimshot", "Rim", [40, 0], 0.8, Group::KickSnare),
    pad(
        "xstick",
        "Cross Stick",
        "X-Stk",
        [37, 0],
        0.5,
        Group::KickSnare,
    ),
    pad("hhc", "Closed Hat", "CH", [42, 0], 0.35, Group::Hats),
    pad("hhp", "Pedal Hat", "Pedal", [44, 0], 0.25, Group::Hats),
    pad("hhh", "Half-Open Hat", "Half", [52, 0], 0.4, Group::Hats),
    pad("hho", "Open Hat", "OH", [46, 0], 0.45, Group::Hats),
    pad("hhs", "Hat Splash", "Splash", [55, 0], 0.4, Group::Hats),
    pad("htom", "High Tom", "HT", [50, 0], 0.8, Group::Toms),
    pad("mtom", "Mid Tom", "MT", [48, 47], 0.8, Group::Toms),
    pad("ltom", "Low Tom", "LT", [45, 0], 0.85, Group::Toms),
    pad("ftom", "Floor Tom", "FT", [43, 41], 0.9, Group::Toms),
    pad("crash", "Crash", "Crash", [49, 57], 0.6, Group::Cymbals),
    pad("ride", "Ride", "Ride", [51, 59], 0.4, Group::Cymbals),
    pad("bell", "Ride Bell", "Bell", [53, 0], 0.45, Group::Cymbals),
    pad(
        "cowbell",
        "Cowbell",
        "Cowbl",
        [56, 0],
        0.45,
        Group::Percussion,
    ),
    pad(
        "tamb",
        "Tambourine",
        "Tamb",
        [54, 0],
        0.4,
        Group::Percussion,
    ),
    pad(
        "shaker",
        "Shaker",
        "Shakr",
        [70, 82],
        0.35,
        Group::Percussion,
    ),
    pad(
        "claves",
        "Claves",
        "Clave",
        [75, 0],
        0.45,
        Group::Percussion,
    ),
    pad(
        "wbhi",
        "Woodblock Hi",
        "WB Hi",
        [76, 0],
        0.45,
        Group::Percussion,
    ),
    pad(
        "wblo",
        "Woodblock Lo",
        "WB Lo",
        [77, 0],
        0.45,
        Group::Percussion,
    ),
    pad(
        "bongoh",
        "Bongo Hi",
        "Bng Hi",
        [60, 0],
        0.6,
        Group::Percussion,
    ),
    pad(
        "bongol",
        "Bongo Lo",
        "Bng Lo",
        [61, 0],
        0.6,
        Group::Percussion,
    ),
    pad("conga", "Conga", "Conga", [63, 62], 0.65, Group::Percussion),
    pad("tumba", "Tumba", "Tumba", [64, 0], 0.65, Group::Percussion),
    pad(
        "timbh",
        "Timbale Hi",
        "Tmb Hi",
        [65, 0],
        0.6,
        Group::Percussion,
    ),
    pad(
        "timbl",
        "Timbale Lo",
        "Tmb Lo",
        [66, 0],
        0.6,
        Group::Percussion,
    ),
];

/// The knobs every drum has, in AcousticDrumsKernel::Param's order.
#[derive(Clone, Copy, Debug)]
pub struct ParamSpec {
    /// The property is `<pad id>_<key>`.
    pub key: &'static str,
    pub name: &'static str,
    pub minimum: f32,
    pub maximum: f32,
    pub default_value: f32,
}

pub const LEVEL: usize = 0;
pub const TUNE: usize = 1;
pub const DECAY: usize = 2;
pub const ATTACK: usize = 3;
pub const BODY: usize = 4;
pub const NOISE: usize = 5;
pub const TONE: usize = 6;
pub const PARAMS_PER_PAD: usize = 7;

pub const PARAM_SPECS: [ParamSpec; PARAMS_PER_PAD] = [
    ParamSpec {
        key: "level",
        name: "Level",
        minimum: -30.0,
        maximum: 6.0,
        default_value: 0.0,
    },
    ParamSpec {
        key: "tune",
        name: "Tune",
        minimum: -12.0,
        maximum: 12.0,
        default_value: 0.0,
    },
    ParamSpec {
        key: "decay",
        name: "Decay",
        minimum: 0.25,
        maximum: 4.0,
        default_value: 1.0,
    },
    ParamSpec {
        key: "attack",
        name: "Attack",
        minimum: -30.0,
        maximum: 12.0,
        default_value: 0.0,
    },
    ParamSpec {
        key: "body",
        name: "Body",
        minimum: -30.0,
        maximum: 12.0,
        default_value: 0.0,
    },
    ParamSpec {
        key: "noise",
        name: "Noise",
        minimum: -30.0,
        maximum: 12.0,
        default_value: 0.0,
    },
    ParamSpec {
        key: "tone",
        name: "Tone",
        minimum: -6.0,
        maximum: 6.0,
        default_value: 0.0,
    },
];

// What the host hands over in `Context::inputs` (AcousticDrumsKernel's
// PortBridge): each pad's seven knobs, pad by pad, then the compressor's
// switch.
pub const INPUT_COMPRESSOR_ON: usize = NUM_PADS * PARAMS_PER_PAD;
pub const NUM_INPUTS: usize = INPUT_COMPRESSOR_ON + 1;

/// The input a pad's knob comes in.
pub const fn input_index(pad: usize, param: usize) -> usize {
    pad * PARAMS_PER_PAD + param
}

// What goes back after a block (AcousticDrumsKernel::publishMeters): how
// many times each pad was hit in it, whether the compressor ran, its most
// reduction (dB) and the block's input peak (a gain) for its history.
pub const METER_COMPRESSOR_ON: usize = NUM_PADS;
pub const METER_REDUCTION_DB: usize = NUM_PADS + 1;
pub const METER_PEAK_IN: usize = NUM_PADS + 2;
pub const NUM_METERS: usize = NUM_PADS + 3;

const MAX_VOICES: usize = 32;
const CHOKE_SECONDS: f64 = 0.04; // an open hat closed by the next hat
const STEAL_SECONDS: f64 = 0.01; // a voice taken for a new hit
const MASTER_GAIN: f64 = 0.7; // the prototype's master, which its balance assumes

/// juce::Decibels::decibelsToGain for a double, with its -100 dB floor.
fn decibels_to_gain_f64(db: f64) -> f64 {
    if db > -100.0 {
        10.0f64.powf(db * 0.05)
    } else {
        0.0
    }
}

/// The pad a note plays, or None (later pads take a note from earlier ones,
/// as the C++'s map is built).
fn note_map() -> [i8; 128] {
    let mut map = [-1i8; 128];
    for (i, p) in PADS.iter().enumerate() {
        for &note in &p.notes {
            if note > 0 {
                map[note as usize] = i as i8;
            }
        }
    }
    map
}

fn find_alias(kit: &'static Kit, id: &str) -> Option<&'static Alias> {
    kit.aliases.iter().find(|a| a.id == id)
}

fn find_instrument(kit: &'static Kit, id: &str) -> Option<&'static Instrument> {
    match find_alias(kit, id) {
        Some(alias) => kit.find(&alias.of),
        None => kit.find(id),
    }
}

/// What the decoder is handed for `pad` with the knobs as `values` has them
/// (AcousticDrumsKernel::makeRenderOptions).
pub fn render_options(pad: usize, values: &[[f32; PARAMS_PER_PAD]; NUM_PADS]) -> RenderOptions {
    let value = |p: usize| f64::from(values[pad][p]);
    let mut opts = RenderOptions {
        tune: value(TUNE),
        decay: value(DECAY),
        attack: value(ATTACK),
        modes_gain: value(BODY),
        noise_gain: value(NOISE),
        tilt: value(TONE),
        ..RenderOptions::default()
    };

    // A knob at the bottom of its travel is that part switched off, which
    // also saves synthesising it.
    opts.transient = opts.attack > f64::from(PARAM_SPECS[ATTACK].minimum) + 0.01;
    opts.modes = opts.modes_gain > f64::from(PARAM_SPECS[BODY].minimum) + 0.01;
    opts.noise = opts.noise_gain > f64::from(PARAM_SPECS[NOISE].minimum) + 0.01;

    // The two toms the kit has no recordings of are its other two, retuned.
    if let Some(kit) = kit()
        && let Some(alias) = find_alias(kit, PADS[pad].id)
    {
        opts = with_alias(alias, opts);
    }

    opts
}

/// Runs the kit at its own rate and hands the host its rate: the voices
/// fill a FIFO at 48kHz, a Lagrange interpolator drains it. Pass-through
/// when the two agree, which is the usual case.
struct Bridge {
    ratio: f64,
    pass_through: bool,
    fifo: Vec<f32>,
    available: usize,
    interpolator: Lagrange,
}

impl Bridge {
    const CHUNK_SIZE: usize = 256;

    fn new() -> Self {
        Bridge {
            ratio: 1.0,
            pass_through: true,
            fifo: Vec::new(),
            available: 0,
            interpolator: Lagrange::new(),
        }
    }

    fn prepare(&mut self, source: f64, host: f64) {
        self.ratio = source / host;
        self.pass_through = (self.ratio - 1.0).abs() < 1.0e-9;
        self.fifo = vec![0.0; (Self::CHUNK_SIZE as f64 * self.ratio).ceil() as usize + 16];
        self.available = 0;
        self.interpolator = Lagrange::new();
    }

    fn process(&mut self, mut out: &mut [f32], mut generate: impl FnMut(&mut [f32])) {
        if self.pass_through {
            generate(out);
            return;
        }

        // In pieces no larger than the FIFO was sized for.
        while !out.is_empty() {
            let chunk = out.len().min(Self::CHUNK_SIZE);
            let needed = (chunk as f64 * self.ratio).ceil() as usize + 2;

            if self.available < needed {
                generate(&mut self.fifo[self.available..needed]);
                self.available = needed;
            }

            let (head, rest) = out.split_at_mut(chunk);
            let used = self.interpolator.process(self.ratio, &self.fifo, head);
            if used < self.available {
                self.fifo.copy_within(used..self.available, 0);
            }
            self.available = self.available.saturating_sub(used);
            out = rest;
        }
    }
}

struct Slot {
    voice: HitVoice,
    active: bool,
    /// In the hats' choke group.
    choke: bool,
    gain: f64,
    fade: f64,
    /// 0: not fading.
    fade_step: f64,
    age: u64,
    scratch: [f32; HitVoice::BLOCK],
}

/// The voices into `out` (cleared first).
fn render_voices(slots: &mut [Slot], out: &mut [f32]) {
    out.fill(0.0);
    let num_samples = out.len();

    for slot in slots.iter_mut() {
        if !slot.active {
            continue;
        }

        let mut done = 0;
        while done < num_samples && slot.active {
            let count = (num_samples - done).min(HitVoice::BLOCK);
            let written = slot.voice.render(&mut slot.scratch, count);

            for i in 0..written {
                out[done + i] += (f64::from(slot.scratch[i]) * slot.gain * slot.fade) as f32;

                if slot.fade_step > 0.0 {
                    slot.fade -= slot.fade_step;

                    if slot.fade <= 0.0 {
                        slot.active = false;
                        break;
                    }
                }
            }

            done += written;

            if written < count || slot.voice.done() {
                slot.active = false;
            }
        }
    }
}

/// AcousticDrumsKernel: the voices, the hats' choke, the bridge to the
/// host's rate and the compressor.
pub struct AcousticDrums {
    sample_rate: f64,
    kit: Option<&'static Kit>,
    /// Each pad's instrument in the kit (an alias's, for an alias).
    instruments: [Option<&'static Instrument>; NUM_PADS],
    note_map: [i8; 128],
    slots: Vec<Slot>,
    round_robin: [u32; NUM_PADS],
    note_seed: u32,
    age: u64,
    bridge: Bridge,
    compressor: BusCompressor,
    values: [[f32; PARAMS_PER_PAD]; NUM_PADS],
    meters: [f32; NUM_METERS],
    num_meters: usize,
}

impl Default for AcousticDrums {
    fn default() -> Self {
        // Voices are made, and their working memory reserved, here rather
        // than on the audio thread: after reserve() a hit allocates nothing.
        let kit = kit();
        let mut slots = Vec::new();
        let mut instruments = [None; NUM_PADS];
        if let Some(kit) = kit {
            for _ in 0..MAX_VOICES {
                let mut voice = HitVoice::default();
                voice.reserve(kit);
                slots.push(Slot {
                    voice,
                    active: false,
                    choke: false,
                    gain: 1.0,
                    fade: 1.0,
                    fade_step: 0.0,
                    age: 0,
                    scratch: [0.0; HitVoice::BLOCK],
                });
            }
            for (i, slot) in instruments.iter_mut().enumerate() {
                *slot = find_instrument(kit, PADS[i].id);
            }
        }
        let mut values = [[0.0f32; PARAMS_PER_PAD]; NUM_PADS];
        for pad_values in &mut values {
            for (p, v) in pad_values.iter_mut().enumerate() {
                *v = PARAM_SPECS[p].default_value;
            }
        }
        AcousticDrums {
            sample_rate: 44100.0,
            kit,
            instruments,
            note_map: note_map(),
            slots,
            round_robin: [0; NUM_PADS],
            note_seed: 0,
            age: 0,
            bridge: Bridge::new(),
            compressor: BusCompressor::default(),
            values,
            meters: [0.0; NUM_METERS],
            num_meters: 0,
        }
    }
}

impl AcousticDrums {
    fn kill_all(&mut self) {
        for slot in &mut self.slots {
            slot.active = false;
        }
    }

    fn trigger(&mut self, pad: usize, velocity: f32, full_quality: bool) {
        let (Some(kit), Some(inst)) = (self.kit, self.instruments[pad]) else {
            return;
        };
        if inst.layers.is_empty() || self.slots.is_empty() {
            return;
        }

        self.meters[pad] += 1.0;

        let level = self.values[pad][LEVEL];
        if level <= PARAM_SPECS[LEVEL].minimum + 0.01 {
            return;
        }

        // Velocity picks a layer, and a gain that runs continuously across
        // the layers: each layer's average level at its centre, interpolated
        // in between, so a velocity ramp is a smooth crescendo, not steps.
        let vel = jlimit(1.0, 127.0, f64::from(velocity) * 127.0);
        let l = inst.layers.len() as i32;
        let li = (l - 1).min((vel / 128.0 * f64::from(l)).floor() as i32);

        let layer_level = |i: i32| {
            let layer = &inst.layers[i as usize];
            let mut sum = 0.0;
            for h in layer {
                sum += h.lvl;
            }
            sum / layer.len() as f64
        };
        let centre = |i: i32| (f64::from(i) + 0.5) / f64::from(l) * 127.0;
        let pos_in_layers = vel / 127.0 * f64::from(l) - 0.5;
        let target = if pos_in_layers <= 0.0 {
            let ratio = vel / centre(0);
            layer_level(0) * if 0.15 < ratio { ratio } else { 0.15 }
        } else if pos_in_layers >= f64::from(l - 1) {
            layer_level(l - 1) * (1.0 + 0.25 * (pos_in_layers - f64::from(l - 1)))
        } else {
            let i = pos_in_layers.floor() as i32;
            let f = pos_in_layers - f64::from(i);
            (layer_level(i).ln() * (1.0 - f) + layer_level(i + 1).ln() * f).exp()
        };

        let hits = &inst.layers[li as usize];
        let at = self.round_robin[pad] as usize % hits.len();
        self.round_robin[pad] = self.round_robin[pad].wrapping_add(1);
        let hit = &hits[at];

        // The hats choke each other.
        let choke = !inst.choke.is_empty();
        let fs = f64::from(kit.fs);

        if choke {
            for slot in &mut self.slots {
                if slot.active && slot.choke && slot.fade_step == 0.0 {
                    slot.fade_step = 1.0 / (CHOKE_SECONDS * fs);
                }
            }
        }

        // A free voice, or the oldest one, faded out quickly.
        let mut free = self.slots.iter().position(|s| !s.active);

        if free.is_none() {
            let mut oldest: Option<usize> = None;
            for (i, slot) in self.slots.iter().enumerate() {
                if slot.fade_step == 0.0 && oldest.is_none_or(|o| slot.age < self.slots[o].age) {
                    oldest = Some(i);
                }
            }
            if let Some(o) = oldest {
                self.slots[o].fade_step = 1.0 / (STEAL_SECONDS * fs);
            }

            // Take whichever is closest to silent.
            let mut quietest = 0;
            for (i, slot) in self.slots.iter().enumerate() {
                if slot.fade < self.slots[quietest].fade {
                    quietest = i;
                }
            }
            free = Some(quietest);
        }
        let Some(free) = free else { return };

        let mut opts = render_options(pad, &self.values);
        opts.quality = if full_quality {
            Quality::Full
        } else {
            Quality::Mid
        };

        // A different noise every hit, but the same sequence on every export.
        self.note_seed = self.note_seed.wrapping_add(1);
        opts.seed = 1u32.wrapping_add(self.note_seed.wrapping_mul(2_654_435_761));

        self.age += 1;
        let age = self.age;
        let slot = &mut self.slots[free];
        slot.voice.start(kit, inst, hit, &opts);
        slot.active = true;
        slot.choke = choke;
        slot.gain = target / hit.lvl
            * f64::from(PADS[pad].mix)
            * MASTER_GAIN
            * decibels_to_gain_f64(f64::from(level));
        slot.fade = 1.0;
        slot.fade_step = 0.0;
        slot.age = age;
    }
}

impl KernelEffect for AcousticDrums {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        self.sample_rate = sample_rate;
        let source = self.kit.map_or(sample_rate, |k| f64::from(k.fs));
        self.bridge.prepare(source, sample_rate);
        self.compressor.prepare(sample_rate, max_block);
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        self.num_meters = 0;
        self.meters = [0.0; NUM_METERS];
        if channels.is_empty() || p.len() < NUM_PARAMS {
            return;
        }

        // The drums' knobs as the plugin's tree has them (the defaults when
        // the host hands none over).
        for (pad, pad_values) in self.values.iter_mut().enumerate() {
            for (param, v) in pad_values.iter_mut().enumerate() {
                *v = ctx
                    .inputs
                    .get(input_index(pad, param))
                    .copied()
                    .unwrap_or(PARAM_SPECS[param].default_value);
            }
        }
        let compressor_on = ctx.inputs.get(INPUT_COMPRESSOR_ON).copied().unwrap_or(0.0) >= 0.5;

        for c in channels.iter_mut() {
            c.fill(0.0);
        }

        if ctx.all_notes_off {
            self.kill_all();
        }

        let num_samples = channels[0].len();
        let (first, rest) = channels.split_at_mut(1);
        let out: &mut [f32] = &mut first[0][..];
        let mut pos = 0usize;

        for m in ctx.midi {
            // juce::MidiMessage::isNoteOn: a note-on with a velocity.
            if m.data[0] & 0xf0 != 0x90 || m.data[2] == 0 {
                continue;
            }

            let pad = self
                .note_map
                .get(usize::from(m.data[1]))
                .copied()
                .unwrap_or(-1);
            if pad < 0 {
                continue;
            }

            // Seconds from the start of the block, as the host hands every
            // instrument its MIDI.
            let at = jlimit(
                0,
                num_samples as i32,
                round_to_int(m.time * self.sample_rate),
            ) as usize;

            if at > pos {
                let slots = &mut self.slots;
                self.bridge
                    .process(&mut out[pos..at], |dst| render_voices(slots, dst));
                pos = at;
            }

            // juce::MidiMessage::getFloatVelocity, a float.
            let velocity = f32::from(m.data[2]) * (1.0f32 / 127.0);
            self.trigger(pad as usize, velocity, ctx.rendering);
        }

        if pos < num_samples {
            let slots = &mut self.slots;
            self.bridge
                .process(&mut out[pos..], |dst| render_voices(slots, dst));
        }

        if compressor_on {
            self.compressor
                .process(&mut [&mut out[..]], &p[..NUM_PARAMS]);
            let m = self.compressor.meters();
            self.meters[METER_COMPRESSOR_ON] = 1.0;
            self.meters[METER_REDUCTION_DB] = m.first().copied().unwrap_or(0.0);
            self.meters[METER_PEAK_IN] = m.get(1).copied().unwrap_or(0.0);
        }

        if let Some(second) = rest.first_mut() {
            second.copy_from_slice(out);
        }

        self.num_meters = NUM_METERS;
    }

    fn meters(&self) -> &[f32] {
        &self.meters[..self.num_meters]
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::effects::MidiMessage;

    #[test]
    fn the_kit_parses_with_every_pad() {
        let kit = kit().expect("the kit parses");
        assert_eq!(kit.fs, 48000);
        for p in &PADS {
            assert!(
                find_instrument(kit, p.id).is_some(),
                "no instrument for {}",
                p.id
            );
        }
    }

    fn play(sample_rate: f64, rendering: bool) -> Vec<f32> {
        let mut drums = AcousticDrums::default();
        drums.prepare(sample_rate, 512);
        let params = [-18.0, 4.0, 10.0, 120.0, 0.0, 1.0];
        let midi = [
            MidiMessage::short(0.0, [0x90, 36, 100]),
            MidiMessage::short(0.001, [0x90, 42, 80]),
        ];
        let mut out = Vec::new();
        for block in 0..300 {
            let (mut l, mut r) = (vec![0.0f32; 512], vec![0.0f32; 512]);
            let mut channels: [&mut [f32]; 2] = [&mut l, &mut r];
            let ctx = Context {
                midi: if block == 0 { &midi } else { &[] },
                rendering,
                ..Context::IDLE
            };
            drums.process_with(&mut channels, &params, &ctx);
            if block == 0 {
                assert_eq!(drums.meters()[0], 1.0);
                assert_eq!(drums.meters()[4], 1.0);
            }
            out.extend_from_slice(&l);
        }
        out
    }

    #[test]
    fn a_kick_and_a_hat_sound_and_end() {
        for (rate, rendering) in [(48000.0, true), (48000.0, false), (44100.0, false)] {
            let out = play(rate, rendering);
            let peak = out.iter().fold(0.0f32, |a, &x| a.max(x.abs()));
            assert!(peak > 0.05 && peak < 4.0, "peak {peak} at {rate}");
            assert!(out.iter().all(|x| x.is_finite()));
            let tail = &out[out.len() - 512..];
            assert!(
                tail.iter().all(|x| x.abs() < 1e-3),
                "still ringing at the end"
            );
        }
    }

    #[test]
    fn a_pad_at_the_bottom_of_its_level_is_silent_but_counted() {
        let mut drums = AcousticDrums::default();
        drums.prepare(48000.0, 512);
        let mut inputs = [0.0f32; NUM_INPUTS];
        for pad in 0..NUM_PADS {
            for p in 0..PARAMS_PER_PAD {
                inputs[input_index(pad, p)] = PARAM_SPECS[p].default_value;
            }
        }
        inputs[input_index(0, LEVEL)] = PARAM_SPECS[LEVEL].minimum;
        let midi = [MidiMessage::short(0.0, [0x90, 36, 100])];
        let (mut l, mut r) = (vec![0.0f32; 512], vec![0.0f32; 512]);
        let mut channels: [&mut [f32]; 2] = [&mut l, &mut r];
        let ctx = Context {
            midi: &midi,
            inputs: &inputs,
            ..Context::IDLE
        };
        drums.process_with(&mut channels, &[0.0; NUM_PARAMS], &ctx);
        assert_eq!(drums.meters()[0], 1.0);
        assert!(l.iter().all(|&x| x == 0.0));
    }
}
