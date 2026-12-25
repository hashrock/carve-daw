//! Notes and placements as text on the clipboard, in the app's own formats
//! (src/app/NoteClipboard.h, PlaylistClipboard.cpp): what is copied here can
//! be pasted there, and the other way round.

use serde::Deserialize;

use crate::load::NOTE_MIN_LENGTH;
use crate::tempo::Tempo;
use crate::tree::{self, Tree};
use crate::view::clips_of;

const NOTES: &str = "CARVENOTES";
const CLIPS: &str = "CARVECLIPS";
const CLIPS_VERSION: i32 = 1;
/// The roll's shortest note, longer than the model's.
const SHORTEST: f64 = 1.0 / 32.0;

/// What to copy: notes by where they are in their pattern, or placements.
#[derive(Deserialize)]
#[serde(untagged, deny_unknown_fields)]
pub enum Copy {
    Notes { generator: String, pattern: String, notes: Vec<usize> },
    Clips { clips: Vec<String> },
}

fn generator<'a>(song: &'a Tree, id: &'a str) -> Option<&'a Tree> {
    song.list("GENERATORS", "GENERATOR").find(|g| g.text("id") == id)
}

fn earliest(items: &[Tree]) -> f64 {
    items.iter().map(|n| n.number("start", 0.0)).fold(f64::INFINITY, f64::min)
}

pub fn copy(song: &Tree, what: Copy) -> Result<String, String> {
    let mut out;
    match what {
        Copy::Notes { generator: g, pattern, notes } => {
            let pattern = generator(song, &g).and_then(|g| g.list("PATTERNS", "PATTERN").find(|p| p.text("id") == pattern)).ok_or("no such pattern")?;
            let all: Vec<&Tree> = pattern.all("NOTE").collect();
            out = Tree::new(NOTES);
            out.children = notes.iter().filter_map(|i| all.get(*i)).map(|n| (*n).clone()).collect();
            let origin = earliest(&out.children);
            out.set("origin", origin);
        }
        Copy::Clips { clips } => {
            out = Tree::new(CLIPS);
            out.set("version", CLIPS_VERSION);
            for clip in song.child("PLAYLIST").map(|p| &p.children[..]).unwrap_or_default().iter().filter(|c| clips.iter().any(|id| id == c.text("id"))) {
                let Some(g) = generator(song, clip.text("generatorId")) else { continue };
                let mut entry = clip.clone();
                // What it is known by in another song, where the ids are others.
                entry.set("generatorName", g.text("name"));
                if let Some(p) = g.list("PATTERNS", "PATTERN").find(|p| p.text("id") == clip.text("patternId")) {
                    entry.set("patternName", p.text("name"));
                }
                entry.remove("id");
                out.children.push(entry);
            }
            let first = earliest(&out.children);
            for entry in &mut out.children {
                entry.set("start", entry.number("start", 0.0) - first);
            }
        }
    }
    if out.children.is_empty() { Err("nothing to copy".into()) } else { Ok(out.to_xml()) }
}

/// What is on the clipboard, when it is what is asked for; anything else is
/// left alone.
fn read(text: &str, kind: &str) -> Option<Tree> {
    if !text.contains(kind) {
        return None;
    }
    tree::parse(text).ok().filter(|t| t.name == kind)
}

