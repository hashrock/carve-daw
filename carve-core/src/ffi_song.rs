//! A song handed over as plain C structs (include/carve_song.h) rather than
//! as JSON text: the host fills a `CarveSongDesc` pointing into its own
//! arrays, `carve_song_new` copies it into a `Song` in one call, and the
//! engine, an analysis or a preview takes that. What `Song::from_json` reads
//! from a file (carve-core's own songs, the CLI, the tests) and what this
//! makes are the same `Song`; the JSON path stays for those.
//!
//! The numbers the host used to write as plain JSON numbers went through
//! juce::JSON (15 decimal places) and serde_json's parse, which moves some of
//! them by a little: a beat in a tempo map, a fader's float widened to a
//! double. `through_json` does to each such number what that did, so the
//! songs, and so the sound, are the very ones the JSON hand-off made. The
//! numbers the host wrote with all their digits (a native plugin's settings,
//! as `"%.17g"` strings) come exact, as they did.

use std::ffi::{CStr, c_char, c_int};

use serde_json::{Map, Number, Value};

use crate::automation::AutoPoint;
use crate::ffi_util::{guard, read_str};
use crate::mixer::PanLaw;
use crate::song::{Bus, Clip, Midi, Note, Send, Song, TempoChange, Track};

/// A song made by `carve_song_new`, for `carve_engine_load_song`,
/// `carve_analysis_new_song` and `carve_preview_new_song`.
pub struct CarveSong {
    pub(crate) song: Song,
}

#[repr(C)]
pub struct CarveMidiEvent {
    /// Beats from the clip start.
    pub beat: f64,
    /// Where its bytes are in the clip's `midi_bytes`.
    pub offset: u32,
    pub size: u32,
}

#[repr(C)]
pub struct CarveNote {
    pub beat: f64,
    pub length: f64,
    pub note: u8,
    pub velocity: u8,
}

#[repr(C)]
pub struct CarveClip {
    pub start: f64,
    pub length: f64,
    pub has_loop: c_int,
    pub loop_beats: f64,
    pub notes: *const CarveNote,
    pub num_notes: usize,
    pub midi: *const CarveMidiEvent,
    pub num_midi: usize,
    pub midi_bytes: *const u8,
    pub num_midi_bytes: usize,
}

/// A fader's or a pan's point: beats, and the float value and curve the
/// song has, widened.
#[repr(C)]
pub struct CarveCurvePoint {
    pub beat: f64,
    pub value: f64,
    pub curve: f64,
}

#[repr(C)]
pub struct CarveAudioClip {
    pub start: f64,
    pub length: f64,
    pub offset: f64,
    pub file: *const c_char,
}

#[repr(C)]
pub struct CarveSend {
    pub to: *const c_char,
    pub gain_db: f64,
}

/// A native plugin's automated parameter (its `"settings"`' `"automation"`):
/// points in seconds, exact.
#[repr(C)]
pub struct CarveAutomationPoint {
    pub seconds: f64,
    pub value: f64,
    pub curve: f64,
}

#[repr(C)]
pub struct CarveAutomationCurve {
    pub param: u32,
    pub start: f64,
    pub end: f64,
    pub points: *const CarveAutomationPoint,
    pub num_points: usize,
}

pub const CARVE_PLUGIN_SILENCE: c_int = 0;
pub const CARVE_PLUGIN_HOSTED: c_int = 1;
pub const CARVE_PLUGIN_NATIVE: c_int = 2;

/// An instrument or an effect, as the spec carve-core makes it from (see
/// native.rs and instruments/hosted.rs). A null string is a key the spec
/// does not have.
#[repr(C)]
pub struct CarvePluginSpec {
    pub kind: c_int,
    pub plugin: *const c_char,
    pub generator: *const c_char,
    pub effect: *const c_char,
    pub bus: *const c_char,
    pub sidechain: *const c_char,
    /// `num_wires` pairs (source, the effect's channel); written only when
    /// `has_wires`.
    pub has_wires: c_int,
    pub wires: *const i32,
    pub num_wires: usize,
    /// None written when 0.
    pub inputs: *const f64,
    pub num_inputs: usize,
    pub automation: *const CarveAutomationCurve,
    pub num_curves: usize,
    /// `num_tempo` pairs (seconds, bpm); written only when `has_tempo`.
    pub has_tempo: c_int,
    pub tempo: *const f64,
    pub num_tempo: usize,
    /// Pairs (seconds, seconds a beat) of a Ducker's triggers; none written
    /// when 0.
    pub events: *const f64,
    pub num_events: usize,
    /// The type's patch as its table writes it (JSON), or null.
    pub patch_json: *const c_char,
}

