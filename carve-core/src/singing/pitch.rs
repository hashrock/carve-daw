//! The pitch a UTAU singer sings a note at. One definition, because several
//! places need the same line -- the synthesis (utau.rs), which sings it, and
//! the app's piano roll and the web page, which draw it over the notes and
//! measure a hand-drawn pitch away from it. Had they each had their own, the
//! drawn line would one day not be what was heard.
//!
//! Pitches are MIDI note numbers with a fraction (60.5 is a quarter tone above
//! middle C); times are ms from the note's start, negative before it.

use std::f64::consts::{PI, TAU};

const VIBRATO_DELAY_MS: f64 = 180.0; // held this long before it starts
const VIBRATO_GROW_MS: f64 = 250.0; // and this long to grow to its depth
/// The vibrato fades out over this, into the next note's line.
const VIBRATO_HANDOVER_MS: f64 = 80.0;

// The numbers below are from measurements of singers where there are any:
//
//   Saitou et al. (Interspeech 2004; Speech Communication 2005) model a
//   sung F0 as the score's steps through a damped second-order system:
//   past the note after a leap (overshoot) and away from it just before
//   (preparation), overshoot mattering most to how natural it sounds.
//   Saitou & Goto (Interspeech 2009) measured professionals' overshoot at
//   11% of the leap, settled in 126 ms, and their preparation at 10%,
//   119 ms.
//   Xu & Sun (JASA 2002): the fastest a pitch change can be made is
//   89.6 + 8.7 d ms up and 100.4 + 5.8 d ms down (d semitones) -- the two
//   nearly alike; a big leap up only a little slower.
//   Yamamoto et al. (IPSJ MUS 2021; ISMIR 2022): scooping (shakuri) is the
//   commonest technique in J-pop, on notes higher than their neighbours,
//   long, and high in the song; ~0.24 s. Vibrato is
//   shallower and faster on high notes, shallower and slower when long.
//   Vibrato speeds up towards a note's end (Prame, 1990s), and a step up
//   leaves it on the vibrato's rise (d'Alessandro & Castellengo 1991).

// A step down is sung a little lighter than a step up: a voice reaches up
// for a note and drops onto one. Down, the glide takes this share of its
// time and the overshoot this share of its size; there is no preparation.
const DOWNWARD_GLIDE_SHARE: f64 = 0.9;
const DOWNWARD_OVERSHOOT_SHARE: f64 = 0.4;

/// Of the leap, at 100 (a semitone at most).
const OVERSHOOT_SHARE: f64 = 0.14;
// The dip before a step up, ending as the glide starts: half what Saitou &
// Goto measured (10%, ~120 ms), which on a drawn line reads as the pitch
// sagging before the leap rather than as a run-up to it.
const PREPARATION_SHARE: f64 = 0.05;
const PREPARATION_MS: f64 = 80.0;
// The scoop: deep and quick, the idol-pop flick up into a note, rather than
// the 0.24 s measured on J-pop singers copying songs -- slow and shallow,
// that sounded out of tune on a synthetic voice rather than sung into.
const SCOOP_MS: f64 = 80.0;
const SCOOP_MAX_SEMITONES: f64 = 1.2;
/// A shorter note has no room for a scoop.
const ORNAMENT_MIN_LENGTH_MS: f64 = 300.0;

pub fn midi_for_hz(hz: f64) -> f64 {
    69.0 + 12.0 * (hz / 440.0).log2()
}

pub fn hz_for_midi(note: f64) -> f64 {
    440.0 * 2f64.powf((note - 69.0) / 12.0)
}

/// A note's pitch by itself: its own, glided into from the note before when it
/// follows straight on, and a vibrato that waits for the note to settle and
/// then grows in.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Shape {
    pub midi: f64,
    /// The note before, when this one follows straight on.
    pub from_midi: Option<f64>,
    /// The glide either side of the start (0..200).
    pub glide_ms: f64,
    /// 0..100: 100 is half a semitone either way.
    pub vibrato: f64,
    /// 3..8.
    pub vibrato_hz: f64,
    /// 0..100: how far past it a leap lands, and how far it dips first.
    pub overshoot: f64,
    /// 0..100: how deep a high, long note is scooped into.
    pub scoop: f64,

    // What is around the note, for what depends on it; unknown leaves each
    // out. Its length (ms); the notes either side, whether or not they follow
    // on; and, when the next one follows on, where its line takes over from
    // this one's (ms from this note's start).
    pub length_ms: f64,
    pub before_midi: Option<f64>,
    pub after_midi: Option<f64>,
    pub handover_ms: Option<f64>,
}

