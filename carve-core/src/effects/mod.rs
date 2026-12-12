//! carve-daw's built-in effects, ported from its C++ kernels (src/kernels/)
//! one at a time. Each is the same arithmetic as the kernel it replaces, so
//! the app can play the port (CARVE_RUST_WAVETABLE, through ffi_effects) and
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

// Time and modulation.
pub mod chorus;
pub mod delay;
pub mod phaser;
pub mod reverb;

/// What a ported kernel is: prepared off the audio thread, then fed blocks.
pub trait KernelEffect: Send {
    /// Before the first block, and again on a new rate. May allocate.
    fn prepare(&mut self, sample_rate: f64, max_block: usize);

    /// One block in place. `channels` are equally long (at most the
    /// `max_block` prepared for); `params` one value per parameter in the C++
    /// table's order. Must not allocate, lock or block.
    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]);

    /// The song's tempo where the next block starts, before it is processed:
    /// for a kernel whose PluginInfo has readsTempo (a delay synced to the
    /// beat). The rest ignore it.
    fn set_tempo(&mut self, _bpm: f64) {}
}

/// A graph an editor draws from the parameters alone: `ys[i]` for `xs[i]`.
/// What x and y are is the graph's (a response curve takes Hz and gives dB).
/// The app (through ffi_effects) and the web page both draw the polyline
/// this gives, so the picture cannot drift from the sound.
pub type GraphFn = fn(params: &[f32], sample_rate: f64, xs: &[f32], ys: &mut [f32]);

/// One ported type: its name as the app's PLUGIN element has it, how to make
/// one, its parameter count, and the graphs its editor can draw.
pub struct Port {
    pub type_name: &'static str,
    pub num_params: usize,
    pub make: fn() -> Box<dyn KernelEffect>,
    pub graphs: &'static [(&'static str, GraphFn)],
}

/// Every ported type. A new port adds its line here.
pub const PORTS: &[Port] = &[
    Port {
        type_name: "carveBitcrusher",
        num_params: bitcrusher::NUM_PARAMS,
        make: || Box::new(bitcrusher::Bitcrusher::default()),
        graphs: &[],
    },
    Port {
        type_name: "carveFilter",
        num_params: filter::NUM_PARAMS,
        make: || Box::new(filter::Filter::default()),
        graphs: &[("response", filter::response_db)],
    },
    // Time and modulation.
    Port {
        type_name: "carveDelay",
        num_params: delay::NUM_PARAMS,
        make: || Box::new(delay::Delay::default()),
        graphs: &[],
    },
    Port {
        type_name: "carveChorus",
        num_params: chorus::NUM_PARAMS,
        make: || Box::new(chorus::Chorus::default()),
        graphs: &[],
    },
    Port {
        type_name: "carvePhaser",
        num_params: phaser::NUM_PARAMS,
        make: || Box::new(phaser::Phaser::default()),
        graphs: &[],
    },
    Port {
        type_name: "carveReverb",
        num_params: reverb::NUM_PARAMS,
        make: || Box::new(reverb::Reverb::default()),
        graphs: &[],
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

/// kernels::dbToGain: tracktion's arithmetic, in float.
#[inline]
pub(crate) fn db_to_gain(db: f32) -> f32 {
    10.0f32.powf(db * (1.0 / 20.0))
}

/// juce::jmin: `b < a ? b : a`, which is what decides a NaN.
#[inline]
pub(crate) fn jmin<T: PartialOrd>(a: T, b: T) -> T {
    if b < a { b } else { a }
}

/// juce::roundToInt: through the 2^52 + 2^51 trick, so halves round to even
/// as the FPU's default mode does, where f64::round would round them away.
#[inline]
pub(crate) fn round_to_int(v: f64) -> i32 {
    (v + 6_755_399_441_055_744.0).to_bits() as u32 as i32
}
