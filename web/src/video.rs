//! The rows of a video made in one go, and what they show of the song, for the
//! page to draw (www/scene.js): src/model/QuickVideo.cpp and VisualNotes.cpp.
//! The rows are the app's own, so the song opens there as the same video.
//!
//! The app's has no words but the lyrics; here a title is one row more, in the
//! same way, which the app draws as it draws any text.

use serde::Deserialize;
use serde_json::{Map, Value, json};

use crate::clips::{Pattern, Placement, repeats};
use crate::convert::generators;
use crate::document::{list, write};
use crate::files::key_of;
use crate::line;
use crate::singer::{Placed, Style};
use crate::tables::GeneratorType;
use crate::tempo::Tempo;
use crate::tree::Tree;
use crate::view;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Video {
    portrait: bool,
    /// The part whose notes are shown; empty for all of them.
    source: String,
    lyrics: bool,
    /// What names the picture behind, as a clip names its file; without one
    /// it is `colour`, "ffrrggbb".
    picture: Option<Map<String, Value>>,
    colour: String,
    /// The title, a line each; none when empty.
    text: String,
}

const ROLL: &str = "roll";
const TITLE: &str = "title";
const BACKGROUND: &str = "background";

fn is_visual(g: &Tree) -> bool {
    GeneratorType::of(g.text("type")).is_some_and(|t| t.family() == "visual")
}

fn row<'a>(song: &'a Tree, mark: &str) -> Option<&'a Tree> {
    generators(song).find(|g| g.text("quickVideo") == mark)
}

/// A marked row's first clip, which says how all of it looks.
fn look<'a>(song: &'a Tree, mark: &str) -> Option<&'a Tree> {
    let id = row(song, mark)?.text("id");
    song.list("PLAYLIST", "VISUALCLIP").filter(|c| c.text("generatorId") == id).min_by(|a, b| a.number("start", 0.0).total_cmp(&b.number("start", 0.0)))
}

/// The song's without the marked rows, which are only there to be as long.
fn length_to_fill(song: &Tree) -> f64 {
    let tempo = Tempo::of(song);
    let length = view::length_of(song, &tempo, generators(song).filter(|g| g.text("quickVideo").is_empty()));
    if length > 0.0 { length } else { tempo.bars(1.0, 1).first().map_or(4.0, |b| b.1) }
}

/// Song::getVideoShape.
pub fn is_portrait(song: &Tree) -> bool {
    match song.get("videoShape") {
        Some(shape) => shape == "portrait",
        // One from when 16:9 went unwritten keeps it.
        None => !generators(song).any(is_visual),
    }
}

/// The video in the song, for the page; null when it has none.
pub fn read(song: &Tree) -> Value {
    let [roll, title, background] = [ROLL, TITLE, BACKGROUND].map(|mark| look(song, mark));
    if roll.is_none() && background.is_none() {
        return Value::Null;
    }
    // Where it was put in the app, if it was moved there.
    let place = |look: Option<&Tree>| {
        let number = |key: &str| look.and_then(|l| l.get(key)).map(|_| look.map_or(0.0, |l| l.number(key, 0.0)));
        json!({ "position": number("visualPosition"), "size": number("visualSize"), "beats": number("visualBeats"), "tint": look.map_or("", |l| l.text("visualTint")) })
    };
    let source = roll.map_or("", |r| r.text("visualSource"));
    json!({
        "portrait": is_portrait(song),
        "source": if generators(song).any(|g| g.text("id") == source) { source } else { "" },
        "lyrics": roll.is_none_or(|r| r.flag("visualLyrics", true)),
        "picture": background.map_or("", key_of),
        "colour": background.map_or("", |b| b.text("visualColour")),
        "text": title.map_or("", |t| t.text("visualText")),
        "roll": place(roll),
        "title": place(title),
    })
}

