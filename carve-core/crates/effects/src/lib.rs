//! carve-daw's built-in effects (re-exported as `carve_core::effects`), ported from its C++ kernels (src/kernels/)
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

// What every effect is made of (super::Context and the like in the modules).
#[allow(unused_imports)]
use carve_dsp::*;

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

