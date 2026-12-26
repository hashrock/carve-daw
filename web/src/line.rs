//! The pitch a UTAU singer sings a pattern at, for the piano roll to draw and
//! the pitch pen to write: src/model/Singing.h's lineSegments,
//! polyphonicSpans and drawPitchStroke, and what
//! src/app/PianoRollSinging.cpp does with them.

use carve_core::singing::pitch::{Shape, snapped};
use serde_json::{Value, json};

use crate::clips::{Pattern, value_on};
use crate::singer::{Placed, Style, links_of};

/// Between the points a stroke writes, in beats.
const SPACING: f64 = 1.0 / 64.0;
/// How far outside its ends a stroke pins the curve as it was
/// (Pattern::spanPinBeats).
const PIN: f64 = 1.0 / 512.0;
const EPSILON: f64 = 1.0e-9;
/// Pattern::maxSungPitchOffset.
const MOST: f32 = 12.0;

/// The stretch of beats a note's line governs.
pub struct Segment {
    from: f64,
    to: f64,
    start: f64,
    shape: Shape,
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
        out.push(Segment { from: n.start - lead, to: n.start + n.length, start: n.start, shape });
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
    let ms = (beat - s.start) * ms_per_beat;
    Some(if vibrato { s.shape.at(ms) } else { s.shape.glided_at(ms) })
}

/// Where several notes sound at once: there no one line is the sung pitch.
fn chords(notes: &[Placed]) -> Vec<(f64, f64)> {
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
pub fn drawn(notes: &[Placed], style: &Style, ms_per_beat: f64, drawn: &[(f64, f32)]) -> Vec<Vec<(f64, f64)>> {
    let gaps = chords(notes);
    let mut out = Vec::new();
    for s in segments(notes, style, ms_per_beat) {
        let at = |beat: f64| (beat, snapped(s.shape.at((beat - s.start) * ms_per_beat) + f64::from(value_on(drawn, beat)), style.snap()));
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
    pub fn new(pattern: &'a Pattern, style: &Style, bpm: f64) -> Sung<'a> {
        let mut notes: Vec<Placed> = pattern
            .notes
            .iter()
            .map(|n| Placed { start: n.start, length: n.length, pitch: n.pitch, velocity: n.velocity, lyric: &n.lyric, sing: n.sing })
            .collect();
        notes.sort_by(|a, b| a.start.total_cmp(&b.start).then(a.pitch.cmp(&b.pitch)));
        let ms_per_beat = 60000.0 / bpm.max(1.0);
        Sung { pattern, snap: style.snap(), ms_per_beat, line: segments(&notes, style, ms_per_beat), chords: chords(&notes) }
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
        Sung::new(pattern, &Style::of(&crate::tree::Tree::new("GENERATOR")), 120.0)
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
