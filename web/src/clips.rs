//! A generator's placements as MIDI: src/sync/ClipContent.cpp (a pattern
//! repeated, cut and transposed into its clip), TriggerContent.cpp (the
//! SysEx an electric bass and a modelled voice read beside their notes) and
//! CoreSong.cpp's midiClipOf (what is left of it at the clip's ends), step
//! for step: an instrument hears the order of the messages.

use carve_core::song::{Clip, MidiList};

use crate::singer::{Sing, Voice};
use crate::load::{NOTE_MIN_LENGTH, PATTERN_MIN_LENGTH};
use crate::tables::{Content, GeneratorType};
use crate::tempo::Tempo;
use crate::tree::Tree;

/// The generator a Ducker follows (Generator::gabberKickType).
pub const KICK: &str = "gabber-kick";

pub const EPSILON: f64 = 1.0e-9;
const MAX_REPEATS: usize = 512;
/// How finely a drawn curve is sent.
const CONTROLLER_STEP: f64 = 1.0 / 64.0;

/// juce::roundToInt: halves to the even.
fn round_to_int(v: f64) -> i32 {
    v.round_ties_even() as i32
}

#[derive(Clone, Debug)]
pub struct Note {
    pub start: f64,
    pub length: f64,
    pub pitch: i32,
    pub velocity: i32,
    pub lyric: String,
    technique: Technique,
    slide_length: f64,
    slide_out: f64,
    slice: Slice,
    pub sing: Sing,
    /// Note::getSingColour
    pub color: Option<String>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Technique {
    Automatic = 0,
    Pluck = 1,
    Hammer = 2,
    Slide = 3,
}

type Curve = Vec<(f64, f32)>;

/// A pattern as a clip plays it.
#[derive(Clone, Debug, Default)]
pub struct Pattern {
    pub length: f64,
    pub notes: Vec<Note>,
    bend: Curve,
    modulation: Curve,
    dynamics: Curve,
    /// Drawn over a UTAU singer's notes, in semitones.
    pub pitch: Curve,
}

/// The controllers a pattern has curves for: what a CTRL calls it, and its
/// range (Pattern::minValue and maxValue).
pub const CONTROLLERS: [(&str, f32, f32); 3] = [("bend", -1.0, 1.0), ("mod", 0.0, 1.0), ("dyn", -24.0, 12.0)];

/// A curve with a stroke of the pen along `path` in place of what was under it
/// (PianoRollComponent::drawControllerStroke), or with `erase` nothing there.
pub fn stroke(mut curve: Curve, (low, high): (f32, f32), length: f64, path: &[(f64, f64)], erase: bool) -> Curve {
    // The curve is drawn by hand: closer than this adds nothing.
    const SPACING: f64 = 1.0 / 32.0;
    let ends: Vec<_> = path.iter().map(|&(beat, value)| (beat.clamp(0.0, length), (value as f32).clamp(low, high))).collect();
    let single = [ends.clone(), ends.clone()].concat();
    for pair in if ends.len() == 1 { &single } else { &ends }.windows(2) {
        let (from, to) = if pair[0].0 <= pair[1].0 { (pair[0], pair[1]) } else { (pair[1], pair[0]) };
        let at = curve.partition_point(|p| p.0 < from.0);
        let past = curve.partition_point(|p| p.0 <= to.0);
        let mut drawn = Vec::new();
        if !erase {
            let span = to.0 - from.0;
            let value = |beat: f64| if span > 0.0 { from.1 + (to.1 - from.1) * ((beat - from.0) / span) as f32 } else { to.1 };
            drawn.push((from.0, value(from.0)));
            let first = (from.0 / SPACING + 1.0).floor();
            drawn.extend((0..).map(|i| (first + f64::from(i)) * SPACING).take_while(|b| *b < to.0 - 1.0e-9).map(|b| (b, value(b))));
            if span > 0.0 {
                drawn.push(to);
            }
        }
        curve.splice(at..past, drawn);
    }
    curve
}

impl Pattern {
    pub fn curve(&self, kind: &str) -> &Curve {
        match kind {
            "bend" => &self.bend,
            "mod" => &self.modulation,
            _ => &self.dynamics,
        }
    }

