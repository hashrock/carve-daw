//! The song as carve-core plays it: src/sync/CoreSong.cpp's coreSongOf, so a
//! `.carve` sounds here as it does in the app. What this version cannot play
//! is left silent and said so (`Problem`), never played wrong.

use std::collections::{HashMap, HashSet};

use carve_core::audio_clip::AudioClip;
use carve_core::automation::AutoPoint;
use carve_core::instruments::gabber_kick;
use carve_core::instruments::vocal_model::{lyric, part};
use carve_core::instruments::wavetable::table;
use carve_core::mixer::PanLaw;
use carve_core::singing::english::has_dictionary;
use carve_core::song::{Bus, Send, Song, TempoChange, Track};
use serde_json::{Map, Value, json};

use crate::clips::{self, Part, Prepared, Singer};
use crate::files::{Files, key_of};
use crate::live::{Live, LiveTable, Sings};
use crate::rows;
use crate::singer::{Style, Voice};
use crate::tables::{Content, EffectType, GeneratorType, PluginType, engine_effect_type};
use crate::tempo::{Tempo, song_bpm, tempo_changes};
use crate::tree::Tree;
use crate::video::sung_lyric;

/// Why something is not heard; the page has the words.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Problem {
    /// A VST3 or AU, or a type this version does not know.
    Plugin,
    /// Its instrument plays files the page has not been given.
    Files,
    /// English lyrics are read with the app's dictionary, not given yet.
    English,
    Modifiers,
    /// It listens to a track left out.
    Sidechain,
    /// A wavetable of the user's own: a factory one plays in its place.
    ImportedTable,
}

impl Problem {
    pub fn name(self) -> &'static str {
        match self {
            Problem::Plugin => "plugin",
            Problem::Files => "files",
            Problem::English => "english",
            Problem::Modifiers => "modifiers",
            Problem::Sidechain => "sidechain",
            Problem::ImportedTable => "importedTable",
        }
    }
}

pub struct Converted {
    pub song: Song,
    /// (whose it is: a generator's, group's or return's id, or "master"; the
    /// effect, or empty; why).
    pub problems: Vec<(String, String, Problem)>,
}

/// Whose chain an effect is in, and so how a spec names it.
#[derive(Clone, Copy)]
enum Owner<'a> {
    Generator(&'a Tree),
    Group(&'a str),
    Return(&'a str),
    Master,
}

impl Owner<'_> {
    fn id(&self) -> String {
        match self {
            Owner::Generator(g) => g.text("id").into(),
            Owner::Group(id) | Owner::Return(id) => (*id).into(),
            Owner::Master => "master".into(),
        }
    }
}

struct Converter<'a> {
    song: &'a Tree,
    tempo: Tempo,
    rate: f64,
    live: &'a LiveTable,
    /// The generators that make a sound.
    sounding: HashSet<&'a str>,
    problems: Vec<(String, String, Problem)>,
}

pub fn convert(song: &Tree, rate: f64, live: &LiveTable) -> Result<Converted, String> {
    let sounding = song.list("GENERATORS", "GENERATOR").filter(|g| makes_sound(g)).map(|g| g.text("id")).collect();
    let mut c = Converter { song, tempo: Tempo::of(song), rate, live, sounding, problems: Vec::new() };
    let song = c.song()?;
    live.keep_only(&c.sounding);
    Ok(Converted { song, problems: c.problems })
}

pub fn makes_sound(generator: &Tree) -> bool {
    GeneratorType::of(generator.text("type")).is_none_or(|t| t.family() != "visual")
}

pub fn generators(song: &Tree) -> impl Iterator<Item = &Tree> {
    song.list("GENERATORS", "GENERATOR")
}

