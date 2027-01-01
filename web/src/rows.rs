//! What a row's menu does to it in the song: another instrument for its notes
//! (Generator::replaceInstrument, with src/model/SingerSwap.cpp for what is
//! sung), and a copy of it (Song::duplicateGenerator).

use std::collections::HashMap;

use carve_core::instruments::vocal_model::lyric::read_lyric;
use carve_core::singing::kana::{romaji_to_kana, vowel_of};

use crate::clips::Pattern;
use crate::document::list;
use crate::line::{self, Own};
use crate::singer::{Placed, STYLE, Sing, links_of};
use crate::tables::{Content, GeneratorType};
use crate::tree::Tree;
use crate::ust;
use crate::video::sung_lyric;

/// voice::lyrics::Reading
#[derive(Clone, Copy, PartialEq)]
enum Reading {
    Voicebank,
    Modelled,
    English,
}

fn reading_of(kind: GeneratorType) -> Option<Reading> {
    match kind.content() {
        Content::Voicebank => Some(Reading::Voicebank),
        Content::Modelled if kind.english() => Some(Reading::English),
        Content::Modelled => Some(Reading::Modelled),
        _ => None,
    }
}

/// Another instrument plays the row; its patterns, clips, effects and mixer
/// stay. An instrument's own knobs stay in the row for when it is back. `bpm`
/// is the song's opening tempo, for a pitch drawn by hand.
pub fn replace_instrument(generator: &mut Tree, kind: &str, bpm: f64) -> Result<(), String> {
    let instrument = |name: &str| GeneratorType::of(name).filter(|k| k.family() == "instrument");
    let to = instrument(kind).ok_or_else(|| format!("no instrument {kind}"))?;
    let was = generator.text("type").to_string();
    // A plugin of the user's own is an instrument no table has.
    let from = instrument(&was);
    if from.is_none() && was != "plugin" {
        return Err("no notes to play".into());
    }
    let ms_per_beat = 60000.0 / bpm.max(1.0);
    let own = Own::of(generator);
    let lines = own.as_ref().map(|own| lines_of(generator, own, ms_per_beat));
    match (from.and_then(reading_of), reading_of(to)) {
        (Some(Reading::Modelled), Some(Reading::Voicebank)) => list(generator, "PATTERNS").children.iter_mut().for_each(give_each_mora_a_note),
        (Some(Reading::Voicebank), Some(Reading::Modelled)) => list(generator, "PATTERNS").children.iter_mut().for_each(drop_connected_aliases),
        _ => {}
    }
    generator.children.retain(|c| !matches!(c.name.as_str(), "PLUGIN" | "SOUNDS" | "SLICES"));
    for (name, ..) in STYLE {
        generator.remove(name);
    }
    generator.remove("voiceColour");
    generator.remove("breakBars");
    generator.remove("breakRepitch");
    for held in &mut generator.children {
        match held.name.as_str() {
            "AUTOMATION" => held.children.retain(|lane| lane.text("target") != "instrument"),
            "MODIFIERS" => held.children.iter_mut().for_each(|m| m.children.retain(|a| a.name != "ASSIGN" || a.text("target") != "instrument")),
            _ => {}
        }
    }
    generator.set("type", kind);
    // From one modelled singer to the other the line is made alike, and the
    // words are still the last one's.
    if let (Some(was), Some(lines), Some(is)) = (own, lines, Own::of(generator))
        && !(was.is_modelled() && is.is_modelled())
    {
        refit_drawn_pitch(generator, &lines, &is, ms_per_beat);
    }
    Ok(())
}

/// Each pattern's line, as its singer has it by itself.
fn lines_of(generator: &Tree, own: &Own, ms_per_beat: f64) -> Vec<Vec<line::Segment>> {
    generator.list("PATTERNS", "PATTERN").map(|p| line::line_of(&Pattern::of(p), own, ms_per_beat)).collect()
}