#[repr(C)]
pub struct CarveTrackDesc {
    pub id: *const c_char,
    pub name: *const c_char,
    pub instrument: CarvePluginSpec,
    pub volume_db: f64,
    pub pan: f64,
    pub mute: c_int,
    pub clips: *const CarveClip,
    pub num_clips: usize,
    pub effects: *const CarvePluginSpec,
    pub num_effects: usize,
    pub volume_automation: *const CarveCurvePoint,
    pub num_volume_points: usize,
    pub pan_automation: *const CarveCurvePoint,
    pub num_pan_points: usize,
    pub audio_clips: *const CarveAudioClip,
    pub num_audio_clips: usize,
    /// Null: straight to the master.
    pub group: *const c_char,
    pub sends: *const CarveSend,
    pub num_sends: usize,
}

pub const CARVE_PAN_LAW_SONG: c_int = -1;
pub const CARVE_PAN_LAW_EQUAL_POWER: c_int = 0;
pub const CARVE_PAN_LAW_LINEAR: c_int = 1;

#[repr(C)]
pub struct CarveBusDesc {
    pub id: *const c_char,
    pub name: *const c_char,
    pub volume_db: f64,
    pub pan: f64,
    pub mute: c_int,
    /// CARVE_PAN_LAW_SONG for the song's.
    pub pan_law: c_int,
    pub effects: *const CarvePluginSpec,
    pub num_effects: usize,
}

#[repr(C)]
pub struct CarveSongDesc {
    pub bpm: f64,
    pub sample_rate: f64,
    pub tail: f64,
    pub master_volume_db: f64,
    pub pan_law: c_int,
    /// `num_tempo_changes` pairs (beat, bpm).
    pub tempo_changes: *const f64,
    pub num_tempo_changes: usize,
    pub tracks: *const CarveTrackDesc,
    pub num_tracks: usize,
    pub groups: *const CarveBusDesc,
    pub num_groups: usize,
    pub returns: *const CarveBusDesc,
    pub num_returns: usize,
    pub master_effects: *const CarvePluginSpec,
    pub num_master_effects: usize,
}

/// What `x` became written by juce::JSON (`serialiseDouble` at its 15
/// decimal places) and read back by serde_json (its parse without
/// `float_roundtrip`): the number the JSON hand-off gave carve-core.
pub fn through_json(x: f64) -> f64 {
    if !x.is_finite() {
        return x;
    }
    let a = x.abs();
    if a > 1e-5 && a < 1e6 {
        // A whole number is written with ".0", and its digits over ten
        // divide back to it exactly.
        if (x as i32) as f64 == x {
            return x;
        }
        // Otherwise "%.15f" (exact, ties to even), trailing zeros off but
        // one: worked out here in integers rather than written out. Its
        // digits as one integer over a power of ten are what serde_json
        // divides (f64_from_parts), when they fit its u64.
        let bits = a.to_bits();
        let (mantissa, exponent) = match ((bits >> 52) & 0x7ff) as i32 {
            0 => (bits & ((1 << 52) - 1), -1074),
            e => ((bits & ((1 << 52) - 1)) | (1 << 52), e - 1075),
        };
        // Here 2^-70 < a < 2^20 with a fraction: 32 <= shift <= 127.
        let shift = (-exponent) as u32;
        let wide = mantissa as u128 * 1_000_000_000_000_000u128;
        let (whole, rest, half) = (wide >> shift, wide & ((1u128 << shift) - 1), 1u128 << (shift - 1));
        let mut digits = if rest > half || (rest == half && whole & 1 == 1) { whole + 1 } else { whole };
        let mut decimals = 15;
        // Trimmed in u64 when they fit it (dividing a u128 is slow).
        while digits > u64::MAX as u128 && decimals > 1 && digits % 10 == 0 {
            digits /= 10;
            decimals -= 1;
        }
        if let Ok(mut digits) = u64::try_from(digits) {
            while decimals > 1 && digits % 10 == 0 {
                digits /= 10;
                decimals -= 1;
            }
            let read = digits as f64 / POW10[decimals];
            return if x < 0.0 { -read } else { read };
        }
    }
    serde_json::from_str::<f64>(&juce_json_text(x)).unwrap_or(x)
}