impl<'a> Converter<'a> {
    fn song(&mut self) -> Result<Song, String> {
        let song = self.song;
        let groups: HashMap<&str, &Tree> = song.list("GROUPS", "GROUP").map(|g| (g.text("id"), g)).collect();
        // A soloed group is its members soloed.
        let soloed = |g: &Tree| g.flag("solo", false) || groups.get(g.text("groupId")).is_some_and(|b| b.flag("solo", false));
        let any_solo = generators(song).any(soloed);

        let tracks: Vec<&Tree> = generators(song).filter(|g| makes_sound(g)).collect();
        let effects: Vec<Vec<Value>> = tracks.iter().map(|g| self.effects(g, Owner::Generator(g))).collect();
        let left_out = self.left_out(&tracks, &effects);

        let mut out = Song {
            bpm: song_bpm(song),
            sample_rate: self.rate,
            tail: 1.0,
            master_volume_db: 0.0,
            pan_law: if song.text("panLaw") == "equalPower" { PanLaw::EqualPower } else { PanLaw::Linear },
            // The first beat's own is `bpm` (carve-core's changes come after it).
            tempo_changes: Vec::new(),
            tracks: Vec::new(),
            master_effects: Vec::new(),
            groups: Vec::new(),
            returns: Vec::new(),
        };
        for (beat, bpm) in tempo_changes(song) {
            if beat <= 0.0 {
                out.bpm = bpm;
            } else {
                out.tempo_changes.push(TempoChange { beat, bpm });
            }
        }

        for (g, effects) in tracks.into_iter().zip(effects) {
            let id = g.text("id");
            let mut mute = g.flag("mute", false) || (any_solo && !soloed(g));
            if let Some(why) = left_out.get(id) {
                self.problems.push((id.into(), String::new(), *why));
                mute = true;
            }
            let (instrument, clips) = self.instrument(g)?;
            let audio_clips = if g.text("type") == "audio" { self.audio_clips(id) } else { Vec::new() };
            out.tracks.push(Track {
                id: Some(id.into()),
                name: g.text("name").into(),
                instrument,
                volume_db: g.float("volumeDb", -6.0),
                pan: g.float("pan", 0.0),
                mute,
                clips,
                effects,
                volume_automation: fader_curve(g, "volume"),
                pan_automation: fader_curve(g, "pan"),
                audio_clips,
                group: groups.contains_key(g.text("groupId")).then(|| g.text("groupId").into()),
                sends: g.list("SENDS", "SEND").map(|s| Send { to: s.text("returnId").into(), gain_db: s.float("gainDb", -12.0) }).collect(),
            });
        }
        for g in song.list("GROUPS", "GROUP") {
            let effects = self.effects(g, Owner::Group(g.text("id")));
            out.groups.push(bus(g, g.float("pan", 0.0), None, effects));
        }
        for r in song.list("RETURNS", "RETURN") {
            let effects = self.effects(r, Owner::Return(r.text("id")));
            out.returns.push(bus(r, 0.0, Some(PanLaw::Linear), effects));
        }
        if let Some(master) = song.child("MASTER") {
            out.master_volume_db = master.float("volumeDb", 0.0);
            out.master_effects = self.effects(master, Owner::Master);
            if let Some(mastering) = master.child("MASTERING").filter(|_| !self.live.unmastered.get()) {
                out.master_effects.extend(self.effects(mastering, Owner::Master));
            }
        }
        Ok(out)
    }

