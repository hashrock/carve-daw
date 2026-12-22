//! carve-daw's built-in effects, ported from its C++ kernels (src/kernels/)
//! one at a time. Each is the same arithmetic as the kernel it replaces, so
//! the app plays the port (through ffi_effects) and
//! the web playground can play the very same code.
//!
//! A port takes the kernel's parameters as the kernel does: one f32 per
//! parameter, in the order of the C++ table (`K::parameters`), every block.
//! The table itself (ids, ranges, names) stays in the C++ for now and reaches
//! the web through `carve-render --dump-web-generators`.
//!
//! Bit-identity with the C++ needs the C++ compiled without fused
//! multiply-add (-ffp-contract=off, which CMakeLists.txt sets on every ported
//! kernel's source) and the same libm calls in the same precision: f32 where
//! the C++ calls the float overloads (powf, log2f, roundf), f64 where it calls
//! the double ones. `carve-render --check-rust-ports` renders both and
//! compares them sample for sample.

pub mod bitcrusher;
pub mod filter;
// Tone: distortion and stereo.
pub mod distortion;
pub mod overtop;
pub mod saturation;
pub mod stereo_imager;

// Time and modulation.
pub mod chorus;
pub mod delay;
pub mod phaser;
pub mod pitch_shifter;
pub mod reverb;

// Dynamics and EQ.
pub mod bus_compressor;
pub mod compressor;
pub mod crossover;
pub mod ducker;
pub mod equaliser;
pub mod limiter;
pub mod multiband_compressor;
pub mod multiband_limiter;

// Instruments ported the same way (src/instruments).
use crate::instruments::{
    acoustic_drums, bass_model, break_slicer, drum_synth, electric_bass, gabber_kick, piano, sampler, sfz, slate, soundfont,
    utau, vocal_model, wavetable,
};

/// What a ported kernel is: prepared off the audio thread, then fed blocks.
pub trait KernelEffect: Send {
    /// Before the first block, and again on a new rate. May allocate.
    fn prepare(&mut self, sample_rate: f64, max_block: usize);

    /// `prepare`, with the parameters' values as they are when it is
    /// prepared (the host's kernels::ProcessSpec::parameters): a type whose
    /// state is made from them (the Modelled Voice's voice) makes it from
    /// these. The rest ignore them.
    fn prepare_with(&mut self, sample_rate: f64, max_block: usize, _params: &[f32]) {
        self.prepare(sample_rate, max_block);
    }

