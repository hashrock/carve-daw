//! Where a UTAU singer's recordings sit around one of its notes: which entries
//! sing it, where each one's sound starts and ends, and how it overlaps the
//! sound before. One definition, for the synthesis and for what draws it (the
//! piano roll's phoneme band, the web page).
//!
//! Times are in ms from the note's start; negative is before it.

use super::arpasing::CONSONANT_MS;
use super::phones::{NotePhones, Phone};
use super::voicebank::{Entry, Oto, Tone, Voicebank};

/// A note left to fade with nothing after it does so over this long, at most
/// half the note; one with nothing before it fades in over ATTACK_MS.
const RELEASE_MS: f64 = 30.0;
const ATTACK_MS: f64 = 5.0;

/// A note's own adjustments: needed for the note itself and for the one before
/// it, whose sound ends under this one's head.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Timing {
    /// -100..100: the consonant 0.5x..2x as long, UTAU's consonant velocity.
    pub consonant: i32,
    /// Added to the oto.ini's.
    pub preutter_ms: i32,
    pub overlap_ms: i32,
}

/// One recording, placed.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Part {
    /// How much longer the consonant is sung than it was recorded.
    pub stretch: f64,
    /// The preutterance as the note asks for it (stretched, with the note's
    /// offset): where the anchor falls before any shortening.
    pub asked_preutter_ms: f64,
    /// The preutterance point: the note's start, or a VC's consonant.
    pub anchor_ms: f64,
    /// As sung, after UTAU's at-most-half rule.
    pub preutter_ms: f64,
    pub overlap_ms: f64,
    /// Where its sound stops.
    pub end_ms: f64,
    pub fade_in_ms: f64,
    pub fade_out_ms: f64,
}

impl Part {
    pub fn start_ms(&self) -> f64 {
        self.anchor_ms - self.preutter_ms
    }

    /// Where its consonant (the entry's fixed part, `consonant_ms` long) ends
    /// and the vowel, which is stretched to fill the note, begins. As the
    /// synthesis reads it (Oto::region): a shortened preutterance enters the
    /// recording later, taking that much off the fixed part.
    pub fn consonant_end_ms(&self, consonant_ms: f64) -> f64 {
        let shift = ((self.asked_preutter_ms - self.preutter_ms) / self.stretch).max(0.0);
        self.start_ms() + (consonant_ms - shift).max(0.0) * self.stretch
    }

    /// Where the sound before gives way to it.
    fn head_end_ms(&self) -> f64 {
        self.start_ms() + self.overlap_ms
    }

    /// Ends it where `next` takes over.
    fn end_under(&mut self, next: &Part) {
        self.end_ms = next.head_end_ms();
        self.fade_out_ms = next.overlap_ms.max(0.0);
    }
}

/// A recording with the note's own adjustments, its preutterance point at
/// `anchor_ms`, `previous_ms` after the sound before it when there is one.
pub fn place(oto: &Oto, timing: Timing, anchor_ms: f64, previous_ms: Option<f64>) -> Part {
    let stretch = 2f64.powf(f64::from(timing.consonant.clamp(-100, 100)) / 100.0);
    let asked = (oto.preutter_ms * stretch + f64::from(timing.preutter_ms)).max(0.0);
    let overlap = oto.overlap_ms * stretch + f64::from(timing.overlap_ms);
    let mut part = Part { stretch, asked_preutter_ms: asked, anchor_ms, preutter_ms: asked, overlap_ms: overlap, ..Part::default() };

    // UTAU's own rule for a part that follows a short one: the preutterance
    // and overlap together may take at most half the part before, and are
    // shrunk in proportion to fit.
    let taken = asked - overlap;
    if let Some(allowed) = previous_ms.map(|ms| ms * 0.5)
        && taken > allowed
        && taken > 0.0
    {
        let factor = (allowed / taken).max(0.0);
        part.preutter_ms *= factor;
        part.overlap_ms *= factor;
    }
    part.fade_in_ms = previous_ms.map_or(ATTACK_MS, |_| part.overlap_ms.max(ATTACK_MS));
    part
}

