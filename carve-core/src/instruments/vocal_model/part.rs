//! A whole part planned ahead, off the audio thread: how each note is sung,
//! from the shape of the melody (`auto_express`), then each mora's moves
//! (score.rs), carrying on from the one before it.

use super::bend::{self, Curve};
use super::score::{
    END_NONE, END_UP, EventList, Expression, Mora, PHRASE_GAP, PhoneSpan, PlanState, SPAN_CONSONANT, SPAN_HELD, SPAN_VOWEL, SungNote,
    plan_and_describe,
};
use super::synth::Event;

/// A note of a part as the app has it, and the moras it is sung as
/// (lyric.rs's read_part).
#[derive(Clone, Debug, PartialEq)]
pub struct PartNote {
    /// Seconds, on the part's clock.
    pub start: f64,
    pub length: f64,
    pub midi: i32,
    /// Scales the note's dynamics: 100 is as planned.
    pub velocity: i32,
    /// Two or more share the note out between them; none, and it is silent.
    pub moras: Vec<Mora>,
}

/// A part planned: each note's events at absolute times on the part's clock,
/// and, when asked for, its sounds.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct PlannedPart {
    pub events: Vec<Vec<Event>>,
    pub sounds: Vec<Vec<PhoneSpan>>,
}

// std::min and std::max, as score.rs has them.
fn smin(a: f64, b: f64) -> f64 {
    if b < a { b } else { a }
}

fn smax(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}

/// The expression for every mora of a score, from the shape of its phrases
/// (a gap of more than 0.12s ends one). `strength` 0 sings it as written.
pub fn auto_express(notes: &[SungNote], strength: f64) -> Vec<Expression> {
    let k = strength;
    let mut out = vec![Expression::default(); notes.len()];
    let mut from = 0;
    for i in 1..=notes.len() {
        if i == notes.len() || notes[i].t - (notes[i - 1].t + notes[i - 1].dur) > PHRASE_GAP {
            express_phrase(&notes[from..i], k, &mut out[from..i]);
            from = i;
        }
    }
    out
}

fn express_phrase(notes: &[SungNote], k: f64, out: &mut [Expression]) {
    let len = notes.len();
    let mut top = -1;
    let mut top_i = 0;
    for (j, n) in notes.iter().enumerate() {
        if n.midi > top || (n.midi == top && n.dur > notes[top_i].dur) {
            top = n.midi;
            top_i = j;
        }
    }

    let mut prev_scoop = false;
    for (j, n) in notes.iter().enumerate() {
        let first = j == 0;
        let last = j == len - 1;
        let up = if first { 0 } else { n.midi - notes[j - 1].midi };
        let next_up = if last { 0 } else { notes[j + 1].midi - n.midi };
        let plain = matches!(n.mora.v, b'-' | b'Q' | b'N');
        let peak = !first && up > 0 && next_up <= 0;

        // A scoop up from below, only where there is room for one: the start
        // of a phrase, a leap up of 3 semitones or more, a long note reached
        // by going up. Never two running unless leaping.
        let room = smin(1.0, smax(0.0, (n.dur - 0.16) / 0.3));
        let mut scoop = 0.0;
        if !plain && first && n.dur >= 0.15 {
            scoop = 0.5 + 0.8 * room;
        } else if !plain && n.dur >= 0.22 {
            if up >= 3 {
                scoop = smin(1.3, 0.35 + 0.13 * f64::from(up)) * (0.5 + 0.5 * room);
            } else if n.dur >= 0.45 && up > 0 && (peak || last) {
                scoop = 0.45 + 0.25 * room;
            } else if n.dur >= 0.9 && up == 0 {
                scoop = 0.4;
            }
            if scoop > 0.0 && prev_scoop && up < 5 {
                scoop = 0.0;
            }
        }
        prev_scoop = scoop > 0.0;

        // Overshoot past the target on a leap; none on a short note.
        let au = f64::from(up.abs());
        let mut over = if up.abs() >= 3 {
            smin(0.8, 0.2 + 0.07 * au)
        } else if up != 0 {
            0.08 * au
        } else {
            0.0
        };
        over *= smin(1.0, smax(0.0, (n.dur - 0.12) / 0.25)) * if up < 0 { 0.6 } else { 1.0 };
        if scoop > 0.0 {
            over = smax(over, 0.25 * room);
        }

        // Accent: the phrase's peak and its start.
        let accent = if j == top_i || first {
            1.0
        } else if peak && n.dur >= 0.2 {
            0.6
        } else {
            0.0
        };

        // The end: short ones flick up and stop; long ones just fade. (Not
        // falling away of their own accord: a fall is a choice of the
        // song's, not something every long last note should do.)
        let end = if last && !plain && n.dur < 0.75 { END_UP } else { END_NONE };

        let vib = if n.dur >= 0.5 { if last { 1.0 } else { 0.7 } } else { 0.0 };

        // Dynamics: growing towards the phrase's peak.
        let along = |j: usize| if len > 1 { j as f64 / (len - 1) as f64 } else { 0.5 };
        let arc = 1.0 - 0.22 * smin(1.0, (along(j) - along(top_i)).abs() * 1.6);

        out[j] = Expression {
            scoop: scoop * k,
            accent: accent * k,
            end: if k > 0.0 { end } else { END_NONE },
            end_depth: k,
            vib: if k > 0.0 {
                vib * (0.6 + 0.4 * k)
            } else if n.dur >= 0.6 {
                0.6
            } else {
                0.0
            },
            g: 1.0 + k * ((arc - 1.0) + 0.2 * accent - 0.04),
            bounce: k,
            over: over * k,
        };
    }
}

