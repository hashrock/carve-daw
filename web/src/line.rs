//! The pitch a singer sings a pattern at, for the piano roll to draw and
//! the pitch pen to write: src/model/Singing.h's lineSegments,
//! polyphonicSpans and drawPitchStroke, and what
//! src/app/PianoRollSinging.cpp does with them.

use std::rc::Rc;

use carve_core::instruments::vocal_model::bend::PitchLine;
use carve_core::instruments::vocal_model::{lyric, part};
use carve_core::singing::pitch::{Shape, snapped};
use serde_json::{Value, json};

use crate::clips::{Pattern, value_on};
use crate::convert::instrument_state;
use crate::singer::{Placed, Style, links_of};
use crate::tables::{Content, GeneratorType};
use crate::tree::Tree;

/// Between the points a stroke writes, in beats.
const SPACING: f64 = 1.0 / 64.0;
/// How far outside its ends a stroke pins the curve as it was
/// (Pattern::spanPinBeats).
const PIN: f64 = 1.0 / 512.0;
const EPSILON: f64 = 1.0e-9;
/// Pattern::maxSungPitchOffset.
const MOST: f32 = 12.0;

/// What a singer does to the pitch by itself (singing::LineVoice).
pub enum Own {
    Voicebank(Style),
    /// The modelled one plans it, out of the whole phrase.
    Modelled { strength: f64, speed: f64, english: bool },
}

impl Own {
    /// A generator's (singing::lineVoiceOf); none for one that draws no pitch.
    pub fn of(g: &Tree) -> Option<Own> {
        let kind = GeneratorType::of(g.text("type")).filter(|k| k.sung_pitch())?;
        if kind.content() == Content::Voicebank {
            return Some(Own::Voicebank(Style::of(g)));
        }
        let state = instrument_state(g, kind.plugin().unwrap_or_default());
        let knob = |name: &str, low: f64, high: f64| state.map_or(1.0, |s| s.number(name, 1.0)).clamp(low, high);
        Some(Own::Modelled { strength: knob("strength", 0.0, 2.0), speed: knob("speed", 0.5, 2.0), english: kind.english() })
    }

    pub fn is_modelled(&self) -> bool {
        matches!(self, Own::Modelled { .. })
    }

    fn snap(&self) -> f64 {
        match self {
            Own::Voicebank(style) => style.snap(),
            Own::Modelled { .. } => 0.0,
        }
    }

    /// `notes` in singing order.
    pub fn segments(&self, notes: &[Placed], ms_per_beat: f64) -> Vec<Segment> {
        let (strength, speed, english) = match self {
            Own::Voicebank(style) => return segments(notes, style, ms_per_beat),
            Own::Modelled { strength, speed, english } => (*strength, *speed, *english),
        };
        let seconds = ms_per_beat * 0.001;
        let lyrics: Vec<&str> = notes.iter().map(|n| n.lyric).collect();
        let part: Vec<_> = notes
            .iter()
            .zip(lyric::read_part(&lyrics, english))
            .map(|(n, moras)| part::PartNote { start: n.start * seconds, length: n.length * seconds, midi: n.pitch, velocity: n.velocity, moras })
            .collect();
        // The middle of the voice's range is the breath's business.
        let planned = part::plan_part(&part, 60.0, strength, speed, false, &[]);
        let line = Rc::new(PitchLine::new(&planned.events));
        let mut out: Vec<Segment> = Vec::new();
        for (i, (n, _)) in notes.iter().zip(links_of(notes)).enumerate().filter(|(_, (_, l))| !l.chord) {
            let modelled = (!planned.events[i].is_empty()).then(|| (line.clone(), n.start * seconds));
            if let Some(last) = out.last_mut() {
                last.to = last.from.max(last.to.min(n.start));
            }
            out.push(Segment { from: n.start, to: n.start + n.length, start: n.start, shape: Shape { midi: f64::from(n.pitch), ..Shape::default() }, modelled });
        }
        out
    }
}

/// The stretch of beats a note's line governs.
pub struct Segment {
    from: f64,
    to: f64,
    start: f64,
    shape: Shape,
    /// The modelled singer's line, one for the whole part, and where on its
    /// clock this note starts.
    modelled: Option<(Rc<PitchLine>, f64)>,
}