impl Shape {
    /// The glide into the note as sung, either side of its start (ms): a
    /// little shorter on the way down.
    pub fn glide(&self) -> f64 {
        let glide = self.glide_ms.clamp(0.0, 200.0);
        if self.from_midi.is_some_and(|from| self.midi < from) { glide * DOWNWARD_GLIDE_SHARE } else { glide }
    }

    fn prepares(&self) -> bool {
        self.from_midi.is_some_and(|from| self.midi > from) && self.overshoot > 0.0
    }

    /// How long before its start a note's line takes over from the one before:
    /// its glide, and the dip before a step up.
    pub fn lead(&self) -> f64 {
        self.glide() + if self.prepares() { PREPARATION_MS } else { 0.0 }
    }

    // How deep a scoop the note has (semitones, 0 for none): only a note long
    // enough, higher than the note before it and not lower than the one after.
    fn scoop_depth(&self) -> f64 {
        let amount = self.scoop.clamp(0.0, 100.0) / 100.0;
        if amount <= 0.0
            || self.length_ms < ORNAMENT_MIN_LENGTH_MS
            || self.before_midi.is_none_or(|before| self.midi <= before)
            || self.after_midi.is_some_and(|after| after > self.midi)
        {
            return 0.0;
        }
        let depth = amount * SCOOP_MAX_SEMITONES;
        // Followed on from below: no deeper than half the step.
        self.from_midi.map_or(depth, |from| depth.min((self.midi - from) * 0.5))
    }

    // The overshoot: a leap lands past the note and springs back, up past it
    // on the way up and (smaller) down past it on the way down. It peaks 25 ms
    // after the glide arrives and is settled as long again later. A scooped
    // note reaches up from below instead, and overshoots that much less.
    fn overshoot_at(&self, ms: f64) -> f64 {
        let amount = self.overshoot.clamp(0.0, 100.0) / 100.0;
        let Some(from) = self.from_midi.filter(|_| amount > 0.0) else { return 0.0 };
        let leap = self.midi - from;
        let share = if leap < 0.0 {
            DOWNWARD_OVERSHOOT_SHARE
        } else {
            1.0 - self.scoop.clamp(0.0, 100.0) / 100.0 * if self.scoop_depth() > 0.0 { 1.0 } else { 0.0 }
        };
        let size = (leap.abs() * OVERSHOOT_SHARE * amount).min(1.0) * share;
        let length = 2.0 * (self.glide() + 25.0);
        if size <= 0.0 || ms <= 0.0 || ms >= length {
            return 0.0;
        }
        let bump = (PI * ms / length).sin();
        (if leap > 0.0 { size } else { -size }) * bump * bump
    }

    // The preparation: before a step up the voice first dips away from it, and
    // comes back up into the glide. With the overshoot, the same movement.
    fn preparation_at(&self, ms: f64) -> f64 {
        let Some(note_before) = self.from_midi.filter(|_| self.prepares()) else { return 0.0 };
        let amount = self.overshoot.clamp(0.0, 100.0) / 100.0;
        let size = ((self.midi - note_before) * PREPARATION_SHARE * amount).min(0.6);
        let glide = self.glide();
        let (from, to) = (-glide - PREPARATION_MS, -glide + 20.0);
        if ms <= from || ms >= to {
            return 0.0;
        }
        let bump = (PI * (ms - from) / (to - from)).sin();
        -size * bump * bump
    }

    // The scoop (shakuri): a high, long note reached for from below. After a
    // rest it starts under the note and rises onto it; followed on from below,
    // its glide lags beneath its path and catches up.
    fn scoop_at(&self, ms: f64) -> f64 {
        let depth = self.scoop_depth();
        if depth <= 0.0 {
            return 0.0;
        }
        if self.from_midi.is_none() {
            // A little ahead of the note, as singers do; flicked up fast and
            // landing softly.
            let u = ((ms + 20.0) / SCOOP_MS).clamp(0.0, 1.0);
            return -depth * (1.0 - u) * (1.0 - u);
        }
        let glide = self.glide();
        let u = ((ms + glide) / (glide + SCOOP_MS)).clamp(0.0, 1.0);
        -depth * (PI * u).sin()
    }

    /// The line without the vibrato: what a drawn pitch is measured from, so
    /// that drawing does not iron the vibrato out.
    pub fn glided_at(&self, ms: f64) -> f64 {
        let mut line = self.midi;
        if let Some(from) = self.from_midi {
            let glide = self.glide();
            let a = if glide <= 0.0 {
                if ms >= 0.0 { 1.0 } else { 0.0 }
            } else {
                ((ms + glide) / (2.0 * glide)).clamp(0.0, 1.0)
            };
            let eased = 0.5 - 0.5 * (PI * a).cos();
            line = from + (self.midi - from) * eased;
        }
        line + self.preparation_at(ms) + self.overshoot_at(ms) + self.scoop_at(ms)
    }