    /// One block in place. `channels` are equally long (at most the
    /// `max_block` prepared for); `params` one value per parameter in the C++
    /// table's order. Must not allocate, lock or block.
    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]);

    /// `process` with what the host knows besides audio and parameters: the
    /// transport and tempo, values it hands over, and timed events (see
    /// `Context`). For an effect that needs none of that, the same as
    /// `process`. `channels` may hold more than two: what follows the audio
    /// pair is the host's (a sidechain), as the C++ kernels see it.
    fn process_with(&mut self, channels: &mut [&mut [f32]], params: &[f32], _ctx: &Context) {
        self.process(channels, params);
    }

    /// The delay the effect adds, in samples, as the C++ kernel's
    /// `latencySamples()` reports it. After `prepare`.
    fn latency_samples(&self) -> f64 {
        0.0
    }

    /// What the effect publishes for its editor after a block (the C++
    /// kernel's `Shared` meters), in the order the C++ reads them back
    /// (`K::publishMeters`). Empty for an effect with none, and for one that
    /// had nothing to report from the last block (where the C++ leaves its
    /// meters as they were).
    fn meters(&self) -> &[f32] {
        &[]
    }

    /// A sampler's new set of sounds, before the block that plays it (see
    /// `Sound`). Must not allocate. A type without sounds ignores it.
    fn set_sounds(&mut self, _sounds: &[Sound]) {}

    /// The break slicer's loop and its cuts, before the block that plays
    /// them; None for no loop at all (see `LoopView`). Must not allocate. A
    /// type without a loop ignores it.
    fn set_loop(&mut self, _source: Option<LoopView>) {}

    /// An SF2 player's font and preset, before the block that plays them (see
    /// `soundfont::SoundFont::set_font` for how long the views must live).
    /// Must not allocate. A type without a font ignores it.
    fn set_font(&mut self, _font: Option<soundfont::FontView>, _bank: i32, _preset: i32) {}

    /// The SFZ Player's instrument, before the block that plays it; None is
    /// none (see `sfz::Sfz::set_sfz` for how long the views must live). Must
    /// not allocate. A type without one ignores it.
    fn set_sfz(&mut self, _view: Option<sfz::SourceView>) {}

    /// The UTAU singer's snippets that the block's triggers name and that
    /// are ready, and its live-note recording if the block has a note-on
    /// (see `SnippetView`), before the block. Must not allocate. A type
    /// without snippets ignores them.
    fn set_snippets(&mut self, _snippets: &[SnippetView], _live: Option<SnippetView>) {}

    /// Played natively, where the UTAU singer's snippets are, which the host
    /// fills as its workers finish (see `SnippetTable`): from here on the
    /// type looks each block's up itself rather than being handed them.
    /// Null: let go of every snippet it counts itself on (before the host
    /// unbinds). Off the audio thread. A type without snippets ignores it.
    fn bind_snippets(&mut self, _table: *const SnippetTable) {}

    /// Played natively, where the Modelled Voice's plans and live lyric are,
    /// which the host replaces while the song plays (see
    /// `vocal_model::kernel::PlanTable`); null to forget them. Off the audio
    /// thread. A type without plans ignores it.
    fn bind_plans(&mut self, _table: *const vocal_model::kernel::PlanTable) {}

    /// The Kick Designer's newest rendered kick, before the block that may
    /// play it; None for none yet (see `KickView`). Must not allocate. A
    /// type without a kick ignores it.
    fn set_kick(&mut self, _kick: Option<KickView>) {}

    /// After a block: the `handle` of every view a voice still reads, one per
    /// voice, into `out`; how many. The host keeps those alive until a later
    /// block no longer reports them (the UTAU singer's snippets, the Kick
    /// Designer's kicks). None for a type without such views.
    fn held(&self, _out: &mut [*const std::ffi::c_void]) -> usize {
        0
    }

    /// What its port's `build` made, before the block that plays it: taken
    /// in, and what it replaces left in `built` to be freed off the audio
    /// thread (with anything a voice no longer plays). Must not allocate or
    /// free. A type that builds nothing ignores it.
    fn take_built(&mut self, _built: &mut Built) {}
}

/// One of a sampler's sounds, as the host hands it over
/// (include/carve_effects.h's CarveFxSound, carve-daw's
/// kernels::sampler::SoundView): an excerpt of a file's audio, the keys it
/// answers and how it sits in the mix.
///
/// The audio is the host's: `left` and `right` (the same for a mono file)
/// point at `frames` samples, and must stay valid until the host hands a set
/// without this `audio`, the file's identity. The sampler then stops, in that
/// same call, every voice still reading it. That is the C++ kernel's own
/// contract with its Shared, which frees a set only after the audio thread
/// has let it go.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Sound {
    pub left: *const f32,
    pub right: *const f32,
    pub audio: *const std::ffi::c_void,
    pub sample_rate: f64,
    pub frames: i32,
    pub start: i32,
    pub length: i32,
    pub root_note: i32,
    pub min_note: i32,
    pub max_note: i32,
    pub gain_db: f32,
    pub pan: f32,
}

/// The break slicer's loop, as the host hands it over
/// (include/carve_effects.h's CarveFxLoop, carve-daw's
/// kernels::breakslicer::LoopView): the file's audio, where it is cut, and
/// how fast it plays (1 as recorded; else to last a number of the song's
/// beats).
///
/// The audio and the cuts are the host's: `left` and `right` point at
/// `frames` samples (two channels always; the left again for a mono file),
/// `slices` at `num_slices` cuts in the file's own frames, in order. They
/// must stay valid until the host hands another loop. `audio` is the file's
/// identity, null when the file did not load: a loop of other audio stops
/// what was sounding, as the C++ kernel does.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct LoopView {
    pub left: *const f32,
    pub right: *const f32,
    pub audio: *const std::ffi::c_void,
    pub sample_rate: f64,
    pub frames: i32,
    pub num_slices: i32,
    pub slices: *const f64,
    pub rate: f64,
}

