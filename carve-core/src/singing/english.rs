//! English lyrics, as both English singers read them: the UTAU singer on an
//! ARPAsing bank (arpasing.rs) and the modelled one
//! (instruments/vocal_model/lyric.rs). One reading, so a word the piano roll
//! marks as sung is sung by either, and a word is shared out over the "+"
//! notes after it the same way whichever of them sings it.
//!
//! What each does with the sounds differs, and stays theirs: the UTAU singer
//! looks up a recording for each step from one sound into the next, the
//! modelled one moves its tongue and lips.
//!
//! So, deliberately, does which syllable a consonant between two vowels
//! joins. ARPAsing puts them all at the head of the next syllable, because
//! its recordings join one sound to the next; the modelled singer does that
//! for one, but of two or more it ends the syllable before with the first (so
//! twinkle's ng sounds on the first note). Both are ways to sing it; sharing
//! one rule would lose either.

use std::collections::HashMap;
use std::sync::OnceLock;

/// The pronouncing dictionary: the CMU Pronouncing Dictionary as the
/// web-voice prototype's tools/build-en-dict.mjs writes it ("word arpabet..."
/// a line).
struct Dictionary {
    text: &'static str,
    words: OnceLock<HashMap<&'static str, &'static str>>,
}

static DICTIONARY: OnceLock<Dictionary> = OnceLock::new();

/// Hands it over. Indexed once, on first use; until then words read as
/// nothing (ARPAbet written out still reads). The first one handed in stays.
pub fn set_dictionary(text: &'static str) {
    let _ = DICTIONARY.set(Dictionary { text, words: OnceLock::new() });
}

pub fn has_dictionary() -> bool {
    DICTIONARY.get().is_some()
}

/// A word's line in the dictionary, as it has it ("hh ah0 l ow1" for
/// "hello"): lower case, punctuation-free words only.
fn look_up(word: &str) -> Option<&'static str> {
    let d = DICTIONARY.get()?;
    let words = d.words.get_or_init(|| {
        let mut words = HashMap::with_capacity(130_000);
        for (word, sounds) in d.text.split('\n').filter_map(|line| line.split_once(' ')) {
            words.entry(word).or_insert(sounds);
        }
        words
    });
    words.get(word).copied()
}

/// One ARPAbet sound: its symbol in lower case without the stress digit, and
/// the stress (0 weak, 1 primary, 2 secondary; none where none was written --
/// a consonant, or a vowel typed without one).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Symbol {
    pub name: String,
    pub stress: Option<u8>,
}

pub type Word = Vec<Symbol>;

impl Symbol {
    /// "ah0" -> ah, stress 0; "AH" -> ah, none.
    fn read(token: &str) -> Symbol {
        let mut name = token.to_ascii_lowercase();
        let stress = name.bytes().last().filter(|b| (b'0'..=b'2').contains(b)).map(|b| b - b'0');
        if stress.is_some() {
            name.pop();
        }
        Symbol { name, stress }
    }
}

const SPACE: [char; 4] = [' ', '\t', '\r', '\n'];

const VOWELS: [&str; 19] =
    ["aa", "ae", "ah", "ao", "aw", "ax", "axr", "ay", "eh", "er", "ey", "ih", "ix", "iy", "ow", "oy", "uh", "uw", "ux"];
const CONSONANTS: [&str; 29] = [
    "b", "ch", "d", "dh", "dx", "el", "em", "en", "f", "g", "hh", "jh", "k", "l", "m", "n", "ng", "p", "q", "r", "s", "sh", "t",
    "th", "v", "w", "y", "z", "zh",
];

/// The ARPAbet symbols, without their stress digits, including those the CMU
/// dictionary does not use but a singer may type (axr ix ux, the syllabic el
/// em en, the flap dx, the glottal stop q).
pub fn is_symbol(symbol: &str) -> bool {
    is_vowel(symbol) || CONSONANTS.contains(&symbol)
}

