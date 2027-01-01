//! The open song being edited: the tree as it was read, what the page does to
//! it, and undo. Every edit is a list of operations as JSON, applied whole or
//! not at all.
//!
//! A gesture (a drag, a run of key presses) is one step to undo: its edits
//! carry the same `step`, and each says all of what the gesture has done
//! since it began, not what it did since the last. So a drag that comes back
//! to where it started has changed nothing, and one given up is `cancel`.

use serde::Deserialize;
use serde_json::{Map, Value};

use crate::breaks::{self, Cut};
use crate::clipboard;
use crate::clips::{CONTROLLERS, Pattern, stroke};
use crate::convert::instrument_state;
use crate::files::key_of;
use crate::line::{Own, Sung};
use crate::load;
use crate::rows;
use crate::tables::{EffectType, GeneratorType};
use crate::singer::Bank;
use crate::tempo::{MAX_BPM, MIN_BPM, Tempo, song_bpm};
use crate::tree::Tree;
use crate::ust::{self, Ust};
use crate::ustx;
use crate::video::{self, Video};

/// Steps kept to go back.
const MAX_UNDO: usize = 200;

pub struct Document {
    tree: Tree,
    undo: Vec<Tree>,
    redo: Vec<Tree>,
    /// The gesture whose start is the last of `undo`.
    step: Option<String>,
    /// As last saved, to tell whether there is anything to save by comparing.
    saved: Tree,
}

/// Properties to write; null takes one away.
type Props = Map<String, Value>;

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "camelCase", deny_unknown_fields)]
enum Op {
    /// The song's own properties: its name, tempo, loop range.
    Song { set: Props },
    /// A row's: its name, mute, solo, volume.
    Generator { id: String, set: Props },
    /// A new row, `at` a place among them or at the end.
    AddGenerator {
        id: String,
        name: String,
        kind: String,
        #[serde(default)]
        at: Option<usize>,
    },
    /// A row to another place among them (Song::moveGenerator).
    MoveGenerator { id: String, at: usize },
    /// The tempo from a beat on, a change made there if there is none; without
    /// a `bpm`, the change there goes.
    TempoAt { at: f64, bpm: Option<f64> },
    /// The same for the time signature, (numerator, denominator).
    SignatureAt { at: f64, signature: Option<(i32, i32)> },
    /// A tempo change, or a signature's, to another beat.
    MoveChange { signature: bool, from: f64, to: f64 },
    /// The song's tempo and its changes, (beat, BPM), the first at beat 0, in
    /// place of those it has and of its signatures (midiio::
    /// takeTempoAndSignature). Audio stays where it is in seconds.
    Tempos {
        tempos: Vec<(f64, f64)>,
        /// (beat, numerator, denominator); with none it is in 4/4.
        #[serde(default)]
        signatures: Vec<(f64, i32, i32)>,
    },
    /// A new pattern from a .ust, its notes under `tempos`, where they were
    /// in seconds. `bank`: the text of the voicebank that sings it.
    Ust {
        generator: String,
        id: String,
        name: String,
        #[serde(flatten)]
        from: UstText,
    },
    /// What only a voicebank can say of a .ust, for the pattern made from it
    /// before there was one.
    UstTiming {
        generator: String,
        id: String,
        #[serde(flatten)]
        from: UstText,
    },
    /// A video of the song in one go (video.rs), in place of the one it has.
    QuickVideo { set: Video },
    /// With it go its placements, and what listens to it does no longer.
    RemoveGenerator { id: String },
    /// Another instrument for a row's notes, by its type (rows.rs).
    ReplaceInstrument { id: String, kind: String },
    /// A copy of a row, of that id, after it.
    DuplicateGenerator { id: String, copy: String },
    /// The files a row plays, by where they are among its own before this
    /// operation, as for notes.
    Sounds {
        generator: String,
        #[serde(default)]
        remove: Vec<usize>,
        #[serde(default)]
        change: Vec<(usize, Props)>,
        #[serde(default)]
        add: Vec<Props>,
    },
    /// A break slicer's cuts (breaks.rs), in a loop `seconds` long.
    Break { generator: String, seconds: f64, cut: Cut },
    /// Placements, by id. What is added brings its own; one that names a file
    /// is an audio clip.
    Clips {
        #[serde(default)]
        remove: Vec<String>,
        #[serde(default)]
        change: Vec<(String, Props)>,
        #[serde(default)]
        add: Vec<Props>,
    },
    /// Points of what moves a knob over the song, by where they are among
    /// their lane's (as the view lists them). `target`: "volume", "pan",
    /// "instrument" or an effect's id; `param` names the knob of the last two.
    Automation {
        generator: String,
        target: String,
        #[serde(default)]
        param: String,
        #[serde(default)]
        remove: Vec<usize>,
        #[serde(default)]
        change: Vec<(usize, Props)>,
        #[serde(default)]
        add: Vec<Props>,
    },
    /// A stroke of the pen on one of the pattern's controllers (clips.rs,
    /// `CONTROLLERS`), along (beat, value); `erase` takes out what is under it.
    Curve {
        generator: String,
        pattern: String,
        kind: String,
        path: Vec<(f64, f64)>,
        #[serde(default)]
        erase: bool,
    },
    /// Notes, by where they are among their pattern's (as the view lists
    /// them) before this operation. What is added goes to the end.
    Notes {
        generator: String,
        pattern: String,
        #[serde(default)]
        remove: Vec<usize>,
        #[serde(default)]
        change: Vec<(usize, Props)>,
        #[serde(default)]
        add: Vec<Props>,
    },
    /// Notes off the clipboard, from `at` or where they were; text that is
    /// none changes nothing (clipboard.rs).
    PasteNotes { generator: String, pattern: String, text: String, at: Option<f64> },
    PasteClips { text: String, at: f64, row: Option<String>, id: String },
    /// The tempo in force at a beat: the song's, or the last change's.
    Tempo { at: f64, bpm: f64 },
    /// The pitch pen's stroke over a UTAU singer's notes: (beat, MIDI) each,
    /// or with `reset` back to the singer's own line.
    Pitch {
        generator: String,
        pattern: String,
        path: Vec<(f64, f64)>,
        #[serde(default)]
        reset: bool,
    },
    Pattern { generator: String, id: String, set: Props },
    /// A new pattern; `from`: a copy of that one's notes and curves.
    AddPattern {
        generator: String,
        id: String,
        #[serde(default)]
        from: Option<String>,
        set: Props,
    },
    /// With it go the clips that play it. A row's last one stays.
    RemovePattern { generator: String, id: String },
    /// To be the `at`th of its row's: the order the app lists them in too.
    MovePattern { generator: String, id: String, at: usize },
    /// A strip: its level, pan, mute, solo, group; a bus's name too.
    Strip { of: Strip, set: Props },
    /// The level a row sends to a return; none takes the send away.
    Send { generator: String, to: String, db: Option<f64> },
    AddBus { of: Strip, name: String },
    /// With it go its members' routing and the sends into it.
    RemoveBus { of: Strip },
    /// `kind` is an effect's type; it goes to the chain's end.
    AddEffect { of: Strip, id: String, kind: String },
    RemoveEffect { of: Strip, id: String },
    MoveEffect { of: Strip, id: String, to: usize },
    /// An effect's own properties: whether it is on, what it listens to.
    Effect { of: Strip, id: String, set: Props },
    /// Knobs: the row's instrument's, or those of the effect `effect`.
    Knobs {
        of: Strip,
        #[serde(default)]
        effect: Option<String>,
        set: Props,
    },
}