// How much of its note a mora takes, beside the others on it: a stressed
// syllable longer, a weak one shorter.
fn weight(m: &Mora) -> f64 {
    match (m.en, m.stress) {
        (0, _) => 1.0,
        (_, 1) => 1.3,
        (_, 2) => 1.1,
        _ => 0.7,
    }
}

/// A part's notes, in singing order, planned. `center` is the voice's
/// (Synth::center), `strength` the expression's, `speed` how quickly it moves
/// into every note (SungNote's). `describe` for the sounds as well. `drawn` is
/// the pitch drawn over it (bend.rs), empty for none.
pub fn plan_part(notes: &[PartNote], center: f64, strength: f64, speed: f64, describe: bool, drawn: &Curve) -> PlannedPart {
    let mut sung = Vec::new();
    let mut source = Vec::new();
    for (k, n) in notes.iter().enumerate() {
        let mut sum = 0.0;
        for m in &n.moras {
            sum += weight(m);
        }
        let mut at = 0.0;
        for m in &n.moras {
            let dur = n.length * weight(m) / sum;
            sung.push(SungNote { t: n.start + at, dur, midi: n.midi, mora: *m, speed, ..SungNote::default() });
            source.push(k);
            at += dur;
        }
    }

    let expressions = auto_express(&sung, strength);
    for ((s, x), k) in sung.iter_mut().zip(expressions).zip(&source) {
        s.has_expression = 1;
        s.x = x;
        s.x.g *= f64::from(notes[*k].velocity) / 100.0;
    }

    let mut events = vec![Vec::new(); notes.len()];
    let mut st = PlanState::default();
    let mut list = EventList::default();
    let mut sounds = Vec::new();
    let mut sound_source = Vec::new();
    for i in 0..sung.len() {
        list.size = 0;
        let prev = i.checked_sub(1).map(|p| &sung[p]);
        plan_and_describe(&sung[i], prev, sung.get(i + 1), &mut st, center, &mut list, describe.then_some(&mut sounds));
        events[source[i]].extend_from_slice(list.as_slice());
        sound_source.resize(sounds.len(), source[i]);
    }

    bend::apply(&mut events, notes, drawn);

    let mut per_note = vec![Vec::new(); if describe { notes.len() } else { 0 }];
    settle_sounds(&mut sounds);
    for (sound, k) in sounds.into_iter().zip(sound_source) {
        per_note[k].push(sound);
    }
    PlannedPart { events, sounds: per_note }
}

fn settle_sounds(sounds: &mut [PhoneSpan]) {
    // A vowel sounds until the next sound starts: the consonants of the
    // syllable after it come in under its end.
    for i in 1..sounds.len() {
        let next = sounds[i].start;
        let s = &mut sounds[i - 1];
        if s.kind != SPAN_CONSONANT && next < s.end {
            s.end = smax(s.start, next);
        }
    }

    // A held vowel is named as the one it holds on (ow, not the uh its glide
    // ended on).
    let mut last = None;
    for s in sounds {
        if s.kind == SPAN_VOWEL {
            last = Some((s.v, s.v2));
        } else if s.kind == SPAN_HELD
            && let Some((v, v2)) = last
        {
            s.v = v;
            if s.v2 == 0 {
                s.v2 = v2;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn note(start: f64, length: f64, midi: i32, moras: &[Mora]) -> PartNote {
        PartNote { start, length, midi, velocity: 100, moras: moras.to_vec() }
    }

    #[test]
    fn a_note_with_nothing_to_sing_is_silent_and_the_rest_sing() {
        let a = Mora::default();
        let p = plan_part(&[note(0.0, 0.5, 60, &[a]), note(0.5, 0.5, 62, &[]), note(1.0, 0.5, 64, &[a])], 60.0, 1.0, 1.0, true, &[]);
        assert!(!p.events[0].is_empty() && p.events[1].is_empty() && !p.events[2].is_empty());
        assert!(p.sounds[1].is_empty());
        assert_eq!(p.sounds[0].len(), 1);
    }

    /// Asking for the sounds changes nothing that is sung.
    #[test]
    fn describing_is_planning() {
        let ka = Mora { c: 1, ..Mora::default() };
        let friends = Mora { c: 28, v: 4, en: 1, n_pre: 1, pre: [11, 0, 0], n_coda: 3, coda: [17, 4, 8, 0], ..Mora::default() };
        let notes = [note(0.1, 0.4, 60, &[ka, ka]), note(0.5, 0.8, 67, &[friends])];
        let plain = plan_part(&notes, 60.0, 1.0, 2.0, false, &[]);
        let described = plan_part(&notes, 60.0, 1.0, 2.0, true, &[]);
        assert_eq!(plain.events, described.events);
        assert!(plain.sounds.is_empty());
        // か か (a consonant and a vowel each), then f r eh n d z.
        assert_eq!(described.sounds.iter().map(Vec::len).collect::<Vec<_>>(), [4, 6]);
        for s in described.sounds.concat().windows(2) {
            assert!(s[0].start <= s[1].start);
        }
    }

    /// Strength 0 sings it as written: no scoops, no accents.
    #[test]
    fn no_strength_adds_nothing() {
        let notes = [SungNote { dur: 0.6, ..SungNote::default() }, SungNote { t: 0.6, dur: 0.6, midi: 67, ..SungNote::default() }];
        for x in auto_express(&notes, 0.0) {
            assert_eq!((x.scoop, x.accent, x.end, x.over, x.g), (0.0, 0.0, END_NONE, 0.0, 1.0));
        }
        assert!(auto_express(&notes, 1.0)[1].scoop > 0.0);
    }
}
