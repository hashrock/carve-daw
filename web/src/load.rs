//! A `.carve` read, and the repairs the app makes to one as it loads it
//! (src/model/SongLoad.cpp, LegacyInstruments.cpp): ids for placements
//! without one, tempo changes on one beat, values out of range, instruments
//! since replaced.

use crate::tempo::{MAX_BPM, MIN_BPM};
use crate::tree::{Tree, parse};

const SAME_BEAT: f64 = 1.0e-9;
pub const NOTE_MIN_LENGTH: f64 = 1.0 / 128.0;
/// The shortest a pattern, and a placement of one, may be.
pub const PATTERN_MIN_LENGTH: f64 = 1.0 / 16.0;
const AUDIO_MIN_SECONDS: f64 = 0.1;

pub fn song_from_xml(xml: &str) -> Result<Tree, String> {
    let mut song = parse(xml)?;
    if song.name != "SONG" {
        return Err(format!("not a Carve song: it starts with <{}>", song.name));
    }
    name_clips(&mut song);
    drop_duplicate_changes(&mut song, "TEMPOS", "TEMPO");
    drop_duplicate_changes(&mut song, "TIMESIGS", "TIMESIG");
    clamp_values(&mut song);
    upgrade_instruments(&mut song);
    Ok(song)
}

fn name_clips(song: &mut Tree) {
    let Some(playlist) = song.child_mut("PLAYLIST") else { return };
    let taken: Vec<String> = playlist.children.iter().map(|c| c.text("id").to_string()).collect();
    let mut n = 0;
    for clip in &mut playlist.children {
        while clip.text("id").is_empty() {
            n += 1;
            let id = format!("clip-{n}");
            if !taken.contains(&id) {
                clip.set("id", id);
            }
        }
    }
}

/// Of two changes on one beat the later is the one heard; one at no beat at
/// all is never reached.
fn drop_duplicate_changes(song: &mut Tree, list: &str, item: &str) {
    let Some(list) = song.child_mut(list) else { return };
    let mut kept: Vec<f64> = Vec::new();
    for i in (0..list.children.len()).rev() {
        if list.children[i].name != item {
            continue;
        }
        let beat = list.children[i].number("start", 0.0);
        if !beat.is_finite() || kept.iter().any(|k| (k - beat).abs() < SAME_BEAT) {
            list.children.remove(i);
        } else {
            kept.push(beat);
        }
    }
}

/// `property`, if the element has it, through `fix`; gone when that gives no
/// finite number, so its default is read.
fn clamp(tree: &mut Tree, property: &str, fix: impl Fn(f64) -> f64) {
    if tree.get(property).is_none() {
        return;
    }
    let value = tree.number(property, 0.0);
    let fixed = if value.is_nan() { value } else { fix(value) };
    if !fixed.is_finite() {
        tree.remove(property);
    } else if fixed != value {
        tree.set(property, fixed);
    }
}

fn whole(lo: f64, hi: f64) -> impl Fn(f64) -> f64 {
    move |v| v.trunc().clamp(lo, hi)
}

/// Every number that has a range, in it.
pub fn clamp_values(song: &mut Tree) {
    let bpm = |v: f64| v.clamp(MIN_BPM, MAX_BPM);
    clamp(song, "tempo", bpm);
    for list in &mut song.children {
        for item in &mut list.children {
            match (list.name.as_str(), item.name.as_str()) {
                ("TEMPOS", "TEMPO") => clamp(item, "bpm", bpm),
                ("GENERATORS", "GENERATOR") => {
                    for patterns in item.children.iter_mut().filter(|c| c.name == "PATTERNS") {
                        patterns.children.iter_mut().for_each(clamp_pattern);
                    }
                }
                ("PLAYLIST", "CLIP" | "VISUALCLIP") => {
                    clamp(item, "start", |v| v.max(0.0));
                    clamp(item, "length", |v| v.max(PATTERN_MIN_LENGTH));
                    clamp(item, "offset", |v| v.max(0.0));
                }
                ("PLAYLIST", "AUDIOCLIP") => {
                    clamp(item, "start", |v| v.max(0.0));
                    clamp(item, "offset", |v| v.max(0.0));
                    clamp(item, "length", |v| v.max(AUDIO_MIN_SECONDS));
                }
                _ => {}
            }
        }
    }
    let (start, end) = (song.number("loopStart", 0.0), song.number("loopEnd", 0.0));
    if !(start.is_finite() && end.is_finite() && start >= 0.0 && end > start) {
        song.remove("loopStart");
        song.remove("loopEnd");
    }
}

fn clamp_pattern(pattern: &mut Tree) {
    clamp(pattern, "lengthBeats", |v| v.max(PATTERN_MIN_LENGTH));
    for note in pattern.children.iter_mut().filter(|c| c.name == "NOTE") {
        clamp(note, "start", |v| v.max(0.0));
        clamp(note, "length", |v| v.max(NOTE_MIN_LENGTH));
        clamp(note, "pitch", whole(0.0, 127.0));
        clamp(note, "velocity", whole(1.0, 127.0));
    }
}