/// The marked row, made at `at` when it is not there, and its clips, to look
/// as `set` has them.
fn put_row(song: &mut Tree, mark: &str, name: &str, kind: &str, at: usize, length: f64, set: impl Fn(&mut Tree) -> Result<(), String>) -> Result<(), String> {
    let id = match row(song, mark) {
        Some(r) => r.text("id").to_string(),
        None => {
            // One of each mark is all there is.
            let id = format!("quickVideo-{mark}");
            let mut made = Tree::new("GENERATOR");
            for (key, value) in [("id", id.as_str()), ("name", name), ("type", kind), ("quickVideo", mark)] {
                made.set(key, value);
            }
            made.children.push(Tree::new("PATTERNS"));
            let rows = &mut list(song, "GENERATORS").children;
            rows.insert(at.min(rows.len()), made);
            id
        }
    };
    let clips = &mut list(song, "PLAYLIST").children;
    if !clips.iter().any(|c| c.name == "VISUALCLIP" && c.text("generatorId") == id) {
        let mut clip = Tree::new("VISUALCLIP");
        clip.set("id", format!("{id}-clip"));
        clip.set("generatorId", &id);
        clip.set("start", 0.0);
        clip.set("length", length);
        clips.push(clip);
    }
    let mut own: Vec<&mut Tree> = clips.iter_mut().filter(|c| c.name == "VISUALCLIP" && c.text("generatorId") == id).collect();
    own.sort_by(|a, b| a.number("start", 0.0).total_cmp(&b.number("start", 0.0)));
    // Cut up by hand, only the last one follows the song's end.
    if let Some(last) = own.last_mut().filter(|c| c.number("start", 0.0) < length) {
        let start = last.number("start", 0.0);
        last.set("length", length - start);
    }
    own.into_iter().try_for_each(set)
}

fn remove_row(song: &mut Tree, mark: &str) {
    let Some(id) = row(song, mark).map(|r| r.text("id").to_string()) else { return };
    list(song, "GENERATORS").children.retain(|g| g.text("id") != id);
    list(song, "PLAYLIST").children.retain(|c| c.text("generatorId") != id);
}

fn index_of(song: &Tree, found: impl Fn(&Tree) -> bool) -> usize {
    song.child("GENERATORS").and_then(|g| g.children.iter().position(found)).unwrap_or(usize::MAX)
}

/// putQuickVideo: the title and the notes in front of whatever is seen
/// already, and at the bottom what is behind it all. A character the app put
/// there stays.
pub fn put(song: &mut Tree, video: Video) -> Result<(), String> {
    let length = length_to_fill(song);
    let is_new = row(song, ROLL).is_none();
    let first = index_of(song, is_visual);
    put_row(song, ROLL, "Piano Roll", "visual-piano-roll", first, length, |clip| {
        clip.remove("visualSource");
        if !video.source.is_empty() {
            clip.set("visualSource", &video.source);
        }
        clip.remove("visualLyrics");
        if !video.lyrics {
            clip.set("visualLyrics", 0);
        }
        Ok(())
    })?;
    if video.text.trim().is_empty() {
        remove_row(song, TITLE);
    } else {
        let roll = index_of(song, |g| g.text("quickVideo") == ROLL);
        put_row(song, TITLE, "Title", "visual-text", roll, length, |clip| {
            clip.set("visualText", &video.text);
            Ok(())
        })?;
    }
    let kind = if video.picture.is_some() { "visual-sampler" } else { "visual-colour" };
    if row(song, BACKGROUND).is_some_and(|r| r.text("type") != kind) {
        remove_row(song, BACKGROUND);
    }
    put_row(song, BACKGROUND, "Background", kind, usize::MAX, length, |clip| {
        let Some(file) = &video.picture else {
            clip.set("visualColour", &video.colour);
            return Ok(());
        };
        clip.remove("file");
        clip.remove("relPath");
        write(clip, file)?;
        if is_new || clip.get("visualFit").is_none() {
            clip.set("visualFit", "fill");
        }
        Ok(())
    })?;
    song.set("videoShape", if video.portrait { "portrait" } else { "landscape" });
    Ok(())
}