const POW10: [f64; 16] = [1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15];

/// `x` as juce::JSON writes a double (juce_String.cpp's `serialiseDouble`
/// with 15 decimal places, then `reduceLengthOfFloatString`), up to what the
/// parse reads the same: the exponent is written as Rust writes it.
fn juce_json_text(x: f64) -> String {
    // Trailing zeros off the decimals, one kept.
    fn trimmed(s: &str) -> &str {
        let Some(point) = s.find('.') else { return s };
        let digits = s[point + 1..].trim_end_matches('0');
        &s[..point + 1 + digits.len().max(1)]
    }
    let a = x.abs();
    if a >= 1e6 || a <= 1e-5 {
        let s = format!("{x:.15e}");
        let (mantissa, exponent) = s.split_once('e').unwrap_or((&s, "0"));
        format!("{}e{exponent}", trimmed(mantissa))
    } else if (x as i32) as f64 == x {
        format!("{x:.1}")
    } else {
        trimmed(&format!("{x:.15}")).to_string()
    }
}

fn text(s: *const c_char) -> Result<Option<String>, String> {
    if s.is_null() {
        return Ok(None);
    }
    // SAFETY: the caller's strings are NUL-terminated and outlive the call.
    let s = unsafe { CStr::from_ptr(s) }.to_str().map_err(|_| "a string in the song is not UTF-8")?;
    Ok(Some(s.to_string()))
}

fn slice<'a, T>(p: *const T, n: usize) -> &'a [T] {
    if p.is_null() || n == 0 {
        &[]
    } else {
        // SAFETY: the caller's arrays have the counts it gives, and outlive the call.
        unsafe { std::slice::from_raw_parts(p, n) }
    }
}

fn exact(x: f64) -> Value {
    Number::from_f64(x).map_or(Value::Null, Value::Number)
}

/// The spec as a JSON song spells it (CoreSong.cpp's describeNative), so
/// both songs make the same instruments and effects and compare the same.
fn plugin_spec(p: &CarvePluginSpec) -> Result<Value, String> {
    let mut o = Map::new();
    let kind = match p.kind {
        CARVE_PLUGIN_SILENCE => "silence",
        CARVE_PLUGIN_HOSTED => "hosted",
        CARVE_PLUGIN_NATIVE => "native",
        other => return Err(format!("no plugin kind {other}")),
    };
    o.insert("type".into(), Value::String(kind.into()));
    for (key, value) in [("plugin", p.plugin), ("generator", p.generator), ("effect", p.effect), ("bus", p.bus), ("sidechain", p.sidechain)] {
        if let Some(v) = text(value)? {
            o.insert(key.into(), Value::String(v));
        }
    }
    if p.has_wires != 0 {
        let wires = slice(p.wires, p.num_wires * 2);
        o.insert("wires".into(), Value::Array(wires.chunks(2).map(|w| Value::Array(vec![Value::from(w[0]), Value::from(w[1])])).collect()));
    }
    if p.num_inputs > 0 {
        o.insert("inputs".into(), Value::Array(slice(p.inputs, p.num_inputs).iter().map(|&v| exact(v)).collect()));
    }
    let mut settings = Map::new();
    if p.num_curves > 0 {
        let curves = slice(p.automation, p.num_curves)
            .iter()
            .map(|c| {
                let points = slice(c.points, c.num_points)
                    .iter()
                    .map(|q| {
                        let mut point = Map::new();
                        point.insert("s".into(), exact(q.seconds));
                        point.insert("v".into(), exact(q.value));
                        point.insert("c".into(), exact(q.curve));
                        Value::Object(point)
                    })
                    .collect();
                let mut curve = Map::new();
                curve.insert("param".into(), Value::from(c.param));
                curve.insert("range".into(), Value::Array(vec![exact(c.start), exact(c.end)]));
                curve.insert("points".into(), Value::Array(points));
                Value::Object(curve)
            })
            .collect();
        settings.insert("automation".into(), Value::Array(curves));
    }
    if p.has_tempo != 0 {
        let steps = slice(p.tempo, p.num_tempo * 2);
        settings.insert("tempo".into(), Value::Array(steps.chunks(2).map(|s| Value::Array(vec![exact(s[0]), exact(s[1])])).collect()));
    }
    if p.num_events > 0 {
        settings.insert("events".into(), Value::Array(slice(p.events, p.num_events).iter().map(|&v| exact(v)).collect()));
    }
    if let Some(patch) = text(p.patch_json)? {
        settings.insert("patch".into(), serde_json::from_str(&patch).map_err(|e| format!("a plugin's patch: {e}"))?);
    }
    if !settings.is_empty() {
        o.insert("settings".into(), Value::Object(settings));
    }
    Ok(Value::Object(o))
}

