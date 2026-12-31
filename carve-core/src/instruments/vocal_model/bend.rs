//! The pitch drawn by hand over a part, and the line it is drawn against.
//!
//! What is drawn is kept as how far it is from the pitch the voice sings by
//! itself (carve-daw's Pattern::Controller::singPitch, the same curve a UTAU
//! singer reads). So there are two halves here: `PitchLine` is that own
//! pitch -- the planned moves of the PITCH articulator, scoops and overshoots
//! and all, by the same arithmetic synth.rs moves it with -- and `apply` adds
//! the drawn curve to a part's plans as moves of BEND, which the voice sings
//! on top.

use super::part::PartNote;
use super::score::PHRASE_GAP;
use super::synth::{BEND, Event, KIND_RAMP, KIND_VOWEL, PITCH, smooth};

/// A pitch drawn by hand: (seconds on the part's clock, semitones) in time
/// order, straight between the points.
pub type Curve = [(f64, f64)];

/// Under this many semitones nothing is heard (model::singing's
/// drawnPitchWithin).
const HEARD: f64 = 0.005;
/// How finely the curve is read [s], and how far from it a move may be
/// [semitones].
const STEP: f64 = 0.005;
const TOLERANCE: f64 = 0.01;
/// The most moves one note's bend takes: the voice's queue (QUEUE_CAPACITY)
/// has to hold a note's consonants, and the next note's, besides.
const MOST_MOVES: usize = 1500;
/// A curve is at rest where no note is, and its points are only so close
/// together: this near [s] a note's edge it may be on its way there already.
const EDGE: f64 = 0.01;

fn value_on(curve: &Curve, t: f64) -> f64 {
    let after = curve.partition_point(|p| p.0 <= t);
    if after == 0 {
        return 0.0;
    }
    let a = curve[after - 1];
    let Some(&b) = curve.get(after) else { return a.1 };
    let span = b.0 - a.0;
    if span > 0.0 { a.1 + (b.1 - a.1) * (t - a.0) / span } else { b.1 }
}

/// The pitch a part is sung at before anything is drawn over it, without the
/// vibrato and the drift.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct PitchLine {
    /// PITCH's moves in time order: when, from, to, how long.
    moves: Vec<(f64, f64, f64, f64)>,
}

impl PitchLine {
    /// `events` are plan_part's.
    pub fn new(events: &[Vec<Event>]) -> PitchLine {
        let pitch = |e: &&Event| e.kind == KIND_RAMP && usize::from(e.target) == PITCH;
        let mut ramps: Vec<Event> = events.iter().flatten().filter(pitch).copied().collect();
        // As the voice queues them: ties in the order they were planned.
        ramps.sort_by(|a, b| a.t.total_cmp(&b.t));
        let mut line = PitchLine::default();
        for e in ramps {
            let from = line.at(e.t).unwrap_or(e.value);
            line.moves.push((e.t, from, e.value, e.duration));
        }
        line
    }

    /// The MIDI note at `t`; None when the part sings nothing. Before its
    /// first move, where that one starts.
    pub fn at(&self, t: f64) -> Option<f64> {
        let i = self.moves.partition_point(|m| m.0 <= t);
        let Some(&(at, from, to, duration)) = i.checked_sub(1).map(|i| &self.moves[i]) else { return self.moves.first().map(|m| m.1) };
        Some(if t - at < duration { from + (to - from) * smooth((t - at) / duration) } else { to })
    }
}

