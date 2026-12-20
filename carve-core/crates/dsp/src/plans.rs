//! What the Modelled Voice's native kernel is handed by its host
//! (`KernelEffect::bind_plans`): the host's plans and live lyric. The
//! kernel that reads them is carve-instruments' vocal_model::kernel, which
//! re-exports these.

use std::sync::atomic::AtomicPtr;

/// One mora, as VocalScore.h's Mora lays it out (16 bytes, every field a
/// byte; the bools as 0 or 1): the consonant (a `cons` value), a contracted
/// sound, the vowel ('a' 'i' 'u' 'e' 'o', 'N' 'Q' '-', or an English vowel
/// 1..=13), and an English syllable's clusters, diphthong and stress.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Mora {
    pub c: u8,
    pub pal: u8,
    pub v: u8,
    pub en: u8,
    pub n_pre: u8,
    pub n_coda: u8,
    pub pre: [u8; 3],
    pub coda: [u8; 4],
    pub v2: u8,
    pub stress: u8,
    pub cont: u8,
}

impl Default for Mora {
    /// あ (`c` is score::cons::NONE).
    fn default() -> Mora {
        Mora { c: 0, pal: 0, v: b'a', en: 0, n_pre: 0, n_coda: 0, pre: [0; 3], coda: [0; 4], v2: 0, stress: 1, cont: 0 }
    }
}

/// The live lyric (VocalModelKernel::LiveLyric): `count` moras, and a
/// number the host makes new each time it replaces the lyric, so a key
/// after a new one starts from its first mora.
#[repr(C)]
pub struct LiveLyric {
    pub serial: u32,
    pub count: i32,
    pub moras: [Mora; LiveLyric::CAPACITY],
}

impl LiveLyric {
    pub const CAPACITY: usize = 64;
}

/// Where the native kernel finds the host's plans and live lyric
/// (include/carve_engine.h's CarvePlanTable): `count` atomic pointers by
/// id, each `head_offset` bytes before its `PlanHead` (null for none), and
/// an atomic pointer to the live lyric (null for none). The host's until
/// unbind.
#[repr(C)]
pub struct PlanTable {
    pub slots: *const AtomicPtr<u8>,
    pub count: usize,
    pub head_offset: usize,
    pub live: *const AtomicPtr<LiveLyric>,
}