    /// The tracks that would be played wrong, and why: one an LFO moves (the
    /// app runs those nowhere either), and one whose sidechain hears such a
    /// track.
    fn left_out(&self, tracks: &[&'a Tree], effects: &[Vec<Value>]) -> HashMap<&'a str, Problem> {
        let mut out: HashMap<&str, Problem> = tracks
            .iter()
            .filter(|g| g.list("MODIFIERS", "MODIFIER").any(|m| m.child("ASSIGN").is_some()))
            .map(|g| (g.text("id"), Problem::Modifiers))
            .collect();
        loop {
            let before = out.len();
            for (g, chain) in tracks.iter().zip(effects) {
                if !out.contains_key(g.text("id")) && chain.iter().any(|e| e["sidechain"].as_str().is_some_and(|s| out.contains_key(s))) {
                    out.insert(g.text("id"), Problem::Sidechain);
                }
            }
            if out.len() == before {
                return out;
            }
        }
    }

    fn instrument(&mut self, g: &Tree) -> Result<(Value, Vec<carve_core::song::Clip>), String> {
        let silent = || Ok((json!({ "type": "silence" }), Vec::new()));
        let id = g.text("id");
        if self.live.stand_in.get() && g.text("type") == "utau" && self.live.files.bank(g.list("SOUNDS", "SOUND").next().map_or("", key_of)).is_none() {
            return self.stand_in(g);
        }
        let mut problem = |why| self.problems.push((id.into(), String::new(), why));
        let kind = GeneratorType::of(g.text("type"));
        let Some((kind, name)) = kind.and_then(|k| Some((k, k.plugin()?))) else {
            // An audio track is its clips.
            if kind.is_none() {
                problem(Problem::Plugin);
            }
            return silent();
        };
        let Some(plugin) = PluginType::of(name) else {
            problem(Problem::Plugin);
            return silent();
        };
        if kind.english() && !has_dictionary() {
            problem(Problem::English);
            return silent();
        }

        if kind.content() == Content::Voicebank {
            return self.voicebank(g, kind, name);
        }

        let made;
        let state = match instrument_state(g, name) {
            Some(state) if kind.keeps_state() => state,
            _ => {
                made = kind.new_state();
                &made
            }
        };
        if state.children.iter().any(|c| c.name.starts_with("WAVETABLE_")) {
            problem(Problem::ImportedTable);
        }
        let mut spec = json!({ "type": "native", "plugin": name, "generator": id });
        let patch = match file_patch(self.song, g, name, &self.tempo, &self.live.files) {
            Some(patch) => Some(patch),
            None => patch_of(name, state)?,
        };
        if g.list("SOUNDS", "SOUND").map(key_of).any(|key| !key.is_empty() && !self.live.files.has(key)) {
            self.problems.push((id.into(), String::new(), Problem::Files));
        }
        self.settings(&mut spec, plugin, Some((g, "instrument")), &[], patch);
        let sings = kind.content() == Content::Modelled;
        let live = self.bind(&spec, plugin, name, state, if sings { Sings::Plans { english: kind.english() } } else { Sings::Nothing })?;
        let clips = clips::midi_clips(self.song, g, kind, &self.tempo, self.rate, Singer::Modelled(&mut |part| plan(part, state, plugin, &live, kind.english())));
        Ok((spec, clips))
    }

    /// A singer whose voicebank is not here, its notes sung by a Modelled Voice
    /// as it comes.
    fn stand_in(&mut self, g: &Tree) -> Result<(Value, Vec<carve_core::song::Clip>), String> {
        let kind = GeneratorType::of("vocal-model").ok_or("no voice")?;
        let name = kind.plugin().ok_or("no voice")?;
        let plugin = PluginType::of(name).ok_or("no voice")?;
        let state = kind.new_state();
        let mut spec = json!({ "type": "native", "plugin": name, "generator": g.text("id") });
        self.settings(&mut spec, plugin, None, &[], patch_of(name, &state)?);
        let live = self.bind(&spec, plugin, name, &state, Sings::Plans { english: false })?;
        // A pitch drawn against the singer's own line, against this one's.
        let mut g = g.clone();
        rows::lend_drawn_pitch(&mut g, song_bpm(self.song));
        let clips = clips::midi_clips(self.song, &g, kind, &self.tempo, self.rate, Singer::Modelled(&mut |mut part| {
            for n in &mut part.notes {
                n.lyric = sung_lyric(&n.lyric).to_string();
            }
            plan(part, &state, plugin, &live, false)
        }));
        Ok((spec, clips))
    }

    /// A UTAU singer: its voicebank is its generator's one file.
    fn voicebank(&mut self, g: &Tree, kind: GeneratorType, name: &str) -> Result<(Value, Vec<carve_core::song::Clip>), String> {
        let id = g.text("id");
        let mut spec = json!({ "type": "native", "plugin": name, "generator": id });
        let plugin = PluginType::of(name).ok_or("no singer")?;
        self.settings(&mut spec, plugin, Some((g, "instrument")), &[], None);
        let style = Style::of(g);
        let live = self.live.set(&spec, &[], &[style.gain()], Sings::Snippets);
        let key = g.list("SOUNDS", "SOUND").next().map_or("", key_of);
        let bank = self.live.files.bank(key);
        let problem = match &bank {
            None if !key.is_empty() => Some(Problem::Files),
            Some(bank) if bank.is_english() && !has_dictionary() => Some(Problem::English),
            _ => None,
        };
        self.problems.extend(problem.map(|why| (id.into(), String::new(), why)));
        let (Some(bank), None, Some(snippets)) = (bank, problem, &live.snippets) else {
            return Ok((spec, clips::midi_clips(self.song, g, kind, &self.tempo, self.rate, Singer::None)));
        };
        let version = self.live.files.version(key);
        let mut snippets = snippets.borrow_mut();
        let mut voice = Voice::new(key, &version, bank, style, g.text("voiceColour"), &mut snippets, self.live.making());
        let clips = clips::midi_clips(self.song, g, kind, &self.tempo, self.rate, Singer::Voicebank(&mut voice));
        voice.end();
        Ok((spec, clips))
    }

    /// An audio track's placements (CoreSong.cpp's audioClipsOf), those whose
    /// files are here.
    fn audio_clips(&mut self, id: &str) -> Vec<AudioClip> {
        let of_track = |c: &&Tree| c.name == "AUDIOCLIP" && c.text("generatorId") == id && !key_of(c).is_empty();
        let clips = self.song.child("PLAYLIST").into_iter().flat_map(|p| &p.children).filter(of_track);
        let (here, missing): (Vec<&Tree>, Vec<&Tree>) = clips.partition(|c| self.live.files.has(key_of(c)));
        if !missing.is_empty() {
            self.problems.push((id.into(), String::new(), Problem::Files));
        }
        let mut clips: Vec<(f64, &Tree)> = here.into_iter().map(|c| (self.tempo.to_seconds(c.number("start", 0.0)), c)).collect();
        clips.sort_by(|a, b| a.0.total_cmp(&b.0));
        let clip = |(start, c): (f64, &Tree)| {
            // The app's rounding, twice over (storedAs).
            let stored = |end: f64| start + (end - start);
            let end = stored(stored(start + c.number("length", 0.0).max(0.1)));
            AudioClip { start: self.tempo.to_beats(start), length: end - start, offset: c.number("offset", 0.0).max(0.0), file: key_of(c).into() }
        };
        clips.into_iter().map(clip).collect()
    }

    /// The knobs, where the plugin reads them live.
    fn bind(&self, spec: &Value, plugin: PluginType, name: &str, state: &Tree, sings: Sings) -> Result<std::rc::Rc<Live>, String> {
        let values: Vec<f32> = plugin.params().map(|p| state.number(p.property, p.default) as f32).collect();
        let inputs = carve_web::patch::port_inputs(name, &properties(state))?;
        Ok(self.live.set(spec, &values, &inputs, sings))
    }

    fn effects(&mut self, owner: &Tree, of: Owner) -> Vec<Value> {
        let mut out = Vec::new();
        for effect in owner.list("EFFECTS", "EFFECT") {
            let id = effect.text("id");
            if !effect.flag("enabled", true) || id.is_empty() {
                continue;
            }
            let kind = EffectType::of(effect.text("type"));
            let made;
            let state = match (effect.child("PLUGIN"), kind) {
                (Some(state), _) => state,
                (None, Some(kind)) => {
                    made = kind.new_state();
                    &made
                }
                (None, None) => {
                    self.problems.push((of.id(), id.into(), Problem::Plugin));
                    continue;
                }
            };
            let name = engine_effect_type(state.text("type"));
            let Some(plugin) = PluginType::of(name) else {
                self.problems.push((of.id(), id.into(), Problem::Plugin));
                continue;
            };
            let follows_kick = kind.is_some_and(EffectType::follows_kick);
            let source = effect.get("duckSource").unwrap_or(effect.text("sidechainSource"));

            let mut spec = json!({ "type": "native", "plugin": name, "effect": id });
            match of {
                Owner::Generator(g) => spec["generator"] = g.text("id").into(),
                Owner::Group(id) => spec["bus"] = format!("group:{id}").into(),
                Owner::Return(id) => spec["bus"] = format!("return:{id}").into(),
                Owner::Master => {}
            }
            let hears = matches!(of, Owner::Generator(_)) && !follows_kick && self.sounding.contains(source);
            if hears {
                spec["sidechain"] = source.into();
                spec["wires"] = wires(state, plugin);
            }
            if let Some(inputs) = plugin.inputs(hears) {
                spec["inputs"] = inputs.clone();
            }
            let events: Vec<Value> = if follows_kick { self.kick_events(of, source) } else { Vec::new() };
            let lanes = match of {
                Owner::Generator(g) => Some((g, id)),
                _ => None,
            };
            self.settings(&mut spec, plugin, lanes, &events, None);
            let values: Vec<f32> = plugin.params().map(|p| state.number(p.property, p.default) as f32).collect();
            self.live.set(&spec, &values, &[], Sings::Nothing);
            out.push(spec);
        }
        out
    }

    /// What a Ducker pumps to: the notes of a kick on another track, which
    /// neither the master nor the kick's own group may follow.
    fn kick_events(&self, of: Owner, source: &str) -> Vec<Value> {
        let Some(kick) = generators(self.song).find(|g| g.text("id") == source && g.text("type") == clips::KICK) else { return Vec::new() };
        let allowed = match of {
            Owner::Generator(g) => g.text("id") != source,
            Owner::Group(id) => kick.text("groupId") != id,
            Owner::Return(_) => true,
            Owner::Master => false,
        };
        let Some(kind) = GeneratorType::of(kick.text("type")).filter(|_| allowed) else { return Vec::new() };
        clips::kick_hits(self.song, kick, kind, &self.tempo).into_iter().flat_map(|(t, beat)| [t.into(), beat.into()]).collect()
    }

    /// A spec's "settings": its curves (`lanes`: whose, and the target they
    /// name), the tempo, its events, its patch.
    fn settings(&self, spec: &mut Value, plugin: PluginType, lanes: Option<(&Tree, &str)>, events: &[Value], patch: Option<Value>) {
        let mut settings = Map::new();
        if let Some((generator, target)) = lanes {
            let mut curves = Vec::new();
            for (i, param) in plugin.params().enumerate() {
                let points: Vec<(f64, f64, f64)> = lanes_on(generator, target)
                    .filter(|l| l.text("param") == param.id)
                    .flat_map(points)
                    .map(|(beat, v, c)| (self.tempo.song_seconds(beat), v, c))
                    .collect();
                if points.is_empty() {
                    continue;
                }
                let range = param.automation_range(points.iter().map(|p| p.1));
                let points: Vec<Value> = points.iter().map(|(s, v, c)| json!({ "s": s, "v": v, "c": c })).collect();
                curves.push(json!({ "param": i, "range": [range.0, range.1], "points": points }));
            }
            if !curves.is_empty() {
                settings.insert("automation".into(), curves.into());
            }
        }
        if plugin.reads_tempo() {
            settings.insert("tempo".into(), self.tempo.steps().map(|(s, bpm)| json!([s, bpm])).collect());
        }
        if !events.is_empty() {
            settings.insert("events".into(), events.into());
        }
        if let Some(patch) = patch {
            settings.insert("patch".into(), patch);
        }
        if !settings.is_empty() {
            spec["settings"] = settings.into();
        }
    }
}

fn bus(tree: &Tree, pan: f64, pan_law: Option<PanLaw>, effects: Vec<Value>) -> Bus {
    Bus {
        id: tree.text("id").into(),
        name: tree.text("name").into(),
        volume_db: tree.float("volumeDb", 0.0),
        pan,
        mute: tree.flag("mute", false),
        effects,
        pan_law,
    }
}

/// The instrument's state: of its plugin's kind, the last there is.
pub fn instrument_state<'a>(generator: &'a Tree, plugin: &str) -> Option<&'a Tree> {
    generator.children.iter().rev().filter(|c| c.name == "INSTRUMENT").filter_map(|h| h.child("PLUGIN")).find(|p| p.text("type") == plugin)
}

