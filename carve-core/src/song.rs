//! A song as plain data, read from JSON. Much smaller than a `.carve` file:
//! tempo, tracks, and on each track an instrument and clips of notes. Enough
//! to drive the instruments and the mixer end to end.
//!
//! ```json
//! { "bpm": 128, "tracks": [
//!   { "name": "Drums", "instrument": { "type": "drumSynth" }, "volumeDb": -3,
//!     "clips": [ { "start": 0, "length": 16, "loop": 4,
//!                  "notes": [ { "beat": 0, "length": 0.25, "note": 36, "velocity": 110 } ] } ] } ] }
//! ```

use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Song {
    pub bpm: f64,
    #[serde(default = "default_rate")]
    pub sample_rate: f64,
    /// Seconds rendered after the last note ends, for releases and tails.
    #[serde(default = "default_tail")]
    pub tail: f64,
    #[serde(default)]
    pub master_volume_db: f64,
    /// How the tracks' pans split them between the sides (see mixer.rs).
    /// Constant power by default, as a new carve-daw song has.
    #[serde(default)]
    pub pan_law: crate::mixer::PanLaw,
    /// Where the tempo changes from `bpm`, in order. Each holds until the next.
    #[serde(default)]
    pub tempo_changes: Vec<TempoChange>,
    pub tracks: Vec<Track>,
    /// The master's effects, before its volume.
    #[serde(default)]
    pub master_effects: Vec<serde_json::Value>,
    /// Sub-mix busses: the tracks naming one play through it, not straight
    /// to the master.
    #[serde(default)]
    pub groups: Vec<Bus>,
    /// Shared effect busses, fed by the tracks' sends.
    #[serde(default)]
    pub returns: Vec<Bus>,
}

/// A group or a return: effects, then a fader, then the master.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Bus {
    pub id: String,
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub volume_db: f64,
    #[serde(default)]
    pub pan: f64,
    #[serde(default)]
    pub mute: bool,
    #[serde(default)]
    pub effects: Vec<serde_json::Value>,
    /// The song's when not given. (carve-daw leaves a return's fader on
    /// tracktion's default, linear.)
    #[serde(default)]
    pub pan_law: Option<crate::mixer::PanLaw>,
}

/// A copy of a track's sound, after its fader, into a return.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Send {
    /// The return's id.
    pub to: String,
    #[serde(default = "default_send_db")]
    pub gain_db: f64,
}

fn default_send_db() -> f64 {
    -12.0
}

#[derive(Debug, Clone, Copy, PartialEq, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct TempoChange {
    pub beat: f64,
    pub bpm: f64,
}

fn default_rate() -> f64 {
    44100.0
}
fn default_tail() -> f64 {
    2.0
}

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Track {
    /// What identifies the track across edits, so a reloaded song keeps its
    /// instruments (and what they are playing). The name when not given.
    #[serde(default)]
    pub id: Option<String>,
    #[serde(default)]
    pub name: String,
    /// `{ "type": "...", ...settings }`. The settings are the instrument's
    /// own business: see `instruments::create`.
    pub instrument: serde_json::Value,
    #[serde(default)]
    pub volume_db: f64,
    /// -1 (left) .. 1 (right)
    #[serde(default)]
    pub pan: f64,
    #[serde(default)]
    pub mute: bool,
    #[serde(default)]
    pub clips: Vec<Clip>,
    /// Insert effects between the instrument and the fader, in order: specs
    /// as `effect::create` takes them.
    #[serde(default)]
    pub effects: Vec<serde_json::Value>,
    /// The fader's curve, in fader positions (0 to 1, tracktion's): when
    /// given, it, not `volume_db`, sets the level.
    #[serde(default)]
    pub volume_automation: Vec<crate::automation::AutoPoint>,
    /// The pan's curve, -1 to 1: when given, it, not `pan`.
    #[serde(default)]
    pub pan_automation: Vec<crate::automation::AutoPoint>,
    /// Files played on the track, summed with its instrument's sound
    /// before its effects. A track of nothing else has the "silence"
    /// instrument.
    #[serde(default)]
    pub audio_clips: Vec<crate::audio_clip::AudioClip>,
    /// The group it plays through, by id; the master when none (or one
    /// that names no group).
    #[serde(default)]
    pub group: Option<String>,
    #[serde(default)]
    pub sends: Vec<Send>,
}

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Clip {
    /// Beats from the song start.
    pub start: f64,
    /// Beats. Notes past the end are cut there.
    pub length: f64,
    /// Beats. When set, the notes repeat every `loop` beats to fill the clip:
    /// a pattern placed in the arrangement.
    #[serde(default)]
    pub r#loop: Option<f64>,
    pub notes: Vec<Note>,
    /// Other MIDI, as bytes, repeating and cut off as the notes are. Only
    /// hosted instruments hear it.
    #[serde(default)]
    pub midi: MidiList,
}