#[derive(Deserialize)]
struct UstText {
    text: String,
    /// The text is a .ustx, and this one of its parts is meant.
    #[serde(default)]
    part: Option<usize>,
    tempos: Vec<(f64, f64)>,
    #[serde(default)]
    bank: Option<String>,
}

impl UstText {
    fn read(&self) -> Result<(Ust, Option<Bank>), String> {
        let ust = match self.part {
            Some(i) => ustx::parse(&self.text).and_then(|p| p.parts.into_iter().nth(i)).map(|p| p.1),
            None => ust::parse(&self.text),
        };
        let ust = ust.ok_or("not a UTAU sequence")?;
        Ok((ust.with_tempos(&self.tempos), self.bank.as_deref().map(Bank::read).transpose()?))
    }
}

/// Whose strip and whose chain of effects.
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
enum Strip {
    Generator(String),
    Group(String),
    Return(String),
    Master,
    /// The master's second chain.
    Mastering,
}

impl Strip {
    fn list_and_item(&self) -> Option<(&'static str, &'static str, &str)> {
        match self {
            Strip::Generator(id) => Some(("GENERATORS", "GENERATOR", id)),
            Strip::Group(id) => Some(("GROUPS", "GROUP", id)),
            Strip::Return(id) => Some(("RETURNS", "RETURN", id)),
            Strip::Master | Strip::Mastering => None,
        }
    }

    fn of<'a>(&self, song: &'a mut Tree) -> Result<&'a mut Tree, String> {
        match (self.list_and_item(), self) {
            (Some((name, item, id)), _) => find(list(song, name), item, id),
            (None, Strip::Mastering) => Ok(list(list(song, "MASTER"), "MASTERING")),
            (None, _) => Ok(list(song, "MASTER")),
        }
    }
}

impl Document {
    pub fn open(xml: &str) -> Result<Document, String> {
        let tree = load::song_from_xml(xml)?;
        Ok(Document { saved: tree.clone(), tree, undo: Vec::new(), redo: Vec::new(), step: None })
    }

    pub fn tree(&self) -> &Tree {
        &self.tree
    }

    pub fn edit(&mut self, ops: &str, step: &str) -> Result<(), String> {
        let ops: Vec<Op> = serde_json::from_str(ops).map_err(|e| format!("an edit: {e}"))?;
        let goes_on = !step.is_empty() && self.step.as_deref() == Some(step);
        let before = if goes_on { self.undo.last() } else { Some(&self.tree) };
        let before = before.ok_or("an edit with no start")?;
        let mut next = before.clone();
        for op in ops {
            apply(&mut next, op)?;
        }
        load::clamp_values(&mut next);
        if !goes_on {
            if next == self.tree {
                return Ok(());
            }
            self.undo.push(std::mem::take(&mut self.tree));
            if self.undo.len() > MAX_UNDO {
                self.undo.remove(0);
            }
            self.redo.clear();
            self.step = Some(step.into());
        }
        self.tree = next;
        Ok(())
    }

    /// Ends a gesture: the next edit is another step. One that changed
    /// nothing leaves none.
    pub fn end(&mut self) {
        if self.step.take().is_some() && self.undo.last() == Some(&self.tree) {
            self.undo.pop();
        }
    }

    /// Gives a gesture up.
    pub fn cancel(&mut self) {
        if self.step.take().is_some() {
            self.tree = self.undo.pop().unwrap_or_default();
        }
    }

    pub fn undo(&mut self) -> bool {
        self.end();
        let Some(back) = self.undo.pop() else { return false };
        self.redo.push(std::mem::replace(&mut self.tree, back));
        true
    }

    pub fn redo(&mut self) -> bool {
        self.end();
        let Some(on) = self.redo.pop() else { return false };
        self.undo.push(std::mem::replace(&mut self.tree, on));
        true
    }

    /// Whether there is something to undo, to redo, to save: bits 1, 2, 4.
    pub fn status(&self) -> i32 {
        i32::from(!self.undo.is_empty()) | i32::from(!self.redo.is_empty()) << 1 | i32::from(self.tree != self.saved) << 2
    }