impl Segment {
    /// `ms` after the note's start. Where the modelled singer's vibrato is in
    /// its swing only the playing decides: it is never in it.
    fn at(&self, ms: f64, vibrato: bool) -> f64 {
        match &self.modelled {
            Some((line, start)) => line.at(start + ms * 0.001).unwrap_or(self.shape.midi),
            None if vibrato => self.shape.at(ms),
            None => self.shape.glided_at(ms),
        }
    }
}

/// `notes` in singing order: by start, a chord bottom up.
pub fn segments(notes: &[Placed], style: &Style, ms_per_beat: f64) -> Vec<Segment> {
    let midi = |i: usize| f64::from(notes[i].pitch);
    let mut out: Vec<Segment> = Vec::new();
    for (n, link) in notes.iter().zip(links_of(notes)).filter(|(_, l)| !l.chord) {
        let shape = Shape {
            midi: f64::from(n.pitch),
            from_midi: link.previous.map(midi),
            length_ms: n.length * ms_per_beat,
            before_midi: link.before.map(midi),
            after_midi: link.after.map(midi),
            ..style.shape(n.sing)
        };
        let lead = if shape.from_midi.is_some() { shape.lead() / ms_per_beat } else { 0.0 };
        out.push(Segment { from: n.start - lead, to: n.start + n.length, start: n.start, shape, modelled: None });
    }
    // A line gives way where the next one's glide begins.
    for i in 1..out.len() {
        let next = out[i].from;
        let follows = out[i].shape.from_midi.is_some();
        let s = &mut out[i - 1];
        if follows {
            s.shape.handover_ms = Some((next - s.start) * ms_per_beat);
        }
        s.to = s.from.max(s.to.min(next));
    }
    out
}

/// The line at a beat, or none where no note sings; a note's end is its own.
pub fn pitch_at(line: &[Segment], beat: f64, ms_per_beat: f64, vibrato: bool) -> Option<f64> {
    let mut i = line.partition_point(|s| s.to <= beat);
    if line.get(i).is_none_or(|s| beat < s.from) && i > 0 && beat <= line[i - 1].to + EPSILON {
        i -= 1;
    }
    let s = line.get(i).filter(|s| beat >= s.from)?;
    Some(s.at((beat - s.start) * ms_per_beat, vibrato))
}

/// Where several notes sound at once: there no one line is the sung pitch.
pub fn chords(notes: &[Placed]) -> Vec<(f64, f64)> {
    let mut edges = Vec::new();
    for (n, link) in notes.iter().zip(links_of(notes)) {
        let end = link.next.map_or(n.start + n.length, |next| notes[next].start);
        if end - n.start > EPSILON {
            edges.extend([(n.start, 1), (end, -1)]);
        }
    }
    edges.sort_by(|a, b| a.0.total_cmp(&b.0).then(a.1.cmp(&b.1)));
    let mut out: Vec<(f64, f64)> = Vec::new();
    let (mut sounding, mut from) = (0, 0.0);
    for (beat, delta) in edges {
        let before = sounding;
        sounding += delta;
        if before < 2 && sounding >= 2 {
            from = beat;
        } else if before >= 2 && sounding < 2 && beat - from > EPSILON {
            match out.last_mut().filter(|s| from <= s.1 + EPSILON) {
                Some(last) => last.1 = beat,
                None => out.push((from, beat)),
            }
        }
    }
    out
}

/// The line as it is seen in a video, a point every 64th of a beat: a stretch
/// each, (beat, MIDI), where one note sings. `drawn` bends it.
pub fn drawn(notes: &[Placed], own: &Own, ms_per_beat: f64, drawn: &[(f64, f32)]) -> Vec<Vec<(f64, f64)>> {
    let gaps = chords(notes);
    let mut out = Vec::new();
    for s in own.segments(notes, ms_per_beat) {
        let at = |beat: f64| (beat, snapped(s.at((beat - s.start) * ms_per_beat, true) + f64::from(value_on(drawn, beat)), own.snap()));
        for (from, to) in outside(s.from, s.to, &gaps).into_iter().filter(|(from, to)| to > from) {
            let steps = ((to - from) / SPACING).ceil() as usize;
            out.push((0..steps).map(|k| from + k as f64 * SPACING).chain([to]).map(at).collect());
        }
    }
    out
}