// SAFETY: as Sound: it only borrows what the host keeps alive and never
// writes to it.
unsafe impl Send for LoopView {}

/// One of the UTAU singer's snippets -- a note, synthesised -- or its
/// live-note recording, as the host hands it over (include/carve_effects.h's
/// CarveFxSnippet, carve-daw's UtauKernel::SnippetView): `frames` mono
/// samples at `sample_rate`, the snippet's `id` (as its trigger names it;
/// -1 for the recording) and, for the recording, its pitch `hz` (0 if none
/// was found). `handle` is the host's identity for it: a voice reading it is
/// reported by `KernelEffect::held`, and the host keeps the audio alive
/// until it no longer is.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct SnippetView {
    pub audio: *const f32,
    pub frames: i32,
    pub id: i32,
    pub sample_rate: f64,
    pub hz: f64,
    pub handle: *const std::ffi::c_void,
}

// SAFETY: as Sound: it only borrows what the host keeps alive and never
// writes to it.
unsafe impl Send for SnippetView {}

/// A snippet the host prepares while the song plays (include/carve_engine.h's
/// CarveSnippetHead, carve-daw's UtauKernel::SnippetHead): `ready` is set,
/// with release, once the rest is written, and nothing changes after.
/// `playing` counts the voices reading it; the host frees none whose count
/// is above 0 (nor one it unpublished only seconds ago).
#[repr(C)]
pub struct SnippetHead {
    pub ready: std::sync::atomic::AtomicBool,
    pub playing: std::sync::atomic::AtomicI32,
    pub audio: *const f32,
    pub frames: i32,
    pub sample_rate: f64,
    pub hz: f64,
}

/// Where a native instrument looks its snippets up each block
/// (include/carve_engine.h's CarveSnippetTable): `count` atomic pointers by
/// id, each `head_offset` bytes before its `SnippetHead`, and an atomic
/// pointer to the live-note recording's head. The host's until unbind.
#[repr(C)]
pub struct SnippetTable {
    pub slots: *const std::sync::atomic::AtomicPtr<u8>,
    pub count: usize,
    pub head_offset: usize,
    pub live: *const std::sync::atomic::AtomicPtr<SnippetHead>,
}

/// The Kick Designer's kick, rendered off the audio thread from its patch
/// (include/carve_effects.h's CarveFxKick, carve-daw's
/// GabberKickKernel::KickView): `frames` mono samples at `sample_rate`.
/// `handle` is the host's identity for it: a voice still playing it is
/// reported by `KernelEffect::held`, and the host keeps the samples alive
/// until it no longer is (a hit plays on from the kick it began with when a
/// new one is handed over, as the C++ voice keeps its shared pointer).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct KickView {
    pub samples: *const f32,
    pub frames: i32,
    pub sample_rate: f64,
    pub handle: *const std::ffi::c_void,
}

// SAFETY: as Sound: it only borrows what the host keeps alive and never
// writes to it.
unsafe impl Send for KickView {}

// SAFETY: a Sound only borrows audio the host keeps alive and never writes
// to (see above); moving it to the audio thread with its sampler is the point.
unsafe impl Send for Sound {}

/// A block's surroundings, for `KernelEffect::process_with`: everything the
/// host hands an effect besides its audio and parameters. What comes back
/// (meters) is `KernelEffect::meters`.
pub struct Context<'a> {
    /// The transport: whether it is running, and the song time (seconds) and
    /// the tempo at the block's first sample. A kernel whose PluginInfo has
    /// readsTempo (a delay synced to the beat) follows `bpm`.
    pub playing: bool,
    pub time: f64,
    pub bpm: f64,
    /// Values the host hands over that are not parameters (whether a
    /// sidechain is wired in), in the effect's own order.
    pub inputs: &'a [f32],
    /// Timed data the host hands over, sorted (the Ducker's kick notes, as
    /// pairs of a time in seconds and the seconds a beat lasts there).
    pub events: &'a [f64],
    /// The block's MIDI, for a ported instrument (Slate), in the host's
    /// order. Empty for an effect.
    pub midi: &'a [MidiMessage],
    /// Every sounding note is to stop before the block's MIDI (the
    /// transport stopped or jumped): kernels::ProcessBlock::allNotesOff.
    pub all_notes_off: bool,
    /// The block is part of a render (an export or a bounce), not live
    /// playback: kernels::ProcessBlock::rendering. An instrument with a
    /// cheaper real-time quality (Acoustic Drums) plays its best here.
    pub rendering: bool,
}