fn refit_drawn_pitch(generator: &mut Tree, lines: &[Vec<line::Segment>], own: &Own, ms_per_beat: f64) {
    for (tree, before) in list(generator, "PATTERNS").children.iter_mut().filter(|p| p.name == "PATTERN").zip(lines) {
        if let Some(curve) = line::refit(&Pattern::of(tree), before, own, ms_per_beat) {
            tree.children.retain(|c| c.name != "CTRL" || c.text("kind") != "pitch");
            ust::draw(tree, "pitch", f64::MAX, &curve);
        }
    }
}

/// A UTAU singer's row as the Modelled Voice that stands in for it sings it:
/// what was drawn over it, drawn against that one's own line.
pub fn lend_drawn_pitch(generator: &mut Tree, bpm: f64) {
    let ms_per_beat = 60000.0 / bpm.max(1.0);
    let Some(own) = Own::of(generator) else { return };
    let lines = lines_of(generator, &own, ms_per_beat);
    for note in list(generator, "PATTERNS").children.iter_mut().flat_map(|p| &mut p.children).filter(|n| n.name == "NOTE") {
        let sung = sung_lyric(note.text("lyric")).to_string();
        note.set("lyric", sung);
    }
    refit_drawn_pitch(generator, &lines, &Own::Modelled { strength: 1.0, speed: 1.0, english: false }, ms_per_beat);
}

/// ー, the wave dashes typed for it, and romaji's "-".
fn is_long_mark(c: char) -> bool {
    matches!(c, 'ー' | '\u{301c}' | '\u{ff5e}' | '-')
}

fn sings_something(lyric: &str) -> bool {
    !read_lyric(lyric, false).is_empty()
}

/// What one new note sings, and how many of the old one's shares it lasts.
fn parts_of(lyric: &str) -> Vec<(String, u32)> {
    let mut parts: Vec<(String, u32)> = Vec::new();
    let mut run = String::new();
    let flush = |run: &mut String, parts: &mut Vec<(String, u32)>| {
        // The modelled singer passed over the rest.
        parts.extend(split(run).into_iter().filter(|unit| sings_something(unit)).map(|unit| (unit, 1)));
        run.clear();
    };
    for c in lyric.chars() {
        if !is_long_mark(c) {
            run.push(c);
            continue;
        }
        flush(&mut run, &mut parts);
        if let Some(last) = parts.last_mut() {
            last.1 += 1;
        }
    }
    flush(&mut run, &mut parts);
    parts
}

fn give_each_mora_a_note(pattern: &mut Tree) {
    let mut order: Vec<usize> = (0..pattern.children.len()).filter(|i| pattern.children[*i].name == "NOTE").collect();
    let key = |i: usize| (pattern.children[i].number("start", 0.0), pattern.children[i].int("pitch", 0));
    order.sort_by(|a, b| key(*a).0.total_cmp(&key(*b).0).then(key(*a).1.cmp(&key(*b).1)));
    let links = {
        let placed: Vec<_> = order
            .iter()
            .map(|i| &pattern.children[*i])
            .map(|n| Placed { start: n.number("start", 0.0), length: n.number("length", 0.0), pitch: n.int("pitch", 0), velocity: 0, lyric: "", color: None, sing: Sing::of(n) })
            .collect();
        links_of(&placed)
    };
    let mut ends_on: Vec<String> = Vec::with_capacity(order.len()); // the last thing each note sings, for a ー after it
    for (at, link) in order.into_iter().zip(links) {
        let note = &mut pattern.children[at];
        let lyric = note.text("lyric").to_string();
        if lyric.is_empty() {
            ends_on.push("あ".into());
            continue;
        }
        let parts = parts_of(&lyric);
        let Some((last, _)) = parts.last() else {
            // With no parts, there is nothing else in it to sing.
            let held = link.previous.filter(|_| lyric.starts_with(is_long_mark)).and_then(|p| split(&format!("{}ー", ends_on[p])).pop());
            if let Some(held) = &held {
                note.set("lyric", held);
            }
            ends_on.push(held.unwrap_or(lyric));
            continue;
        };
        ends_on.push(last.clone());
        // One mora, however it is spelled: a voicebank reads it too.
        if parts.len() == 1 && parts[0].1 == 1 {
            continue;
        }
        let (start, share) = (note.number("start", 0.0), note.number("length", 0.0) / f64::from(parts.iter().map(|p| p.1).sum::<u32>()));
        let whole = note.clone();
        note.set("length", f64::from(parts[0].1) * share);
        note.set("lyric", &parts[0].0);
        let mut before = parts[0].1;
        for (lyric, shares) in &parts[1..] {
            let mut added = whole.clone();
            added.set("start", start + f64::from(before) * share);
            added.set("length", f64::from(*shares) * share);
            added.set("lyric", lyric);
            pattern.children.push(added);
            before += shares;
        }
    }
}