fn lanes_on<'a>(generator: &'a Tree, target: &'a str) -> impl Iterator<Item = &'a Tree> {
    generator.list("AUTOMATION", "AUTOCURVE").filter(move |l| l.text("target") == target)
}

/// A lane's points, (beat, value, curve), in beat order.
fn points(lane: &Tree) -> Vec<(f64, f64, f64)> {
    let mut out: Vec<_> = lane.all("PT").map(|p| (p.number("beat", 0.0), p.float("value", 0.0), p.float("curve", 0.0))).collect();
    out.sort_by(|a, b| a.0.total_cmp(&b.0));
    out
}

fn fader_curve(generator: &Tree, target: &str) -> Vec<AutoPoint> {
    let mut all: Vec<_> = lanes_on(generator, target).flat_map(points).collect();
    all.sort_by(|a, b| a.0.total_cmp(&b.0));
    all.into_iter().map(|(beat, value, curve)| AutoPoint { beat, value: value as f32, curve: curve as f32 }).collect()
}

/// The wires a sidechain comes in by: the song's own, or the ones its engine
/// guesses for that many inputs (plugins::guessSidechainWires).
fn wires(state: &Tree, plugin: PluginType) -> Value {
    let own: Vec<Value> =
        state.child("SIDECHAINCONNECTIONS").into_iter().flat_map(|w| &w.children).map(|w| json!([w.int("srcChan", 0), w.int("dstChan", 0)])).collect();
    if !own.is_empty() {
        return own.into();
    }
    match plugin.input_channels() {
        1 => json!([[0, 0], [1, 0]]),
        2 => json!([[0, 0], [1, 0], [2, 1], [3, 1]]),
        3 => json!([[0, 0], [1, 1], [2, 2], [3, 2]]),
        _ => json!([[0, 0], [1, 1], [2, 2], [3, 3]]),
    }
}