/// Notes at the end of a pattern's, their first at `at` or where they were
/// copied from; kept in the pattern as a block.
pub fn paste_notes(pattern: &mut Tree, text: &str, at: Option<f64>) -> Result<(), String> {
    let Some(from) = read(text, NOTES) else { return Ok(()) };
    let origin = from.get("origin").map(tree::read_double);
    let mut notes: Vec<Tree> = from.children.into_iter().filter(|n| n.name == "NOTE").collect();
    for n in &mut notes {
        // Anyone can write to a clipboard.
        let number = |key: &str, least: f64| Some(n.number(key, 0.0)).filter(|v| v.is_finite()).unwrap_or(0.0).max(least);
        let (start, length) = (number("start", 0.0), number("length", SHORTEST.max(NOTE_MIN_LENGTH)));
        let (pitch, velocity) = (n.int("pitch", 0).clamp(0, 127), n.int("velocity", 100).clamp(1, 127));
        n.set("start", start);
        n.set("length", length);
        n.set("pitch", pitch);
        n.set("velocity", velocity);
        n.children.clear();
    }
    let first = earliest(&notes);
    let end = notes.iter().map(|n| n.number("start", 0.0) + n.number("length", 0.0)).fold(0.0, f64::max);
    let by = at.map_or(0.0, |at| at - origin.unwrap_or(first));
    let room = (pattern.number("lengthBeats", 0.0) - end).max(0.0);
    let by = by.min(room).max((-first).min(0.0));
    for mut n in notes {
        n.set("start", n.number("start", 0.0) + by);
        pattern.children.push(n);
    }
    Ok(())
}