    // The vibrato alone, in semitones. Its depth and speed as set, for a note
    // around the middle of a voice and a second long: shallower and faster
    // higher up, shallower and slower held longer, and quickening by up to 12%
    // over a note's last 400 ms. Into a step up, its speed is evened so that
    // the line is on the vibrato's rise as the next note's takes over; into
    // any next note, it fades out as that one's line takes over.
    fn vibrato_at(&self, ms: f64) -> f64 {
        let mut depth = self.vibrato.clamp(0.0, 100.0) * 0.005;
        let held = ms - VIBRATO_DELAY_MS;
        if depth <= 0.0 || held <= 0.0 {
            return 0.0;
        }

        let mut hz = self.vibrato_hz.clamp(3.0, 8.0);
        let above = self.midi - 65.0;
        depth *= (1.0 - 0.01 * above).clamp(0.8, 1.2);
        hz *= (1.0 + 0.004 * above).clamp(0.92, 1.08);

        if self.length_ms > 0.0 {
            let seconds = self.length_ms / 1000.0;
            depth *= (1.1 - 0.1 * seconds).clamp(0.85, 1.1);
            hz *= (1.03 - 0.03 * seconds).clamp(0.94, 1.03);
        }

        const QUICKEN_MS: f64 = 400.0;
        const QUICKEN_SHARE: f64 = 0.12;
        let end_held = if self.length_ms > 0.0 { self.length_ms - VIBRATO_DELAY_MS } else { -1.0 };
        // Cycles gone by a held time, the quickening counted in.
        let cycles_at = |h: f64, rate: f64| {
            let mut extra = 0.0;
            if end_held > 0.0 {
                let from = end_held - QUICKEN_MS;
                if h > from {
                    let inside = h.min(end_held) - from;
                    extra = QUICKEN_SHARE * (inside * inside / (2.0 * QUICKEN_MS) + (h - end_held).max(0.0));
                }
            }
            rate * (h + extra) / 1000.0
        };

        if let Some(handover) = self.handover_ms {
            if self.after_midi.is_some_and(|after| after > self.midi) {
                let at_handover = cycles_at(handover - VIBRATO_DELAY_MS, hz);
                let whole = at_handover.round();
                if at_handover > 1.0 && whole >= 1.0 {
                    hz *= (whole / at_handover).clamp(0.85, 1.15);
                }
            }
            // Out to nothing where the next note's line takes over, so the two
            // meet without a step whatever the phase.
            depth *= ((handover - ms) / VIBRATO_HANDOVER_MS).clamp(0.0, 1.0);
        }

        let grown = (held / VIBRATO_GROW_MS).min(1.0);
        depth * grown * (TAU * cycles_at(held, hz)).sin()
    }

    pub fn at(&self, ms: f64) -> f64 {
        self.glided_at(ms) + self.vibrato_at(ms)
    }
}

/// The line pulled `snap` (0..100) of the way onto the nearest semitone, as a
/// hard-tuned voice's is: at 100 a glide is a staircase, the pitch jumping
/// from one semitone to the next -- the "kero kero" voice -- and a vibrato,
/// never wider than half a semitone, is ironed flat. Applied last, to what is
/// sung: drawn pitch and the recording's own wobble (Modulation) included.
pub fn snapped(midi: f64, snap: f64) -> f64 {
    midi + (midi.round() - midi) * (snap.clamp(0.0, 100.0) / 100.0)
}

/// The pitch a note is sung at, over to the next note's line from where that
/// one's glide begins. Times are ms from the note's start.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Line {
    note: Shape,
    next: Option<(Shape, f64)>,
}

impl Line {
    /// `next`, when there is a next note to glide into: its pitch, its start,
    /// and its glide.
    pub fn new(note: Shape, next: Option<(f64, f64, f64)>) -> Line {
        let mut note = note;
        let next = next.map(|(midi, start, glide_ms)| {
            let next = Shape {
                midi,
                from_midi: Some(note.midi),
                glide_ms,
                vibrato_hz: 5.5,
                overshoot: note.overshoot,
                before_midi: Some(note.midi),
                ..Shape::default()
            };
            note.handover_ms = Some(start - next.lead());
            (next, start)
        });
        Line { note, next }
    }