pub fn is_vowel(symbol: &str) -> bool {
    VOWELS.contains(&symbol)
}

/// What a note's lyric is to the word before it: "+" carries on its next
/// syllable; "+~" or "+*" holds its vowel on instead.
pub fn is_extender(lyric: &str) -> bool {
    lyric.trim_matches(SPACE) == "+" || holds_vowel(lyric)
}

fn holds_vowel(lyric: &str) -> bool {
    matches!(lyric.trim_matches(SPACE), "+~" | "+*")
}

fn symbols_in<'a>(tokens: impl Iterator<Item = &'a str>) -> Option<Word> {
    let word = tokens.map(Symbol::read).map(|s| is_symbol(&s.name).then_some(s)).collect::<Option<Word>>()?;
    (!word.is_empty()).then_some(word)
}

/// The sounds a lyric sings, a word at a time:
///
/// - words looked up in the dictionary ("Hello," is hello), any number, split
///   by spaces; `[hello]` in brackets is a word too
/// - ARPAbet written out, with a dot or a stress digit ("hh.ah0.l.ow1"), or in
///   brackets ("[r iy d]"), as one word; or, failing the dictionary, a lyric
///   that is nothing but symbols
///
/// Empty for a lyric that reads as neither -- a word the dictionary does not
/// have -- and for an empty lyric or an extender, which callers give their own
/// meaning to.
pub fn pronounce(lyric: &str) -> Vec<Word> {
    let lyric = lyric.trim_matches(SPACE);
    if lyric.is_empty() || is_extender(lyric) {
        return Vec::new();
    }

    let bracketed = lyric.contains(['[', ']']);
    let body = lyric.replace(['[', ']'], "");
    let tokens = || body.split([' ', '.', '\t', '\r', '\n']).filter(|t| !t.is_empty());
    let marked = body.contains(['.', '0', '1', '2']);

    // Symbols written out as such: stress digits or dots, or brackets round
    // nothing but symbols.
    if (marked || bracketed)
        && let Some(word) = symbols_in(tokens())
    {
        return vec![word];
    }
    if marked {
        return Vec::new();
    }

    let words = body
        .split(SPACE)
        .map(|w| w.to_ascii_lowercase().trim_matches(|c: char| !(c.is_ascii_lowercase() || c == '\'')).to_owned())
        .filter(|w| !w.is_empty())
        .map(|w| look_up(&w).map(|line| line.split(' ').filter(|t| !t.is_empty()).map(Symbol::read).collect::<Word>()))
        .collect::<Option<Vec<_>>>()
        .map(|words| words.into_iter().filter(|w| !w.is_empty()).collect::<Vec<_>>());

    match words {
        Some(words) if !words.is_empty() => words,
        // Not words: symbols typed plainly ("hh ah l ow").
        _ => symbols_in(tokens()).into_iter().collect(),
    }
}

/// What a note takes of the word it is part of.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Share {
    /// A note of a word (false: a word nothing reads, or an extender with no
    /// word before it).
    pub sung: bool,
    /// Holds the vowel before it, taking no syllable.
    pub holds: bool,
    /// The word's last note: it takes the word's final consonants.
    pub ends_word: bool,
    /// The index of the note that starts its word.
    pub word: u32,
    /// The syllables it takes, by index into its word's.
    pub first: u32,
    pub count: u32,
}