fn drop_connected_aliases(pattern: &mut Tree) {
    for note in pattern.children.iter_mut().filter(|n| n.name == "NOTE") {
        if let Some((_, sung)) = note.text("lyric").rsplit_once(' ')
            && sings_something(sung)
        {
            let sung = sung.to_string();
            note.set("lyric", sung);
        }
    }
}

/// voice::lyrics::split, for a voicebank: the text cut into one lyric a note.
fn split(text: &str) -> Vec<String> {
    let mut cutter = Cutter { out: Vec::new(), separated: true };
    let chars: Vec<char> = text.chars().collect();
    let mut i = 0;
    while i < chars.len() {
        let c = narrowed(chars[i]);
        if c == '[' {
            // One note as written.
            let end = chars[i + 1..].iter().position(|c| *c == ']').map_or(chars.len(), |n| i + 1 + n);
            cutter.unit(chars[i + 1..end].iter().collect::<String>().trim());
            cutter.separated = true;
            i = end + 1;
            continue;
        }
        if c.is_ascii_alphabetic() {
            let mut run = String::new();
            while let Some(c) = chars.get(i).map(|c| narrowed(*c)).filter(|c| c.is_ascii_alphabetic() || (*c == '-' && !run.is_empty())) {
                run.push(c.to_ascii_lowercase());
                i += 1;
            }
            match romaji_to_kana(&run).filter(|kana| !kana.is_empty() && !kana.contains(|c: char| c.is_ascii_lowercase() || c == '-')) {
                Some(kana) => kana.chars().filter(|c| is_kana(*c) || (is_long_mark(*c) && *c != '-')).for_each(|c| cutter.kana(c)),
                None => cutter.unit(&run),
            }
            continue;
        }
        if is_separator(c) {
            cutter.separated = true;
        } else if is_kana(c) || is_long_mark(c) {
            cutter.kana(c);
        } else {
            cutter.unit(c.encode_utf8(&mut [0; 4]));
        }
        i += 1;
    }
    cutter.out
}

struct Cutter {
    out: Vec<String>,
    separated: bool,
}

impl Cutter {
    fn unit(&mut self, s: &str) {
        self.out.push(s.into());
        self.separated = false;
    }

    fn kana(&mut self, c: char) {
        if is_small(c) && !self.separated && !self.out.is_empty() {
            return self.out.last_mut().unwrap().push(c);
        }
        if !is_long_mark(c) {
            return self.unit(c.encode_utf8(&mut [0; 4]));
        }
        // A voicebank holds a vowel by singing it again, joined on.
        self.unit(match self.out.last().and_then(|l| vowel_of(l)) {
            Some('a') => "あ",
            Some('i') => "い",
            Some('u') => "う",
            Some('e') => "え",
            Some('o') => "お",
            Some('n') => "ん",
            _ => "ー",
        });
    }
}

/// Full-width letters read as the letters they are.
fn narrowed(c: char) -> char {
    match c {
        'Ａ'..='Ｚ' | 'ａ'..='ｚ' => char::from_u32(c as u32 - 0xfee0).unwrap_or(c),
        _ => c,
    }
}

fn is_kana(c: char) -> bool {
    matches!(c, 'ぁ'..='ゖ' | 'ァ'..='ヺ')
}

/// Part of the kana before them.
fn is_small(c: char) -> bool {
    "ぁぃぅぇぉゃゅょゎゕゖァィゥェォャュョヮヵヶ".contains(c)
}