/// One MIDI message as the host has it: when, in seconds from the block's
/// first sample (juce::MidiMessage's timestamp), its first bytes (the rest
/// zero) and how many it has (a SysEx longer than `data` keeps its true size:
/// its bytes are not all here). An instrument decodes them as
/// juce::MidiMessage's predicates do (isNoteOn, isSustainPedalOn,
/// getSysExData...), so a port reads what the C++ read. Laid out as
/// include/carve_effects.h's CarveFxMidi.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct MidiMessage {
    pub time: f64,
    pub data: [u8; MidiMessage::MAX_BYTES],
    pub size: u32,
}

/// `Event::Halt` as the kernels hear it (carve-daw's kernels::isHalt), and
/// as a hosted instrument of Carve's own is sent it: a SysEx of the
/// non-commercial id, then "CH".
pub const HALT: [u8; 5] = [0xf0, 0x7d, 0x43, 0x48, 0xf7];

impl MidiMessage {
    pub const MAX_BYTES: usize = 16;

    /// Whether this is `HALT`.
    pub fn is_halt(&self) -> bool {
        self.sysex_data() == Some(&HALT[1..HALT.len() - 1])
    }

    /// A channel message of three bytes.
    pub const fn short(time: f64, bytes: [u8; 3]) -> MidiMessage {
        let mut data = [0u8; MidiMessage::MAX_BYTES];
        data[0] = bytes[0];
        data[1] = bytes[1];
        data[2] = bytes[2];
        MidiMessage { time, data, size: 3 }
    }

    /// Any message from its bytes (a SysEx with its F0 and F7).
    pub fn from_bytes(time: f64, bytes: &[u8]) -> MidiMessage {
        let mut data = [0u8; MidiMessage::MAX_BYTES];
        let n = bytes.len().min(MidiMessage::MAX_BYTES);
        data[..n].copy_from_slice(&bytes[..n]);
        MidiMessage { time, data, size: bytes.len() as u32 }
    }

    /// juce::MidiMessage::isSysEx.
    pub fn is_sysex(&self) -> bool {
        self.data[0] == 0xf0
    }

    /// juce::MidiMessage::getSysExData, between the F0 and the F7: None for
    /// a message that is not a SysEx, or one whose bytes are not all here.
    pub fn sysex_data(&self) -> Option<&[u8]> {
        let size = self.size as usize;
        if !self.is_sysex() || !(2..=MidiMessage::MAX_BYTES).contains(&size) {
            return None;
        }
        Some(&self.data[1..size - 1])
    }
}

impl Context<'_> {
    /// Stopped at 120 bpm, with nothing handed over: what a plain `process`
    /// means.
    pub const IDLE: Context<'static> =
        Context {
            playing: false,
            time: 0.0,
            bpm: 120.0,
            inputs: &[],
            events: &[],
            midi: &[],
            all_notes_off: false,
            rendering: false,
        };
}

/// A graph an editor draws from the parameters alone: `ys[i]` for `xs[i]`.
/// What x and y are is the graph's (a response curve takes Hz and gives dB).
/// The app (through ffi_effects) and the web page both draw the polyline
/// this gives, so the picture cannot drift from the sound.
pub type GraphFn = fn(params: &[f32], sample_rate: f64, xs: &[f32], ys: &mut [f32]);

/// What a type builds off the audio thread from its patch -- the part of its
/// settings that is neither a parameter nor automation (the Kick Designer's
/// kick, rendered from its patch at the rate it plays at; the Wavetable's
/// choices and tables) -- for `KernelEffect::take_built`.
pub type Built = Box<dyn std::any::Any + Send>;

