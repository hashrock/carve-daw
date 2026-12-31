//! The song as the page draws it: JSON, in beats, with everything looked up.

use serde_json::{Map, Value, json};

use crate::clips::{CONTROLLERS, Pattern, Placement};
use crate::files::{key_of, name_of};
use crate::convert::{Problem, generators, instrument_state};
use crate::singer::STYLE;
use crate::tables::{Content, EffectType, GeneratorType, engine_effect_type};
use crate::tempo::{Tempo, signatures, song_bpm, tempo_changes};
use crate::tree::Tree;
use crate::video;

/// What of a VISUALCLIP says where it is and of what, not how it looks.
const NOT_LOOKS: [&str; 6] = ["id", "generatorId", "start", "length", "file", "relPath"];
/// VisualClip::minLengthBeats.
const MIN_VISUAL: f64 = 1.0 / 16.0;

/// More bar lines than any ruler shows.
const MAX_BARS: usize = 20_000;

pub fn view(song: &Tree, problems: &[(String, String, Problem)]) -> Value {
    let tempo = Tempo::of(song);
    let length = length(song, &tempo);
    let mut rows: Vec<Value> = generators(song)
        .map(|g| {
            let (patterns, order) = patterns_of(g);
            json!({
                "pan": g.float("pan", 0.0),
                "group": g.text("groupId"),
                "sends": g.list("SENDS", "SEND").map(|s| (s.text("returnId").to_string(), s.float("gainDb", -12.0).into())).collect::<Map<_, _>>(),
                "effects": effects_of(g),
                "instrument": instrument_of(g),
                "sounds": g.list("SOUNDS", "SOUND").map(sound).collect::<Vec<_>>(),
                "slices": g.list("SLICES", "SLICE").map(|s| s.number("start", 0.0)).collect::<Vec<_>>(),
                "breakBars": g.int("breakBars", 4),
                "breakRepitch": g.flag("breakRepitch", false),
                "id": g.text("id"),
                "name": g.text("name"),
                "type": g.text("type"),
                "voice": if g.text("type") == "utau" { STYLE.map(|(name, low, high, unset)| json!([name, low, high, unset, g.number(name, unset)])).into() } else { Value::Null },
                "family": GeneratorType::of(g.text("type")).map_or("instrument", GeneratorType::family),
                "sings": GeneratorType::of(g.text("type")).is_some_and(|t| matches!(t.content(), Content::Modelled | Content::Voicebank)),
                "sungPitch": GeneratorType::of(g.text("type")).is_some_and(GeneratorType::sung_pitch),
                "volumeDb": g.float("volumeDb", -6.0),
                "mute": g.flag("mute", false),
                "solo": g.flag("solo", false),
                "quickVideo": g.text("quickVideo"),
                "clips": clips_of(song, g, &tempo),
                "patterns": patterns,
                "patternOrder": order,
                "automation": automation_of(g),
                "controllers": GeneratorType::of(g.text("type")).map_or_else(Vec::new, controllers_of),
            })
        })
        .collect();
    for row in &mut rows {
        let why: Vec<&str> = problems.iter().filter(|p| row["id"] == p.0.as_str()).map(|p| p.2.name()).collect();
        row["problems"] = why.into();
    }
    let (from, to) = (song.number("loopStart", 0.0), song.number("loopEnd", 0.0));
    let bars: Vec<[f64; 2]> = tempo.bars(length + 64.0, MAX_BARS).into_iter().map(|b| [b.0, b.1]).collect();
    json!({
        "name": song.text("name"),
        "bpm": song_bpm(song),
        "tempoChanges": tempo_changes(song),
        "signatures": signatures(song),
        "bars": bars,
        "length": length,
        "seconds": tempo.to_seconds(length),
        "video": video::read(song),
        "portrait": video::is_portrait(song),
        "loop": (to > from).then_some([from, to]),
        "rows": rows,
        "groups": song.list("GROUPS", "GROUP").map(bus).collect::<Vec<_>>(),
        "returns": song.list("RETURNS", "RETURN").map(bus).collect::<Vec<_>>(),
        "master": master(song.child("MASTER")),
        "effectTypes": EffectType::all().map(|t| json!([t.type_name(), t.name()])).collect::<Vec<_>>(),
        "otherProblems": problems.iter().filter(|p| !generators(song).any(|g| g.text("id") == p.0)).map(|p| p.2.name()).collect::<Vec<_>>(),
    })
}