/// Adds the drawn pitch to a planned part, note by note. Every note that is
/// sung says where the bend is as it begins, drawn or not: the voice may come
/// to it from anywhere.
pub fn apply(events: &mut [Vec<Event>], notes: &[PartNote], drawn: &Curve) {
    let sung: Vec<usize> = (0..notes.len()).filter(|&i| !events[i].is_empty()).collect();
    let onset: Vec<f64> = sung.iter().map(|&i| events[i].iter().fold(notes[i].start, |t, e| t.min(e.t))).collect();
    let drawn = if drawn.iter().any(|p| p.1.abs() >= HEARD) { drawn } else { &[] };

    // Each note's own stretch of the curve. One mouth: a note gives way to
    // the next one's start. Beside a gap, clear of the edge.
    let stretch: Vec<(f64, f64)> = (0..sung.len())
        .map(|k| {
            let start = notes[sung[k]].start;
            let next = sung.get(k + 1).map(|&i| notes[i].start);
            let end = (start + notes[sung[k]].length).min(next.unwrap_or(f64::MAX)).max(start);
            let joined = |gap: f64| gap < 0.001;
            let inset = EDGE.min((end - start) * 0.25);
            let from_gap = k == 0 || !joined(start - (notes[sung[k - 1]].start + notes[sung[k - 1]].length));
            let to_gap = next.is_none_or(|n| !joined(n - end));
            (start + if from_gap { inset } else { 0.0 }, end - if to_gap { inset } else { 0.0 })
        })
        .collect();

    // The bend at `t`, held through what is sung outside every note: the
    // consonant before a phrase, the breath after one; and straight across a
    // gap too short to breathe in.
    let bend = |t: f64, k: usize| {
        let (from, to) = stretch[k];
        let across = |a: f64, b: f64| {
            let t = ((t - a) / (b - a)).clamp(0.0, 1.0);
            value_on(drawn, a) * (1.0 - t) + value_on(drawn, b) * t
        };
        if t < from {
            match k.checked_sub(1).map(|p| stretch[p].1) {
                Some(before) if before < from && from - before <= PHRASE_GAP + 2.0 * EDGE => {
                    if t < before { value_on(drawn, t) } else { across(before, from) }
                }
                Some(before) if before >= from => value_on(drawn, t),
                _ => value_on(drawn, from),
            }
        } else if t > to {
            match stretch.get(k + 1).map(|n| n.0) {
                Some(next) if next > to && next - to <= PHRASE_GAP + 2.0 * EDGE => across(to, next),
                _ => value_on(drawn, to),
            }
        } else {
            value_on(drawn, t)
        }
    };

    for (k, &i) in sung.iter().enumerate() {
        let from = onset[k];
        if drawn.is_empty() {
            events[i].push(Event { t: from, kind: KIND_RAMP, target: BEND as u8, value: 0.0, duration: 0.0 });
            continue;
        }
        // The mouth is fitted to the pitch it will sing.
        for e in events[i].iter_mut().filter(|e| e.kind == KIND_VOWEL && e.value > 0.0) {
            e.value += bend((e.t + e.duration).max(stretch[k].0), k);
        }
        // Until the next note's first move, which says where the bend is anew.
        let to = onset.get(k + 1).map_or(stretch[k].1, |&n| n.min(stretch[k + 1].0)).max(from);
        let steps = ((to - from) / STEP).ceil() as usize;
        let samples: Vec<(f64, f64)> =
            (0..=steps).map(|n| if n == steps { to } else { from + n as f64 * STEP }).map(|t| (t, bend(t, k))).collect();
        let mut tolerance = TOLERANCE;
        let mut points = thinned(&samples, tolerance);
        while points.len() > MOST_MOVES {
            tolerance *= 2.0;
            points = thinned(&samples, tolerance);
        }
        events[i].push(Event { t: from, kind: KIND_RAMP, target: BEND as u8, value: points[0].1, duration: 0.0 });
        for w in points.windows(2).filter(|w| w[1].0 > w[0].0 && w[1].1 != w[0].1) {
            events[i].push(Event { t: w[0].0, kind: KIND_RAMP, target: BEND as u8, value: w[1].1, duration: w[1].0 - w[0].0 });
        }
    }
}

