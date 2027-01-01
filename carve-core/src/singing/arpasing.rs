//! English for a UTAU singer with an ARPAsing voicebank: a bank of diphones
//! named in ARPAbet, as the CMU Pronouncing Dictionary spells words. "hello"
//! is hh ah l ow, and is sung from "- hh", "hh ah", "ah l", "l ow" and, with
//! nothing after it, "ow -": each recording is the step from one sound into
//! the next, placed where the second one starts.
//!
//! This is where those steps go, as OpenUtau's ARPAsing phonemizer places
//! them: a word's first vowel on its note's start and the consonants before it
//! ahead of the note, a step each; a word of more syllables spread over the
//! "+" notes after it, a syllable each; the consonants between two vowels
//! before the second, taking at most half the time between them.

use super::english::{is_extender, is_vowel, pronounce, share_out};
use super::kana::is_blank;
use super::phones::{NotePhones, Phone, Placed, SungNote, give_to_notes};

/// How long a consonant takes ahead of the vowel after it, when there is room.
pub const CONSONANT_MS: f64 = 60.0;

/// The symbols a lyric sings, in ARPAbet without stress ("hh ah l ow"), as
/// english::pronounce reads it. Empty for a lyric with any word the dictionary
/// does not have; "aa" for one left blank, as a Japanese bank's sings あ.
pub fn symbols_of(lyric: &str) -> Vec<String> {
    if lyric.chars().all(is_blank) {
        return vec!["aa".into()];
    }
    pronounce(lyric.trim_matches(is_blank)).into_iter().flatten().map(|symbol| symbol.name).collect()
}

/// Whether there is something to sing for a lyric: a word that reads, or an
/// extender.
pub fn sings(lyric: &str) -> bool {
    is_extender(lyric) || !symbols_of(lyric).is_empty()
}

struct Syllable {
    onset: Vec<String>,
    vowel: String,
}

/// A word's syllables, each consonant before a vowel in the vowel's (the step
/// into it is recorded from the sound before); and the consonants after its
/// last vowel.
fn syllables_of(lyric: &str) -> (Vec<Syllable>, Vec<String>) {
    let mut syllables = Vec::new();
    let mut pending = Vec::new();
    for symbol in symbols_of(lyric) {
        if is_vowel(&symbol) {
            syllables.push(Syllable { onset: std::mem::take(&mut pending), vowel: symbol });
        } else {
            pending.push(symbol);
        }
    }
    // A word with no vowel ("hmm", "[m]") is sung on its first sound.
    if syllables.is_empty() && !pending.is_empty() {
        syllables.push(Syllable { onset: Vec::new(), vowel: pending.remove(0) });
    }
    (syllables, pending)
}

/// One recording while the notes are being gone through; no time yet for a
/// consonant, which goes by the vowels around it.
struct Item {
    previous: String,
    symbol: String,
    owner: usize,
    time_ms: Option<f64>,
    holds: bool,
}

/// The recordings of notes that follow on from each other. It ends -- at a
/// rest, or a note that sings nothing -- on the last sound into silence.
#[derive(Default)]
struct Phrase(Vec<Item>);

impl Phrase {
    /// The step from the last sound into this one.
    fn step(&mut self, symbol: &str, owner: usize, time_ms: Option<f64>) {
        let previous = self.last_sound();
        self.0.push(Item { previous, symbol: symbol.into(), owner, time_ms, holds: false });
    }

    fn last_sound(&self) -> String {
        self.0.last().map_or("-", |item| &item.symbol).into()
    }

    fn close(mut self, last: Option<usize>, notes: &[SungNote], result: &mut [NotePhones]) {
        let Some(last) = last.filter(|_| !self.0.is_empty()) else { return };
        self.step("-", last, Some(notes[last].end_ms()));
        give_to_notes(&self.placed(), notes, result);
    }

    /// The consonants between two placed sounds, a step each before the
    /// second, the lot taking at most half the time between them; ahead of the
    /// first sound of a phrase, a full step each.
    fn placed(self) -> Vec<Placed> {
        let mut placed: Vec<Placed> = Vec::with_capacity(self.0.len());
        let mut run = Vec::new();
        for item in self.0 {
            let time = item.time_ms;
            run.push(item);
            let Some(time) = time else { continue };
            let consonants = run.len() - 1;
            let step = match placed.last() {
                Some(before) if consonants > 0 => CONSONANT_MS.min((time - before.time_ms) * 0.5 / consonants as f64),
                _ => CONSONANT_MS,
            };
            for (k, item) in run.drain(..).enumerate() {
                let time_ms = if k == consonants { time } else { time - step * (consonants - k) as f64 };
                let phone = Phone { previous: item.previous, symbol: item.symbol, holds: item.holds, ..Phone::default() };
                placed.push(Placed { phone, owner: item.owner, time_ms });
            }
        }
        placed
    }
}