/// Spaces and punctuation, in either width: they part lyrics but sing nothing.
fn is_separator(c: char) -> bool {
    c.is_whitespace()
        || match c {
            '\0'..='\x7f' => !c.is_ascii_alphanumeric(),
            '\u{301c}' | '\u{ff5e}' => false,
            '\u{3001}'..='\u{303f}' | '・' => true,
            '\u{ff01}'..='\u{ff65}' => !('０'..='９').contains(&c) && narrowed(c) == c,
            _ => false,
        }
}

/// A copy of a row, right after it, playing copies of its patterns where it
/// plays them. `copy` is its id, and begins those of all that is in it.
pub fn duplicate(song: &mut Tree, id: &str, copy: &str) -> Result<(), String> {
    let generators = list(song, "GENERATORS");
    let at = generators.children.iter().position(|g| g.name == "GENERATOR" && g.text("id") == id).ok_or_else(|| format!("no row {id}"))?;
    if copy.is_empty() || generators.children.iter().any(|g| g.text("id") == copy) {
        return Err("a row needs an id of its own".into());
    }
    let mut made = generators.children[at].clone();
    let stem = format!("{} copy", made.text("name"));
    let is_taken = |name: &str| generators.children.iter().any(|g| g.text("name") == name);
    let name = std::iter::once(stem.clone()).chain((2..).map(|n| format!("{stem} {n}"))).find(|name| !is_taken(name)).unwrap_or(stem);
    made.set("id", copy);
    made.set("name", name);
    made.remove("quickVideo"); // the user's own from here on
    // Which one is heard is one reference's to say.
    if made.text("type") == "reference" {
        made.remove("solo");
    }
    let mut renamed = HashMap::new();
    made.children.iter_mut().for_each(|c| renew(c, copy, &mut renamed));
    made.children.iter_mut().for_each(|c| repoint(c, (id, copy), &renamed));
    generators.children.insert(at + 1, made);

    let playlist = list(song, "PLAYLIST");
    let mut placed: Vec<Tree> = playlist.children.iter().filter(|c| c.text("generatorId") == id).cloned().collect();
    placed.retain_mut(|clip| {
        let Some(pattern) = clip.get("patternId") else { return true };
        let Some(new) = renamed.get(pattern).cloned() else { return false };
        clip.set("patternId", new);
        true
    });
    for (i, mut clip) in placed.into_iter().enumerate() {
        clip.set("id", format!("{copy}c{i:x}"));
        clip.set("generatorId", copy);
        playlist.children.push(clip);
    }
    Ok(())
}

fn renew(node: &mut Tree, copy: &str, renamed: &mut HashMap<String, String>) {
    if matches!(node.name.as_str(), "PATTERN" | "EFFECT" | "MODIFIER" | "SOUND") && !node.text("id").is_empty() {
        let new = format!("{copy}n{:x}", renamed.len());
        renamed.insert(node.text("id").to_string(), new.clone());
        node.set("id", new);
    }
    node.children.iter_mut().for_each(|c| renew(c, copy, renamed));
}

/// What points at those: what moves an effect's knob, and an effect that
/// listens to its own row.
fn repoint(node: &mut Tree, (id, copy): (&str, &str), renamed: &HashMap<String, String>) {
    match node.name.as_str() {
        "AUTOCURVE" | "ASSIGN" => {
            if let Some(new) = renamed.get(node.text("target")) {
                node.set("target", new);
            }
        }
        "EFFECT" => {
            for key in ["sidechainSource", "duckSource"] {
                if node.text(key) == id {
                    node.set(key, copy);
                }
            }
        }
        _ => {}
    }
    node.children.iter_mut().for_each(|c| repoint(c, (id, copy), renamed));
}

#[cfg(test)]
mod tests {
    use super::*;

    fn singer(kind: &str, notes: &[(f64, f64, &str)]) -> Tree {
        let mut g = Tree::new("GENERATOR");
        g.set("type", kind);
        let mut p = Tree::new("PATTERN");
        for (start, length, lyric) in notes {
            let mut n = Tree::new("NOTE");
            n.set("start", start);
            n.set("length", length);
            n.set("pitch", 60);
            n.set("velocity", 90);
            if !lyric.is_empty() {
                n.set("lyric", lyric);
            }
            p.children.push(n);
        }
        list(&mut g, "PATTERNS").children.push(p);
        g
    }