// ---------------------------------------------------------------------------
// What there is to see

/// "a か" is how a VCV bank is told which recording joins on; what is sung,
/// and what a viewer should read, is the か.
pub fn shown_lyric(lyric: &str) -> &str {
    let lyric = lyric.trim();
    match lyric.rsplit_once(' ') {
        Some((_, last)) if last.chars().next().is_some_and(|c| !c.is_ascii()) => last,
        _ => lyric,
    }
}

/// What of a voicebank's alias any other voice can sing: か of "a か" and
/// "か_C4".
pub fn sung_lyric(lyric: &str) -> &str {
    let shown = shown_lyric(lyric);
    if shown.is_ascii() { shown } else { shown.trim_end_matches(|c: char| c.is_ascii()) }
}

/// Every part that plays patterns, its notes placed over the song in beats:
/// [{ id, heard, notes: [[start, end, pitch, level, lyric]], lines }]. `lines`
/// is the pitch each of `sources` is sung at, [beat, pitch, beat, pitch...]
/// each; empty for the others, and for one that is no UTAU singer.
pub fn parts(song: &Tree, sources: &[&str]) -> Value {
    let tempo = Tempo::of(song);
    let switched = |g: &Tree, key: &str| g.flag(key, false) || song.list("GROUPS", "GROUP").any(|b| b.text("id") == g.text("groupId") && b.flag(key, false));
    let playing = || generators(song).filter(|g| GeneratorType::of(g.text("type")).is_none_or(|t| t.family() == "instrument"));
    let any_solo = generators(song).filter(|g| !is_visual(g)).any(|g| switched(g, "solo"));
    let part = |g: &Tree| {
        let id = g.text("id");
        let style = (sources.contains(&id) && g.text("type") == "utau").then(|| Style::of(g));
        let (mut notes, mut lines) = (Vec::new(), Vec::new());
        for clip in song.list("PLAYLIST", "CLIP").filter(|c| c.text("generatorId") == id) {
            let Some(tree) = g.list("PATTERNS", "PATTERN").find(|p| p.text("id") == clip.text("patternId")) else { continue };
            let mut pattern = Pattern::of(tree);
            let place = Placement::of(clip, pattern.length);
            if place.played <= 0.0 || place.length <= 0.0 {
                continue;
            }
            if place.offset > 0.0 {
                pattern = pattern.without_head(place.offset);
            }
            for (_, offset) in repeats(&place) {
                let (origin, left) = (place.start + offset, place.length - offset);
                let mut placed: Vec<Placed> = pattern
                    .notes
                    .iter()
                    .filter(|n| n.start < left - 1.0e-9)
                    .map(|n| Placed {
                        start: n.start,
                        length: n.length.min(left - n.start),
                        pitch: (n.pitch + place.transpose).clamp(0, 127),
                        velocity: n.velocity,
                        lyric: &n.lyric,
                        sing: n.sing,
                    })
                    .collect();
                placed.sort_by(|a, b| a.start.total_cmp(&b.start).then(a.pitch.cmp(&b.pitch)));
                notes.extend(placed.iter().map(|n| (origin + n.start, origin + n.start + n.length, n.pitch, f64::from(n.velocity.clamp(0, 127)) / 127.0, shown_lyric(n.lyric).to_string())));
                if let Some(style) = &style {
                    // One tempo a repeat: a change inside it moves what is in
                    // ms by less than is seen.
                    let ms_per_beat = 1000.0 / tempo.beats_per_second_at(tempo.to_seconds(origin)).max(1.0e-3);
                    for piece in line::drawn(&placed, style, ms_per_beat, &pattern.pitch) {
                        lines.push(piece.into_iter().flat_map(|(beat, pitch)| [round(origin + beat), round(pitch)]).collect::<Vec<_>>());
                    }
                }
            }
        }
        notes.sort_by(|a, b| a.0.total_cmp(&b.0));
        json!({ "id": id, "heard": !switched(g, "mute") && (!any_solo || switched(g, "solo")), "notes": notes, "lines": lines })
    };
    playing().map(part).collect()
}