fn plugins(p: *const CarvePluginSpec, n: usize) -> Result<Vec<Value>, String> {
    slice(p, n).iter().map(plugin_spec).collect()
}

fn curve(p: *const CarveCurvePoint, n: usize) -> Vec<AutoPoint> {
    slice(p, n)
        .iter()
        .map(|q| AutoPoint { beat: through_json(q.beat), value: through_json(q.value) as f32, curve: through_json(q.curve) as f32 })
        .collect()
}

fn clip(c: &CarveClip) -> Result<Clip, String> {
    let bytes = slice(c.midi_bytes, c.num_midi_bytes);
    let midi = slice(c.midi, c.num_midi)
        .iter()
        .map(|m| {
            let (from, to) = (m.offset as usize, m.offset as usize + m.size as usize);
            let data = bytes.get(from..to).ok_or("a MIDI message past its clip's bytes")?;
            Ok(Midi { beat: through_json(m.beat), data: data.to_vec() })
        })
        .collect::<Result<Vec<_>, String>>()?;
    Ok(Clip {
        start: through_json(c.start),
        length: through_json(c.length),
        r#loop: (c.has_loop != 0).then(|| through_json(c.loop_beats)),
        notes: slice(c.notes, c.num_notes)
            .iter()
            .map(|n| Note { beat: through_json(n.beat), length: through_json(n.length), note: n.note, velocity: n.velocity })
            .collect(),
        midi,
    })
}

fn track(t: &CarveTrackDesc) -> Result<Track, String> {
    Ok(Track {
        id: text(t.id)?,
        name: text(t.name)?.unwrap_or_default(),
        instrument: plugin_spec(&t.instrument)?,
        volume_db: through_json(t.volume_db),
        pan: through_json(t.pan),
        mute: t.mute != 0,
        clips: slice(t.clips, t.num_clips).iter().map(clip).collect::<Result<_, _>>()?,
        effects: plugins(t.effects, t.num_effects)?,
        volume_automation: curve(t.volume_automation, t.num_volume_points),
        pan_automation: curve(t.pan_automation, t.num_pan_points),
        audio_clips: slice(t.audio_clips, t.num_audio_clips)
            .iter()
            .map(|c| {
                Ok(crate::audio_clip::AudioClip {
                    start: through_json(c.start),
                    length: through_json(c.length),
                    offset: through_json(c.offset),
                    file: text(c.file)?.unwrap_or_default(),
                })
            })
            .collect::<Result<_, String>>()?,
        group: text(t.group)?,
        sends: slice(t.sends, t.num_sends)
            .iter()
            .map(|s| Ok(Send { to: text(s.to)?.unwrap_or_default(), gain_db: through_json(s.gain_db) }))
            .collect::<Result<_, String>>()?,
    })
}