/// Every note's recordings, the notes in singing order.
pub fn phones_for(notes: &[SungNote]) -> Vec<NotePhones> {
    let mut result = vec![NotePhones::default(); notes.len()];
    let words: Vec<_> =
        notes.iter().map(|n| if is_extender(n.lyric) { Default::default() } else { syllables_of(n.lyric) }).collect();
    let counted: Vec<_> = notes.iter().zip(&words).map(|(n, (syllables, _))| (n.lyric, syllables.len())).collect();

    let mut phrase = Phrase::default();
    let mut last_sung = None;
    // The vowel a "+~" holds, and the sound it was entered from.
    let mut held: Option<(String, String)> = None;

    for (i, (note, share)) in notes.iter().zip(share_out(&counted)).enumerate() {
        if !share.sung || last_sung.is_none() || !note.follows_on {
            std::mem::take(&mut phrase).close(last_sung.take(), notes, &mut result);
        }
        if !share.sung {
            continue;
        }

        let (syllables, coda) = &words[share.word as usize];
        let taken = &syllables[share.first as usize..][..share.count as usize];
        if share.holds
            && taken.is_empty()
            && let Some((previous, symbol)) = held.clone()
        {
            phrase.0.push(Item { previous, symbol, owner: i, time_ms: Some(note.start_ms), holds: true });
        }
        for (s, syllable) in taken.iter().enumerate() {
            for consonant in &syllable.onset {
                phrase.step(consonant, i, None);
            }
            held = Some((phrase.last_sound(), syllable.vowel.clone()));
            phrase.step(&syllable.vowel, i, Some(note.start_ms + note.length_ms * s as f64 / taken.len() as f64));
        }
        if share.ends_word {
            for consonant in coda {
                phrase.step(consonant, i, None);
            }
        }
        last_sung = Some(i);
    }
    phrase.close(last_sung, notes, &mut result);
    result
}

/// OpenUtau's ARPAsing stand-ins, for vowels a bank may not have recorded
/// every step into or out of.
pub(super) fn close_to(symbol: &str) -> &'static [&'static str] {
    match symbol {
        "aa" => &["ah", "ae"],
        "ae" => &["ah", "aa"],
        "ah" => &["aa", "ae"],
        "ax" => &["ah", "aa"],
        "ao" => &["ow", "aa"],
        "ow" => &["ao"],
        "eh" => &["ae", "ey"],
        "ih" => &["iy"],
        "iy" => &["ih"],
        "ix" => &["ih", "iy"],
        "uh" => &["uw"],
        "uw" => &["uh"],
        "ux" => &["uw"],
        "er" => &["ah"],
        "axr" => &["er", "ah"],
        "dx" => &["d", "t"],
        _ => &[],
    }
}

#[cfg(test)]
mod tests {
    use super::super::english::use_test_dictionary;
    use super::*;

    fn note(lyric: &str, start_ms: f64, length_ms: f64, follows_on: bool) -> SungNote<'_> {
        SungNote { lyric, start_ms, length_ms, follows_on, tone: 60.into() }
    }

    fn describe(note: &NotePhones) -> Vec<String> {
        let held = |p: &Phone| if p.holds { " held" } else { "" };
        note.phones.iter().map(|p| format!("{} {} @{}{}", p.previous, p.symbol, p.anchor_ms.round(), held(p))).collect()
    }

    #[test]
    fn a_lyric_reads_as_symbols() {
        use_test_dictionary();
        assert_eq!(symbols_of("Hello,"), ["hh", "ah", "l", "ow"]);
        assert_eq!(symbols_of("[r iy1 d]"), ["r", "iy", "d"]);
        assert_eq!(symbols_of(" "), ["aa"]);
        assert!(symbols_of("nonsenseword").is_empty());
        assert!(sings("+~") && sings("hello") && sings("") && !sings("nonsenseword"));
    }

    #[test]
    fn a_word_is_spread_over_its_notes() {
        use_test_dictionary();
        let phones = phones_for(&[note("hello", 0.0, 400.0, false), note("+", 400.0, 400.0, true), note("+~", 800.0, 400.0, true)]);
        assert_eq!(describe(&phones[0]), ["- hh @-60", "hh ah @0"]);
        assert_eq!(describe(&phones[1]), ["ah l @-60", "l ow @0"]);
        assert_eq!(describe(&phones[2]), ["l ow @0 held", "ow - @400"]);
        // Each note knows the recordings either side of its own.
        assert_eq!(phones[0].after.as_ref().map(|p| (p.symbol.as_str(), p.anchor_ms)), Some(("l", 340.0)));
        assert_eq!(phones[1].before.as_ref().map(|p| (p.symbol.as_str(), p.anchor_ms)), Some(("ah", -400.0)));
        assert_eq!((&phones[0].before, &phones[2].after), (&None, &None));
    }

    #[test]
    fn consonants_take_at_most_half_the_time_between_vowels() {
        use_test_dictionary();
        let sung = |ms| phones_for(&[note("[b ao l]", 0.0, ms, false), note("[g ey m]", ms, 500.0, true)]);
        let (long, short) = (sung(500.0), sung(100.0));
        assert_eq!((describe(&long[0]), describe(&long[1])[0].as_str()), (["- b @-60", "b ao @0", "ao l @380"].map(String::from).to_vec(), "l g @-60"));
        assert_eq!((describe(&short[0])[2].as_str(), describe(&short[1])[0].as_str()), ("ao l @50", "l g @-25"));
    }

    #[test]
    fn a_rest_or_an_unread_word_ends_the_phrase() {
        use_test_dictionary();
        let phones = phones_for(&[note("my", 0.0, 400.0, false), note("zzyzx", 400.0, 100.0, true), note("my", 500.0, 500.0, true), note("[m]", 1200.0, 100.0, false)]);
        assert_eq!(describe(&phones[0]), ["- m @-60", "m ay @0", "ay - @400"]);
        assert_eq!(phones[1], NotePhones::default());
        assert_eq!(describe(&phones[2])[0], "- m @-60");
        assert_eq!(describe(&phones[3]), ["- m @0", "m - @100"]); // no vowel: on its first sound
        assert!(phones.iter().all(|p| p.before.is_none() && p.after.is_none()));
    }
}