    pub fn of(tree: &Tree) -> Pattern {
        let notes = tree.all("NOTE").map(|n| Note {
            start: n.number("start", 0.0),
            length: n.number("length", 0.0),
            pitch: n.int("pitch", 0),
            velocity: n.int("velocity", 0),
            lyric: n.text("lyric").to_string(),
            technique: match n.text("tech") {
                "pluck" => Technique::Pluck,
                "hammer" => Technique::Hammer,
                "slide" => Technique::Slide,
                _ => Technique::Automatic,
            },
            slide_length: n.number("slideLen", 0.25).clamp(0.125, 2.0),
            slide_out: n.number("slideOut", 0.0).clamp(-2.0, 2.0),
            slice: Slice::of(n),
            sing: Sing::of(n),
            color: n.get("singColour").map(str::to_string),
        });
        let curve = |kind: &str, lo: f32, hi: f32| {
            let mut points: Curve = tree
                .all("CTRL")
                .filter(|c| c.text("kind") == kind)
                .map(|c| (c.number("beat", 0.0), (c.number("value", 0.0) as f32).clamp(lo, hi)))
                .collect();
            points.sort_by(|a, b| a.0.total_cmp(&b.0));
            points
        };
        Pattern {
            length: tree.number("lengthBeats", 0.0),
            notes: notes.collect(),
            bend: curve("bend", -1.0, 1.0),
            modulation: curve("mod", 0.0, 1.0),
            dynamics: curve("dyn", -24.0, 12.0),
            pitch: curve("pitch", -12.0, 12.0),
        }
    }

    /// What is left of it past `offset` beats (patternsplit::withoutHead).
    pub fn without_head(&self, offset: f64) -> Pattern {
        const BEAT_EPSILON: f64 = 1.0e-6;
        if self.length - offset <= BEAT_EPSILON {
            return Pattern { length: PATTERN_MIN_LENGTH, ..Pattern::default() };
        }
        let mut sorted = self.notes.clone();
        sorted.sort_by(|a, b| a.start.total_cmp(&b.start));
        let mut notes = Vec::new();
        for n in sorted {
            let end = n.start + n.length;
            if n.start >= self.length - BEAT_EPSILON {
                break;
            }
            let start = n.start.max(offset) - offset;
            let crosses = n.start < offset - BEAT_EPSILON;
            if end <= offset + BEAT_EPSILON || (crosses && end - offset - start < 1.0 / 64.0) {
                continue;
            }
            notes.push(Note { start, length: (end - offset - start).max(NOTE_MIN_LENGTH), ..n });
        }
        let length = self.length - offset;
        let cut = |points: &Curve| -> Curve {
            let Some(first) = points.first() else { return Vec::new() };
            let mut out = Vec::new();
            if !points.iter().any(|p| (p.0 - offset).abs() <= BEAT_EPSILON) && offset >= first.0 - BEAT_EPSILON {
                out.push((0.0, value_on(points, offset)));
            }
            out.extend(points.iter().filter(|p| p.0 >= offset - BEAT_EPSILON && p.0 <= self.length + BEAT_EPSILON).map(|p| ((p.0 - offset).clamp(0.0, length), p.1)));
            if out.iter().all(|p| p.1.abs() < 1.0e-4) { Vec::new() } else { out }
        };
        Pattern { length: length.max(PATTERN_MIN_LENGTH), notes, bend: cut(&self.bend), modulation: cut(&self.modulation), dynamics: cut(&self.dynamics), pitch: cut(&self.pitch) }
    }
}

/// A curve at a beat (Pattern::valueOn): at rest before its first point, a
/// line between two, held after the last.
pub fn value_on(points: &[(f64, f32)], beat: f64) -> f32 {
    let after = points.partition_point(|p| p.0 <= beat);
    let Some(before) = after.checked_sub(1).map(|i| points[i]) else { return 0.0 };
    let Some(next) = points.get(after) else { return before.1 };
    let span = next.0 - before.0;
    if span <= 0.0 {
        return next.1;
    }
    before.1 + (next.1 - before.1) * ((beat - before.0) / span) as f32
}

#[derive(Clone, Copy, Debug)]
struct Wanted {
    pitch: i32,
    start: f64,
    length: f64,
    velocity: i32,
}

/// A placement's content, in beats from its start.
struct Compiled {
    start: f64,
    length: f64,
    notes: Vec<Wanted>,
    /// (beat, controller or WHEEL, 14-bit value)
    controllers: Vec<(f64, i32, i32)>,
    /// (beat, SysEx payload)
    triggers: Vec<(f64, Vec<u8>)>,
}

/// tracktion's number for the pitch wheel among its controllers.
const WHEEL: i32 = 0x1005;
const EXPRESSION: i32 = 11;
const MOD_WHEEL: i32 = 1;

/// One part a singer is to plan: which placement and repeat, and its notes
/// with their times in the song.
pub struct Part<'a> {
    pub clip: &'a str,
    pub repeat: usize,
    pub notes: Vec<PartNote>,
    /// The pitch drawn over them: (seconds, semitones from the singer's own).
    pub drawn: Vec<(f64, f64)>,
}