/// A file a row plays, as it plays it. `key`: what the song calls the file.
fn sound(s: &Tree) -> Value {
    json!({
        "key": key_of(s), "file": name_of(key_of(s)), "name": s.text("name"),
        "root": s.int("rootNote", 60), "min": s.int("minNote", 0), "max": s.int("maxNote", 127),
        "gainDb": s.float("gainDb", 0.0), "pan": s.float("pan", 0.0),
        "start": s.number("start", 0.0), "span": s.number("span", 0.0), "length": s.number("length", 0.0),
        "bank": s.int("bank", 0), "program": s.int("program", 0),
    })
}

fn bus(b: &Tree) -> Value {
    json!({
        "id": b.text("id"),
        "name": b.text("name"),
        "volumeDb": b.float("volumeDb", 0.0),
        "pan": b.float("pan", 0.0),
        "mute": b.flag("mute", false),
        "solo": b.flag("solo", false),
        "effects": effects_of(b),
    })
}

/// The master, and the mastering chain after its own.
fn master(m: Option<&Tree>) -> Value {
    json!({
        "volumeDb": m.map_or(0.0, |m| m.float("volumeDb", 0.0)),
        "effects": m.map(effects_of).unwrap_or_default(),
        "mastering": m.and_then(|m| m.child("MASTERING")).map(effects_of).unwrap_or_default(),
    })
}

/// A plugin's numbers and choices as its editor reads them; what is not here
/// is at its default.
fn values(state: &Tree) -> Value {
    state.props().filter(|(k, _)| *k != "type").map(|(k, v)| (k.to_string(), v.into())).collect::<Map<_, _>>().into()
}

/// The instrument's knobs; null for one this version has none for.
fn instrument_of(g: &Tree) -> Value {
    let Some(kind) = GeneratorType::of(g.text("type")).filter(|k| k.keeps_state()) else { return Value::Null };
    let Some(plugin) = kind.plugin() else { return Value::Null };
    let made = kind.new_state();
    json!({ "plugin": plugin, "values": values(instrument_state(g, plugin).unwrap_or(&made)) })
}

fn effects_of(owner: &Tree) -> Vec<Value> {
    let effects = owner.list("EFFECTS", "EFFECT").filter(|e| !e.text("id").is_empty());
    effects
        .map(|e| {
            let kind = EffectType::of(e.text("type"));
            let made = kind.map(EffectType::new_state).unwrap_or_default();
            let state = e.child("PLUGIN").unwrap_or(&made);
            // A plugin of the user's own has a state no page can read.
            let known = kind.is_some();
            json!({
                "id": e.text("id"),
                "name": kind.map_or(e.text("type"), |k| k.name()),
                "plugin": known.then(|| engine_effect_type(state.text("type"))),
                "values": if known { values(state) } else { json!({}) },
                "enabled": e.flag("enabled", true),
                "hears": kind.and_then(EffectType::hears),
                "source": e.get("duckSource").unwrap_or(e.text("sidechainSource")),
                "sourceKey": kind.map(EffectType::source_key),
            })
        })
        .collect()
}

/// Where the last placement ends, in beats.
pub fn length(song: &Tree, tempo: &Tempo) -> f64 {
    length_of(song, tempo, generators(song))
}
pub fn length_of<'a>(song: &Tree, tempo: &Tempo, rows: impl Iterator<Item = &'a Tree>) -> f64 {
    let end = |c: &Value| c["start"].as_f64().unwrap_or(0.0) + c["length"].as_f64().unwrap_or(0.0);
    rows.flat_map(|g| clips_of(song, g, tempo)).map(|c| end(&c)).fold(0.0, f64::max)
}