#[derive(Clone, Copy, Debug)]
pub struct Note<'a> {
    pub lyric: &'a str,
    pub tone: Tone,
    pub length_ms: f64,
    pub timing: Timing,
    /// The note straight before, and the one straight after.
    pub previous: Option<Previous<'a>>,
    pub next: Option<Next<'a>>,
}

#[derive(Clone, Copy, Debug)]
pub struct Previous<'a> {
    pub lyric: &'a str,
    pub length_ms: f64,
}

#[derive(Clone, Copy, Debug)]
pub struct Next<'a> {
    pub lyric: &'a str,
    pub tone: Tone,
    pub start_ms: f64,
    pub timing: Timing,
}

/// The recordings that sing a note, each with its entry's number: the note's
/// own, then a CVVC bank's VC into the next note's consonant. None when the
/// bank cannot sing the lyric.
pub fn lay_out(bank: &Voicebank, note: &Note) -> Vec<(usize, Part)> {
    let times = |entry: usize| &bank.entries()[entry].times;
    let Some(entry) = bank.resolve(note.lyric, note.previous.map_or("", |p| p.lyric), note.tone) else { return Vec::new() };
    let mut main = place(times(entry), note.timing, 0.0, note.previous.map(|p| p.length_ms));
    let mut vc = None;

    // Where this note's sound ends: under the next note's head when one
    // follows straight on -- that note's own sound starts its preutterance
    // before it, and the two overlap by its overlap -- or at its own end,
    // fading.
    main.end_ms = note.length_ms;
    main.fade_out_ms = RELEASE_MS.min(note.length_ms * 0.5);
    if let Some(next) = note.next
        && let Some(next_entry) = bank.resolve(next.lyric, note.lyric, next.tone)
    {
        let head = place(times(next_entry), next.timing, next.start_ms, Some(note.length_ms));
        let mut under = head;

        // A CVVC bank's VC part, between this note's vowel and the next one's
        // consonant: its own consonant starts where the next note's sound
        // does, so the two run on, never in the first half of the note, which
        // is its vowel's. UTAU's rule shortens it against the note's own CV,
        // what comes before it.
        if let Some(vc_entry) = bank.resolve_vc(note.lyric, next.lyric, note.tone) {
            let anchor = head.start_ms().max(note.length_ms * 0.5);
            let mut part = place(times(vc_entry), Timing::default(), anchor, Some(anchor));
            part.end_ms = anchor.max(head.head_end_ms());
            part.fade_out_ms = head.overlap_ms.max(ATTACK_MS);
            under = part;
            vc = Some((vc_entry, part));
        }
        main.end_under(&under);
    }
    main.end_ms = main.end_ms.max(10.0);
    std::iter::once((entry, main)).chain(vc).collect()
}

/// A note of an English or a Korean bank: its recordings as phones.rs places
/// them take the place of the lyrics. The note's own timing adjusts the first;
/// the consonant's length, all of them.
#[derive(Clone, Copy, Debug)]
pub struct PhonesNote<'a> {
    pub phones: &'a NotePhones,
    pub tone: Tone,
    pub length_ms: f64,
    pub timing: Timing,
    /// Of the note `phones.after` is part of.
    pub next_tone: Tone,
    pub next_timing: Timing,
}

/// A recording as it is sung: an entry's, but for the times of one that holds
/// a vowel on.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Sung {
    pub entry: i32,
    pub times: Oto,
    pub part: Part,
}