pub struct PartNote {
    pub start: f64,
    pub length: f64,
    pub pitch: i32,
    pub velocity: i32,
    pub lyric: String,
}

/// A note planned: what its trigger names, and how far ahead of the note the
/// singer starts to move.
#[derive(Clone, Copy)]
pub struct Prepared {
    pub id: i32,
    pub lead: f64,
}

/// Who sings a generator's lyrics.
pub enum Singer<'a, 'b> {
    None,
    /// Plans a part for a modelled voice; one entry a note, None for a silent
    /// one.
    Modelled(&'a mut dyn FnMut(Part) -> Vec<Option<Prepared>>),
    Voicebank(&'a mut Voice<'b>),
}

/// Where a placement is and what of its pattern it plays.
pub struct Placement<'a> {
    pub id: &'a str,
    pub start: f64,
    pub length: f64,
    /// One repeat.
    pub played: f64,
    pub offset: f64,
    pub transpose: i32,
}

impl<'a> Placement<'a> {
    pub fn of(clip: &'a Tree, pattern_length: f64) -> Placement<'a> {
        let offset = clip.number("offset", 0.0).max(0.0);
        let played = if offset > 0.0 { (pattern_length - offset).max(PATTERN_MIN_LENGTH) } else { pattern_length };
        let own = clip.number("length", 0.0);
        Placement {
            id: clip.text("id"),
            start: clip.number("start", 0.0),
            length: if own > 0.0 { own } else { played },
            played,
            offset,
            transpose: clip.int("transpose", 0),
        }
    }
}

fn compile(song: &Tree, generator: &Tree, kind: GeneratorType, tempo: &Tempo, mut singer: Singer) -> Vec<Compiled> {
    let id = generator.text("id");
    let mut out = Vec::new();
    for clip in song.list("PLAYLIST", "CLIP").filter(|c| c.text("generatorId") == id) {
        let Some(tree) = generator.list("PATTERNS", "PATTERN").find(|p| p.text("id") == clip.text("patternId")) else { continue };
        let mut pattern = Pattern::of(tree);
        let place = Placement::of(clip, pattern.length);
        if place.played <= 0.0 || place.length <= 0.0 || place.id.is_empty() {
            continue;
        }
        if place.offset > 0.0 {
            pattern = pattern.without_head(place.offset);
        }
        let mut c = Compiled { start: place.start, length: place.length, notes: Vec::new(), controllers: Vec::new(), triggers: Vec::new() };
        match kind.content() {
            Content::Notes => c.notes = plain_notes(&pattern, &place),
            Content::Bass => bass_content(&pattern, &place, tempo, &mut c),
            Content::Modelled | Content::Voicebank => match &mut singer {
                Singer::Modelled(plan) => c.triggers = sung_triggers(&pattern, &place, tempo, *plan),
                Singer::Voicebank(voice) => c.triggers = voice.triggers(&pattern, &place, tempo),
                Singer::None => {}
            },
            Content::Break => break_content(&pattern, &place, tempo, &mut c),
        }
        controllers(&pattern, &place, kind, &mut c.controllers);
        out.push(c);
    }
    out
}

/// Each repeat's start, as far as the clip goes.
pub fn repeats(place: &Placement) -> impl Iterator<Item = (usize, f64)> {
    let (played, length) = (place.played, place.length);
    (0..MAX_REPEATS).map(move |r| (r, r as f64 * played)).take_while(move |(_, at)| *at < length - EPSILON)
}

fn plain_notes(pattern: &Pattern, place: &Placement) -> Vec<Wanted> {
    let mut out = Vec::new();
    for (_, offset) in repeats(place) {
        for n in &pattern.notes {
            let start = offset + n.start;
            if start < place.length - EPSILON {
                out.push(Wanted {
                    pitch: (n.pitch + place.transpose).clamp(0, 127),
                    start,
                    length: n.length.min(place.length - start),
                    velocity: n.velocity,
                });
            }
        }
    }
    out
}

fn controllers(pattern: &Pattern, place: &Placement, kind: GeneratorType, out: &mut Vec<(f64, i32, i32)>) {
    let bend = |v: f32| (8192 + round_to_int(f64::from(v * 8191.0))).clamp(0, 16383);
    let wheel = |v: f32| round_to_int(f64::from(v * 16383.0)).clamp(0, 16383);
    let dynamics = |db: f32| {
        let step = if db <= 0.0 { 96.0 * (1.0 - db / -24.0) } else { 96.0 + 31.0 * db / 12.0 };
        round_to_int(f64::from(step)).clamp(0, 127) << 7
    };
    let lanes: [(bool, &Curve, i32, &dyn Fn(f32) -> i32); 3] = [
        (kind.pitch_bend(), &pattern.bend, WHEEL, &bend),
        (kind.mod_wheel(), &pattern.modulation, MOD_WHEEL, &wheel),
        (kind.sing_dynamics(), &pattern.dynamics, EXPRESSION, &dynamics),
    ];
    for (read, points, number, step) in lanes {
        if !read || points.is_empty() {
            continue;
        }
        let rest = step(0.0);
        let mut last = -1;
        let mut add = |beat: f64, value: f32| {
            let v = step(value);
            if v != last && beat < place.length - EPSILON {
                out.push((beat, number, v));
                last = v;
            }
        };
        for (_, offset) in repeats(place) {
            add(offset, value_on(points, 0.0));
            for (i, p) in points.iter().enumerate() {
                if p.0 >= place.played {
                    break;
                }
                if i > 0 {
                    let mut beat = points[i - 1].0 + CONTROLLER_STEP;
                    while beat < p.0 - EPSILON {
                        add(offset + beat, value_on(points, beat));
                        beat += CONTROLLER_STEP;
                    }
                }
                add(offset + p.0, p.1);
            }
        }
        if last != rest {
            out.push(((place.length - CONTROLLER_STEP / 4.0).max(0.0), number, rest));
        }
    }
}

/// Seven bits at a time, high first.
pub fn bits21(v: i32) -> [u8; 3] {
    [(v >> 14 & 0x7f) as u8, (v >> 7 & 0x7f) as u8, (v & 0x7f) as u8]
}

/// How a break slicer's note plays its slice.
#[derive(Clone, Copy, Debug, Default)]
struct Slice {
    /// Note::PlayMode's number; 0 is forward.
    mode: u8,
    /// Restarts a beat, 0 for none.
    retrigger: i32,
    /// Louder (1) or softer (-1) along the roll.
    dynamics: i32,
    step: i32,
    tune: i32,
    buzz: i32,
    ramped: bool,
}

impl Slice {
    const BUZZ: u8 = 6;

