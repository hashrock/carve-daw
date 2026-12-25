//! carve-core: an experiment in rebuilding the part of Carve DAW's engine a
//! song actually needs -- instruments, a sequencer, a mixer, an offline
//! render -- in Rust, without tracktion_engine or JUCE. See docs/README.md.

#[cfg(feature = "device")]
pub mod audio;
pub mod effect;
pub mod effects;
pub mod event;
#[cfg(feature = "device")]
pub mod ffi;
pub mod ffi_analysis;
pub mod ffi_effects;
pub mod ffi_engine;
pub mod ffi_gabber;
pub mod ffi_preview;
pub mod ffi_psd;
pub mod ffi_singing;
pub mod ffi_song;
mod ffi_util;
pub mod ffi_vocal;
pub mod ffi_wavetable;
pub mod instrument;
pub mod instruments;
pub mod kept;
pub mod libm;
pub mod analysis;
pub mod audio_clip;
pub mod automation;
pub mod mixer;
pub mod native;
pub mod player;
pub mod preview;
pub mod psd;
pub mod render;
pub mod resample;
pub mod singing;
pub mod song;
pub mod spectrum;
pub mod wav;
pub mod world;

// Debug builds: any allocation inside `assert_no_alloc` (the audio path in
// `render`) aborts with a message. Release builds compile the check out.
// Not while rustdoc collects the doctests: it compiles this crate with debug
// assertions even under --release, where assert_no_alloc (built for release)
// has no AllocDisabler.
#[cfg(all(debug_assertions, not(doctest)))]
#[global_allocator]
static ALLOC: assert_no_alloc::AllocDisabler = assert_no_alloc::AllocDisabler;
