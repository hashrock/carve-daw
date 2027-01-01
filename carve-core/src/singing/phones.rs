//! A phrase as an English or a Korean bank sings it: recordings of the steps
//! between sounds, placed over all of its notes together rather than one found
//! for each lyric. Which they are is arpasing.rs's to say, or korean.rs's;
//! layout.rs places the sound of each.

use super::voicebank::{Kind, Tone, Voicebank};
use super::{arpasing, korean};

/// One recording: the step from `previous` into `symbol`, placed with its
/// preutterance point (where `symbol` starts) at `anchor_ms`.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Phone {
    /// "-" for the start of a phrase.
    pub previous: String,
    /// "-" for its end.
    pub symbol: String,
    /// A Korean bank's: the recording by its name in the oto.ini, less the
    /// register's prefix and suffix. Empty for an English bank's, which is
    /// found by its two sounds.
    pub alias: String,
    pub anchor_ms: f64,
    /// The vowel before it, held on from its middle.
    pub holds: bool,
}

/// A note's recordings, with `anchor_ms` from its start (negative: before it),
/// and the ones either side of them: the last of the note straight before and
/// the first of the note straight after, for where the note's own sound starts
/// and ends.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct NotePhones {
    /// Empty: the note sings nothing.
    pub phones: Vec<Phone>,
    pub before: Option<Phone>,
    pub after: Option<Phone>,
}

#[derive(Clone, Copy, Debug)]
pub struct SungNote<'a> {
    pub lyric: &'a str,
    pub start_ms: f64,
    pub length_ms: f64,
    /// Straight after the note before it.
    pub follows_on: bool,
    /// The register, and the colour, a bank of several sings it from.
    pub tone: Tone,
}

impl SungNote<'_> {
    pub(super) fn end_ms(&self) -> f64 {
        self.start_ms + self.length_ms
    }
}

/// A recording on the timeline the notes are on, and the note it is part of.
pub(super) struct Placed {
    /// Its anchor is set by `give_to_notes`.
    pub phone: Phone,
    pub owner: usize,
    pub time_ms: f64,
}

/// One phrase's recordings, in time order, each handed to its note with the
/// ones either side.
pub(super) fn give_to_notes(placed: &[Placed], notes: &[SungNote], result: &mut [NotePhones]) {
    for (k, item) in placed.iter().enumerate() {
        let owner = item.owner;
        let relative = |p: &Placed| Phone { anchor_ms: p.time_ms - notes[owner].start_ms, ..p.phone.clone() };
        let out = &mut result[owner];
        if out.phones.is_empty() && k > 0 {
            out.before = Some(relative(&placed[k - 1]));
        }
        out.phones.push(relative(item));
        if let Some(next) = placed.get(k + 1).filter(|next| next.owner != owner) {
            out.after = Some(relative(next));
        }
    }
}

/// Every note's recordings, the notes in singing order: a Korean bank's, or an
/// English one's.
pub fn phones_for(bank: Option<&Voicebank>, notes: &[SungNote]) -> Vec<NotePhones> {
    match bank {
        Some(bank) if bank.kind() == Kind::Korean => korean::phones_for(bank, notes),
        _ => arpasing::phones_for(notes),
    }
}
