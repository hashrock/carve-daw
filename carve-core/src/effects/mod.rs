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

// The effects themselves, and what they are made of, are crates of their
// own (crates/effects, crates/dsp), so they compile apart from the rest of
// carve-core; here they are where they were.
pub use carve_effects::{
    bitcrusher, filter, distortion, overtop, saturation, stereo_imager, chorus, delay, phaser, pitch_shifter, reverb, bus_compressor, compressor, crossover, ducker, equaliser, limiter, multiband_compressor, multiband_limiter,
};
pub use carve_dsp::{Built, Context, GraphFn, HALT, KernelEffect, KickView, LoopView, MidiMessage, SnippetHead, SnippetTable, SnippetView, Sound};
pub(crate) use carve_dsp::{NoDenormals, db_to_gain, jlimit, jmax, jmin, round_to_int};

// Instruments ported the same way (src/instruments).
use crate::instruments::{
    acoustic_drums, bass_model, break_slicer, drum_synth, electric_bass, gabber_kick, piano, sampler, slate, soundfont,
    utau, vocal_model, wavetable,
};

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