/// A held note's recording: the vowel's own, entered past its consonant, so
/// the vowel goes on rather than starting again -- in under a short crossfade
/// with the sound before. As it is, for one too short to hold anything.
fn held_part_of(vowel: &Entry) -> Oto {
    const CROSSFADE_MS: f64 = 30.0;
    let times = vowel.times;
    let shift = times.consonant_ms.max(times.preutter_ms);
    let offset_ms = times.offset_ms + shift;
    // A cutoff measured from the offset (negative) moves with it.
    let from_offset = times.cutoff_ms < 0.0;
    if from_offset && -times.cutoff_ms - shift < CROSSFADE_MS * 3.0
        || vowel.end_limit_ms > 0.0 && vowel.end_limit_ms - offset_ms < CROSSFADE_MS * 3.0
    {
        return times;
    }
    let cutoff_ms = if from_offset { times.cutoff_ms + shift } else { times.cutoff_ms };
    Oto { offset_ms, cutoff_ms, consonant_ms: CROSSFADE_MS, preutter_ms: CROSSFADE_MS, overlap_ms: CROSSFADE_MS }
}

/// The recordings that sing a note of an English or a Korean bank: each with
/// its preutterance point on its phone's anchor, shortened by UTAU's rule
/// against the one before, and ending under the head of the one after.
pub fn lay_out_phones(bank: &Voicebank, note: &PhonesNote) -> Vec<Sung> {
    let recording = |phone: &Phone, tone| {
        let entry = if phone.alias.is_empty() {
            bank.resolve_diphone(&phone.previous, &phone.symbol, tone)
        } else {
            bank.lookup(&phone.alias, tone)
        }?;
        let found = &bank.entries()[entry];
        Some((entry as i32, if phone.holds { held_part_of(found) } else { found.times }))
    };

    let NotePhones { phones, before, after } = note.phones;
    let mut previous = before.as_ref().map(|p| p.anchor_ms);
    let mut sung: Vec<Sung> = Vec::new();
    for phone in phones {
        // A step the bank cannot sing is left out; its neighbours close up.
        let Some((entry, times)) = recording(phone, note.tone) else { continue };
        let timing = if sung.is_empty() { note.timing } else { Timing { consonant: note.timing.consonant, ..Timing::default() } };
        let part = place(&times, timing, phone.anchor_ms, previous.map(|ms| phone.anchor_ms - ms));
        if let Some(last) = sung.last_mut() {
            last.part.end_under(&part);
        }
        previous = Some(phone.anchor_ms);
        sung.push(Sung { entry, times, part });
    }

    let Some(last) = sung.last_mut() else { return sung };
    let part = &mut last.part;
    if let Some((phone, (_, times))) = after.as_ref().and_then(|phone| Some((phone, recording(phone, note.next_tone)?))) {
        let head = place(&times, note.next_timing, phone.anchor_ms, Some(phone.anchor_ms - part.anchor_ms));
        part.end_under(&head);
    } else {
        // The last sound into silence ("ow -"): its recording's fixed part,
        // the fade out of the vowel, at least a step.
        part.end_ms = (part.anchor_ms + CONSONANT_MS).max(part.consonant_end_ms(last.times.consonant_ms));
        part.fade_out_ms = RELEASE_MS.min((part.end_ms - part.start_ms()) * 0.5);
        // A vowel with its step out missing from the bank: held to the note's
        // end, as a note of a Japanese bank is.
        if phones.last().is_some_and(|phone| phone.symbol != "-") {
            part.end_ms = part.end_ms.max(note.length_ms);
        }
    }
    for Sung { part, .. } in &mut sung {
        part.end_ms = part.end_ms.max(part.start_ms() + 10.0);
    }
    sung
}

#[cfg(test)]
mod tests {
    use super::*;

    const NOTE: Note = Note { lyric: "か", tone: Tone { midi: 60, color: 0 }, length_ms: 500.0, timing: Timing { consonant: 0, preutter_ms: 0, overlap_ms: 0 }, previous: None, next: None };
    const NEXT: Next = Next { lyric: "か", tone: NOTE.tone, start_ms: 500.0, timing: NOTE.timing };

    fn bank() -> Voicebank {
        Voicebank::new(&[("", "ka.wav=か,0,60,-400,40,10\nku.wav=く,0,60,-400,40,10\nuk.wav=u k,0,60,-200,50,20")], "", "")
    }