    /// The song as it is saved packed with its files (SongBundle.h): each is
    /// named by its place beside the song alone. `places`: by `key_of`.
    pub fn packed(&self, places: &str) -> Result<String, String> {
        fn place(tree: &mut Tree, places: &std::collections::HashMap<String, String>) {
            if let Some(to) = places.get(key_of(tree)) {
                tree.remove("file");
                tree.set("relPath", to);
            }
            tree.children.iter_mut().for_each(|c| place(c, places));
        }
        let mut tree = self.tree.clone();
        place(&mut tree, &serde_json::from_str(places).map_err(|e| e.to_string())?);
        Ok(tree.to_xml())
    }

    pub fn mark_saved(&mut self) {
        self.saved = self.tree.clone();
    }
}

pub(crate) fn write(tree: &mut Tree, props: &Props) -> Result<(), String> {
    for (key, value) in props {
        match value {
            Value::Null => tree.remove(key),
            Value::Bool(b) => tree.set(key, u8::from(*b)),
            Value::Number(n) => tree.set(key, n),
            Value::String(s) => tree.set(key, s),
            _ => return Err(format!("{key}: not a value")),
        }
    }
    Ok(())
}

/// The child list of that name, made when there is none.
pub(crate) fn list<'a>(tree: &'a mut Tree, name: &str) -> &'a mut Tree {
    let at = tree.children.iter().position(|c| c.name == name).unwrap_or_else(|| {
        tree.children.push(Tree::new(name));
        tree.children.len() - 1
    });
    &mut tree.children[at]
}

fn find<'a>(list: &'a mut Tree, item: &str, id: &str) -> Result<&'a mut Tree, String> {
    list.children.iter_mut().find(|c| c.name == item && c.text("id") == id).ok_or_else(|| format!("no {item} {id}"))
}

fn made(name: &str, props: &Props) -> Result<Tree, String> {
    let mut tree = Tree::new(name);
    write(&mut tree, props)?;
    Ok(tree)
}

/// Children named `item`, each by where it is among them before any of this.
fn items(parent: &mut Tree, item: &str, remove: Vec<usize>, change: Vec<(usize, Props)>, add: Vec<Props>) -> Result<(), String> {
    let there: Vec<usize> = (0..parent.children.len()).filter(|i| parent.children[*i].name == item).collect();
    let at = |i: usize| there.get(i).copied().ok_or_else(|| format!("no {item} {i}"));
    for (i, set) in change {
        write(&mut parent.children[at(i)?], &set)?;
    }
    let mut gone = remove.into_iter().map(at).collect::<Result<Vec<_>, _>>()?;
    gone.sort_unstable();
    gone.dedup();
    for i in gone.into_iter().rev() {
        parent.children.remove(i);
    }
    for props in add {
        parent.children.push(made(item, &props)?);
    }
    Ok(())
}

/// No effect anywhere listens to the row that is gone (Song::removeGenerator).
fn stop_hearing(tree: &mut Tree, id: &str) {
    if tree.name == "EFFECT" {
        for key in ["sidechainSource", "duckSource"] {
            if tree.text(key) == id {
                tree.remove(key);
            }
        }
    }
    tree.children.iter_mut().for_each(|c| stop_hearing(c, id));
}

/// Two changes this near are on one beat.
const SAME_BEAT: f64 = 1.0e-6;

/// Which of the song's tempo or signature changes is on a beat.
fn change_at(song: &Tree, changes: &str, at: f64) -> Option<usize> {
    song.child(changes)?.children.iter().position(|c| (c.number("start", 0.0) - at).abs() < SAME_BEAT)
}

/// Sets the change on a beat, there already or made for it; with nothing to
/// set, it goes.
fn set_change(song: &mut Tree, changes: &str, change: &str, at: f64, set: Option<impl Fn(&mut Tree)>) {
    let found = change_at(song, changes, at);
    let Some(set) = set else {
        if let Some(i) = found {
            list(song, changes).children.remove(i);
        }
        return;
    };
    let all = &mut list(song, changes).children;
    let i = found.unwrap_or_else(|| {
        let mut made = Tree::new(change);
        made.set("start", at);
        all.push(made);
        all.len() - 1
    });
    set(&mut all[i]);
}