/// One MIDI message of a clip, as a JSON song spells it.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Midi {
    /// Beats from the clip (or loop) start.
    pub beat: f64,
    /// One whole message: a controller, a pitch bend, a SysEx (F0 ... F7).
    pub data: Vec<u8>,
}

/// A clip's MIDI messages, in order, with all their bytes in one buffer: a
/// clip of thousands of messages is two allocations, not one per message,
/// to make, copy and compare. Written and read as a list of `Midi`.
#[derive(Clone, Default)]
pub struct MidiList {
    /// (beat, where its bytes start, how many).
    events: Vec<(f64, u32, u32)>,
    bytes: Vec<u8>,
}

impl MidiList {
    /// Messages laid out as `events` say over `bytes`: (beat, offset into
    /// `bytes`, size). Err if one reaches past the bytes.
    pub fn from_parts(events: Vec<(f64, u32, u32)>, bytes: Vec<u8>) -> Result<MidiList, String> {
        if events.iter().any(|&(_, offset, size)| offset as usize + size as usize > bytes.len()) {
            return Err("a MIDI message past its clip's bytes".into());
        }
        Ok(MidiList { events, bytes })
    }

    pub fn push(&mut self, beat: f64, data: &[u8]) {
        self.events.push((beat, self.bytes.len() as u32, data.len() as u32));
        self.bytes.extend_from_slice(data);
    }

    pub fn len(&self) -> usize {
        self.events.len()
    }

    pub fn is_empty(&self) -> bool {
        self.events.is_empty()
    }

    /// Each message: (beat, its bytes).
    pub fn iter(&self) -> impl Iterator<Item = (f64, &[u8])> + '_ {
        self.events.iter().map(|&(beat, offset, size)| (beat, &self.bytes[offset as usize..offset as usize + size as usize]))
    }

    /// The same messages, beat for beat (to the bit) and byte for byte.
    pub fn same_as(&self, other: &MidiList) -> bool {
        self.events.len() == other.events.len()
            && self.iter().zip(other.iter()).all(|((a, x), (b, y))| a.to_bits() == b.to_bits() && x == y)
    }
}

// As the messages, not their layout: two lists of the same messages print alike.
impl std::fmt::Debug for MidiList {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_list().entries(self.iter().map(|(beat, data)| Midi { beat, data: data.to_vec() })).finish()
    }
}

impl Serialize for MidiList {
    fn serialize<S: serde::Serializer>(&self, serializer: S) -> Result<S::Ok, S::Error> {
        use serde::ser::SerializeSeq;
        let mut seq = serializer.serialize_seq(Some(self.len()))?;
        for (beat, data) in self.iter() {
            seq.serialize_element(&Midi { beat, data: data.to_vec() })?;
        }
        seq.end()
    }
}

impl<'de> Deserialize<'de> for MidiList {
    fn deserialize<D: serde::Deserializer<'de>>(deserializer: D) -> Result<MidiList, D::Error> {
        let mut list = MidiList::default();
        for m in Vec::<Midi>::deserialize(deserializer)? {
            list.push(m.beat, &m.data);
        }
        Ok(list)
    }
}

#[derive(Debug, Clone, Copy, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Note {
    /// Beats from the clip (or loop) start.
    pub beat: f64,
    pub length: f64,
    pub note: u8,
    #[serde(default = "default_velocity")]
    pub velocity: u8,
}

fn default_velocity() -> u8 {
    100
}

impl Track {
    pub fn id(&self) -> &str {
        self.id.as_deref().unwrap_or(&self.name)
    }
}

impl Song {
    pub fn from_json(text: &str) -> Result<Song, String> {
        let song: Song = serde_json::from_str(text).map_err(|e| e.to_string())?;
        song.validate()?;
        Ok(song)
    }

    /// Every instrument's and effect's spec in the song.
    pub(crate) fn plugin_specs_mut(&mut self) -> Vec<&mut serde_json::Value> {
        let mut specs: Vec<&mut serde_json::Value> = Vec::new();
        for t in &mut self.tracks {
            specs.push(&mut t.instrument);
            specs.extend(t.effects.iter_mut());
        }
        for b in self.groups.iter_mut().chain(self.returns.iter_mut()) {
            specs.extend(b.effects.iter_mut());
        }
        specs.extend(self.master_effects.iter_mut());
        specs
    }