    fn sung(g: &Tree) -> Vec<String> {
        let mut notes: Vec<_> = g.list("PATTERNS", "PATTERN").next().unwrap().all("NOTE").collect();
        notes.sort_by(|a, b| a.number("start", 0.0).total_cmp(&b.number("start", 0.0)));
        assert!(notes.iter().all(|n| n.int("pitch", 0) == 60 && n.int("velocity", 0) == 90));
        notes.iter().map(|n| format!("{}+{} {}", n.number("start", 0.0), n.number("length", 0.0), n.text("lyric"))).collect()
    }

    // tests/SingerSwapTests.cpp's own parts and answers.
    #[test]
    fn a_part_is_sung_by_another_singer() {
        let mut g = singer("vocal-model", &[(0.0, 1.0, "か"), (1.0, 1.0, "さん"), (2.0, 1.0, "きゃー"), (3.0, 1.0, "ー"), (4.0, 1.0, "かっ"), (5.0, 1.0, "ka"), (6.0, 1.5, "とーい"), (7.5, 0.5, "")]);
        replace_instrument(&mut g, "utau", 120.0).unwrap();
        assert_eq!(g.text("type"), "utau");
        assert_eq!(sung(&g), ["0+1 か", "1+0.5 さ", "1.5+0.5 ん", "2+1 きゃ", "3+1 あ", "4+0.5 か", "4.5+0.5 っ", "5+1 ka", "6+1 と", "7+0.5 い", "7.5+0.5 "]);

        let english = [(0.0, 1.0, "hello"), (1.0, 1.0, "+"), (2.0, 1.0, "[hh ah l ow]")];
        let mut g = singer("vocal-model-en", &english);
        let before = sung(&g);
        replace_instrument(&mut g, "utau", 120.0).unwrap();
        assert_eq!(sung(&g), before);
        replace_instrument(&mut g, "vocal-model-en", 120.0).unwrap();
        assert_eq!(sung(&g), before);

        let mut g = singer("utau", &[(0.0, 1.0, "- か"), (1.0, 1.0, "a さ"), (2.0, 1.0, "ん"), (3.0, 1.0, "a R")]);
        replace_instrument(&mut g, "vocal-model", 120.0).unwrap();
        assert_eq!(sung(&g), ["0+1 か", "1+1 さ", "2+1 ん", "3+1 a R"]);
    }

    /// A pitch drawn by hand is at the same height for the next singer, and
    /// what was left alone is left alone.
    #[test]
    fn a_drawn_pitch_stays_where_it_was_drawn() {
        let mut g = singer("vocal-model", &[(0.0, 1.0, "か"), (1.0, 1.0, "さん"), (2.0, 2.0, "ら")]);
        list(&mut g, "PATTERNS").children[0].set("lengthBeats", 8);
        let curve = |g: &Tree| Pattern::of(g.list("PATTERNS", "PATTERN").next().unwrap());
        let drawn = line::Sung::new(&curve(&g), &Own::of(&g).unwrap(), 120.0).stroke(&[(0.5, 58.0), (2.5, 63.0)], false);
        ust::draw(&mut list(&mut g, "PATTERNS").children[0], "pitch", 8.0, &drawn);
        let sung = |g: &Tree| {
            let view = line::Sung::new(&curve(g), &Own::of(g).unwrap(), 120.0).view(0.5, 1.0 / 64.0, 129);
            view["sung"].as_array().unwrap().iter().map(|m| m.as_f64().unwrap()).collect::<Vec<_>>()
        };
        for kind in ["utau", "vocal-model", "utau"] {
            replace_instrument(&mut g, kind, 120.0).unwrap();
            for (k, midi) in sung(&g).into_iter().enumerate() {
                assert!((midi - (58.0 + 5.0 * k as f64 / 128.0)).abs() < 0.01, "{kind} {k}: {midi}");
            }
            let p = curve(&g);
            assert!([0.0, 0.25, 0.49, 2.51, 3.0, 5.0].iter().all(|b| crate::clips::value_on(&p.pitch, *b) == 0.0), "{kind}");
        }
    }