/// A state's properties as patch.rs reads them.
fn properties(state: &Tree) -> Value {
    Value::Object(state.props().map(|(k, v)| (k.to_string(), v.into())).collect())
}

/// What an instrument plays from beside its knobs (NativePlugin::patch), for
/// the ones that have any.
fn patch_of(plugin: &str, state: &Tree) -> Result<Option<Value>, String> {
    type Build = fn(&Tree) -> Result<Value, String>;
    const PATCHES: &[(&str, Build)] = &[("carveWavetable", wavetable_patch), ("carveGabberKick", kick_patch)];
    PATCHES.iter().find(|p| p.0 == plugin).map(|p| (p.1)(state)).transpose()
}

/// The same for one that plays its generator's files (CorePlugin.cpp's
/// nativePatch of the three); None for the others.
fn file_patch(song: &Tree, g: &Tree, plugin: &str, tempo: &Tempo, files: &Files) -> Option<Value> {
    let sounds = || g.list("SOUNDS", "SOUND");
    let first = sounds().next();
    let path = first.map_or("", key_of);
    Some(match plugin {
        "carveSampler" => {
            let sound = |s: &Tree| {
                let (length, span) = (s.number("length", 0.0), s.number("span", 0.0).max(0.0));
                json!({
                    "path": key_of(s), "modified": files.version(key_of(s)), "start": s.number("start", 0.0).max(0.0),
                    "played": if length > 0.0 && span > 0.0 { length.min(span) } else if length > 0.0 { length } else { span },
                    "root": s.int("rootNote", 60), "min": s.int("minNote", 0), "max": s.int("maxNote", 127),
                    "gain": s.float("gainDb", 0.0), "pan": s.float("pan", 0.0),
                })
            };
            json!({ "sounds": sounds().map(sound).collect::<Vec<_>>() })
        }
        "carveSoundFont" => {
            let number = |key| first.map_or(0, |s| s.int(key, 0));
            json!({ "path": path, "modified": files.version(path), "bank": number("bank"), "program": number("program") })
        }
        "carveSfz" => json!({ "path": path, "modified": files.version(path) }),
        "carveBreak" => {
            let mut slices: Vec<f64> = g.list("SLICES", "SLICE").map(|s| s.number("start", 0.0).max(0.0)).collect();
            slices.sort_by(f64::total_cmp);
            // Repitched to the song's opening tempo.
            let (beats, bpm) = if g.flag("breakRepitch", false) {
                let bar = tempo.bars(1.0, 1).first().map_or(4.0, |b| b.1);
                (f64::from(g.int("breakBars", 4).clamp(1, 64)) * bar, song_bpm(song))
            } else {
                (0.0, 0.0)
            };
            json!({ "path": path, "modified": files.version(path), "slices": slices, "beats": beats, "bpm": bpm })
        }
        _ => return None,
    })
}