    pub(crate) fn validate(&self) -> Result<(), String> {
        if !(self.bpm.is_finite() && self.bpm > 0.0 && self.bpm <= 999.0) {
            return Err(format!("bpm out of range: {}", self.bpm));
        }
        if !(8000.0..=384000.0).contains(&self.sample_rate) {
            return Err(format!("sampleRate out of range: {}", self.sample_rate));
        }
        if !(self.tail.is_finite() && (0.0..=60.0).contains(&self.tail)) {
            return Err(format!("tail out of range: {}", self.tail));
        }
        let mut last = 0.0;
        for c in &self.tempo_changes {
            if !(c.beat.is_finite() && c.beat > last && c.bpm.is_finite() && c.bpm > 0.0 && c.bpm <= 999.0) {
                return Err(format!("tempo changes must be in order, after beat 0, at 0..999 bpm: {c:?}"));
            }
            last = c.beat;
        }
        let mut ids = std::collections::HashSet::new();
        for t in &self.tracks {
            if !ids.insert(t.id()) {
                return Err(format!("two tracks with the id '{}'", t.id()));
            }
        }
        for (kind, busses) in [("group", &self.groups), ("return", &self.returns)] {
            let mut ids = std::collections::HashSet::new();
            for b in busses {
                if !ids.insert(b.id.as_str()) {
                    return Err(format!("two {kind}s with the id '{}'", b.id));
                }
            }
        }
        for t in &self.tracks {
            for c in &t.clips {
                let ok = c.start.is_finite() && c.start >= 0.0 && c.length.is_finite() && c.length >= 0.0;
                if !ok {
                    return Err(format!("track '{}': bad clip position", t.name));
                }
                if let Some(l) = c.r#loop {
                    if !(l.is_finite() && l > 0.0) {
                        return Err(format!("track '{}': loop must be > 0", t.name));
                    }
                }
                for n in &c.notes {
                    if !(n.beat.is_finite() && n.length.is_finite() && n.length >= 0.0) || n.note > 127 || n.velocity > 127 {
                        return Err(format!("track '{}': bad note {:?}", t.name, n));
                    }
                }
            }
        }
        Ok(())
    }

    pub fn seconds_per_beat(&self) -> f64 {
        60.0 / self.bpm
    }

    /// The tempo as segments: (first beat, its time in seconds, seconds a beat).
    pub fn tempo_segments(&self) -> Vec<(f64, f64, f64)> {
        let mut segs = vec![(0.0, 0.0, self.seconds_per_beat())];
        for c in &self.tempo_changes {
            let &(beat, secs, spb) = segs.last().unwrap();
            segs.push((c.beat, secs + (c.beat - beat) * spb, 60.0 / c.bpm));
        }
        segs
    }

    /// The notes a clip plays, looped and cut to the clip, in song beats.
    /// A clip's MIDI bytes as (song beat, message), in order, with looping
    /// and the clip end applied as `clip_notes` applies them.
    pub fn clip_midi(clip: &Clip) -> Vec<(f64, &[u8])> {
        let (step, repeats) = match clip.r#loop {
            Some(l) if l > 0.0 => (l, (clip.length / l).ceil() as usize),
            _ => (f64::INFINITY, 1),
        };
        let mut out = Vec::new();
        for r in 0..repeats {
            let offset = if r == 0 { 0.0 } else { r as f64 * step };
            for (beat, data) in clip.midi.iter().filter(|m| m.0 < step) {
                let b = beat + offset;
                if b >= 0.0 && b < clip.length {
                    out.push((clip.start + b, data));
                }
            }
        }
        out
    }

    /// The note-ons among a clip's MIDI bytes, as (song beat, key).
    pub fn clip_midi_note_ons(clip: &Clip) -> Vec<(f64, u8)> {
        Song::clip_midi(clip)
            .into_iter()
            .filter_map(|(beat, data)| match data {
                [s, key, v, ..] if s & 0xf0 == 0x90 && *v > 0 => Some((beat, *key & 127)),
                _ => None,
            })
            .collect()
    }

    pub fn clip_notes(clip: &Clip) -> Vec<Note> {
        let mut out = Vec::new();
        let end = clip.length;
        let mut push = |n: &Note, offset: f64| {
            let b = n.beat + offset;
            if b < 0.0 || b >= end {
                return;
            }
            let len = n.length.min(end - b);
            out.push(Note { beat: clip.start + b, length: len, ..*n });
        };
        match clip.r#loop {
            None => clip.notes.iter().for_each(|n| push(n, 0.0)),
            Some(l) => {
                let mut offset = 0.0;
                while offset < end {
                    clip.notes.iter().filter(|n| n.beat < l).for_each(|n| push(n, offset));
                    offset += l;
                }
            }
        }
        out
    }
}