/// Finer than is seen, and shorter to say.
fn round(v: f64) -> f64 {
    (v * 1.0e4).round() / 1.0e4
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::tree::parse;

    fn song() -> Tree {
        parse(
            r#"<SONG tempo="120"><GENERATORS><GENERATOR id="v" name="V" type="utau"><PATTERNS><PATTERN id="p" lengthBeats="4">
            <NOTE start="0" length="1" pitch="60" velocity="127" lyric="- か"/><NOTE start="1" length="1" pitch="64" velocity="100" lyric="a き_C4"/></PATTERN></PATTERNS></GENERATOR>
            <GENERATOR id="b" type="audio"/></GENERATORS><PLAYLIST><CLIP id="c" generatorId="v" patternId="p" start="4" length="6" transpose="2"/></PLAYLIST></SONG>"#,
        )
        .unwrap()
    }

    fn video(picture: Option<&str>, text: &str) -> Video {
        let picture = picture.map(|p| serde_json::from_value(json!({ "relPath": p })).unwrap());
        Video { portrait: true, source: "v".into(), lyrics: true, picture, colour: "ff102030".into(), text: text.into() }
    }

    #[test]
    fn a_video_is_rows_in_front_and_one_behind() {
        let mut song = song();
        assert_eq!(read(&song), Value::Null);
        put(&mut song, video(None, "One\nTwo")).unwrap();
        let types = |s: &Tree| generators(s).map(|g| g.text("type").to_string()).collect::<Vec<_>>();
        assert_eq!(types(&song), ["utau", "audio", "visual-text", "visual-piano-roll", "visual-colour"]);
        let now = read(&song);
        assert_eq!((&now["text"], &now["colour"], &now["source"], &now["portrait"]), (&json!("One\nTwo"), &json!("ff102030"), &json!("v"), &json!(true)));
        assert!(song.list("PLAYLIST", "VISUALCLIP").all(|c| c.number("length", 0.0) == 10.0));

        // A picture in the colour's place, no title, and a song that got shorter.
        song.child_mut("PLAYLIST").unwrap().children[0].set("length", 4);
        put(&mut song, video(Some("Media/a.png"), " ")).unwrap();
        assert_eq!(types(&song), ["utau", "audio", "visual-piano-roll", "visual-sampler"]);
        assert_eq!(read(&song)["picture"], "Media/a.png");
        assert!(song.list("PLAYLIST", "VISUALCLIP").all(|c| c.number("length", 0.0) == 8.0));
        assert_eq!(song.list("PLAYLIST", "VISUALCLIP").count(), 2);
    }

    #[test]
    fn notes_are_seen_where_they_are_heard() {
        let all = parts(&song(), &["v"]);
        assert_eq!(all.as_array().unwrap().len(), 1);
        let notes = all[0]["notes"].as_array().unwrap();
        assert_eq!(notes.len(), 4);
        assert_eq!(notes[1], json!([5.0, 6.0, 66, 100.0 / 127.0, "き_C4"]));
        // The repeat, cut by the clip's end.
        assert_eq!((&notes[3][0], &notes[3][1]), (&json!(9.0), &json!(10.0)));
        let line = all[0]["lines"][0].as_array().unwrap();
        assert_eq!(line[0], 4.0);
        assert!((line[1].as_f64().unwrap() - 62.0).abs() < 0.5);
        assert!(parts(&song(), &[])[0]["lines"].as_array().unwrap().is_empty());
    }

    #[test]
    fn an_alias_is_read_as_what_it_sings() {
        assert_eq!(["a か", "か_C4", "- さ", "br", "", "my love"].map(sung_lyric), ["か", "か", "さ", "br", "", "my love"]);
    }
}