/// The parts of `from`..`to` clear of `spans` by the pin.
fn outside(from: f64, to: f64, spans: &[(f64, f64)]) -> Vec<(f64, f64)> {
    let spans = spans.iter().map(|s| (s.0 - PIN, s.1 + PIN));
    if from == to {
        return if spans.into_iter().any(|s| from >= s.0 && from <= s.1) { Vec::new() } else { vec![(from, from)] };
    }
    let (mut out, mut at) = (Vec::new(), from);
    for (low, high) in spans {
        if high < at {
            continue;
        }
        if low > to {
            break;
        }
        if low > at {
            out.push((at, low));
        }
        at = at.max(high);
    }
    if at < to {
        out.push((at, to));
    }
    out
}

/// A pattern's notes in singing order.
fn placed(pattern: &Pattern) -> Vec<Placed<'_>> {
    let mut notes: Vec<Placed> = pattern
        .notes
        .iter()
        .map(|n| Placed { start: n.start, length: n.length, pitch: n.pitch, velocity: n.velocity, lyric: &n.lyric, color: n.color.as_deref(), sing: n.sing })
        .collect();
    notes.sort_by(|a, b| a.start.total_cmp(&b.start).then(a.pitch.cmp(&b.pitch)));
    notes
}

/// A pattern's own line, for `refit` when another singer has it.
pub fn line_of(pattern: &Pattern, own: &Own, ms_per_beat: f64) -> Vec<Segment> {
    own.segments(&placed(pattern), ms_per_beat)
}

/// The drawn pitch as another singer has to have it to sing what was drawn
/// (singing::refitDrawnPitch): `before` is the old singer's line, `pattern`
/// the part as the new one, `own`, has it. None where nothing changes.
pub fn refit(pattern: &Pattern, before: &[Segment], own: &Own, ms_per_beat: f64) -> Option<Vec<(f64, f32)>> {
    const RESTING: f32 = 1.0e-4;
    const APART: f64 = 0.002;
    let drawn = &pattern.pitch;
    if drawn.iter().all(|p| p.1.abs() < RESTING) {
        return None;
    }
    let notes = placed(pattern);
    let (after, chords) = (own.segments(&notes, ms_per_beat), chords(&notes));
    let shift = |beat: f64| {
        if chords.iter().any(|s| beat >= s.0 && beat <= s.1) {
            return 0.0;
        }
        let at = |line: &[Segment]| pitch_at(line, beat, ms_per_beat, false);
        let shift = at(before).zip(at(&after)).map_or(0.0, |(was, is)| was - is);
        if shift.abs() < APART { 0.0 } else { shift }
    };
    let last = drawn.len() - 1;
    let end = pattern.length.max(drawn[last].0);
    let rests = |i: usize| drawn[i].1.abs() < RESTING;
    let clamped = |v: f32| v.clamp(-MOST, MOST);
    let mut out = Vec::new();
    for (i, &(from, value)) in drawn.iter().enumerate() {
        let to = if i < last { drawn[i + 1].0 } else { end };
        // At rest on one side, or a pin beside a stroke: the edge of what was
        // drawn. One the curve only passes through rest at is part of it.
        let edge = rests(i) && (i == 0 || i == last || rests(i - 1) || rests(i + 1) || from - drawn[i - 1].0 <= PIN * 1.5 || to - from <= PIN * 1.5);
        out.push((from, clamped(if edge { value } else { value + shift(from) as f32 })));
        if rests(i) && (i == last || rests(i + 1)) {
            continue;
        }
        // Between the points, wherever the two lines part.
        let mut beat = (from / SPACING + 1.0).floor() * SPACING;
        while beat < to - 1.0e-6 {
            if beat > from + 1.0e-6 && [beat - SPACING, beat, beat + SPACING].into_iter().any(|b| shift(b) != 0.0) {
                out.push((beat, clamped(value_on(drawn, beat) + shift(beat) as f32)));
            }
            beat += SPACING;
        }
    }
    (out != *drawn).then_some(out)
}

/// A pattern's notes as they are sung, and the line they make.
pub struct Sung<'a> {
    pattern: &'a Pattern,
    snap: f64,
    ms_per_beat: f64,
    line: Vec<Segment>,
    chords: Vec<(f64, f64)>,
}