    pub fn at(&self, ms: f64) -> f64 {
        match &self.next {
            Some((next, start)) if ms >= start - next.lead() => next.at(ms - start),
            _ => self.note.at(ms),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn near(a: f64, b: f64) -> bool {
        (a - b).abs() < 1.0e-9
    }

    fn range(shape: &Shape, from: i32, to: i32) -> (f64, f64) {
        let line = (from..to).map(|ms| shape.glided_at(f64::from(ms)));
        line.fold((f64::MAX, f64::MIN), |(low, high), v| (low.min(v), high.max(v)))
    }

    #[test]
    fn a_note_is_glided_into_from_the_one_before() {
        let shape = Shape { midi: 64.0, from_midi: Some(60.0), glide_ms: 50.0, vibrato: 100.0, vibrato_hz: 5.5, ..Shape::default() };
        assert_eq!((shape.glided_at(-50.0), shape.glided_at(50.0)), (60.0, 64.0));
        assert!(near(shape.glided_at(0.0), 62.0)); // halfway on the beat
        assert_eq!(shape.vibrato_at(VIBRATO_DELAY_MS), 0.0); // not before it settles
        let widest = (0..2000).map(|ms| shape.vibrato_at(f64::from(ms)).abs()).fold(0.0, f64::max);
        assert!((0.45..0.6).contains(&widest), "{widest}");
        let alone = Shape { from_midi: None, ..shape };
        assert_eq!(alone.glided_at(-50.0), 64.0); // nothing to glide from
    }

    #[test]
    fn snapping_pulls_onto_the_semitones() {
        assert_eq!((snapped(60.3, 0.0), snapped(60.3, 100.0), snapped(60.7, 100.0)), (60.3, 60.0, 61.0));
        assert!(near(snapped(60.4, 50.0), 60.2));
    }

    /// Up: a dip before it, past it, and settled. Down: lighter, no dip.
    #[test]
    fn a_leap_overshoots_and_is_prepared() {
        let leap = Shape { midi: 64.0, from_midi: Some(60.0), glide_ms: 40.0, overshoot: 100.0, ..Shape::default() };
        let (low, high) = range(&leap, -200, 200);
        assert!(high > 64.3 && high < 65.0 && low < 59.9 && low > 59.4, "{low} {high}");
        assert!(near(leap.glided_at(130.0), 64.0) && near(leap.glided_at(-leap.lead()), 60.0));
        assert_eq!(leap.lead(), 40.0 + PREPARATION_MS);

        let fall = Shape { midi: 60.0, from_midi: Some(64.0), ..leap };
        let (low, _) = range(&fall, 0, 200);
        assert!(low < 59.9 && 60.0 - low < high - 64.0, "{low}");
        assert_eq!((fall.glide(), fall.lead(), fall.preparation_at(-100.0)), (36.0, 36.0, 0.0));
    }

    /// Only into a long note, higher than the one before, not lower than the
    /// one after.
    #[test]
    fn a_high_long_note_is_scooped_into() {
        let high = Shape { midi: 67.0, before_midi: Some(64.0), length_ms: 800.0, scoop: 100.0, ..Shape::default() };
        assert!(near(high.glided_at(-30.0), 65.8)); // 1.2 under, a little ahead
        assert!(high.glided_at(0.0) > 66.3 && high.glided_at(40.0) < 67.0 && near(high.glided_at(60.0), 67.0));
        for flat in [
            Shape { before_midi: Some(69.0), ..high },
            Shape { after_midi: Some(69.0), ..high },
            Shape { length_ms: 200.0, ..high },
        ] {
            assert_eq!(flat.scoop_at(0.0), 0.0);
        }
        // Followed on from below, it reaches up instead of overshooting.
        let leap = Shape { from_midi: Some(64.0), glide_ms: 40.0, overshoot: 100.0, ..high };
        assert!(leap.glided_at(40.0) < Shape { scoop: 0.0, ..leap }.glided_at(40.0));
        assert_eq!(leap.overshoot_at(65.0), 0.0);
    }

    /// Into a step up, the vibrato is on its rise as it hands over, and gone
    /// by then.
    #[test]
    fn a_vibrato_hands_over_to_the_next_note() {
        let held = Shape { midi: 65.0, vibrato: 100.0, vibrato_hz: 5.5, length_ms: 900.0, after_midi: Some(67.0), handover_ms: Some(860.0), ..Shape::default() };
        assert_eq!((held.vibrato_at(860.0), held.vibrato_at(900.0)), (0.0, 0.0));
        assert!(held.vibrato_at(700.0) != 0.0);
        let (at, after) = (held.vibrato_at(850.0), held.vibrato_at(851.0));
        assert!(at < 0.0 && after > at, "{at} {after}"); // rising through the note's pitch
    }

    #[test]
    fn the_line_hands_over_to_the_next_note() {
        let line = Line::new(Shape { midi: 64.0, glide_ms: 40.0, ..Shape::default() }, Some((67.0, 660.0, 40.0)));
        assert!(near(line.at(300.0), 64.0) && near(line.at(660.0), 65.5) && near(line.at(720.0), 67.0));
    }
}