    #[test]
    fn what_was_the_instruments_goes_with_it() {
        let mut g = singer("utau", &[]);
        g.set("volumeDb", -11);
        g.set("voiceGender", 20);
        for (list_name, item, target) in [("SOUNDS", "SOUND", ""), ("AUTOMATION", "AUTOCURVE", "instrument"), ("AUTOMATION", "AUTOCURVE", "volume"), ("EFFECTS", "EFFECT", ""), ("INSTRUMENT", "PLUGIN", "")] {
            let mut made = Tree::new(item);
            if !target.is_empty() {
                made.set("target", target);
            }
            list(&mut g, list_name).children.push(made);
        }
        assert!(replace_instrument(&mut g, "audio", 120.0).is_err() && replace_instrument(&mut g, "none", 120.0).is_err());
        replace_instrument(&mut g, "piano", 120.0).unwrap();
        assert_eq!((g.text("type"), g.int("volumeDb", 0), g.get("voiceGender")), ("piano", -11, None));
        assert!(g.child("SOUNDS").is_none() && g.child("INSTRUMENT").is_some() && g.child("EFFECTS").is_some());
        assert_eq!(g.list("AUTOMATION", "AUTOCURVE").map(|l| l.text("target")).collect::<Vec<_>>(), ["volume"]);
        assert!(replace_instrument(&mut singer("audio", &[]), "piano", 120.0).is_err());
    }

    #[test]
    fn a_copy_plays_copies_of_its_own() {
        let mut song = crate::tree::parse(
            r#"<SONG><GENERATORS><GENERATOR id="g" name="Bass" type="piano" quickVideo="x"><PATTERNS><PATTERN id="p"/><PATTERN id="q"/></PATTERNS>
            <EFFECTS><EFFECT id="e" sidechainSource="g"/><EFFECT id="f" sidechainSource="h"/></EFFECTS><AUTOMATION><AUTOCURVE target="e"/><AUTOCURVE target="volume"/></AUTOMATION></GENERATOR>
            <GENERATOR id="h" name="Bass copy"/></GENERATORS><PLAYLIST><CLIP id="c" generatorId="g" patternId="q" start="4" length="2"/><CLIP id="d" generatorId="h" patternId="z"/></PLAYLIST></SONG>"#,
        )
        .unwrap();
        duplicate(&mut song, "g", "k").unwrap();
        let rows: Vec<_> = song.list("GENERATORS", "GENERATOR").collect();
        assert_eq!(rows.iter().map(|g| (g.text("id"), g.text("name"))).collect::<Vec<_>>(), [("g", "Bass"), ("k", "Bass copy 2"), ("h", "Bass copy")]);
        let k = rows[1];
        let ids = |list: &str, item: &str| k.list(list, item).map(|t| t.text("id").to_string()).collect::<Vec<_>>();
        let (patterns, effects) = (ids("PATTERNS", "PATTERN"), ids("EFFECTS", "EFFECT"));
        assert!(patterns.iter().chain(&effects).all(|id| id.starts_with('k')) && patterns[0] != patterns[1]);
        assert_eq!(k.list("EFFECTS", "EFFECT").map(|e| e.text("sidechainSource")).collect::<Vec<_>>(), ["k", "h"]);
        assert_eq!(k.list("AUTOMATION", "AUTOCURVE").map(|l| l.text("target")).collect::<Vec<_>>(), [effects[0].as_str(), "volume"]);
        assert_eq!(k.get("quickVideo"), None);
        let clips: Vec<_> = song.list("PLAYLIST", "CLIP").filter(|c| c.text("generatorId") == "k").collect();
        assert_eq!((clips.len(), clips[0].text("patternId"), clips[0].number("start", 0.0), clips[0].number("length", 0.0)), (1, patterns[1].as_str(), 4.0, 2.0));
        assert!(duplicate(&mut song, "g", "k").is_err());
    }
}