fn wavetable_patch(s: &Tree) -> Result<Value, String> {
    let osc = |key: &str, default: i32| json!([s.int(&format!("a{key}"), default), s.int(&format!("b{key}"), default)]);
    let lfo = |key: &str| json!([s.int(&format!("lfo1{key}"), 0), s.int(&format!("lfo2{key}"), 0)]);
    let slots = |key: &str| -> Value { (1..=8).map(|n| s.int(&format!("m{n}{key}"), 0)).collect::<Vec<_>>().into() };
    let last = table::num_factory_tables() as i32 - 1;
    Ok(json!({
        "choices": {
            "oscOn": [s.flag("aOn", true), s.flag("bOn", false)],
            "voices": osc("Voices", 1),
            "warp": osc("Warp", 0),
            "lfoShape": lfo("Shape"),
            "lfoSync": lfo("Sync"),
            "lfoRetrigger": [s.flag("lfo1Retrig", true), s.flag("lfo2Retrig", true)],
            "subOn": s.flag("subOn", false),
            "subShape": s.int("subShape", 0),
            "subOctave": s.int("subOctave", -1),
            "noiseOn": s.flag("noiseOn", false),
            "filterType": s.int("filterType", 0),
            "polyphony": s.int("polyphony", 8),
            "legato": s.flag("legato", false),
            "bendRange": s.int("bendRange", 2),
            "modSource": slots("Src"),
            "modDest": slots("Dst"),
        },
        "tables": [{ "factory": s.int("aTable", 0).clamp(0, last) }, { "factory": s.int("bTable", 1).clamp(0, last) }],
    }))
}