fn pan_law(law: c_int) -> Result<Option<PanLaw>, String> {
    match law {
        CARVE_PAN_LAW_SONG => Ok(None),
        CARVE_PAN_LAW_EQUAL_POWER => Ok(Some(PanLaw::EqualPower)),
        CARVE_PAN_LAW_LINEAR => Ok(Some(PanLaw::Linear)),
        other => Err(format!("no pan law {other}")),
    }
}

fn bus(b: &CarveBusDesc) -> Result<Bus, String> {
    Ok(Bus {
        id: text(b.id)?.unwrap_or_default(),
        name: text(b.name)?.unwrap_or_default(),
        volume_db: through_json(b.volume_db),
        pan: through_json(b.pan),
        mute: b.mute != 0,
        effects: plugins(b.effects, b.num_effects)?,
        pan_law: pan_law(b.pan_law)?,
    })
}

/// The song `d` describes, checked as `Song::from_json` checks one.
pub fn song_from_desc(d: &CarveSongDesc) -> Result<Song, String> {
    let song = Song {
        bpm: through_json(d.bpm),
        sample_rate: through_json(d.sample_rate),
        tail: through_json(d.tail),
        master_volume_db: through_json(d.master_volume_db),
        pan_law: pan_law(d.pan_law)?.ok_or("the song needs a pan law")?,
        tempo_changes: slice(d.tempo_changes, d.num_tempo_changes * 2)
            .chunks(2)
            .map(|c| TempoChange { beat: through_json(c[0]), bpm: through_json(c[1]) })
            .collect(),
        tracks: slice(d.tracks, d.num_tracks).iter().map(track).collect::<Result<_, _>>()?,
        master_effects: plugins(d.master_effects, d.num_master_effects)?,
        groups: slice(d.groups, d.num_groups).iter().map(bus).collect::<Result<_, _>>()?,
        returns: slice(d.returns, d.num_returns).iter().map(bus).collect::<Result<_, _>>()?,
    };
    song.validate()?;
    Ok(song)
}

/// The song `desc` describes, copied: the host's arrays may go once this
/// returns. Null, with `err` filled, if it is not one carve-core plays.
/// Free it with carve_song_free. Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn carve_song_new(desc: *const CarveSongDesc, err: *mut c_char, err_len: usize) -> *mut CarveSong {
    guard(
        || {
            // SAFETY: the caller passes a valid description or null.
            let d = unsafe { desc.as_ref() }.ok_or("null song")?;
            Ok(Box::into_raw(Box::new(CarveSong { song: song_from_desc(d)? })))
        },
        err,
        err_len,
    )
    .unwrap_or(std::ptr::null_mut())
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_song_free(s: *mut CarveSong) {
    if !s.is_null() {
        // SAFETY: from carve_song_new, not used again.
        let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| drop(unsafe { Box::from_raw(s) })));
    }
}

/// 1 when `s` is the very song `json` is (as `Song::from_json` reads it),
/// number for number (a native plugin's exact numbers compared as numbers,
/// not as the strings JSON gives them), 0 with `err` saying where it is not,
/// -1 on an error. For the host's checks that the two hand-offs agree.
#[unsafe(no_mangle)]
pub extern "C" fn carve_song_matches_json(s: *const CarveSong, json: *const c_char, err: *mut c_char, err_len: usize) -> c_int {
    // SAFETY: the caller passes a live song or null.
    let Some(s) = (unsafe { s.as_ref() }) else { return -1 };
    let compared = guard(
        || {
            let mut from_json = Song::from_json(read_str(json)?)?;
            let mut typed = s.song.clone();
            for song in [&mut from_json, &mut typed] {
                for spec in song.plugin_specs_mut() {
                    exact_numbers(spec);
                }
            }
            let (a, b) = (format!("{from_json:#?}"), format!("{typed:#?}"));
            if a == b {
                return Ok(1);
            }
            let line = a.lines().zip(b.lines()).position(|(x, y)| x != y).unwrap_or(0);
            let around = |s: &str| s.lines().skip(line.saturating_sub(3)).take(6).collect::<Vec<_>>().join("\n");
            Err(format!("from JSON:\n{}\ntyped:\n{}", around(&a), around(&b)))
        },
        err,
        err_len,
    );
    compared.unwrap_or(0)
}