/// Words shared out over their notes: the note that starts one and the
/// extenders straight after it. Each note that takes syllables -- the first,
/// and every "+" -- takes one, the last of them whatever is left; "+~" notes,
/// and "+" notes past the word's syllables, hold the vowel before them.
///
/// Each note is its lyric and how many syllables that has (0 for one that
/// reads as nothing; an extender's is not looked at).
pub fn share_out(notes: &[(&str, usize)]) -> Vec<Share> {
    let mut shares = vec![Share::default(); notes.len()];
    let mut i = 0;
    while i < notes.len() {
        let syllables = if is_extender(notes[i].0) { 0 } else { notes[i].1 };
        if syllables == 0 {
            i += 1;
            continue;
        }

        let end = (i + 1..notes.len()).find(|&n| !is_extender(notes[n].0)).unwrap_or(notes.len());
        let mut takers = Vec::new();
        for n in i..end {
            shares[n].sung = true;
            shares[n].word = i as u32;
            if n == i || !holds_vowel(notes[n].0) {
                takers.push(n);
            } else {
                shares[n].holds = true;
            }
        }

        for s in 0..syllables {
            let share = &mut shares[takers[s.min(takers.len() - 1)]];
            if share.count == 0 {
                share.first = s as u32;
            }
            share.count += 1;
        }
        for &t in takers.iter().skip(syllables) {
            shares[t].holds = true;
        }

        shares[end - 1].ends_word = true;
        i = end;
    }
    shares
}

/// A few words, for this crate's tests (a dictionary is set once a process).
#[cfg(test)]
pub(crate) fn use_test_dictionary() {
    set_dictionary(
        "friends f r eh1 n d z\nhello hh ah0 l ow1\nlittle l ih1 t ah0 l\nmy m ay1\nare aa1 r\ntwinkle t w ih1 ng k ah0 l\nmy m iy1\n",
    );
}

#[cfg(test)]
mod tests {
    use super::*;

    fn read(lyric: &str) -> String {
        use_test_dictionary();
        let symbol = |s: &Symbol| s.name.clone() + &s.stress.map_or(String::new(), |d| d.to_string());
        let word = |w: &Word| w.iter().map(symbol).collect::<Vec<_>>().join(" ");
        pronounce(lyric).iter().map(word).collect::<Vec<_>>().join(" | ")
    }

    #[test]
    fn a_lyric_is_words_or_arpabet_written_out() {
        assert_eq!(read("Hello, my friends!"), "hh ah0 l ow1 | m ay1 | f r eh1 n d z");
        assert_eq!(read("[hello]"), "hh ah0 l ow1");
        assert_eq!(read("hh.ah0.l.ow1"), "hh ah0 l ow1");
        assert_eq!(read("[R IY D]"), "r iy d");
        assert_eq!(read("hh ah l ow"), "hh ah l ow");
        assert_eq!(read("l.el.dx.axr"), "l el dx axr");
        for nothing in ["xyzzy", "hello xyzzy", "", " ", "+", "hh.zz1", "あ", "[]", "."] {
            assert_eq!(read(nothing), "", "{nothing}");
        }
    }

    #[test]
    fn a_word_is_shared_out_a_syllable_a_note() {
        let shares = |notes: &[(&str, usize)]| {
            share_out(notes).iter().map(|s| (s.sung, s.holds, s.ends_word, s.word, s.first, s.count)).collect::<Vec<_>>()
        };
        assert_eq!(
            shares(&[("hello", 2), ("+", 9), ("+~", 9)]),
            [(true, false, false, 0, 0, 1), (true, false, false, 0, 1, 1), (true, true, true, 0, 0, 0)]
        );
        // Fewer notes than syllables: the last takes the rest.
        assert_eq!(
            shares(&[("beautiful", 3), (" + ", 0), ("star", 1)]),
            [(true, false, false, 0, 0, 1), (true, false, true, 0, 1, 2), (true, false, true, 2, 0, 1)]
        );
        // More: the "+" notes past them hold; "+~" holds and takes none.
        assert_eq!(
            shares(&[("star", 1), ("+~", 0), ("+", 0), ("+", 0)])[1..],
            [(true, true, false, 0, 0, 0), (true, true, false, 0, 0, 0), (true, true, true, 0, 0, 0)]
        );
        // After a word nothing reads, or with nothing before it: silent.
        assert!(share_out(&[("+", 0), ("xyzzy", 0), ("+", 0)]).iter().all(|s| !s.sung));
    }
}