/// Placements, their first at `at`, each on its own row and where there is
/// room; an audio track's clips on the audio track `row` when that is aimed
/// at. They get ids that begin with `id`.
pub fn paste_clips(song: &mut Tree, text: &str, at: f64, row: Option<&str>, id: &str) -> Result<(), String> {
    if id.is_empty() {
        return Err("a clip needs an id of its own".into());
    }
    let Some(from) = read(text, CLIPS).filter(|t| t.int("version", 0) == CLIPS_VERSION) else { return Ok(()) };
    let tempo = Tempo::of(song);
    let is_audio = |g: &Tree| g.text("type") == "audio";
    // A pattern belongs to its row; a file means the same on any audio track.
    let one_track = from.children.iter().all(|e| e.name == "AUDIOCLIP" && e.text("generatorId") == from.children[0].text("generatorId"));
    let aimed = row.filter(|r| one_track && generator(song, r).is_some_and(is_audio));
    for (i, mut entry) in from.children.into_iter().enumerate() {
        let (gname, pname) = (entry.text("generatorName").to_string(), entry.text("patternName").to_string());
        let own = aimed.unwrap_or(entry.text("generatorId")).to_string();
        let named = || song.list("GENERATORS", "GENERATOR").find(|g| !gname.is_empty() && g.text("name") == gname);
        let known = generator(song, &own);
        let Some(g) = known.or_else(named) else { continue };
        let start = (at + entry.number("start", 0.0)).max(0.0);
        let length = match entry.name.as_str() {
            "CLIP" => {
                let patterns = || g.list("PATTERNS", "PATTERN");
                let Some(p) = patterns().find(|p| p.text("id") == entry.text("patternId")).or_else(|| patterns().find(|p| !pname.is_empty() && p.text("name") == pname)) else { continue };
                let length = Some(entry.number("length", 0.0)).filter(|l| *l > 0.0).unwrap_or(p.number("lengthBeats", 0.0));
                entry.set("patternId", p.text("id").to_string());
                length
            }
            "AUDIOCLIP" if is_audio(g) => tempo.to_beats(tempo.to_seconds(start) + entry.number("length", 0.0)) - start,
            // What a picture fits on, the app decides by more than is here.
            "VISUALCLIP" if known.is_some() => entry.number("length", 0.0),
            _ => continue,
        };
        // None is ever buried under another.
        let taken = clips_of(song, g, &tempo).iter().any(|c| {
            let from = c["start"].as_f64().unwrap_or(0.0);
            start < from + c["length"].as_f64().unwrap_or(0.0) - 1.0e-6 && from < start + length - 1.0e-6
        });
        if taken || !start.is_finite() || length.is_nan() || length <= 0.0 {
            continue;
        }
        entry.set("generatorId", g.text("id").to_string());
        entry.set("id", format!("{id}{i:x}"));
        entry.set("start", start);
        entry.remove("generatorName");
        entry.remove("patternName");
        match song.child_mut("PLAYLIST") {
            Some(playlist) => playlist.children.push(entry),
            None => return Err("the song has no playlist".into()),
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    const SONG: &str = r#"<SONG name="A" tempo="120"><GENERATORS>
        <GENERATOR id="g" name="Voice" type="utau"><PATTERNS><PATTERN id="p" name="P" lengthBeats="4">
        <NOTE start="1" length="1" pitch="60" velocity="90" lyric="か" singVib="20"/><NOTE start="2" length="0.5" pitch="62" velocity="80"/></PATTERN></PATTERNS></GENERATOR>
        <GENERATOR id="a" name="Audio 1" type="audio"/><GENERATOR id="b" name="Audio 2" type="audio"/></GENERATORS>
        <PLAYLIST><CLIP id="c" generatorId="g" patternId="p" start="4"/><AUDIOCLIP id="d" generatorId="a" file="/x/a.wav" start="8" length="1"/></PLAYLIST></SONG>"#;

    fn song() -> Tree {
        tree::parse(SONG).unwrap()
    }
    fn copied(what: &str) -> String {
        copy(&song(), serde_json::from_str(what).unwrap()).unwrap()
    }
    fn starts(song: &Tree) -> Vec<(String, f64)> {
        song.child("PLAYLIST").unwrap().children.iter().map(|c| (c.text("generatorId").to_string(), c.number("start", 0.0))).collect()
    }

    // tests/NoteClipboardTests.cpp's rules.
    #[test]
    fn notes_land_as_a_block_with_all_they_carry() {
        let text = copied(r#"{"generator":"g","pattern":"p","notes":[0,1]}"#);
        let pasted = |at: Option<f64>| {
            let mut p = Tree::new("PATTERN");
            p.set("lengthBeats", 4);
            paste_notes(&mut p, &text, at).unwrap();
            p
        };
        let at = |p: &Tree| p.all("NOTE").map(|n| n.number("start", 0.0)).collect::<Vec<_>>();
        assert_eq!((at(&pasted(None)), at(&pasted(Some(0.0))), at(&pasted(Some(3.0)))), (vec![1.0, 2.0], vec![0.0, 1.0], vec![2.5, 3.5]));
        let p = pasted(None);
        let first = p.all("NOTE").next().unwrap();
        assert_eq!((first.text("lyric"), first.int("singVib", 0)), ("か", 20));
        let mut p = Tree::new("PATTERN");
        for text in ["hello", "<CARVENOTES", "<CARVECLIPS version=\"1\"/>", "<x>CARVENOTES</x>"] {
            paste_notes(&mut p, text, None).unwrap();
        }
        assert!(p.children.is_empty());
    }

    #[test]
    fn placements_go_to_their_rows_where_there_is_room() {
        let text = copied(r#"{"clips":["c","d"]}"#);
        let mut s = song();
        paste_clips(&mut s, &text, 12.0, Some("b"), "n").unwrap();
        // Of two rows: each stays on its own.
        assert_eq!(starts(&s)[2..], [("g".into(), 12.0), ("a".into(), 16.0)]);
        // The bar the voice would be on is taken.
        paste_clips(&mut s, &text, 14.0, None, "m").unwrap();
        assert_eq!(starts(&s)[4..], [("a".into(), 18.0)]);
        let mut s = song();
        paste_clips(&mut s, &copied(r#"{"clips":["d"]}"#), 0.0, Some("b"), "n").unwrap();
        assert_eq!(starts(&s)[2..], [("b".into(), 0.0)]);
        // Into another song, by name.
        let mut other = tree::parse(&SONG.replace(r#"id="g""#, r#"id="h""#).replace(r#"id="p""#, r#"id="q""#).replace(r#"generatorId="g" patternId="p""#, r#"generatorId="h" patternId="q""#)).unwrap();
        paste_clips(&mut other, &copied(r#"{"clips":["c"]}"#), 0.0, None, "n").unwrap();
        assert_eq!(starts(&other)[2..], [("h".into(), 0.0)]);
    }
}