/// The exact numbers JSON gives as strings (a native spec's settings, but
/// for its patch, and its inputs), as numbers.
fn exact_numbers(spec: &mut Value) {
    fn numbers(v: &mut Value) {
        match v {
            Value::String(s) => {
                if let Ok(x) = s.parse::<f64>() {
                    *v = exact(x);
                }
            }
            Value::Array(a) => a.iter_mut().for_each(numbers),
            Value::Object(o) => o.iter_mut().filter(|(k, _)| k.as_str() != "patch").for_each(|(_, v)| numbers(v)),
            _ => {}
        }
    }
    if let Some(o) = spec.as_object_mut() {
        for key in ["settings", "inputs"] {
            if let Some(v) = o.get_mut(key) {
                numbers(v);
            }
        }
    }
}

/// `through_json`, for the host's check that it does what juce::JSON and
/// serde_json did.
#[unsafe(no_mangle)]
pub extern "C" fn carve_song_through_json(x: f64) -> f64 {
    through_json(x)
}

/// A JSON number read as serde_json reads one into a song. NaN if it is not
/// one. For the same check.
#[unsafe(no_mangle)]
pub extern "C" fn carve_song_read_json_number(text: *const c_char) -> f64 {
    read_str(text).ok().and_then(|t| serde_json::from_str::<f64>(t).ok()).unwrap_or(f64::NAN)
}

#[cfg(test)]
mod tests {
    use super::*;

    // What juce::JSON writes for these (checked against juce_String.cpp's
    // unit tests and by hand), and serde_json's reading of it.
    #[test]
    fn writes_numbers_as_juce_does() {
        assert_eq!(juce_json_text(3.0), "3.0");
        assert_eq!(juce_json_text(-0.5), "-0.5");
        assert_eq!(juce_json_text(0.1), "0.1");
        assert_eq!(juce_json_text(1.0 / 3.0), "0.333333333333333");
        assert_eq!(juce_json_text(1000.1), "1000.100000000000023");
        assert_eq!(juce_json_text(2.0e6), "2.0e6");
        assert_eq!(juce_json_text(1.5e-7), "1.5e-7");
        assert_eq!(juce_json_text(0.0), "0.0e0");
        assert_eq!(juce_json_text(-0.0), "-0.0e0");
    }

    #[test]
    fn grid_numbers_come_back_as_they_were() {
        for x in [0.0, 1.0, -3.0, 0.25, 0.125, 1.0 / 1024.0, 63.75, -12.0, 999_999.0, 0.7f32 as f64] {
            let slow = serde_json::from_str::<f64>(&juce_json_text(x)).unwrap();
            assert_eq!(through_json(x).to_bits(), slow.to_bits(), "{x}");
        }
        // Digits dropped below 8, and a float widened, moved.
        assert_ne!(through_json(1.0 / 3.0), 1.0 / 3.0);
        assert_eq!(through_json(1.0 / 3.0), 0.333333333333333);
    }

    #[test]
    fn the_worked_out_answer_is_the_written_one() {
        // Fractions over powers of two, around the boundaries, against
        // writing them out (the ties to even at the 16th decimal included).
        let mut checked = 0;
        for m in 0..20 {
            for k in [1i64, 3, 5, 7, 255, 1023, 65535, 999_999, 8_388_607, 123_456_789_012] {
                for sign in [1.0, -1.0] {
                    let x = sign * k as f64 / 2f64.powi(m);
                    let slow = serde_json::from_str::<f64>(&juce_json_text(x)).unwrap();
                    assert_eq!(through_json(x).to_bits(), slow.to_bits(), "{x}");
                    checked += 1;
                }
            }
        }
        assert!(checked > 300);
        let mut x = 0.000_123_456_789_f64;
        while x < 2.0e6 {
            for y in [x, -x, x * (1.0 + f64::EPSILON), 1.0 / x] {
                let slow = serde_json::from_str::<f64>(&juce_json_text(y)).unwrap();
                assert_eq!(through_json(y).to_bits(), slow.to_bits(), "{y}");
            }
            x *= 1.000_731;
        }
    }
}