    fn of(n: &Tree) -> Slice {
        Slice {
            mode: match n.text("play") {
                "reverse" => 1,
                "stop" => 2,
                "fadein" => 4,
                "fadeout" => 5,
                "buzz" => Slice::BUZZ,
                _ => 0,
            },
            retrigger: Some(n.int("retrig", 0)).filter(|r| [2, 3, 4, 6, 8, 12, 16].contains(r)).unwrap_or(0),
            dynamics: match n.text("rollDyn") {
                "cresc" => 1,
                "decresc" => -1,
                _ => 0,
            },
            step: n.int("rollStep", 0).clamp(-12, 12),
            tune: n.int("tune", 0).clamp(-12, 12),
            buzz: n.int("buzz", 48).clamp(24, 96),
            ramped: n.flag("buzzRamp", false),
        }
    }

    /// Note::rollVelocity
    fn velocity(self, velocity: i32, index: usize, count: usize) -> i32 {
        if self.dynamics == 0 || count <= 1 {
            return velocity.clamp(1, 127);
        }
        let t = index as f64 / (count - 1) as f64;
        let t = if self.dynamics < 0 { 1.0 - t } else { t };
        round_to_int(f64::from(velocity) * (0.1 + (1.0 - 0.1) * t)).clamp(1, 127)
    }
}

/// wantedBreakContentFor: a roll written out as the notes it plays, and in
/// front of each that is not simply played, how.
fn break_content(pattern: &Pattern, place: &Placement, tempo: &Tempo, out: &mut Compiled) {
    const HEADER: [u8; 3] = [0x7d, 0x43, 0x42];
    const MAX_NOTES: usize = 20_000;
    let seconds = |beat: f64| tempo.to_seconds(place.start + beat);
    for (_, offset) in repeats(place) {
        for n in &pattern.notes {
            let from = offset + n.start;
            if from >= place.length - EPSILON {
                continue;
            }
            let end = (from + n.length).min(place.length);
            let pitch = (n.pitch + place.transpose).clamp(0, 127);
            let s = n.slice;
            let step = if s.retrigger > 0 { 1.0 / f64::from(s.retrigger) } else { end - from };
            let climb = if s.retrigger > 0 { s.step } else { 0 };
            let count = (((end - from) / step - EPSILON).ceil() as usize).max(1);
            let (mut start, mut index) = (from, 0);
            while start < end - EPSILON && out.notes.len() < MAX_NOTES {
                let length = step.min(end - start);
                out.notes.push(Wanted { pitch, start, length, velocity: s.velocity(n.velocity, index, count) });
                let tune = (s.tune + climb * index as i32).clamp(-36, 36);
                if s.mode != 0 || tune != 0 {
                    let ms = round_to_int((seconds(start + length) - seconds(start)) * 1000.0).clamp(1, (1 << 21) - 1);
                    let mut data = HEADER.to_vec();
                    data.extend([s.mode, pitch as u8]);
                    data.extend(bits21(ms));
                    data.push((64 + tune) as u8);
                    // What a buzz sounds, and where it comes from: a ramp
                    // starts at a roll of sixteenths, in tenths of a hertz.
                    if s.mode == Slice::BUZZ {
                        let sixteenth = seconds(start + 0.25) - seconds(start);
                        let target = 440.0 * 2f64.powf(f64::from(s.buzz - 69) / 12.0);
                        let hertz = if s.ramped && sixteenth > 0.0 { 1.0 / sixteenth } else { target };
                        data.push(s.buzz as u8);
                        data.extend(bits21(round_to_int(hertz * 10.0).clamp(1, (1 << 21) - 1)));
                    }
                    out.triggers.push((start, data));
                }
                start += step;
                index += 1;
            }
        }
    }
}

fn bass_content(pattern: &Pattern, place: &Placement, tempo: &Tempo, out: &mut Compiled) {
    const HEADER: [u8; 3] = [0x7d, 0x43, 0x62];
    /// Further apart than this is a new phrase.
    const MAX_GAP: f64 = 1.0;
    struct Entry {
        note: Wanted,
        technique: Technique,
        slide_length: f64,
        slide_out: f64,
        drawn_end: f64,
        carried_on: bool,
    }
    let ms_between = |from: f64, to: f64| {
        round_to_int((tempo.to_seconds(place.start + to) - tempo.to_seconds(place.start + from)) * 1000.0).clamp(1, (1 << 21) - 1)
    };

    let mut entries: Vec<Entry> = Vec::new();
    for (_, offset) in repeats(place) {
        for n in &pattern.notes {
            let start = offset + n.start;
            if start >= place.length - EPSILON {
                continue;
            }
            let length = n.length.min(place.length - start);
            entries.push(Entry {
                note: Wanted { pitch: (n.pitch + place.transpose).clamp(0, 127), start, length, velocity: n.velocity },
                technique: n.technique,
                slide_length: n.slide_length,
                slide_out: n.slide_out,
                drawn_end: start + length,
                carried_on: false,
            });
        }
    }
    entries.sort_by(|a, b| a.note.start.total_cmp(&b.note.start));

    // The one that starts last before `start`; of a chord, its first.
    let before = |entries: &[Entry], start: f64| {
        let mut found: Option<usize> = None;
        for (i, e) in entries.iter().enumerate() {
            if e.note.start < start - EPSILON && found.is_none_or(|f| e.note.start > entries[f].note.start) {
                found = Some(i);
            }
        }
        found
    };

    // Slides leave early, which decides which note is before which.
    for i in 0..entries.len() {
        if entries[i].technique != Technique::Slide {
            continue;
        }
        let start = entries[i].note.start;
        let length = match before(&entries, start).map(|b| entries[b].note) {
            Some(b) if start - (b.start + b.length) <= MAX_GAP => entries[i].slide_length.min(start - b.start - 1.0e-3).max(0.0),
            _ => 0.0,
        };
        let e = &mut entries[i];
        e.note.start -= length;
        e.note.length += length;
        e.slide_length = length;
    }

    for i in 0..entries.len() {
        if !matches!(entries[i].technique, Technique::Hammer | Technique::Slide) {
            continue;
        }
        let start = entries[i].note.start;
        if let Some(b) = before(&entries, start).map(|b| &mut entries[b]) {
            let gap = start - (b.note.start + b.note.length);
            if gap > 0.0 && gap <= MAX_GAP {
                b.note.length = start - b.note.start;
            }
            if start - b.drawn_end <= MAX_GAP {
                b.carried_on = true;
            }
        }
    }

    for e in &entries {
        out.notes.push(e.note);
        let mut trigger = |at: f64, kind: &[u8], ms: i32| {
            let mut data = HEADER.to_vec();
            data.extend_from_slice(kind);
            data.extend_from_slice(&bits21(ms));
            out.triggers.push((at, data));
        };
        let pitch = e.note.pitch as u8;
        if e.slide_out != 0.0 && !e.carried_on {
            let length = e.slide_out.abs().min(e.drawn_end - e.note.start);
            let at = e.drawn_end - length;
            if length > 0.0 {
                trigger(at, &[4, pitch, u8::from(e.slide_out > 0.0)], ms_between(at, e.drawn_end));
            }
        }
        if e.technique != Technique::Automatic {
            let slides = e.technique == Technique::Slide && e.slide_length > 0.0;
            let ms = if slides { ms_between(e.note.start, e.note.start + e.slide_length) } else { 0 };
            trigger(e.note.start, &[e.technique as u8, pitch], ms);
        }
    }
}

fn sung_triggers(pattern: &Pattern, place: &Placement, tempo: &Tempo, plan: &mut dyn FnMut(Part) -> Vec<Option<Prepared>>) -> Vec<(f64, Vec<u8>)> {
    let mut notes: Vec<&Note> = pattern.notes.iter().collect();
    notes.sort_by(|a, b| a.start.total_cmp(&b.start).then(a.pitch.cmp(&b.pitch)));
    let seconds = |beat: f64| tempo.to_seconds(place.start + beat);
    let clip_start = seconds(0.0);
    let mut out = Vec::new();
    for (repeat, offset) in repeats(place) {
        let part: Vec<PartNote> = notes
            .iter()
            .map(|n| (offset + n.start, n))
            .filter(|(start, _)| *start < place.length - EPSILON)
            .map(|(start, n)| {
                let at = seconds(start);
                PartNote {
                    start: at,
                    length: seconds((start + n.length).min(place.length)) - at,
                    pitch: (n.pitch + place.transpose).clamp(0, 127),
                    velocity: n.velocity,
                    lyric: n.lyric.clone(),
                }
            })
            .collect();
        // Straight in beats: read often enough that a tempo change between two
        // of its points leaves it where it is drawn.
        const STEP: f64 = 1.0 / 16.0;
        let mut drawn = Vec::new();
        for (i, &(beat, value)) in pattern.pitch.iter().enumerate() {
            drawn.push((seconds(offset + beat), f64::from(value)));
            let next = pattern.pitch.get(i + 1).map_or(beat, |p| p.0);
            let between = (1..).map(|k| beat + f64::from(k) * STEP).take_while(|b| *b < next);
            drawn.extend(between.map(|b| (seconds(offset + b), f64::from(value_on(&pattern.pitch, b)))));
        }
        let starts: Vec<f64> = part.iter().map(|n| n.start).collect();
        for (note, prepared) in starts.into_iter().zip(plan(Part { clip: place.id, repeat, notes: part, drawn })) {
            let Some(p) = prepared else { continue };
            // A lead-in from before the clip starts with it, that far in.
            let sound = note - p.lead;
            let (beat, skip) = if sound < clip_start { (0.0, clip_start - sound) } else { (tempo.to_beats(sound) - place.start, 0.0) };
            let mut data = carve_core::instruments::vocal_model::kernel::TRIGGER_HEADER.to_vec();
            data.extend(bits21(p.id));
            // In tenths of a millisecond.
            data.extend(bits21(((skip * 10000.0).round() as i32).clamp(0, (1 << 21) - 1)));
            out.push((beat.max(0.0), data));
        }
    }
    out.sort_by(|a, b| a.0.total_cmp(&b.0));
    out
}

/// What plays of a clip's content, in the order it plays in
/// (CoreSong.cpp's playbackSequenceOf).
fn sequence(clip: &Compiled) -> Vec<(f64, Vec<u8>)> {
    fn by_beat<T: Clone>(list: &[T], beat: impl Fn(&T) -> f64) -> Vec<T> {
        let mut out = list.to_vec();
        out.sort_by(|a, b| beat(a).total_cmp(&beat(b)));
        out
    }
    let notes = by_beat(&clip.notes, |n| n.start);
    let controllers = by_beat(&clip.controllers, |c| c.0);
    let sysexes = by_beat(&clip.triggers, |t| t.0);

    let firsts = [notes.first().map(|n| n.start), controllers.first().map(|c| c.0), sysexes.first().map(|s| s.0)];
    let lasts = [notes.last().map(|n| n.start + n.length), controllers.last().map(|c| c.0), sysexes.last().map(|s| s.0)];
    let first = firsts.into_iter().flatten().fold(f64::MAX, f64::min) - 0.5;
    let last = lasts.into_iter().flatten().fold(0.0, f64::max) + 0.5;

    let mut out: Vec<(f64, Vec<u8>)> = Vec::new();
    for &(beat, number, value) in controllers.iter().filter(|c| c.0 >= first && c.0 < last) {
        out.push((beat, if number == WHEEL { vec![0xe0, (value & 0x7f) as u8, (value >> 7) as u8] } else { vec![0xb0, number as u8, (value >> 7) as u8] }));
    }
    for (i, n) in notes.iter().enumerate() {
        let end = n.start + n.length;
        // Struck again on its key before it ends: the next strike stands in
        // for its release.
        let again = notes[i + 1..].iter().take_while(|m| m.start < last && m.start < end).any(|m| m.pitch == n.pitch);
        if n.length <= 0.00001 {
            continue;
        }
        let on = vec![0x90, n.pitch as u8, n.velocity.clamp(0, 127) as u8];
        if again {
            out.push((n.start, on));
        } else if end > n.start && end > 0.0 {
            out.push((n.start.max(0.0), on));
            out.push((end, vec![0x80, n.pitch as u8, 0]));
        }
    }
    for (beat, data) in sysexes {
        if beat >= first && beat < last {
            let mut message = vec![0xf0];
            message.extend(data);
            message.push(0xf7);
            out.push((beat, message));
        }
    }
    // Each after those at its time already there (MidiMessageSequence::addEvent).
    out.sort_by(|a, b| a.0.total_cmp(&b.0));
    out
}

fn midi_clip(clip: &Compiled, tempo: &Tempo, rate: f64) -> Clip {
    // Through the tempo map and back, for the rounding songs have always had.
    let from = tempo.to_seconds(clip.start);
    let to = from + (tempo.to_seconds(clip.start + clip.length) - from);
    let (start, end) = (tempo.to_beats(from), tempo.to_beats(to));
    let end_sample = (tempo.to_seconds(end) * rate).round();
    let last_sample = tempo.to_beats((end_sample - 1.0) / rate) - start;
    let one_sample = end - tempo.to_beats(tempo.to_seconds(end) - 1.0 / rate);

    let mut midi = MidiList::default();
    let mut held = [false; 128];
    for (beat, data) in sequence(clip) {
        if beat < 0.0 || start + beat >= end {
            continue;
        }
        let release = data[0] == 0x80;
        // A release within a sample of the end comes one earlier, so the end
        // does not drop it.
        let nudged = release && (start + beat - end).abs() <= one_sample;
        midi.push(if nudged { beat - one_sample } else { beat }, &data);
        if release || data[0] == 0x90 {
            held[usize::from(data[1])] = !release;
        }
    }
    // What the clip's end releases, then the pedals up.
    let mut any = false;
    for (key, _) in held.iter().enumerate().filter(|(_, h)| **h) {
        midi.push(last_sample, &[0x80, key as u8, 0]);
        any = true;
    }
    if any {
        midi.push(last_sample, &[0xb0, 66, 0]);
        midi.push(last_sample, &[0xb0, 64, 0]);
    }
    Clip { start, length: end - start, r#loop: None, notes: Vec::new(), midi }
}

/// A generator's clips as carve-core plays them: by start, and of those that
/// start together the one placed last first (CoreSong.cpp's midiClipsOf).
pub fn midi_clips(song: &Tree, generator: &Tree, kind: GeneratorType, tempo: &Tempo, rate: f64, singer: Singer) -> Vec<Clip> {
    let mut clips: Vec<Clip> = compile(song, generator, kind, tempo, singer).iter().map(|c| midi_clip(c, tempo, rate)).collect();
    clips.reverse();
    clips.sort_by(|a, b| a.start.total_cmp(&b.start));
    clips
}

/// The hits a Ducker pumps to: when, and how long a beat lasts there
/// (LiveSync.cpp's kickTriggers).
pub fn kick_hits(song: &Tree, kick: &Tree, kind: GeneratorType, tempo: &Tempo) -> Vec<(f64, f64)> {
    let mut hits: Vec<(f64, f64)> = Vec::new();
    for clip in compile(song, kick, kind, tempo, Singer::None) {
        for n in clip.notes.iter().filter(|n| n.start >= 0.0 && n.start < clip.length) {
            let time = tempo.to_seconds(clip.start + n.start);
            hits.push((time, 1.0 / tempo.beats_per_second_at(time)));
        }
    }
    hits.sort_by(|a, b| a.0.total_cmp(&b.0));
    // A chord on the kick is one hit.
    hits.dedup_by(|b, a| (a.0 - b.0).abs() < 1.0e-9);
    hits
}

#[cfg(test)]
mod stroke_tests {
    use super::*;

    #[test]
    fn a_stroke_takes_the_place_of_what_was_under_it() {
        let range = (-24.0, 12.0);
        let drawn = stroke(vec![(0.0, 3.0), (1.0, 6.0), (3.0, 9.0)], range, 4.0, &[(2.0, 0.0), (1.0, -40.0)], false);
        assert_eq!((drawn[0], drawn[1], drawn[33], drawn[34], drawn.len()), ((0.0, 3.0), (1.0, -24.0), (2.0, 0.0), (3.0, 9.0), 35));
        assert_eq!(drawn[17], (1.5, -12.0));
        // A press alone is one point; off the pattern's end is its end.
        assert_eq!(stroke(Vec::new(), range, 4.0, &[(9.0, 1.0)], false), [(4.0, 1.0)]);
        assert_eq!(stroke(drawn, range, 4.0, &[(0.5, 0.0), (2.5, 0.0)], true), [(0.0, 3.0), (3.0, 9.0)]);
    }
}