/// Builds from a patch (a native spec's `"settings"."patch"`, see native.rs)
/// at a sample rate. `old`: the patch the kernel already has what it built
/// from, at that rate, if any; then only what changed need be built, and
/// None means nothing did. `host`: the engine's instrument host, which may
/// lend what the patch names (a sampler's audio, an SF2 font: hosted.rs's
/// `lend_audio`). May allocate and take its time.
pub type BuildFn = fn(
    patch: &serde_json::Value,
    old: Option<&serde_json::Value>,
    sample_rate: f64,
    host: Option<&crate::instruments::hosted::CarveInstrumentHost>,
) -> Result<Option<Built>, String>;

/// One ported type: its name as the app's PLUGIN element has it, how to make
/// one, its parameter count, the graphs its editor can draw, and, for a type
/// with a patch, how to build what it plays from it.
pub struct Port {
    pub type_name: &'static str,
    pub num_params: usize,
    pub make: fn() -> Box<dyn KernelEffect>,
    pub graphs: &'static [(&'static str, GraphFn)],
    pub build: Option<BuildFn>,
}

/// Every ported type. A new port adds its line here.
pub const PORTS: &[Port] = &[
    Port {
        type_name: "carveBitcrusher",
        num_params: bitcrusher::NUM_PARAMS,
        make: || Box::new(bitcrusher::Bitcrusher::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveFilter",
        num_params: filter::NUM_PARAMS,
        make: || Box::new(filter::Filter::default()),
        graphs: &[("response", filter::response_db)],
        build: None,
    },
    // Tone.
    Port {
        type_name: "carveDistortion",
        num_params: distortion::NUM_PARAMS,
        make: || Box::new(distortion::Distortion::default()),
        graphs: &[("curve", distortion::curve)],
        build: None,
    },
    Port {
        type_name: "carveSaturation",
        num_params: saturation::NUM_PARAMS,
        make: || Box::new(saturation::Saturation::default()),
        graphs: &[("curve", saturation::curve)],
        build: None,
    },
    Port {
        type_name: "carveOvertop",
        num_params: overtop::NUM_PARAMS,
        make: || Box::new(overtop::Overtop::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveStereoImager",
        num_params: stereo_imager::NUM_PARAMS,
        make: || Box::new(stereo_imager::StereoImager::default()),
        graphs: &[],
        build: None,
    },
    // Time and modulation.
    Port {
        type_name: "carveDelay",
        num_params: delay::NUM_PARAMS,
        make: || Box::new(delay::Delay::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveChorus",
        num_params: chorus::NUM_PARAMS,
        make: || Box::new(chorus::Chorus::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carvePhaser",
        num_params: phaser::NUM_PARAMS,
        make: || Box::new(phaser::Phaser::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveReverb",
        num_params: reverb::NUM_PARAMS,
        make: || Box::new(reverb::Reverb::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carvePitchShifter",
        num_params: pitch_shifter::NUM_PARAMS,
        make: || Box::new(pitch_shifter::PitchShifter::default()),
        graphs: &[],
        build: None,
    },
    // Dynamics and EQ.
    Port {
        type_name: "carveCompressor",
        num_params: compressor::NUM_PARAMS,
        make: || Box::new(compressor::Compressor::default()),
        graphs: &[("transfer", compressor::transfer_db)],
        build: None,
    },
    Port {
        type_name: "carveBusCompressor",
        num_params: bus_compressor::NUM_PARAMS,
        make: || Box::new(bus_compressor::BusCompressor::default()),
        graphs: &[("transfer", bus_compressor::transfer_db)],
        build: None,
    },
    Port {
        type_name: "carveLimiter",
        num_params: limiter::NUM_PARAMS,
        make: || Box::new(limiter::Limiter::default()),
        graphs: &[("transfer", limiter::transfer_db)],
        build: None,
    },
    Port {
        type_name: "carveMultibandComp",
        num_params: multiband_compressor::NUM_PARAMS,
        make: || Box::new(multiband_compressor::MultibandCompressor::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveMultibandLimiter",
        num_params: multiband_limiter::NUM_PARAMS,
        make: || Box::new(multiband_limiter::MultibandLimiter::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveEq",
        num_params: equaliser::NUM_PARAMS,
        make: || Box::new(equaliser::Equaliser::default()),
        graphs: &[("response", equaliser::response_db)],
        build: None,
    },
    Port {
        type_name: "carveDucker",
        num_params: ducker::NUM_PARAMS,
        make: || Box::new(ducker::Ducker::default()),
        graphs: &[("shape", ducker::shape)],
        build: None,
    },
    // Instruments: the same kind of port, fed notes through Context::midi.
    Port {
        type_name: "carveSlate",
        num_params: slate::NUM_PARAMS,
        make: || Box::new(slate::Slate::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveElectricBass",
        num_params: electric_bass::NUM_PARAMS,
        make: || Box::new(electric_bass::ElectricBass::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carvePiano",
        num_params: piano::NUM_PARAMS,
        make: || Box::new(piano::Piano::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveBassModel",
        num_params: bass_model::NUM_PARAMS,
        make: || Box::new(bass_model::BassModel::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveSampler",
        num_params: sampler::NUM_PARAMS,
        make: || Box::new(sampler::Sampler::default()),
        graphs: &[],
        build: Some(sampler::build),
    },
    Port {
        type_name: "carveAcousticDrums",
        num_params: acoustic_drums::NUM_PARAMS,
        make: || Box::new(acoustic_drums::AcousticDrums::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveBreak",
        num_params: break_slicer::NUM_PARAMS,
        make: || Box::new(break_slicer::BreakSlicer::default()),
        graphs: &[],
        build: Some(break_slicer::build),
    },
    Port {
        type_name: "carveUtau",
        num_params: utau::NUM_PARAMS,
        make: || Box::new(utau::Utau::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveDrumSynth",
        num_params: drum_synth::NUM_PARAMS,
        make: || Box::new(drum_synth::DrumSynth::default()),
        graphs: &[],
        build: None,
    },
    Port {
        type_name: "carveGabberKick",
        num_params: gabber_kick::NUM_PARAMS,
        make: || Box::new(gabber_kick::GabberKickPort::default()),
        graphs: &[],
        build: Some(gabber_kick::build_kick),
    },
    Port {
        type_name: "carveSfz",
        num_params: sfz::NUM_PARAMS,
        make: || Box::new(sfz::Sfz::default()),
        graphs: &[],
        build: Some(sfz::build),
    },
    Port {
        type_name: "carveSoundFont",
        num_params: soundfont::NUM_PARAMS,
        make: || Box::new(soundfont::SoundFont::default()),
        graphs: &[],
        build: Some(soundfont::build),
    },
    Port {
        type_name: "carveWavetable",
        num_params: wavetable::port::NUM_PARAMS,
        make: || Box::new(wavetable::port::WavetablePort::default()),
        graphs: &[],
        build: Some(wavetable::port::build),
    },
    Port {
        type_name: "carveVocalModel",
        num_params: vocal_model::kernel::NUM_PARAMS,
        make: || Box::new(vocal_model::kernel::VocalModelPort::default()),
        graphs: &[],
        build: None,
    },
];

pub fn port(type_name: &str) -> Option<&'static Port> {
    PORTS.iter().find(|p| p.type_name == type_name)
}

/// A new, unprepared effect of a ported type.
pub fn create(type_name: &str) -> Option<Box<dyn KernelEffect>> {
    port(type_name).map(|p| (p.make)())
}

/// Fills `ys` from one of a type's graphs; false for a type or graph there
/// is none of (ys untouched).
pub fn graph(type_name: &str, name: &str, params: &[f32], sample_rate: f64, xs: &[f32], ys: &mut [f32]) -> bool {
    let Some(p) = port(type_name) else { return false };
    let Some((_, f)) = p.graphs.iter().find(|(n, _)| *n == name) else { return false };
    if params.len() < p.num_params || xs.len() != ys.len() {
        return false;
    }
    f(params, sample_rate, xs, ys);
    true
}

/// juce::jlimit: `v` held to [lo, hi], comparing as JUCE does (NaN passes).
#[inline]
pub(crate) fn jlimit<T: PartialOrd>(lo: T, hi: T, v: T) -> T {
    if v < lo {
        lo
    } else if hi < v {
        hi
    } else {
        v
    }
}

/// juce::jmax: `a < b ? b : a`, NaN as JUCE has it.
#[inline]
pub(crate) fn jmax<T: PartialOrd>(a: T, b: T) -> T {
    if a < b { b } else { a }
}

/// juce::jmin: `b < a ? b : a`, NaN as JUCE has it.
#[inline]
pub(crate) fn jmin<T: PartialOrd>(a: T, b: T) -> T {
    if b < a { b } else { a }
}

/// kernels::gainToDb: -100 for silence.
#[inline]
pub(crate) fn gain_to_db(gain: f32) -> f32 {
    if gain > 0.0 { 20.0 * gain.log10() } else { -100.0 }
}

/// kernels::dbToGain: tracktion's arithmetic, in float.
#[inline]
pub(crate) fn db_to_gain(db: f32) -> f32 {
    10.0f32.powf(db * (1.0 / 20.0))
}

/// juce::Decibels::decibelsToGain, with its -100 dB floor.
#[inline]
pub(crate) fn decibels_to_gain(db: f32) -> f32 {
    if db > -100.0 { 10.0f32.powf(db * 0.05) } else { 0.0 }
}

/// juce::Decibels::gainToDecibels.
#[inline]
pub(crate) fn gain_to_decibels(gain: f32, minus_infinity_db: f32) -> f32 {
    if gain > 0.0 { jmax(minus_infinity_db, gain.log10() * 20.0) } else { minus_infinity_db }
}

/// juce::ScopedNoDenormals: denormals flushed to zero (FZ on ARM; FTZ and
/// DAZ on x86) until dropped, then the mode as it was. For a port of a C++
/// kernel that ran under one, whose sound depends on it.
pub(crate) struct NoDenormals {
    #[cfg_attr(not(any(target_arch = "aarch64", target_arch = "x86_64")), allow(dead_code))]
    saved: u64,
}

impl NoDenormals {
    #[inline]
    pub(crate) fn new() -> NoDenormals {
        #[cfg(target_arch = "aarch64")]
        {
            let fpcr: u64;
            // SAFETY: reads and sets the floating-point control register's
            // flush-to-zero bit, which only changes how denormals round.
            unsafe {
                std::arch::asm!("mrs {}, fpcr", out(reg) fpcr, options(nomem, nostack, preserves_flags));
                std::arch::asm!("msr fpcr, {}", in(reg) fpcr | (1 << 24), options(nomem, nostack, preserves_flags));
            }
            NoDenormals { saved: fpcr }
        }
        #[cfg(target_arch = "x86_64")]
        {
            let mut csr: u32 = 0;
            // SAFETY: as above, MXCSR's FTZ and DAZ bits.
            unsafe {
                std::arch::asm!("stmxcsr [{}]", in(reg) &mut csr, options(nostack, preserves_flags));
                let set = csr | 0x8040;
                std::arch::asm!("ldmxcsr [{}]", in(reg) &set, options(nostack, preserves_flags));
            }
            NoDenormals { saved: u64::from(csr) }
        }
        #[cfg(not(any(target_arch = "aarch64", target_arch = "x86_64")))]
        NoDenormals { saved: 0 }
    }
}

impl Drop for NoDenormals {
    #[inline]
    fn drop(&mut self) {
        #[cfg(target_arch = "aarch64")]
        // SAFETY: puts back the register read in `new`.
        unsafe {
            std::arch::asm!("msr fpcr, {}", in(reg) self.saved, options(nomem, nostack, preserves_flags));
        }
        #[cfg(target_arch = "x86_64")]
        {
            let csr = self.saved as u32;
            // SAFETY: as above.
            unsafe { std::arch::asm!("ldmxcsr [{}]", in(reg) &csr, options(nostack, preserves_flags)) };
        }
    }
}

/// juce::roundToInt: through the 2^52 + 2^51 trick, so halves round to even
/// as the FPU's default mode does, where f64::round would round them away.
#[inline]
pub(crate) fn round_to_int(v: f64) -> i32 {
    (v + 6_755_399_441_055_744.0).to_bits() as u32 as i32
}