    #[test]
    fn a_note_ends_under_the_head_of_the_next() {
        let alone = lay_out(&bank(), &NOTE);
        assert_eq!(alone.len(), 1);
        let part = alone[0].1;
        assert_eq!((part.start_ms(), part.end_ms, part.fade_in_ms, part.fade_out_ms), (-40.0, 500.0, 5.0, 30.0));

        let followed = lay_out(&bank(), &Note { next: Some(NEXT), ..NOTE });
        assert_eq!((followed.len(), followed[0].1.end_ms, followed[0].1.fade_out_ms), (1, 470.0, 10.0));
        assert!(lay_out(&bank(), &Note { lyric: "た", ..NOTE }).is_empty());
    }

    #[test]
    fn a_vc_runs_into_the_next_consonant() {
        let parts = lay_out(&bank(), &Note { lyric: "く", next: Some(NEXT), ..NOTE });
        let [(0 | 1, main), (2, vc)] = parts[..] else { panic!("{parts:?}") };
        assert_eq!((vc.anchor_ms, vc.start_ms(), vc.end_ms, vc.fade_in_ms, vc.fade_out_ms), (460.0, 410.0, 470.0, 20.0, 10.0));
        assert_eq!((main.end_ms, main.fade_out_ms), (430.0, 20.0));
    }

    #[test]
    fn a_word_is_laid_out_step_by_step() {
        let bank = Voicebank::new(&[("", "1=- b,0,80,-300,50,10\n2=b ao,0,100,-400,60,20\n4=ao -,0,120,-300,40,20")], "", "");
        let phone = |previous: &str, symbol: &str, anchor_ms, holds| {
            Phone { previous: previous.into(), symbol: symbol.into(), anchor_ms, holds, ..Phone::default() }
        };
        let step = [phone("-", "b", -60.0, false), phone("b", "ao", 0.0, false), phone("ao", "zz", 300.0, false), phone("ao", "-", 500.0, false)];
        let lay = |phones: &[Phone]| {
            let phones = NotePhones { phones: phones.to_vec(), ..NotePhones::default() };
            let timing = Timing::default();
            lay_out_phones(&bank, &PhonesNote { phones: &phones, tone: 60.into(), length_ms: 500.0, timing, next_tone: 60.into(), next_timing: timing })
        };

        // "ao zz" is not there. "b ao" has 60 ms after "- b": it may take 30.
        let sung = lay(&step);
        let [b, ao, end] = &sung[..] else { panic!("{sung:?}") };
        assert_eq!((b.entry, ao.entry, end.entry, b.part.start_ms()), (0, 1, 2, -110.0));
        assert_eq!(ao.part.preutter_ms - ao.part.overlap_ms, 30.0);
        assert_eq!((b.part.end_ms, ao.part.end_ms), (ao.part.head_end_ms(), end.part.head_end_ms()));
        assert_eq!((end.part.end_ms, end.part.fade_out_ms), (580.0, 30.0));

        // Held: past its consonant. With no way out, to the note's end.
        let held = lay(&[phone("b", "ao", 0.0, true)]);
        assert_eq!((held[0].times.offset_ms, held[0].times.cutoff_ms, held[0].times.preutter_ms), (100.0, -300.0, 30.0));
        assert_eq!((held[0].part.end_ms, lay(&[]).len()), (500.0, 0));
    }

    /// A short note before gives up at most half of itself.
    #[test]
    fn a_short_note_shortens_what_follows() {
        let oto = Oto { preutter_ms: 40.0, overlap_ms: 10.0, ..Oto::default() };
        let part = place(&oto, Timing::default(), 0.0, Some(30.0));
        assert_eq!((part.asked_preutter_ms, part.preutter_ms, part.overlap_ms, part.fade_in_ms), (40.0, 20.0, 5.0, 5.0));
        let stretched = place(&oto, Timing { consonant: 100, preutter_ms: -20, overlap_ms: 5 }, 100.0, None);
        assert_eq!((stretched.stretch, stretched.start_ms(), stretched.overlap_ms), (2.0, 40.0, 25.0));
    }
}
