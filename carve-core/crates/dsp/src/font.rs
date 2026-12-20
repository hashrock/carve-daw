//! An SF2 font as a player reads it (re-exported as
//! `carve_core::instruments::soundfont::font`, which has the whole story):
//! TinySoundFont's layout, field for field. Here because
//! `KernelEffect::set_font` hands a kernel a `FontView`.

use std::ffi::c_char;

pub const LOOP_NONE: i32 = 0;
pub const LOOP_CONTINUOUS: i32 = 1;
pub const LOOP_SUSTAIN: i32 = 2;

/// struct tsf_envelope: times in seconds (hold and decay stay in timecents
/// while a key scales them), sustain as a level.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Envelope {
    pub delay: f32,
    pub attack: f32,
    pub hold: f32,
    pub decay: f32,
    pub sustain: f32,
    pub release: f32,
    pub keynum_to_hold: f32,
    pub keynum_to_decay: f32,
}

/// struct tsf_region.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Region {
    pub loop_mode: i32,
    pub sample_rate: u32,
    pub lokey: u8,
    pub hikey: u8,
    pub lovel: u8,
    pub hivel: u8,
    pub group: u32,
    pub offset: u32,
    pub end: u32,
    pub loop_start: u32,
    pub loop_end: u32,
    pub transpose: i32,
    pub tune: i32,
    pub pitch_keycenter: i32,
    pub pitch_keytrack: i32,
    pub attenuation: f32,
    pub pan: f32,
    pub ampenv: Envelope,
    pub modenv: Envelope,
    pub initial_filter_q: i32,
    pub initial_filter_fc: i32,
    pub mod_env_to_pitch: i32,
    pub mod_env_to_filter_fc: i32,
    pub mod_lfo_to_filter_fc: i32,
    pub mod_lfo_to_volume: i32,
    pub delay_mod_lfo: f32,
    pub freq_mod_lfo: i32,
    pub mod_lfo_to_pitch: i32,
    pub delay_vib_lfo: f32,
    pub freq_vib_lfo: i32,
    pub vib_lfo_to_pitch: i32,
}

/// struct tsf_preset: its name, numbers and regions (borrowed: from the C's
/// allocation in the app, from a `Font` here).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Preset {
    pub name: [c_char; 20],
    pub preset: u16,
    pub bank: u16,
    pub regions: *const Region,
    pub region_num: i32,
}

/// What the player plays from: include/carve_effects.h's CarveFxFont. Every
/// pointer is the font owner's and must outlive the player's use of it (see
/// `SoundFont::set_font`).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct FontView {
    pub presets: *const Preset,
    pub preset_count: i32,
    pub samples: *const f32,
    pub sample_count: usize,
}

// SAFETY: a view only borrows what its owner keeps alive and never writes to
// it; handing it to the audio thread with its player is the point.
unsafe impl Send for FontView {}

impl FontView {
    pub fn presets(&self) -> &[Preset] {
        if self.presets.is_null() || self.preset_count <= 0 {
            &[]
        } else {
            // SAFETY: the owner keeps `preset_count` presets alive (above).
            unsafe { std::slice::from_raw_parts(self.presets, self.preset_count as usize) }
        }
    }

    pub fn samples(&self) -> &[f32] {
        if self.samples.is_null() {
            &[]
        } else {
            // SAFETY: as for the presets.
            unsafe { std::slice::from_raw_parts(self.samples, self.sample_count) }
        }
    }

    /// tsf_get_presetindex.
    pub fn preset_index(&self, bank: i32, preset: i32) -> i32 {
        self.presets()
            .iter()
            .position(|p| i32::from(p.preset) == preset && i32::from(p.bank) == bank)
            .map_or(-1, |i| i as i32)
    }
}

impl Preset {
    pub fn regions(&self) -> &[Region] {
        if self.regions.is_null() || self.region_num <= 0 {
            &[]
        } else {
            // SAFETY: the owner keeps them alive with the preset.
            unsafe { std::slice::from_raw_parts(self.regions, self.region_num as usize) }
        }
    }

    /// The name, up to its terminator.
    pub fn name(&self) -> String {
        let bytes: Vec<u8> = self.name.iter().take_while(|&&c| c != 0).map(|&c| c as u8).collect();
        String::from_utf8_lossy(&bytes).trim().to_string()
    }
}