/// The fewest of `samples`, greedily, that straight lines between stay within
/// `tolerance` of the rest.
fn thinned(samples: &[(f64, f64)], tolerance: f64) -> Vec<(f64, f64)> {
    let mut out = vec![samples[0]];
    // The slopes from the last one kept that pass near enough to all since.
    let (mut low, mut high) = (f64::NEG_INFINITY, f64::INFINITY);
    let mut k = 1;
    while k < samples.len() {
        let anchor = out[out.len() - 1];
        let span = samples[k].0 - anchor.0;
        if span <= 0.0 {
            k += 1;
            continue;
        }
        let slope = (samples[k].1 - anchor.1) / span;
        if slope < low || slope > high {
            out.push(samples[k - 1]);
            (low, high) = (f64::NEG_INFINITY, f64::INFINITY);
            continue;
        }
        low = low.max(slope - tolerance / span);
        high = high.min(slope + tolerance / span);
        k += 1;
    }
    if samples.len() > 1 {
        out.push(samples[samples.len() - 1]);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::super::part::plan_part;
    use super::super::score::Mora;
    use super::super::{Options, Synth};
    use super::*;

    fn note(start: f64, length: f64, midi: i32) -> PartNote {
        PartNote { start, length, midi, velocity: 100, moras: vec![Mora::default()] }
    }

    fn center() -> f64 {
        Synth::new(48000.0, &Options::default()).center()
    }

    /// The voice's PITCH, BEND and measured pitch every 10 ms of a part. The
    /// part starts a second in.
    fn sing(notes: &[PartNote], drawn: &Curve, seconds: f64) -> Vec<(f64, f64, f64)> {
        let mut synth = Synth::new(48000.0, &Options { drift: 0.0, vibrato: 0.0, jitter: 0.0, ..Options::default() });
        let planned = plan_part(notes, center(), 1.0, 1.0, false, drawn);
        for list in &planned.events {
            synth.schedule(list, 1.0);
        }
        let mut out = vec![0.0; 480];
        let mut heard = Vec::new();
        for _ in 0..((seconds + 1.0) * 100.0) as usize {
            synth.process(&mut out);
            let midi = 69.0 + 12.0 * (synth.measured_hz().max(1.0) / 440.0).log2();
            heard.push((synth.get(PITCH), synth.get(BEND), if synth.is_voiced() { midi } else { 0.0 }));
        }
        heard.split_off(100)
    }

    /// The line shown is the one the voice moves along.
    #[test]
    fn the_line_is_what_the_voice_does() {
        let notes = [note(0.0, 0.5, 57), note(0.5, 0.6, 64), note(1.1, 0.3, 60), note(1.7, 0.5, 62)];
        let line = PitchLine::new(&plan_part(&notes, center(), 1.0, 1.0, false, &[]).events);
        for (k, (pitch, bend, _)) in sing(&notes, &[], 2.2).into_iter().enumerate() {
            // process() stops at the end of the k-th 10 ms.
            let t = (k + 1) as f64 * 0.01;
            let near = (-2..=2).map(|d| (line.at(t + f64::from(d) * 0.001).unwrap() - pitch).abs()).fold(f64::MAX, f64::min);
            assert!(near < 0.02, "{t}: {pitch}");
            assert_eq!(bend, 0.0);
        }
    }

    /// What is drawn is what is sung: the pitch asked for all along a note,
    /// whatever the voice would have done there.
    #[test]
    fn a_drawn_pitch_is_sung() {
        let notes = [note(0.0, 0.8, 57), note(0.8, 0.8, 60)];
        let line = PitchLine::new(&plan_part(&notes, center(), 1.0, 1.0, false, &[]).events);
        let target = |t: f64| 58.5 + (t * 5.0).sin();
        let drawn: Vec<_> = (0..=320).map(|k| f64::from(k) * 0.005).map(|t| (t, target(t) - line.at(t).unwrap())).collect();
        let heard = sing(&notes, &drawn, 1.6);
        for (k, (pitch, bend, _)) in heard.iter().enumerate().take(158) {
            let t = (k + 1) as f64 * 0.01;
            assert!((pitch + bend - target(t)).abs() < 0.12, "{t}: {pitch} + {bend} for {}", target(t));
        }
        // And by the folds themselves, once they have settled.
        let off = |k: usize| (heard[k].2 - target((k + 1) as f64 * 0.01)).abs();
        let worst = (30..70).chain(100..140).map(off).fold(0.0, f64::max);
        assert!(worst < 0.5, "{worst} semitones off");
    }

    /// As far as can be drawn, the folds still sound and follow.
    #[test]
    fn an_octave_either_way_is_sung() {
        for (midi, by) in [(57, 12.0), (57, -5.0), (69, -12.0), (62, 7.0), (52, 12.0)] {
            let heard = sing(&[note(0.0, 1.2, midi)], &[(0.0, by), (1.2, by)], 1.2);
            let off = (40..90).map(|k| (heard[k].2 - f64::from(midi) - by).abs()).fold(0.0, f64::max);
            assert!(off < 0.6, "{midi} by {by}: {off} semitones off");
        }
    }

    /// The bend holds through the breath after a phrase and the consonant
    /// before one, crosses a short gap, and is gone in a part that has none.
    #[test]
    fn a_bend_is_held_past_its_note() {
        let notes = [note(0.0, 0.5, 57), note(0.55, 0.45, 57), note(2.0, 0.5, 57)];
        // As the pen leaves it: at rest wherever no note is.
        let drawn = [(0.0, 2.0), (0.5, 2.0), (0.502, 0.0), (0.548, 0.0), (0.55, 2.0), (1.0, 2.0), (1.002, 0.0)];
        let heard = sing(&notes, &drawn, 2.5);
        assert!(heard[..150].iter().all(|h| (h.1 - 2.0).abs() < 0.02));
        assert!(heard[205..].iter().all(|h| h.1 == 0.0));
        for list in plan_part(&notes, center(), 1.0, 1.0, false, &[]).events {
            let bends: Vec<_> = list.iter().filter(|e| e.kind == KIND_RAMP && usize::from(e.target) == BEND).collect();
            assert_eq!((bends.len(), bends[0].value, bends[0].duration), (1, 0.0, 0.0));
        }
    }

    /// A long note bent all along still leaves room in the queue.
    #[test]
    fn a_bend_fits_the_queue() {
        let drawn: Vec<_> = (0..12000).map(|k| f64::from(k) * 0.005).map(|t| (t, (t * 40.0).sin() * 3.0)).collect();
        let planned = plan_part(&[note(0.0, 60.0, 57)], center(), 1.0, 1.0, false, &drawn);
        assert!(planned.events[0].len() < MOST_MOVES + 60, "{}", planned.events[0].len());
    }
}
