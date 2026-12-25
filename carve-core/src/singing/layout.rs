//! Where a UTAU singer's recordings sit around one of its notes: which entries
//! sing it, where each one's sound starts and ends, and how it overlaps the
//! sound before. One definition, for the synthesis and for what draws it (the
//! piano roll's phoneme band, the web page).
//!
//! Times are in ms from the note's start; negative is before it. An English or
//! a Korean bank's notes are laid out by the app still (src/voice/UtauLayout.cpp),
//! each recording placed by `place`.

use super::voicebank::{Oto, Voicebank};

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

    /// Where the sound before gives way to it.
    fn head_end_ms(&self) -> f64 {
        self.start_ms() + self.overlap_ms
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
    pub midi: i32,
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
    pub midi: i32,
    pub start_ms: f64,
    pub timing: Timing,
}

/// The recordings that sing a note, each with its entry's number: the note's
/// own, then a CVVC bank's VC into the next note's consonant. None when the
/// bank cannot sing the lyric.
pub fn lay_out(bank: &Voicebank, note: &Note) -> Vec<(usize, Part)> {
    let times = |entry: usize| &bank.entries()[entry].times;
    let Some(entry) = bank.resolve(note.lyric, note.previous.map_or("", |p| p.lyric), note.midi) else { return Vec::new() };
    let mut main = place(times(entry), note.timing, 0.0, note.previous.map(|p| p.length_ms));
    let mut vc = None;

    // Where this note's sound ends: under the next note's head when one
    // follows straight on -- that note's own sound starts its preutterance
    // before it, and the two overlap by its overlap -- or at its own end,
    // fading.
    main.end_ms = note.length_ms;
    main.fade_out_ms = RELEASE_MS.min(note.length_ms * 0.5);
    if let Some(next) = note.next
        && let Some(next_entry) = bank.resolve(next.lyric, note.lyric, next.midi)
    {
        let head = place(times(next_entry), next.timing, next.start_ms, Some(note.length_ms));
        let mut under = head;

        // A CVVC bank's VC part, between this note's vowel and the next one's
        // consonant: its own consonant starts where the next note's sound
        // does, so the two run on, never in the first half of the note, which
        // is its vowel's. UTAU's rule shortens it against the note's own CV,
        // what comes before it.
        if let Some(vc_entry) = bank.resolve_vc(note.lyric, next.lyric, note.midi) {
            let anchor = head.start_ms().max(note.length_ms * 0.5);
            let mut part = place(times(vc_entry), Timing::default(), anchor, Some(anchor));
            part.end_ms = anchor.max(head.head_end_ms());
            part.fade_out_ms = head.overlap_ms.max(ATTACK_MS);
            under = part;
            vc = Some((vc_entry, part));
        }
        main.end_ms = under.head_end_ms();
        main.fade_out_ms = under.overlap_ms.max(0.0);
    }
    main.end_ms = main.end_ms.max(10.0);
    std::iter::once((entry, main)).chain(vc).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    const NOTE: Note = Note { lyric: "か", midi: 60, length_ms: 500.0, timing: Timing { consonant: 0, preutter_ms: 0, overlap_ms: 0 }, previous: None, next: None };
    const NEXT: Next = Next { lyric: "か", midi: 60, start_ms: 500.0, timing: NOTE.timing };

    fn bank() -> Voicebank {
        Voicebank::new(&["ka.wav=か,0,60,-400,40,10\nku.wav=く,0,60,-400,40,10\nuk.wav=u k,0,60,-200,50,20"], "", "")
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