fn apply(song: &mut Tree, op: Op) -> Result<(), String> {
    match op {
        Op::Song { set } => write(song, &set),
        Op::Generator { id, set } => write(find(list(song, "GENERATORS"), "GENERATOR", &id)?, &set),
        Op::MoveGenerator { id, at } => {
            let generators = &mut list(song, "GENERATORS").children;
            let from = generators.iter().position(|g| g.name == "GENERATOR" && g.text("id") == id).ok_or_else(|| format!("no row {id}"))?;
            let moved = generators.remove(from);
            generators.insert(at.min(generators.len()), moved);
            Ok(())
        }
        Op::Clips { remove, change, add } => {
            let visual: Vec<String> = song.list("GENERATORS", "GENERATOR").filter(|g| video::is_visual(g)).map(|g| g.text("id").to_string()).collect();
            let playlist = list(song, "PLAYLIST");
            let at = |playlist: &Tree, id: &str| playlist.children.iter().position(|c| c.text("id") == id).ok_or_else(|| format!("no clip {id}"));
            for (id, set) in change {
                let i = at(playlist, &id)?;
                write(&mut playlist.children[i], &set)?;
            }
            for id in remove {
                let i = at(playlist, &id)?;
                playlist.children.remove(i);
            }
            for props in add {
                // On a visual row whatever is placed is seen, with a file or not.
                let is_seen = props.get("generatorId").and_then(Value::as_str).is_some_and(|id| visual.iter().any(|v| v == id));
                let has_file = props.contains_key("relPath") || props.contains_key("file");
                let clip = made(if is_seen { "VISUALCLIP" } else if has_file { "AUDIOCLIP" } else { "CLIP" }, &props)?;
                if clip.text("id").is_empty() || at(playlist, clip.text("id")).is_ok() {
                    return Err("a clip needs an id of its own".into());
                }
                playlist.children.push(clip);
            }
            Ok(())
        }
        Op::Notes { generator, pattern, remove, change, add } => {
            let generator = find(list(song, "GENERATORS"), "GENERATOR", &generator)?;
            items(find(list(generator, "PATTERNS"), "PATTERN", &pattern)?, "NOTE", remove, change, add)
        }
        Op::Automation { generator, target, param, remove, change, add } => {
            let generator = find(list(song, "GENERATORS"), "GENERATOR", &generator)?;
            let lanes = &mut list(generator, "AUTOMATION").children;
            // The first point makes the lane; the last leaves it, empty.
            let i = lanes.iter().position(|l| l.name == "AUTOCURVE" && l.text("target") == target && l.text("param") == param).unwrap_or_else(|| {
                let mut lane = Tree::new("AUTOCURVE");
                lane.set("target", &target);
                if !param.is_empty() {
                    lane.set("param", &param);
                }
                lanes.push(lane);
                lanes.len() - 1
            });
            items(&mut lanes[i], "PT", remove, change, add)
        }
        Op::PasteNotes { generator, pattern, text, at } => {
            let generator = find(list(song, "GENERATORS"), "GENERATOR", &generator)?;
            clipboard::paste_notes(find(list(generator, "PATTERNS"), "PATTERN", &pattern)?, &text, at)
        }
        Op::PasteClips { text, at, row, id } => {
            list(song, "PLAYLIST");
            clipboard::paste_clips(song, &text, at, row.as_deref(), &id)
        }
        Op::Tempo { at, bpm } => {
            if !bpm.is_finite() {
                return Err("no tempo".into());
            }
            let bpm = bpm.clamp(MIN_BPM, MAX_BPM);
            let changes = song.child_mut("TEMPOS").map(|t| &mut t.children[..]).unwrap_or_default();
            let now = changes.iter_mut().filter(|t| t.name == "TEMPO" && t.number("start", 0.0) <= at).max_by(|a, b| a.number("start", 0.0).total_cmp(&b.number("start", 0.0)));
            match now {
                Some(change) => change.set("bpm", bpm),
                None => song.set("tempo", bpm),
            }
            Ok(())
        }
        Op::TempoAt { at, bpm } => {
            let at = at.max(0.0);
            let bpm = bpm.map(|b| b.clamp(MIN_BPM, MAX_BPM)).filter(|b| b.is_finite());
            // The one the song opens with is its own, not a change.
            if at < SAME_BEAT && change_at(song, "TEMPOS", at).is_none() {
                if let Some(bpm) = bpm {
                    song.set("tempo", bpm);
                }
                return Ok(());
            }
            set_change(song, "TEMPOS", "TEMPO", at, bpm.map(|bpm| move |t: &mut Tree| t.set("bpm", bpm)));
            Ok(())
        }
        Op::SignatureAt { at, signature } => {
            let signature = signature.map(|(n, d)| (n.clamp(1, 99), d.clamp(1, 64)));
            set_change(
                song,
                "TIMESIGS",
                "TIMESIG",
                at.max(0.0),
                signature.map(|(numerator, denominator)| {
                    move |t: &mut Tree| {
                        t.set("numerator", numerator);
                        t.set("denominator", denominator);
                    }
                }),
            );
            Ok(())
        }
        Op::MoveChange { signature, from, to } => {
            let changes = if signature { "TIMESIGS" } else { "TEMPOS" };
            let to = to.max(0.0);
            let it = change_at(song, changes, from).ok_or("no change there")?;
            // One a beat, as the app keeps it: onto another it does not go.
            if change_at(song, changes, to).is_none_or(|other| other == it) {
                list(song, changes).children[it].set("start", to);
            }
            Ok(())
        }
        Op::Pitch { generator, pattern, path, reset } => {
            let bpm = song_bpm(song);
            let generator = find(list(song, "GENERATORS"), "GENERATOR", &generator)?;
            let own = Own::of(generator).ok_or("no singer")?;
            let tree = find(list(generator, "PATTERNS"), "PATTERN", &pattern)?;
            let pattern = Pattern::of(tree);
            let curve = Sung::new(&pattern, &own, bpm).stroke(&path, reset);
            tree.children.retain(|c| c.name != "CTRL" || c.text("kind") != "pitch");
            ust::draw(tree, "pitch", pattern.length, &curve);
            Ok(())
        }
        Op::Curve { generator, pattern, kind, path, erase } => {
            let (kind, low, high) = CONTROLLERS.into_iter().find(|c| c.0 == kind).ok_or("no such controller")?;
            let tree = find(list(find(list(song, "GENERATORS"), "GENERATOR", &generator)?, "PATTERNS"), "PATTERN", &pattern)?;
            let pattern = Pattern::of(tree);
            let curve = stroke(pattern.curve(kind).clone(), (low, high), pattern.length, &path, erase);
            tree.children.retain(|c| c.name != "CTRL" || c.text("kind") != kind);
            ust::draw(tree, kind, pattern.length, &curve);
            Ok(())
        }
        Op::Sounds { generator, remove, change, add } => {
            let generator = find(list(song, "GENERATORS"), "GENERATOR", &generator)?;
            items(list(generator, "SOUNDS"), "SOUND", remove, change, add)
        }
        Op::Break { generator, seconds, cut } => {
            let bar = Tempo::of(song).bars(1.0, 1).first().map_or(4.0, |b| b.1);
            breaks::edit(find(list(song, "GENERATORS"), "GENERATOR", &generator)?, seconds, bar, cut)
        }
        Op::Tempos { tempos, signatures } => {
            let before = Tempo::of(song);
            let (first, changes) = tempos.split_first().ok_or("no tempo")?;
            song.set("tempo", first.1);
            song.children.retain(|c| c.name != "TEMPOS" && c.name != "TIMESIGS");
            if !changes.is_empty() {
                list(song, "TEMPOS").children = changes
                    .iter()
                    .map(|(start, bpm)| {
                        let mut change = Tree::new("TEMPO");
                        change.set("start", start);
                        change.set("bpm", bpm);
                        change
                    })
                    .collect();
            }
            // Only where it changes: a file may restate the one it is in.
            let mut now = (4, 4);
            for (start, numerator, denominator) in signatures {
                if (numerator, denominator) != now {
                    now = (numerator, denominator);
                    let mut change = Tree::new("TIMESIG");
                    change.set("start", start);
                    change.set("numerator", numerator);
                    change.set("denominator", denominator);
                    list(song, "TIMESIGS").children.push(change);
                }
            }
            let after = Tempo::of(song);
            for clip in list(song, "PLAYLIST").children.iter_mut().filter(|c| c.name == "AUDIOCLIP") {
                let start = clip.number("start", 0.0);
                if start > 0.0 {
                    clip.set("start", after.to_beats(before.to_seconds(start)));
                }
            }
            Ok(())
        }
        Op::Ust { generator, id, name, from } => {
            let (ust, bank) = from.read()?;
            let bpm = song_bpm(song);
            let bar = Tempo::of(song).bars(1.0, 1).first().map_or(4.0, |b| b.1);
            let row = find(list(song, "GENERATORS"), "GENERATOR", &generator)?;
            let color = row.text("voiceColour").to_string();
            let patterns = list(row, "PATTERNS");
            if id.is_empty() || find(patterns, "PATTERN", &id).is_ok() {
                return Err("a pattern needs an id of its own".into());
            }
            let mut pattern = Tree::new("PATTERN");
            pattern.set("id", id);
            pattern.set("name", name);
            pattern.set("lengthBeats", bar);
            let timing = bank.as_ref().map(|b| |lyric: &str, before: &str, pitch: i32| b.oto_timing(lyric, before, pitch, &color));
            ust.write(&mut pattern, bpm, bar, timing.as_ref().map(|t| t as ust::OtoTiming));
            patterns.children.push(pattern);
            Ok(())
        }
        Op::UstTiming { generator, id, from } => {
            let (ust, bank) = from.read()?;
            let bank = bank.ok_or("no voicebank")?;
            let row = find(list(song, "GENERATORS"), "GENERATOR", &generator)?;
            let color = row.text("voiceColour").to_string();
            let pattern = find(list(row, "PATTERNS"), "PATTERN", &id)?;
            ust.time(pattern, &|lyric, before, pitch| bank.oto_timing(lyric, before, pitch, &color));
            Ok(())
        }
        Op::AddGenerator { id, name, kind, at } => {
            let known = GeneratorType::of(&kind).ok_or_else(|| format!("no generator {kind}"))?;
            // The song's first picture says which way up it is; a song that
            // has one and says nothing is wide (Song::addGenerator).
            let is_first = known.family() == "visual" && song.get("videoShape").is_none() && !song.list("GENERATORS", "GENERATOR").any(video::is_visual);
            if is_first {
                song.set("videoShape", "portrait");
            }
            let generators = list(song, "GENERATORS");
            if id.is_empty() || find(generators, "GENERATOR", &id).is_ok() {
                return Err("a row needs an id of its own".into());
            }
            let mut generator = Tree::new("GENERATOR");
            generator.set("id", id);
            generator.set("name", name);
            generator.set("type", kind);
            // An audio row plays off the playlist: no patterns.
            if known.family() != "audio" {
                generator.children.push(Tree::new("PATTERNS"));
            }
            let at = at.unwrap_or(usize::MAX).min(generators.children.len());
            generators.children.insert(at, generator);
            Ok(())
        }
        Op::QuickVideo { set } => video::put(song, set),
        Op::RemoveGenerator { id } => {
            find(list(song, "GENERATORS"), "GENERATOR", &id)?;
            list(song, "GENERATORS").children.retain(|g| g.text("id") != id);
            list(song, "PLAYLIST").children.retain(|c| c.text("generatorId") != id);
            stop_hearing(song, &id);
            Ok(())
        }
        Op::ReplaceInstrument { id, kind } => {
            let bpm = song_bpm(song);
            rows::replace_instrument(find(list(song, "GENERATORS"), "GENERATOR", &id)?, &kind, bpm)
        }
        Op::DuplicateGenerator { id, copy } => rows::duplicate(song, &id, &copy),
        Op::Pattern { generator, id, set } => {
            let generator = find(list(song, "GENERATORS"), "GENERATOR", &generator)?;
            write(find(list(generator, "PATTERNS"), "PATTERN", &id)?, &set)
        }
        Op::AddPattern { generator, id, from, set } => {
            let patterns = list(find(list(song, "GENERATORS"), "GENERATOR", &generator)?, "PATTERNS");
            if id.is_empty() || find(patterns, "PATTERN", &id).is_ok() {
                return Err("a pattern needs an id of its own".into());
            }
            let mut pattern = match from {
                Some(from) => find(patterns, "PATTERN", &from)?.clone(),
                None => Tree::new("PATTERN"),
            };
            pattern.set("id", id);
            write(&mut pattern, &set)?;
            patterns.children.push(pattern);
            Ok(())
        }
        Op::RemovePattern { generator, id } => {
            let patterns = list(find(list(song, "GENERATORS"), "GENERATOR", &generator)?, "PATTERNS");
            find(patterns, "PATTERN", &id)?;
            if patterns.children.iter().filter(|p| p.name == "PATTERN").count() < 2 {
                return Err("a row keeps its last pattern".into());
            }
            patterns.children.retain(|p| p.text("id") != id);
            list(song, "PLAYLIST").children.retain(|c| c.text("generatorId") != generator || c.text("patternId") != id);
            Ok(())
        }
        Op::MovePattern { generator, id, at } => {
            let patterns = &mut list(find(list(song, "GENERATORS"), "GENERATOR", &generator)?, "PATTERNS").children;
            let from = patterns.iter().position(|p| p.name == "PATTERN" && p.text("id") == id).ok_or_else(|| format!("no pattern {id}"))?;
            let moved = patterns.remove(from);
            patterns.insert(at.min(patterns.len()), moved);
            Ok(())
        }
        Op::Strip { of, set } => write(of.of(song)?, &set),
        Op::Send { generator, to, db } => {
            find(list(song, "RETURNS"), "RETURN", &to)?;
            let sends = list(find(list(song, "GENERATORS"), "GENERATOR", &generator)?, "SENDS");
            let at = sends.children.iter().position(|s| s.text("returnId") == to);
            match (at, db) {
                (Some(i), Some(db)) => sends.children[i].set("gainDb", db),
                (Some(i), None) => drop(sends.children.remove(i)),
                (None, Some(db)) => {
                    let mut send = Tree::new("SEND");
                    send.set("returnId", to);
                    send.set("gainDb", db);
                    sends.children.push(send);
                }
                (None, None) => {}
            }
            Ok(())
        }
        Op::AddBus { of, name } => {
            let Some((list_name, item, id)) = of.list_and_item().filter(|_| !matches!(of, Strip::Generator(_))) else {
                return Err("not a bus".into());
            };
            let busses = list(song, list_name);
            if id.is_empty() || find(busses, item, id).is_ok() {
                return Err("a bus needs an id of its own".into());
            }
            let mut bus = Tree::new(item);
            bus.set("id", id);
            bus.set("name", name);
            if matches!(of, Strip::Return(_)) {
                // The lowest number free: older versions' sends find it by that.
                let free = (1..).find(|n| busses.children.iter().all(|b| b.int("busNumber", 0) != *n));
                bus.set("busNumber", free.unwrap_or(1));
            }
            busses.children.push(bus);
            Ok(())
        }
        Op::RemoveBus { of } => {
            let Some((list_name, item, id)) = of.list_and_item().filter(|_| !matches!(of, Strip::Generator(_))) else {
                return Err("not a bus".into());
            };
            find(list(song, list_name), item, id)?;
            list(song, list_name).children.retain(|b| b.text("id") != id);
            for generator in &mut list(song, "GENERATORS").children {
                if generator.text("groupId") == id {
                    generator.remove("groupId");
                }
                for sends in generator.children.iter_mut().filter(|c| c.name == "SENDS") {
                    sends.children.retain(|s| s.text("returnId") != id);
                }
            }
            Ok(())
        }
        Op::AddEffect { of, id, kind } => {
            let effects = list(of.of(song)?, "EFFECTS");
            let known = EffectType::of(&kind).ok_or_else(|| format!("no effect {kind}"))?;
            if id.is_empty() || find(effects, "EFFECT", &id).is_ok() {
                return Err("an effect needs an id of its own".into());
            }
            let mut effect = Tree::new("EFFECT");
            effect.set("id", id);
            effect.set("type", kind);
            effect.children.push(known.new_state());
            effects.children.push(effect);
            Ok(())
        }
        Op::RemoveEffect { of, id } => {
            let owner = of.of(song)?;
            find(list(owner, "EFFECTS"), "EFFECT", &id)?;
            list(owner, "EFFECTS").children.retain(|e| e.text("id") != id);
            // What moves its knobs goes with it (EffectChain::removeEffect).
            for held in &mut owner.children {
                match held.name.as_str() {
                    "AUTOMATION" => held.children.retain(|lane| lane.text("target") != id),
                    "MODIFIERS" => held.children.iter_mut().for_each(|m| m.children.retain(|a| a.name != "ASSIGN" || a.text("target") != id)),
                    _ => {}
                }
            }
            Ok(())
        }
        Op::MoveEffect { of, id, to } => {
            let effects = &mut list(of.of(song)?, "EFFECTS").children;
            let from = effects.iter().position(|e| e.text("id") == id).ok_or_else(|| format!("no effect {id}"))?;
            let effect = effects.remove(from);
            effects.insert(to.min(effects.len()), effect);
            Ok(())
        }
        Op::Effect { of, id, set } => write(find(list(of.of(song)?, "EFFECTS"), "EFFECT", &id)?, &set),
        Op::Knobs { of, effect: Some(id), set } => {
            let effect = find(list(of.of(song)?, "EFFECTS"), "EFFECT", &id)?;
            let kind = EffectType::of(effect.text("type")).ok_or("a plugin's knobs are its own")?;
            if effect.child("PLUGIN").is_none() {
                effect.children.push(kind.new_state());
            }
            write(list(effect, "PLUGIN"), &set)
        }
        Op::Knobs { of, effect: None, set } => {
            let generator = of.of(song)?;
            let kind = GeneratorType::of(generator.text("type")).filter(|k| k.keeps_state()).ok_or("no knobs")?;
            let plugin = kind.plugin().ok_or("no knobs")?;
            if instrument_state(generator, plugin).is_none() {
                let mut holder = Tree::new("INSTRUMENT");
                holder.children.push(kind.new_state());
                generator.children.push(holder);
            }
            // The last there is, as instrument_state reads it.
            let holders = generator.children.iter_mut().rev().filter(|c| c.name == "INSTRUMENT");
            let state = holders.flat_map(|h| &mut h.children).find(|p| p.name == "PLUGIN" && p.text("type") == plugin);
            write(state.ok_or("no knobs")?, &set)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SONG: &str = r#"<SONG name="A" tempo="120"><GENERATORS><GENERATOR id="g" type="plugin" kept="yes"><PLUGIN state="abc"/><PATTERNS><PATTERN id="p" lengthBeats="4">
        <NOTE start="0" length="1" pitch="60" velocity="100" tech="slide"/><CTRL kind="bend" beat="0" value="1"/><NOTE start="1" length="1" pitch="62" velocity="100"/>
        </PATTERN></PATTERNS></GENERATOR></GENERATORS><PLAYLIST><CLIP id="c" generatorId="g" patternId="p" start="0"/></PLAYLIST></SONG>"#;

    fn notes(d: &Document) -> Vec<(f64, i32)> {
        let g = d.tree().list("GENERATORS", "GENERATOR").next().unwrap();
        let p = g.list("PATTERNS", "PATTERN").next().unwrap();
        p.all("NOTE").map(|n| (n.number("start", 0.0), n.int("pitch", 0))).collect()
    }

    #[test]
    fn a_gesture_is_one_step_said_from_its_start() {
        let mut d = Document::open(SONG).unwrap();
        for start in ["0.5", "1.5", "2"] {
            d.edit(&format!(r#"[{{"op":"notes","generator":"g","pattern":"p","change":[[0,{{"start":{start}}}]]}}]"#), "drag").unwrap();
        }
        d.end();
        assert_eq!(notes(&d), [(2.0, 60), (1.0, 62)]);
        assert_eq!(d.status(), 0b101);
        assert!(d.undo() && !d.undo());
        assert_eq!(notes(&d), [(0.0, 60), (1.0, 62)]);
        assert_eq!(d.status(), 0b010);
        assert!(d.redo());
        assert_eq!(notes(&d)[0].0, 2.0);
    }

    #[test]
    fn a_gesture_given_up_or_back_where_it_began_leaves_nothing() {
        let mut d = Document::open(SONG).unwrap();
        let to = |start: f64| format!(r#"[{{"op":"clips","change":[["c",{{"start":{start}}}]]}}]"#);
        d.edit(&to(8.0), "a").unwrap();
        d.cancel();
        assert_eq!(d.status(), 0);
        d.edit(&to(8.0), "b").unwrap();
        d.edit("[]", "b").unwrap();
        d.end();
        assert_eq!(d.status(), 0);
    }

    #[test]
    fn notes_are_taken_by_where_they_were_and_the_rest_of_them_stays() {
        let mut d = Document::open(SONG).unwrap();
        d.edit(r#"[{"op":"notes","generator":"g","pattern":"p","remove":[1],"change":[[0,{"pitch":300}]],"add":[{"start":3,"length":1,"pitch":70,"velocity":90}]}]"#, "").unwrap();
        assert_eq!(notes(&d), [(0.0, 127), (3.0, 70)]);
        let xml = d.tree().to_xml();
        assert!(xml.contains(r#"tech="slide""#) && xml.contains("<CTRL") && xml.contains(r#"state="abc""#) && xml.contains(r#"kept="yes""#), "{xml}");
    }

    #[test]
    fn what_is_placed_on_a_visual_row_is_seen_and_the_first_such_row_says_which_way_up() {
        let mut d = Document::open(SONG).unwrap();
        let clips = |d: &Document| d.tree().child("PLAYLIST").unwrap().children.iter().map(|c| c.name.clone()).collect::<Vec<_>>();
        d.edit(
            r#"[{"op":"addGenerator","id":"t","name":"Text 1","kind":"visual-text","at":0},{"op":"clips","add":[{"id":"x","generatorId":"t","start":0,"length":4,"visualText":"a"}]},
            {"op":"addGenerator","id":"v","name":"Video","kind":"visual-sampler"},{"op":"clips","add":[{"id":"y","generatorId":"v","relPath":"Media/a.png","start":0,"length":4}]}]"#,
            "",
        )
        .unwrap();
        assert_eq!(clips(&d), ["CLIP", "VISUALCLIP", "VISUALCLIP"]);
        assert_eq!(d.tree().list("GENERATORS", "GENERATOR").map(|g| g.text("id")).collect::<Vec<_>>(), ["t", "g", "v"]);
        assert_eq!(d.tree().text("videoShape"), "portrait");
        assert!(d.undo() && d.tree().get("videoShape").is_none());
        // One that has a picture already and says nothing stays wide.
        let mut d = Document::open(&SONG.replace("</GENERATORS>", r#"<GENERATOR id="v" type="visual-sampler"/></GENERATORS>"#)).unwrap();
        d.edit(r#"[{"op":"addGenerator","id":"t","name":"Text","kind":"visual-text"}]"#, "").unwrap();
        assert!(!video::is_portrait(d.tree()));
    }

    #[test]
    fn an_edit_that_cannot_be_made_changes_nothing() {
        let mut d = Document::open(SONG).unwrap();
        for ops in [
            r#"[{"op":"song","set":{"name":"B"}},{"op":"clips","remove":["x"]}]"#,
            r#"[{"op":"clips","add":[{"id":"c"}]}]"#,
            r#"[{"op":"notes","generator":"g","pattern":"p","remove":[2]}]"#,
            r#"[{"op":"what"}]"#,
        ] {
            assert!(d.edit(ops, "").is_err(), "{ops}");
        }
        assert_eq!((d.status(), d.tree().text("name")), (0, "A"));
    }

    #[test]
    fn the_tempo_in_force_is_the_one_set() {
        let mut d = Document::open(r#"<SONG name="" tempo="120"><TEMPOS><TEMPO start="8" bpm="90"/><TEMPO start="16" bpm="60"/></TEMPOS><GENERATORS/><PLAYLIST/></SONG>"#).unwrap();
        d.edit(r#"[{"op":"tempo","at":4,"bpm":100},{"op":"tempo","at":8,"bpm":5000}]"#, "").unwrap();
        assert_eq!((song_bpm(d.tree()), crate::tempo::tempo_changes(d.tree())), (100.0, vec![(8.0, 999.0), (16.0, 60.0)]));
    }

    #[test]
    fn a_copied_pattern_is_the_same_under_another_id() {
        let mut d = Document::open(SONG).unwrap();
        d.edit(r#"[{"op":"addPattern","generator":"g","id":"q","from":"p","set":{"name":"Two"}},{"op":"clips","change":[["c",{"patternId":"q"}]]}]"#, "").unwrap();
        let g = d.tree().list("GENERATORS", "GENERATOR").next().unwrap();
        let p: Vec<_> = g.list("PATTERNS", "PATTERN").collect();
        assert_eq!((p[1].text("id"), p[1].text("name"), &p[1].children), ("q", "Two", &p[0].children));
    }

    #[test]
    fn a_pattern_goes_with_its_clips_and_the_last_one_stays() {
        let mut d = Document::open(SONG).unwrap();
        assert!(d.edit(r#"[{"op":"removePattern","generator":"g","id":"p"}]"#, "").is_err());
        d.edit(r#"[{"op":"addPattern","generator":"g","id":"q","from":"p","set":{"name":"Two"}},{"op":"clips","add":[{"id":"d","generatorId":"g","patternId":"q","start":8}]}]"#, "").unwrap();
        let ids = |d: &Document| {
            let g = d.tree().list("GENERATORS", "GENERATOR").next().unwrap();
            let patterns: Vec<_> = g.list("PATTERNS", "PATTERN").map(|p| p.text("id").to_string()).collect();
            let clips: Vec<_> = d.tree().list("PLAYLIST", "CLIP").map(|c| c.text("id").to_string()).collect();
            (patterns, clips)
        };
        let before = ids(&d);
        assert!(before.1.contains(&"d".to_string()));
        d.edit(r#"[{"op":"removePattern","generator":"g","id":"q"}]"#, "").unwrap();
        assert_eq!(ids(&d).0, ["p"]);
        assert!(!ids(&d).1.contains(&"d".to_string()) && ids(&d).1.contains(&"c".to_string()));
        d.undo();
        assert_eq!(ids(&d), before);
    }

    #[test]
    fn a_pattern_moves_among_its_rows_and_nothing_else_does() {
        let mut d = Document::open(SONG).unwrap();
        d.edit(r#"[{"op":"addPattern","generator":"g","id":"q","from":"p","set":{"name":"Two"}},{"op":"addPattern","generator":"g","id":"r","set":{"name":"Three"}}]"#, "").unwrap();
        let ids = |d: &Document| d.tree().list("GENERATORS", "GENERATOR").next().unwrap().list("PATTERNS", "PATTERN").map(|p| p.text("id").to_string()).collect::<Vec<_>>();
        let clips = |d: &Document| d.tree().list("PLAYLIST", "CLIP").map(|c| (c.text("id").to_string(), c.text("patternId").to_string())).collect::<Vec<_>>();
        let before = clips(&d);
        d.edit(r#"[{"op":"movePattern","generator":"g","id":"p","at":2}]"#, "").unwrap();
        assert_eq!((ids(&d), clips(&d)), (vec!["q".into(), "r".into(), "p".into()], before));
        d.undo();
        assert_eq!(ids(&d), ["p", "q", "r"]);
        d.edit(r#"[{"op":"movePattern","generator":"g","id":"r","at":0}]"#, "").unwrap();
        assert_eq!(ids(&d), ["r", "p", "q"]);
        assert!(d.edit(r#"[{"op":"movePattern","generator":"g","id":"none","at":0}]"#, "").is_err());
    }

    #[test]
    fn a_strip_and_its_chain() {
        let mut d = Document::open(&SONG.replace(r#"type="plugin""#, r#"type="internal-synth""#)).unwrap();
        d.edit(
            r#"[{"op":"addBus","of":{"group":"b"},"name":"Group 1"},{"op":"addBus","of":{"return":"r"},"name":"Return 1"},
            {"op":"strip","of":{"generator":"g"},"set":{"volumeDb":-3.5,"groupId":"b"}},{"op":"send","generator":"g","to":"r","db":-9},
            {"op":"addEffect","of":{"return":"r"},"id":"v","kind":"reverb"},{"op":"addEffect","of":{"generator":"g"},"id":"c","kind":"compressor"},
            {"op":"addEffect","of":"master","id":"l","kind":"carveLimiter"},{"op":"addEffect","of":{"generator":"g"},"id":"e","kind":"4bandEq"},
            {"op":"moveEffect","of":{"generator":"g"},"id":"e","to":0},{"op":"effect","of":{"generator":"g"},"id":"e","set":{"enabled":false}},
            {"op":"knobs","of":{"generator":"g"},"set":{"filterFreq":90}},{"op":"knobs","of":{"return":"r"},"effect":"v","set":{"roomSize":0.25}}]"#,
            "",
        )
        .unwrap();
        d.end();
        let view: Value = serde_json::from_str(&crate::describe(d.tree()).unwrap()).unwrap();
        let row = &view["rows"][0];
        assert_eq!((&row["volumeDb"], &row["group"], &row["sends"]), (&serde_json::json!(-3.5), &"b".into(), &serde_json::json!({ "r": -9.0 })));
        assert_eq!((&row["effects"][0]["id"], &row["effects"][0]["enabled"], &row["effects"][1]["id"]), (&"e".into(), &false.into(), &"c".into()));
        assert_eq!((&row["instrument"]["plugin"], &row["instrument"]["values"]["filterFreq"]), (&"carveSlate".into(), &"90".into()));
        assert_eq!((&view["returns"][0]["effects"][0]["values"]["roomSize"], &view["master"]["effects"][0]["plugin"]), (&"0.25".into(), &"carveLimiter".into()));

        d.edit(r#"[{"op":"removeBus","of":{"group":"b"}},{"op":"removeBus","of":{"return":"r"}},{"op":"removeEffect","of":{"generator":"g"},"id":"c"}]"#, "").unwrap();
        let g = d.tree().list("GENERATORS", "GENERATOR").next().unwrap();
        assert_eq!((g.get("groupId"), g.list("SENDS", "SEND").count(), g.list("EFFECTS", "EFFECT").count()), (None, 0, 1));
        assert!(d.undo() && d.undo() && !d.undo());
        assert_eq!(d.status() & 4, 0);
    }

    #[test]
    fn what_is_saved_opens_as_the_same_song() {
        for xml in [SONG, include_str!("../tests/everything.carve")] {
            let d = Document::open(xml).unwrap();
            assert_eq!(Document::open(&d.tree().to_xml()).unwrap().tree(), d.tree());
        }
        let mut odd = Tree::new("SONG");
        odd.set("name", "a\"b<c>&'d'\n\tあ 😀");
        assert_eq!(crate::tree::parse(&odd.to_xml()).unwrap(), odd);
    }
}