/// GabberKickPlugin::readPatch, by carve-core's own reader of the app's names.
fn kick_patch(s: &Tree) -> Result<Value, String> {
    let props = properties(s);
    let spec = carve_web::patch::core_spec(carve_web::patch::Kind::GabberKick, &props)?;
    let mut p = gabber_kick::patch_from_json(&spec)?;
    if !s.text("stages").is_empty() && spec.get("stages").is_none() {
        p.stages.clear();
    }
    let stages: Vec<Value> = p
        .stages
        .iter()
        .map(|t| {
            json!({
                "enabled": t.enabled, "startFreq": t.start_freq, "endFreq": t.end_freq, "startGain": t.start_gain, "endGain": t.end_gain,
                "q": t.q, "drive": t.drive, "mix": t.mix, "output": t.output,
                "shape": gabber_kick::dsp::Shape::ALL.iter().position(|s| *s == t.shape),
                "points": t.points.iter().map(|p| [p.x, p.y]).collect::<Vec<_>>(),
            })
        })
        .collect();
    Ok(json!({
        "base": p.base, "sweep": p.sweep, "pitchDecay": p.pitch_decay, "attack": p.attack, "duration": p.duration,
        "click": p.click, "noise": p.noise, "gain": p.gain, "normalize": p.normalize, "stages": stages,
    }))
}

/// A sung part, planned (VocalModelSinger::preparePart).
fn plan(part: Part, state: &Tree, plugin: PluginType, live: &Live, english: bool) -> Vec<Option<Prepared>> {
    let silent = part.notes.iter().map(|_| None).collect();
    let Some(plans) = &live.plans else { return silent };
    let knob = |id: &str| plugin.params().find(|p| p.id == id).map_or(0.0, |p| state.float(p.property, p.default));
    let lyrics: Vec<&str> = part.notes.iter().map(|n| n.lyric.trim()).collect();
    let moras = lyric::read_part(&lyrics, english);
    let notes: Vec<part::PartNote> = part
        .notes
        .iter()
        .zip(moras)
        .map(|(n, moras)| part::PartNote { start: n.start, length: n.length, midi: n.pitch, velocity: n.velocity, moras })
        .collect();
    let center = 55.0 + 12.0 * (1.0 / knob("fold")).log2();
    let planned = part::plan_part(&notes, center, knob("strength"), knob("speed"), false, &part.drawn);
    let mut plans = plans.borrow_mut();
    let mut out = Vec::new();
    for (i, (note, mut events)) in notes.iter().zip(planned.events).enumerate() {
        if events.is_empty() {
            out.push(None);
            continue;
        }
        // Relative to the note, and the trigger as far ahead as its first move.
        let mut earliest: f64 = 0.0;
        for e in &mut events {
            e.t -= note.start;
            earliest = earliest.min(e.t);
        }
        let lead = -earliest;
        out.push(plans.id_for(format!("{}:{}:{i}", part.clip, part.repeat), events, lead).map(|id| Prepared { id, lead }));
    }
    out
}
