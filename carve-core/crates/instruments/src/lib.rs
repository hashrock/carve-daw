//! carve-core's instruments that are ported kernels (`KernelEffect`s, as
//! the effects are) and need nothing of the engine's instrument host:
//! re-exported as `carve_core::instruments::*`. The rest of the instruments,
//! and the table of them all, stay in carve-core (src/instruments/mod.rs).
//! A crate of its own so it compiles apart from carve-core and in parallel
//! with carve-effects (docs/build-time-profile.md).

pub mod acoustic_drums;
pub mod bass_model;
pub mod electric_bass;
pub mod piano;
pub mod slate;
pub mod utau;
pub mod vocal_model;