pub fn clips_of(song: &Tree, generator: &Tree, tempo: &Tempo) -> Vec<Value> {
    let Some(playlist) = song.child("PLAYLIST") else { return Vec::new() };
    let mut out = Vec::new();
    for clip in playlist.children.iter().filter(|c| c.text("generatorId") == generator.text("id")) {
        let start = clip.number("start", 0.0);
        match clip.name.as_str() {
            "CLIP" => {
                let Some(pattern) = generator.list("PATTERNS", "PATTERN").find(|p| p.text("id") == clip.text("patternId")) else { continue };
                let p = Placement::of(clip, pattern.number("lengthBeats", 0.0));
                out.push(json!({
                    "id": p.id, "kind": "pattern", "own": clip.number("length", 0.0) > 0.0, "start": p.start, "length": p.length, "played": p.played, "offset": p.offset,
                    "transpose": p.transpose, "pattern": clip.text("patternId"), "name": pattern.text("name"),
                }));
            }
            // A file's length is in seconds.
            "AUDIOCLIP" => {
                let end = tempo.to_beats(tempo.to_seconds(start) + clip.number("length", 0.0));
                out.push(json!({
                    "id": clip.text("id"), "kind": "audio", "start": start, "length": end - start, "name": name_of(key_of(clip)), "key": key_of(clip),
                    "seconds": clip.number("length", 0.0), "offset": clip.number("offset", 0.0),
                }));
            }
            // How it looks is the page's to read (www/visuals.js), as a plugin's
            // values are.
            "VISUALCLIP" => {
                let key = key_of(clip);
                let look: Map<_, _> = clip.props().filter(|(k, _)| !NOT_LOOKS.contains(k)).map(|(k, v)| (k.to_string(), v.into())).collect();
                out.push(json!({
                    "id": clip.text("id"), "kind": "visual", "start": start, "length": clip.number("length", 0.0).max(MIN_VISUAL), "name": name_of(key), "key": key, "look": look,
                }));
            }
            _ => {}
        }
    }
    out
}

/// The controllers its instrument reads, by what a pattern's curves call them.
fn controllers_of(kind: GeneratorType) -> Vec<&'static str> {
    [("bend", kind.pitch_bend()), ("mod", kind.mod_wheel()), ("dyn", kind.sing_dynamics())].into_iter().filter(|c| c.1).map(|c| c.0).collect()
}

/// What moves over the song: (beat, value) by lane, in the song's own order.
fn automation_of(generator: &Tree) -> Vec<Value> {
    let points = |l: &Tree| l.all("PT").map(|p| json!([p.number("beat", 0.0), p.float("value", 0.0)])).collect::<Vec<_>>();
    generator.list("AUTOMATION", "AUTOCURVE").map(|l| json!({ "target": l.text("target"), "param": l.text("param"), "points": points(l) })).collect()
}

/// The patterns by id, and their ids as the app lists them.
fn patterns_of(generator: &Tree) -> (Value, Value) {
    let mut out = Map::new();
    let mut order = Vec::new();
    for tree in generator.list("PATTERNS", "PATTERN") {
        let p = Pattern::of(tree);
        let notes: Vec<Value> = p.notes.iter().map(|n| json!([n.start, n.length, n.pitch, n.velocity, n.lyric])).collect();
        let curves: Map<_, _> = CONTROLLERS.iter().filter(|c| !p.curve(c.0).is_empty()).map(|c| (c.0.to_string(), json!(p.curve(c.0)))).collect();
        order.push(tree.text("id"));
        out.insert(tree.text("id").into(), json!({ "name": tree.text("name"), "length": p.length, "notes": notes, "curves": curves }));
    }
    (out.into(), order.into())
}