// ---------------------------------------------------------------------------
// LegacyInstruments.cpp

fn upgrade_instruments(tree: &mut Tree) {
    for child in &mut tree.children {
        if child.name == "GENERATOR" && child.text("type") == "drum-model" {
            child.set("type", "acoustic-drums");
            child.children.retain(|c| c.name != "INSTRUMENT");
            crash_chokes_to_crashes(child);
        }
        if child.name == "PLUGIN" && child.text("type") == "4osc" {
            upgrade_four_osc(child);
        } else {
            upgrade_instruments(child);
        }
    }
}

fn crash_chokes_to_crashes(tree: &mut Tree) {
    for child in &mut tree.children {
        if child.name != "NOTE" {
            crash_chokes_to_crashes(child);
        } else if child.int("pitch", 0) == 52 {
            child.set("pitch", 49);
        }
    }
}

fn upgrade_four_osc(plugin: &mut Tree) {
    plugin.set("type", "carveSlate");
    let target = |parameter: &str| match parameter {
        p if p.starts_with("fineTune") || p.starts_with("tune") => 1,
        "filterFreq" => 2,
        p if p.starts_with("pulseWidth") => 3,
        _ => 0,
    };
    let lfo = plugin.child("MODMATRIX").into_iter().flat_map(|m| &m.children).filter(|i| i.text("modItem") == "lfo1");
    let to = lfo.map(|i| target(i.text("modParam"))).find(|t| *t != 0).unwrap_or(0);
    plugin.children.retain(|c| c.name != "MODMATRIX");
    plugin.set("lfoDestination1", to);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn values_out_of_range_are_brought_in_and_what_is_no_number_goes() {
        let s = song_from_xml(
            r#"<SONG tempo="5" loopStart="0" loopEnd="1e309"><GENERATORS><GENERATOR id="g"><PATTERNS><PATTERN id="p" lengthBeats="0">
               <NOTE start="-1" length="0" pitch="200" velocity="0"/><NOTE start="nan" length="1e309" pitch="60" velocity="90"/></PATTERN></PATTERNS></GENERATOR></GENERATORS>
               <PLAYLIST><CLIP generatorId="g" patternId="p" start="-4"/><CLIP id="clip-1"/></PLAYLIST></SONG>"#,
        )
        .unwrap();
        assert_eq!(s.number("tempo", 0.0), 20.0);
        assert_eq!(s.get("loopEnd"), None);
        let p = s.list("GENERATORS", "GENERATOR").next().unwrap().list("PATTERNS", "PATTERN").next().unwrap();
        assert_eq!(p.number("lengthBeats", 0.0), PATTERN_MIN_LENGTH);
        let n: Vec<_> = p.all("NOTE").collect();
        assert_eq!((n[0].number("start", 9.0), n[0].number("length", 9.0), n[0].int("pitch", 0), n[0].int("velocity", 0)), (0.0, NOTE_MIN_LENGTH, 127, 1));
        assert_eq!((n[1].get("start"), n[1].get("length")), (None, None));
        let clips: Vec<_> = s.list("PLAYLIST", "CLIP").map(|c| (c.text("id"), c.number("start", 9.0))).collect();
        assert_eq!(clips, [("clip-2", 0.0), ("clip-1", 9.0)]);
    }

    #[test]
    fn instruments_since_replaced_are_the_ones_that_replaced_them() {
        let s = song_from_xml(
            r#"<SONG><GENERATORS><GENERATOR type="internal-synth"><INSTRUMENT><PLUGIN type="4osc" tune1="3"><MODMATRIX><M modItem="lfo1" modParam="filterFreq"/></MODMATRIX></PLUGIN></INSTRUMENT></GENERATOR>
               <GENERATOR type="drum-model"><INSTRUMENT/><PATTERNS><PATTERN><NOTE pitch="52"/></PATTERN></PATTERNS></GENERATOR></GENERATORS></SONG>"#,
        )
        .unwrap();
        let g: Vec<_> = s.list("GENERATORS", "GENERATOR").collect();
        let plugin = &g[0].children[0].children[0];
        assert_eq!((plugin.text("type"), plugin.int("lfoDestination1", 0), plugin.children.len()), ("carveSlate", 2, 0));
        assert_eq!(g[1].text("type"), "acoustic-drums");
        assert!(g[1].child("INSTRUMENT").is_none());
        assert_eq!(g[1].children[0].children[0].children[0].int("pitch", 0), 49);
    }

    #[test]
    fn what_is_no_song_is_refused() {
        assert!(song_from_xml("<html></html>").unwrap_err().contains("not a Carve song"));
    }
}
