//! The rows of a video made in one go, and what they show of the song, for the
//! page to draw (www/scene.js): src/model/QuickVideo.cpp and VisualNotes.cpp.
//! The rows are the app's own, so the song opens there as the same video.
//!
//! The app's has no words but the lyrics; here a title is one row more, in the
//! same way, which the app draws as it draws any text.

use carve_core::instruments::vocal_model::score::{SPAN_CONSONANT, cons, vowel};
use carve_core::instruments::vocal_model::{lyric, part};
use carve_core::singing::kana::romaji_to_kana;
use serde::Deserialize;
use serde_json::{Map, Value, json};

use crate::clips::{Pattern, Placement, repeats};
use crate::convert::generators;
use crate::document::{list, write};
use crate::files::key_of;
use crate::line::{self, Own};
use crate::singer::Placed;
use crate::tables::{Content, GeneratorType};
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
const PORTRAIT: &str = "portrait";
const BACKGROUND: &str = "background";

pub(crate) fn is_visual(g: &Tree) -> bool {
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
/// there stays, for as long as the song now is.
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
    if row(song, PORTRAIT).is_some() {
        put_row(song, PORTRAIT, "Character", "visual-portrait", usize::MAX, length, |_| Ok(()))?;
    }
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

// What a singer's mouth is seen to do (visual/MouthShape.h).
const MOUTH_A: u8 = 0;
const MOUTH_I: u8 = 1;
const MOUTH_U: u8 = 2;
const MOUTH_E: u8 = 3;
const MOUTH_O: u8 = 4;
const MOUTH_CLOSED: u8 = 5;

/// From when to when, in beats, a mouth is at which shape.
type Mouth = (f64, f64, u8);

/// A vowel as the lyrics' reader has it, as a mouth seen from outside.
fn mouth_of(v: u8) -> u8 {
    match v {
        b'a' | vowel::AA | vowel::AE | vowel::AH => MOUTH_A,
        b'i' | vowel::IY | vowel::IH => MOUTH_I,
        b'u' | vowel::UW | vowel::UH => MOUTH_U,
        b'e' | vowel::EH | vowel::EY | vowel::AX | vowel::ER => MOUTH_E,
        b'o' | vowel::AO | vowel::OW => MOUTH_O,
        _ => MOUTH_CLOSED, // ん, っ
    }
}

/// Hangul, which that reader does not take: its vowel is worked out from
/// where the syllable is in Unicode.
fn hangul_mouth(lyric: &str) -> Option<u8> {
    let c = lyric.chars().last().filter(|c| ('가'..='힣').contains(c))?;
    // ㅏㅐㅑㅒㅓㅔㅕㅖㅗㅘㅙㅚㅛㅜㅝㅞㅟㅠㅡㅢㅣ
    Some(mouth_of(b"aeaeoeoeoaeeouoeiuuii"[(c as usize - '가' as usize) / 28 % 21]))
}

/// A voicebank may be an English one, which only its words tell here: letters
/// that are no romaji, and no kana beside them (R and br, for a rest and a
/// breath, are in Japanese parts too).
fn is_english(notes: &[Placed]) -> bool {
    let shown = || notes.iter().map(|n| shown_lyric(n.lyric));
    shown().all(str::is_ascii) && shown().any(|l| l.len() > 2 && romaji_to_kana(l).is_none())
}

/// What is no syllable (R, br, 息) is a breath with the mouth shut.
fn mouthed_lyric(lyric: &str) -> &str {
    let sung = sung_lyric(lyric);
    if sung.is_ascii() && !sung.is_empty() && romaji_to_kana(sung).is_none() { "っ" } else { sung }
}

/// One repeat's notes as mouths, from the sounds the lyrics are read as: the
/// vowels, the lips shut for a moment before a ま, ば or ぱ, and any other
/// consonant sung through whatever the mouth was at.
fn add_mouths(mouths: &mut Vec<Mouth>, notes: &[Placed], kind: GeneratorType, origin: f64, ms_per_beat: f64) {
    let english = kind.english() || (kind.content() == Content::Voicebank && is_english(notes));
    let lyrics: Vec<_> = notes.iter().map(|n| if english { n.lyric } else { mouthed_lyric(n.lyric) }).collect();
    let seconds = ms_per_beat / 1000.0;
    let sung: Vec<_> = notes
        .iter()
        .zip(lyric::read_part(&lyrics, english))
        .map(|(n, moras)| part::PartNote { start: n.start * seconds, length: n.length * seconds, midi: n.pitch, velocity: n.velocity, moras })
        .collect();
    let add = |mouths: &mut Vec<Mouth>, from: f64, to: f64, shape: u8| {
        if to > from {
            mouths.push((from, to, shape));
        }
    };
    // The pitch and the loudness move no lips: any centre and strength do.
    for (n, spans) in notes.iter().zip(part::plan_part(&sung, 60.0, 1.0, 1.0, true, &[]).sounds) {
        let (start, end) = (origin + n.start, origin + n.start + n.length);
        if spans.is_empty()
            && let Some(shape) = hangul_mouth(n.lyric)
        {
            add(mouths, start, end, shape);
        }
        for s in spans {
            let (from, to) = (origin + s.start / seconds, (origin + s.end / seconds).min(end));
            if s.v == b'Q' {
                add(mouths, from, to, MOUTH_CLOSED);
            } else if s.kind == SPAN_CONSONANT {
                if matches!(s.c, cons::M | cons::B | cons::P) {
                    add(mouths, from, to, MOUTH_CLOSED);
                } else if let Some(last) = mouths.last_mut().filter(|m| from <= m.1 + 1.0e-9) {
                    last.1 = last.1.max(to);
                }
            } else if s.v2 != 0 {
                // A diphthong gets where it goes past the middle.
                let turn = from + (to - from) * 0.6;
                add(mouths, from, turn, mouth_of(s.v));
                add(mouths, turn, to, mouth_of(s.v2));
            } else {
                add(mouths, from, to, mouth_of(s.v));
            }
        }
    }
}

/// In order, each until the next one: two clips can overlap, and a part can
/// sing chords, with the one mouth.
fn settle_mouths(mouths: &mut [Mouth]) {
    mouths.sort_by(|a, b| a.0.total_cmp(&b.0));
    for i in 1..mouths.len() {
        mouths[i - 1].1 = mouths[i - 1].1.min(mouths[i].0);
    }
}

/// Every part that plays patterns, its notes placed over the song in beats:
/// [{ id, heard, notes: [[start, end, pitch, level, lyric]], lines, mouths }]. `lines`
/// is the pitch each of `sources` is sung at, [beat, pitch, beat, pitch...]
/// each; empty for the others, and for one that is no singer.
/// `mouths`, [from, to, shape] each, when they are asked for: what a character
/// does who sings it; empty for a part with no words.
pub fn parts(song: &Tree, sources: &[&str], with_mouths: bool) -> Value {
    let tempo = Tempo::of(song);
    let switched = |g: &Tree, key: &str| g.flag(key, false) || song.list("GROUPS", "GROUP").any(|b| b.text("id") == g.text("groupId") && b.flag(key, false));
    let playing = || generators(song).filter(|g| GeneratorType::of(g.text("type")).is_none_or(|t| t.family() == "instrument"));
    let any_solo = generators(song).filter(|g| !is_visual(g)).any(|g| switched(g, "solo"));
    let part = |g: &Tree| {
        let id = g.text("id");
        let own = Own::of(g).filter(|_| sources.contains(&id));
        let singer = GeneratorType::of(g.text("type")).filter(|t| with_mouths && matches!(t.content(), Content::Modelled | Content::Voicebank));
        let (mut notes, mut lines, mut mouths) = (Vec::new(), Vec::new(), Vec::new());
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
                        color: n.color.as_deref(),
                        sing: n.sing,
                    })
                    .collect();
                placed.sort_by(|a, b| a.start.total_cmp(&b.start).then(a.pitch.cmp(&b.pitch)));
                notes.extend(placed.iter().map(|n| (origin + n.start, origin + n.start + n.length, n.pitch, f64::from(n.velocity.clamp(0, 127)) / 127.0, shown_lyric(n.lyric).to_string())));
                // One tempo a repeat: a change inside it moves what is in ms by
                // less than is seen.
                let ms_per_beat = 1000.0 / tempo.beats_per_second_at(tempo.to_seconds(origin)).max(1.0e-3);
                if let Some(kind) = singer {
                    add_mouths(&mut mouths, &placed, kind, origin, ms_per_beat);
                }
                if let Some(own) = &own {
                    for piece in line::drawn(&placed, own, ms_per_beat, &pattern.pitch) {
                        lines.push(piece.into_iter().flat_map(|(beat, pitch)| [round(origin + beat), round(pitch)]).collect::<Vec<_>>());
                    }
                }
            }
        }
        notes.sort_by(|a, b| a.0.total_cmp(&b.0));
        settle_mouths(&mut mouths);
        let mouths: Vec<_> = mouths.into_iter().filter(|m| m.1 > m.0).map(|(from, to, shape)| (round(from), round(to), shape)).collect();
        json!({ "id": id, "heard": !switched(g, "mute") && (!any_solo || switched(g, "solo")), "notes": notes, "lines": lines, "mouths": mouths })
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
        let all = parts(&song(), &["v"], false);
        assert_eq!(all.as_array().unwrap().len(), 1);
        let notes = all[0]["notes"].as_array().unwrap();
        assert_eq!(notes.len(), 4);
        assert_eq!(notes[1], json!([5.0, 6.0, 66, 100.0 / 127.0, "き_C4"]));
        // The repeat, cut by the clip's end.
        assert_eq!((&notes[3][0], &notes[3][1]), (&json!(9.0), &json!(10.0)));
        let line = all[0]["lines"][0].as_array().unwrap();
        assert_eq!(line[0], 4.0);
        assert!((line[1].as_f64().unwrap() - 62.0).abs() < 0.5);
        assert!(parts(&song(), &[], false)[0]["lines"].as_array().unwrap().is_empty());
    }

    /// tests/PortraitTests.cpp's: a note a beat, half a second each, and what
    /// the mouth is at in the middle of every quarter of a beat; N is shut.
    fn mouths_of(kind: &str, lyrics: &[&str]) -> String {
        let notes: String = lyrics.iter().enumerate().map(|(i, l)| format!(r#"<NOTE start="{i}" length="1" pitch="60" velocity="100" lyric="{l}"/>"#)).collect();
        let song = parse(&format!(
            r#"<SONG tempo="120"><GENERATORS><GENERATOR id="v" type="{kind}"><PATTERNS><PATTERN id="p" lengthBeats="{}">{notes}</PATTERN></PATTERNS></GENERATOR></GENERATORS>
            <PLAYLIST><CLIP id="c" generatorId="v" patternId="p" start="4"/></PLAYLIST></SONG>"#,
            lyrics.len() + 1
        ))
        .unwrap();
        let all = parts(&song, &[], true);
        let mouths: Vec<Mouth> = serde_json::from_value(all[0]["mouths"].clone()).unwrap();
        assert!(mouths.windows(2).all(|m| m[0].1 <= m[1].0), "{mouths:?}");
        let at = |beat: f64| mouths.iter().find(|m| m.0 <= beat && beat < m.1).map_or('N', |m| char::from(b"aiueoN"[m.2 as usize]));
        assert_eq!(at(1.0), 'N');
        (0..(lyrics.len() + 1) * 4).map(|i| at(4.125 + i as f64 * 0.25)).collect()
    }

    #[test]
    fn the_mouth_is_at_the_vowel_that_is_sung() {
        assert_eq!(mouths_of("utau", &["か", "ー", "ん", "そ"]), "aaaaaaaaNNNNooooNNNN");
        assert_eq!(mouths_of("utau", &["a し", "ふ_C4", "ke", "R"]), "iiiiuuuueeeeNNNNNNNN");
        assert_eq!(mouths_of("vocal-model", &["あ", "っ", "い"]), "aaaaNNNNiiiiNNNN");
        assert_eq!(mouths_of("utau", &["노", "래"]), "ooooeeeeNNNN");
        // A synth's notes have words and no mouth.
        assert_eq!(mouths_of("internal-synth", &["あ"]), "NNNNNNNN");
        // The lips meet before a ma, and for no other sound.
        assert!(mouths_of("utau", &["あ", "ま"]).starts_with("aaa"));
    }

    #[test]
    fn a_character_the_app_put_there_stays_as_long_as_the_song() {
        let mut song = song();
        put(&mut song, video(None, "")).unwrap();
        put_row(&mut song, PORTRAIT, "Character", "visual-portrait", 3, 2.0, |_| Ok(())).unwrap();
        put(&mut song, video(None, "")).unwrap();
        assert_eq!(look(&song, PORTRAIT).unwrap().number("length", 0.0), 10.0);
        assert_eq!(generators(&song).filter(|g| g.text("type") == "visual-portrait").count(), 1);
    }

    #[test]
    fn an_alias_is_read_as_what_it_sings() {
        assert_eq!(["a か", "か_C4", "- さ", "br", "", "my love"].map(sung_lyric), ["か", "か", "さ", "br", "", "my love"]);
    }
}