impl<'a> Sung<'a> {
    /// `bpm`: the song's opening tempo; a pattern is at no place in the song.
    pub fn new(pattern: &'a Pattern, own: &Own, bpm: f64) -> Sung<'a> {
        let notes = placed(pattern);
        let ms_per_beat = 60000.0 / bpm.max(1.0);
        Sung { pattern, snap: own.snap(), ms_per_beat, line: own.segments(&notes, ms_per_beat), chords: chords(&notes) }
    }

    /// `count` beats of it from `from`, `step` apart: the singer's own line
    /// and the one sung, null where there is none, and the chords, each with
    /// whether a drawn pitch bends it unseen.
    pub fn view(&self, from: f64, step: f64, count: usize) -> Value {
        let drawn = &self.pattern.pitch;
        // No screen is wider; and a page that miscounts does not end it all.
        let count = count.min(1 << 15);
        let (mut own, mut sung) = (Vec::with_capacity(count), Vec::with_capacity(count));
        for beat in (0..count).map(|k| from + k as f64 * step) {
            let clear = !self.chords.iter().any(|s| beat > s.0 && beat < s.1);
            let midi = pitch_at(&self.line, beat, self.ms_per_beat, true).filter(|_| clear);
            let at = |bend: f32| midi.map(|m| (snapped(m + f64::from(bend), self.snap) * 1000.0).round() / 1000.0);
            own.push(at(0.0));
            sung.push(at(value_on(drawn, beat)));
        }
        let bent = |s: &(f64, f64)| {
            let heard = |v: f32| v.abs() >= 0.005;
            heard(value_on(drawn, s.0)) || heard(value_on(drawn, s.1)) || drawn.iter().any(|p| p.0 > s.0 && p.0 < s.1 && heard(p.1))
        };
        json!({ "own": own, "sung": sung, "chords": self.chords.iter().map(|s| json!([s.0, s.1, bent(s)])).collect::<Vec<_>>() })
    }

    /// The drawn pitch after the pen has gone along `path`, (beat, MIDI)
    /// each; `reset` puts it back to the singer's own instead.
    pub fn stroke(&self, path: &[(f64, f64)], reset: bool) -> Vec<(f64, f32)> {
        let mut curve = self.pattern.pitch.clone();
        let clamped = |p: (f64, f64)| (p.0.clamp(0.0, self.pattern.length), p.1);
        let pairs = path.windows(2).map(|w| (w[0], w[1]));
        // Where it is put down is a stroke too.
        for (a, b) in path.first().map(|p| (*p, *p)).into_iter().chain(pairs) {
            let (a, b) = if a.0 > b.0 { (clamped(b), clamped(a)) } else { (clamped(a), clamped(b)) };
            let value = |beat: f64| {
                // Vibrato left out, or drawing would iron it flat.
                let Some(own) = pitch_at(&self.line, beat, self.ms_per_beat, false).filter(|_| !reset) else { return 0.0 };
                let t = if b.0 > a.0 { (beat - a.0) / (b.0 - a.0) } else { 1.0 };
                ((a.1 + (b.1 - a.1) * t - own) as f32).clamp(-MOST, MOST)
            };
            // Back to rest needs no line, and is the one way to clear a bend
            // under a chord.
            for (from, to) in outside(a.0, b.0, if reset { &[] } else { &self.chords }) {
                self.replace(&mut curve, from, to, &value);
            }
        }
        curve
    }

    /// Pattern::replaceControllerSpan: either side keeps the shape it had.
    fn replace(&self, curve: &mut Vec<(f64, f32)>, from: f64, to: f64, value: &dyn Fn(f64) -> f32) {
        let (before, after) = (from - PIN, to + PIN);
        let mut points = Vec::new();
        if before >= 0.0 {
            points.push((before, value_on(curve, before)));
        }
        points.push((from, value(from)));
        let mut beat = (from / SPACING + 1.0).floor() * SPACING;
        while beat < to - EPSILON {
            points.push((beat, value(beat)));
            beat += SPACING;
        }
        if to > from {
            points.push((to, value(to)));
        }
        if after <= self.pattern.length {
            points.push((after, value_on(curve, after)));
        }
        let (low, high) = (curve.partition_point(|p| p.0 < before), curve.partition_point(|p| p.0 <= after));
        curve.splice(low..high, points);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::tree::parse;

    fn pattern(notes: &[(f64, f64, i32)], points: &[(f64, f64)]) -> Pattern {
        let notes: String = notes.iter().map(|n| format!(r#"<NOTE start="{}" length="{}" pitch="{}" velocity="100"/>"#, n.0, n.1, n.2)).collect();
        let points: String = points.iter().map(|p| format!(r#"<CTRL kind="pitch" beat="{}" value="{}"/>"#, p.0, p.1)).collect();
        Pattern::of(&parse(&format!(r#"<PATTERN lengthBeats="8">{notes}{points}</PATTERN>"#)).unwrap())
    }
    fn sung(pattern: &Pattern) -> Sung<'_> {
        Sung::new(pattern, &Own::Voicebank(Style::of(&Tree::new("GENERATOR"))), 120.0)
    }

    // tests/SingingLineTests.cpp, "...and a chord keeps its own".
    #[test]
    fn a_stroke_passes_over_a_chord_and_resetting_clears_it() {
        let p = pattern(&[(0.0, 1.0, 60), (1.0, 2.0, 60), (1.0, 2.0, 64), (3.0, 1.0, 62)], &[(1.498, 0.0), (1.5, 1.0), (2.0, 2.0), (2.5, 1.0), (2.502, 0.0)]);
        let s = sung(&p);
        assert_eq!(s.chords, [(1.0, 3.0)]);
        let after = s.stroke(&[(0.0, 59.0), (0.5, 59.0), (3.5, 61.0), (4.0, 61.0)], false);
        for k in 0..=256 {
            let beat = 1.0 + f64::from(k) / 128.0;
            assert!((value_on(&after, beat) - value_on(&p.pitch, beat)).abs() < 1.0e-6, "{beat}");
        }
        assert!((value_on(&after, 0.5) + 1.0).abs() < 1.0e-6 && (value_on(&after, 3.5) + 1.0).abs() < 1.0e-6);
        assert_eq!(s.stroke(&[(2.0, 80.0)], false), p.pitch);
        assert!(s.stroke(&[(0.0, 0.0), (4.0, 0.0)], true).iter().all(|p| p.1 == 0.0));
    }

    /// The modelled singer's scoops are its own line; drawn over, they go.
    #[test]
    fn the_modelled_singers_line_is_drawn_over_too() {
        let own = Own::Modelled { strength: 1.0, speed: 1.0, english: false };
        let mut p = pattern(&[(0.0, 2.0, 60), (2.0, 2.0, 67)], &[]);
        let before = Sung::new(&p, &own, 120.0).view(0.0, 1.0 / 32.0, 128);
        let far = |v: &Value, to: f64| v["sung"].as_array().unwrap().iter().filter_map(Value::as_f64).map(|m| (m - to).abs()).fold(0.0, f64::max);
        assert!(before["own"][0].as_f64().unwrap() < 59.9 && far(&before, 60.0) > 6.0);
        p.pitch = Sung::new(&p, &own, 120.0).stroke(&[(0.0, 62.0), (4.0, 62.0)], false);
        assert!(far(&Sung::new(&p, &own, 120.0).view(0.0, 1.0 / 64.0, 256), 62.0) < 0.01);
    }

    #[test]
    fn what_is_drawn_is_what_is_sung() {
        let mut drawn = pattern(&[(0.0, 2.0, 60), (2.0, 2.0, 64)], &[]);
        drawn.pitch = sung(&drawn).stroke(&[(1.0, 61.0), (3.0, 63.0), (2.5, 62.5)], false);
        let view = sung(&drawn).view(0.0, 0.25, 33);
        let at = |line: &str, beat: f64| view[line][(beat * 4.0) as usize].as_f64();
        // Through the glide as well, and nowhere else.
        for (beat, midi) in [(0.5, 60.0), (1.0, 61.0), (1.5, 61.5), (2.0, 62.0), (2.75, 62.75), (3.0, 63.0), (3.5, 64.0)] {
            assert!((at("sung", beat).unwrap() - midi).abs() < 0.002, "{beat}: {:?}", at("sung", beat));
        }
        assert_eq!((at("own", 1.0), at("own", 2.0), at("own", 5.0)), (Some(60.0), Some(62.0), None));
    }
}
