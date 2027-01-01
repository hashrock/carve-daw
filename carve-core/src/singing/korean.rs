//! Korean for a UTAU singer with a CVVC voicebank: lyrics in Hangul, a
//! syllable a note, sung from recordings named in romanised jamo -- "ga" for
//! the start of a syllable, "a g" for the way out of its vowel into the next
//! one's consonant, "a N" for its batchim (final consonant), "N g" from that
//! into the next consonant, "a R" into silence.
//!
//! What is written is not what is sung: the consonants where two syllables
//! meet change each other (the standard pronunciation's rules), so the notes
//! of a phrase are read together. The choice of recordings follows OpenUtau's
//! Korean CVVC phonemizer (MIT; RYUUSEI & EX3).

use super::kana::{is_blank, trim};
use super::phones::{NotePhones, Phone, Placed, SungNote, give_to_notes};
use super::voicebank::{Tone, Voicebank};

/// The jamo that start a syllable, by their places in Unicode's order. A
/// doubled letter is the tense consonant; K T P CH are the aspirated ones.
mod onset {
    pub const G: u8 = 0;
    pub const GG: u8 = 1;
    pub const N: u8 = 2;
    pub const D: u8 = 3;
    pub const DD: u8 = 4;
    pub const R: u8 = 5;
    pub const M: u8 = 6;
    pub const B: u8 = 7;
    pub const BB: u8 = 8;
    pub const S: u8 = 9;
    pub const SS: u8 = 10;
    pub const NONE: u8 = 11;
    pub const J: u8 = 12;
    pub const JJ: u8 = 13;
    pub const CH: u8 = 14;
    pub const K: u8 = 15;
    pub const T: u8 = 16;
    pub const P: u8 = 17;
    pub const H: u8 = 18;
}

/// Those that end one.
mod coda {
    pub const NONE: u8 = 0;
    pub const G: u8 = 1;
    pub const GG: u8 = 2;
    pub const GS: u8 = 3;
    pub const N: u8 = 4;
    pub const NJ: u8 = 5;
    pub const NH: u8 = 6;
    pub const D: u8 = 7;
    pub const L: u8 = 8;
    pub const LG: u8 = 9;
    pub const LM: u8 = 10;
    pub const LB: u8 = 11;
    pub const LS: u8 = 12;
    pub const LT: u8 = 13;
    pub const LP: u8 = 14;
    pub const LH: u8 = 15;
    pub const M: u8 = 16;
    pub const B: u8 = 17;
    pub const BS: u8 = 18;
    pub const S: u8 = 19;
    pub const SS: u8 = 20;
    pub const NG: u8 = 21;
    pub const J: u8 = 22;
    pub const CH: u8 = 23;
    pub const K: u8 = 24;
    pub const T: u8 = 25;
    pub const P: u8 = 26;
    pub const H: u8 = 27;
}

const VOWEL_YEO: u8 = 6;
const VOWEL_UI: u8 = 19;
const VOWEL_I: u8 = 20;
const VOWEL_COUNT: u32 = 21;
const CODA_COUNT: u32 = 28;
const FIRST_SYLLABLE: u32 = 0xac00;

/// As the banks spell them.
const ONSET_NAMES: [&str; 19] =
    ["g", "kk", "n", "d", "tt", "r", "m", "b", "pp", "s", "ss", "", "j", "jj", "ch", "k", "t", "p", "h"];

/// Each vowel's glide, and its tail: what is held, and what the next sound is
/// entered from.
const VOWELS: [(&str, &str); VOWEL_COUNT as usize] = [
    ("", "a"), ("", "e"), ("y", "a"), ("y", "e"), ("", "eo"), ("", "e"), ("y", "eo"),
    ("y", "e"), ("", "o"), ("w", "a"), ("w", "e"), ("w", "e"), ("y", "o"), ("", "u"),
    ("w", "eo"), ("w", "e"), ("w", "i"), ("y", "u"), ("", "eu"), ("", "i"), ("", "i"),
];

/// A syllable as its three jamo, each by its place in Unicode's order.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Syllable {
    /// 0-18; 11 is the silent one.
    pub onset: u8,
    /// 0-20.
    pub vowel: u8,
    /// 0-27; 0 is none.
    pub coda: u8,
}

impl Syllable {
    fn glide(self) -> &'static str {
        VOWELS[usize::from(self.vowel)].0
    }

    fn tail(self) -> &'static str {
        VOWELS[usize::from(self.vowel)].1
    }

    fn onset_name(self) -> &'static str {
        ONSET_NAMES[usize::from(self.onset)]
    }

    /// 의 with nothing before it: the one vowel sung as two.
    fn is_bare_ui(self) -> bool {
        self.vowel == VOWEL_UI && self.onset == onset::NONE
    }
}

//==============================================================================
// Reading a lyric

/// One syllable as the banks name it ("gang").
fn romanised(lyric: &str) -> Option<Syllable> {
    use onset::*;
    const STARTS: [(&str, u8); 24] = [
        ("", NONE), ("g", G), ("kk", GG), ("gg", GG), ("n", N), ("d", D), ("tt", DD), ("dd", DD), ("r", R), ("l", R), ("m", M),
        ("b", B), ("pp", BB), ("bb", BB), ("s", S), ("ss", SS), ("j", J), ("jj", JJ), ("ch", CH), ("k", K), ("t", T), ("p", P),
        ("h", H), ("ng", NONE),
    ];
    const MIDDLES: [(&str, u8); 24] = [
        ("a", 0), ("ae", 1), ("ya", 2), ("yae", 3), ("eo", 4), ("e", 5), ("yeo", 6), ("ye", 7), ("o", 8), ("wa", 9), ("wae", 10),
        ("oe", 11), ("yo", 12), ("u", 13), ("weo", 14), ("wo", 14), ("we", 15), ("wi", 16), ("yu", 17), ("eu", 18), ("eui", 19),
        ("ui", 19), ("i", 20), ("yi", 20),
    ];
    const ENDS: [(&str, u8); 11] = [
        ("", coda::NONE), ("k", coda::G), ("g", coda::G), ("n", coda::N), ("t", coda::D), ("d", coda::D), ("l", coda::L),
        ("m", coda::M), ("p", coda::B), ("b", coda::B), ("ng", coda::NG),
    ];
    // The longest name the text starts with, and what is left after it.
    fn start<'a>(text: &'a str, names: &[(&str, u8)]) -> Option<(u8, &'a str)> {
        let found = names.iter().filter_map(|&(name, index)| Some((index, text.strip_prefix(name)?)));
        found.min_by_key(|(_, rest)| rest.len())
    }
    let (onset, rest) = start(lyric, &STARTS)?;
    let (vowel, rest) = start(rest, &MIDDLES)?;
    let (_, coda) = ENDS.into_iter().find(|(name, _)| *name == rest)?;
    Some(Syllable { onset, vowel, coda })
}

/// The syllables a lyric spells: Hangul, whether precomposed or in the
/// conjoining jamo macOS hands over, or one syllable romanised. Empty for
/// anything else. A note left blank -- or on あ, which is what the app has for
/// one -- sings the plain vowel a Japanese bank would.
pub fn syllables_of(lyric: &str) -> Vec<Syllable> {
    let lyric = trim(lyric);
    if lyric.is_empty() || lyric == "あ" {
        return vec![Syllable { onset: onset::NONE, vowel: 0, coda: coda::NONE }];
    }
    if lyric.bytes().all(|b| b.is_ascii_lowercase()) {
        return romanised(lyric).into_iter().collect();
    }

    // A jamo by its place among `count` of them from `first`.
    let place = |c: Option<&char>, first: u32, count: u32| (*c? as u32).checked_sub(first).filter(|i| *i < count).map(|i| i as u8);
    let mut out = Vec::new();
    let mut chars = lyric.chars().peekable();
    while let Some(c) = chars.next() {
        let mut syllable = if let '가'..='힣' = c {
            let index = c as u32 - FIRST_SYLLABLE;
            let vowel = index / CODA_COUNT % VOWEL_COUNT;
            Syllable { onset: (index / (VOWEL_COUNT * CODA_COUNT)) as u8, vowel: vowel as u8, coda: (index % CODA_COUNT) as u8 }
        } else if let Some(onset) = place(Some(&c), 0x1100, ONSET_NAMES.len() as u32)
            && let Some(vowel) = place(chars.peek(), 0x1161, VOWEL_COUNT)
        {
            chars.next();
            Syllable { onset, vowel, coda: coda::NONE }
        } else if is_blank(c) {
            continue;
        } else {
            return Vec::new();
        };
        // A conjoining coda after either: 가 + U+11A8 is one syllable too.
        if syllable.coda == coda::NONE
            && let Some(coda) = place(chars.peek(), 0x11a7, CODA_COUNT).filter(|coda| *coda != coda::NONE)
        {
            chars.next();
            syllable.coda = coda;
        }
        out.push(syllable);
    }
    out
}

/// Hangul back from syllables, precomposed.
pub fn to_hangul(syllables: &[Syllable]) -> String {
    let code = |s: &Syllable| FIRST_SYLLABLE + (u32::from(s.onset) * VOWEL_COUNT + u32::from(s.vowel)) * CODA_COUNT + u32::from(s.coda);
    syllables.iter().filter_map(|s| char::from_u32(code(s))).collect()
}

//==============================================================================
// Pronunciation

/// A coda before a vowel moves over to it; of two letters, the second. By
/// coda: what stays, and the onset that moves.
const LIAISON: [(u8, u8); CODA_COUNT as usize] = [
    (coda::NONE, onset::NONE), (coda::NONE, onset::G), (coda::NONE, onset::GG), (coda::G, onset::SS),
    (coda::NONE, onset::N), (coda::N, onset::J), (coda::NONE, onset::N), (coda::NONE, onset::D),
    (coda::NONE, onset::R), (coda::L, onset::G), (coda::L, onset::M), (coda::L, onset::B),
    (coda::L, onset::SS), (coda::L, onset::T), (coda::L, onset::P), (coda::NONE, onset::R),
    (coda::NONE, onset::M), (coda::NONE, onset::B), (coda::B, onset::SS), (coda::NONE, onset::S),
    (coda::NONE, onset::SS), (coda::NG, onset::NONE), (coda::NONE, onset::J), (coda::NONE, onset::CH),
    (coda::NONE, onset::K), (coda::NONE, onset::T), (coda::NONE, onset::P), (coda::NONE, onset::NONE),
];

/// A coda with a consonant or silence after it is one of seven.
fn neutralised(c: u8) -> u8 {
    use coda::*;
    match c {
        GG | K | GS | LG => G,
        S | SS | J | CH | T | H => D,
        P | BS | LP => B,
        NJ | NH => N,
        LB | LS | LT | LH => L,
        LM => M,
        _ => c,
    }
}

fn is_stop(c: u8) -> bool {
    matches!(c, coda::G | coda::D | coda::B)
}

fn tensed(o: u8) -> u8 {
    use onset::*;
    match o {
        G => GG,
        D => DD,
        B => BB,
        S => SS,
        J => JJ,
        _ => o,
    }
}

/// An h after the coda and the coda become one aspirated consonant: 축하 ->
/// 추카. None when they do not (전화 keeps both).
fn aspirated(c: u8, vowel: u8) -> Option<(u8, u8)> {
    use coda::*;
    Some(match c {
        G | GG | K | GS => (NONE, onset::K),
        LG => (L, onset::K),
        D | T if matches!(vowel, VOWEL_I | VOWEL_YEO) => (NONE, onset::CH), // 닫히다 -> 다치다, 닫혀 -> 다쳐
        D | T | S | SS | CH => (NONE, onset::T),
        J => (NONE, onset::CH),
        NJ => (N, onset::CH),
        B | P | BS => (NONE, onset::P),
        LB => (L, onset::P),
        _ => return None,
    })
}

/// A coda and the onset after it, as they change each other.
fn meet(c: u8, o: u8, vowel: u8) -> (u8, u8) {
    use coda::*;
    if c == NONE {
        return (c, o);
    }
    if o == onset::NONE {
        let (stays, moves) = LIAISON[usize::from(c)];
        let moves = match moves {
            onset::D if vowel == VOWEL_I => onset::J,  // 굳이 -> 구지
            onset::T if vowel == VOWEL_I => onset::CH, // 같이 -> 가치
            _ => moves,
        };
        return (stays, moves);
    }
    if o == onset::H
        && let Some(met) = aspirated(c, vowel)
    {
        return met;
    }

    // The h of a coda goes into what follows, or is lost.
    if let H | NH | LH = c {
        let rest = match c {
            NH => N,
            LH => L,
            _ => NONE,
        };
        match o {
            onset::G => return (rest, onset::K),
            onset::D => return (rest, onset::T), // 좋다 -> 조타
            onset::J => return (rest, onset::CH),
            onset::S => return (rest, onset::SS), // 많소 -> 만쏘
            onset::H if c == H => return (NONE, o),
            _ => {}
        }
    }

    let tenses_next = matches!(c, NJ | LB | LT | LS); // 앉다, 넓다
    let c = neutralised(c);
    let o = if tenses_next || is_stop(c) { tensed(o) } else { o }; // 학교 -> 학꾜
    match (c, o) {
        (G | D | B, onset::N | onset::M | onset::R) => {
            let nasal = match c {
                G => NG, // 국물 -> 궁물
                D => N,
                _ => M,
            };
            (nasal, if o == onset::R { onset::N } else { o }) // 독립 -> 동닙
        }
        (M | NG, onset::R) => (c, onset::N),              // 정류 -> 정뉴
        (N, onset::R) | (L, onset::N) => (L, onset::R), // 신라 -> 실라, 칼날 -> 칼랄
        _ => (c, o),
    }
}

/// The syllables of a phrase as they are said, each coda and the onset after
/// it changed by one another, the last coda by the silence after it: 같이 ->
/// 가치, 국물 -> 궁물, 좋다 -> 조타. What is left of the codas is one of the
/// seven that are said.
pub fn pronounce(mut syllables: Vec<Syllable>) -> Vec<Syllable> {
    for i in 1..syllables.len() {
        let next = syllables[i];
        (syllables[i - 1].coda, syllables[i].onset) = meet(syllables[i - 1].coda, next.onset, next.vowel);
    }
    if let Some(last) = syllables.last_mut() {
        last.coda = neutralised(last.coda);
    }
    syllables
}

//==============================================================================
// Recordings

/// A note that holds the syllable before it on: "-", "+", "~" or a long mark.
pub fn is_extender(lyric: &str) -> bool {
    matches!(trim(lyric), "+~" | "+*" | "-" | "+" | "~" | "ー" | "〜" | "～")
}

/// The first of these the bank has.
fn first_of(bank: &Voicebank, aliases: impl IntoIterator<Item = String>, tone: Tone) -> Option<String> {
    aliases.into_iter().find(|alias| bank.lookup(alias, tone).is_some())
}

/// What the recordings into an onset are named for, best first. A bank records
/// the closure before a tense or aspirated stop once, for both; the one before
/// ch and jj is a t's.
fn consonant_names(s: Syllable) -> Vec<&'static str> {
    use onset::*;
    let others: &[_] = match s.onset {
        GG | K => &["k"],
        DD | T => &["t"],
        BB | P => &["p"],
        JJ | CH => &["t", "j"],
        _ => &[],
    };
    [&[s.onset_name()], others].concat()
}

/// The coda's own name: capital for the one sung out (a N), small for the way
/// into the same consonant (a n), which some banks have alone. A bank may
/// record a stop's closure apart (eu pcl) beside the small one and miss a
/// vowel of the small one (Nerim has no "eu p"): last, so that what a bank
/// already sings stays as it is.
fn coda_names(c: u8) -> &'static [&'static str] {
    match c {
        coda::G => &["K", "k", "kcl"],
        coda::D => &["T", "t", "tcl"],
        coda::B => &["P", "p", "pcl"],
        coda::N => &["N", "n"],
        coda::L => &["L", "l"],
        coda::M => &["M", "m"],
        coda::NG => &["NG", "ng"],
        _ => &[],
    }
}

/// "<from> <into>" for every pair, the first name of `into` with each `from`
/// before the next.
fn steps(from: &[&str], into: &[impl AsRef<str>]) -> Vec<String> {
    into.iter().flat_map(|b| from.iter().map(move |a| format!("{a} {}", b.as_ref()))).collect()
}

/// With the glide the consonant is recorded rounded or palatal for ("a gw"),
/// then without.
fn into_consonant(from: &[&str], next: Syllable, lateral: bool) -> Vec<String> {
    let consonants = if lateral { vec!["l", "r"] } else { consonant_names(next) };
    let glides = [Some(next.glide()).filter(|glide| !glide.is_empty()), Some("")];
    let into: Vec<_> = glides.into_iter().flatten().flat_map(|glide| consonants.iter().map(move |c| format!("{c}{glide}"))).collect();
    steps(from, &into)
}

/// The recording that starts a syllable, given the one it follows.
fn start_of(bank: &Voicebank, s: Syllable, before: Option<Syllable>, tone: Tone) -> Option<String> {
    // A consonant before ui leaves it an i (희 -> 히); alone it starts on eu
    // and steps into the i (phones_for).
    let tail = if s.is_bare_ui() { "eu" } else { s.tail() };
    let vowel = &[s.glide(), tail].concat();
    let mut aliases = Vec::new();
    if s.onset == onset::NONE {
        match before {
            None => aliases.extend([format!("- {vowel}"), format!("-{vowel}")]),
            Some(b) if b.coda == coda::NG => aliases.extend([format!("ng{vowel}"), format!("ng {vowel}")]),
            Some(b) if b.coda == coda::NONE => aliases.push(format!("{} {vowel}", b.tail())),
            Some(_) => {}
        }
        aliases.extend([vowel.clone(), format!("- {vowel}"), tail.to_owned(), format!("- {tail}")]);
    } else {
        // 빨래: one long l.
        let long_l = s.onset == onset::R && before.is_some_and(|b| b.coda == coda::L);
        let consonants = [long_l.then_some("l"), Some(s.onset_name())];
        for full in [vowel, tail] {
            // Without its glide rather than not at all.
            for c in consonants.into_iter().flatten() {
                if before.is_none() {
                    aliases.extend([format!("- {c}{full}"), format!("-{c}{full}")]);
                }
                aliases.push(format!("{c}{full}"));
            }
        }
    }
    first_of(bank, aliases, tone)
}

/// A TABI bank starts a phrase on the consonant alone ("- n", then "na"),
/// where others have the whole syllable ("- na"). Only for a start that is not
/// from silence already, so a bank of the others sings as it did.
fn lead_in_of(bank: &Voicebank, s: Syllable, start: &str, tone: Tone) -> Option<String> {
    if start.starts_with('-') {
        return None;
    }
    let (consonant, glide) = (s.onset_name(), s.glide());
    let with_glide = (!glide.is_empty() && start.starts_with(&[consonant, glide].concat())).then(|| format!("- {consonant}{glide}"));
    let alone = (!consonant.is_empty()).then(|| format!("- {consonant}"));
    first_of(bank, [with_glide, alone].into_iter().flatten(), tone)
}

// How the ms before a syllable's start are shared out, when there is room. The
// way into the next consonant is given as long as that one's own recording
// needs to keep all of its lead-in: UTAU lets a lead-in take half of the sound
// before it (layout::place).
const LEAST_LEAD_MS: f64 = 60.0;
const MOST_LEAD_MS: f64 = 160.0;
const CODA_MS: f64 = 110.0;
const STOP_MS: f64 = 70.0;
const UI_GLIDE_MS: f64 = 90.0;

fn lead_for(bank: &Voicebank, start: Option<&str>, tone: Tone) -> f64 {
    start.and_then(|start| bank.lookup(start, tone)).map_or(LEAST_LEAD_MS, |entry| {
        let times = &bank.entries()[entry].times;
        (2.0 * (times.preutter_ms - times.overlap_ms)).clamp(LEAST_LEAD_MS, MOST_LEAD_MS)
    })
}

/// Whether the bank has something to sing for a lyric: Hangul it has the start
/// of, an extender, or an alias as typed ("br", "a g").
pub fn sings(bank: &Voicebank, lyric: &str, tone: impl Into<Tone>) -> bool {
    let tone = tone.into();
    is_extender(lyric)
        || match pronounce(syllables_of(lyric)).first() {
            Some(first) => start_of(bank, *first, None, tone).is_some(),
            None => bank.resolve(lyric, "", tone).is_some(),
        }
}

/// A syllable in its phrase: where it starts, and the notes after its own that
/// hold it, the last of which has the way out of it.
struct Sung {
    syllable: Syllable,
    note: usize,
    start_ms: f64,
    held_by: Vec<usize>,
}

impl Sung {
    fn last_note(&self) -> usize {
        *self.held_by.last().unwrap_or(&self.note)
    }
}

fn placed(alias: String, owner: usize, time_ms: f64) -> Placed {
    Placed { phone: Phone { alias, ..Phone::default() }, owner, time_ms }
}

fn sing_phrase(bank: &Voicebank, phrase: &[Sung], notes: &[SungNote], result: &mut [NotePhones]) {
    let said = pronounce(phrase.iter().map(|s| s.syllable).collect());
    let mut out: Vec<Placed> = Vec::new();

    for (i, (sung, &s)) in phrase.iter().zip(&said).enumerate() {
        let tone = notes[sung.note].tone;
        // Nothing recorded for it: a hole the length of its notes.
        let Some(start) = start_of(bank, s, i.checked_sub(1).map(|before| said[before]), tone) else { continue };

        // Ahead of the note, as an English word's first consonants are.
        if i == 0
            && let Some(lead_in) = lead_in_of(bank, s, &start, tone)
        {
            out.push(placed(lead_in, sung.note, sung.start_ms - lead_for(bank, Some(&start), tone)));
        }
        out.push(placed(start.clone(), sung.note, sung.start_ms));

        let last_note = sung.last_note();
        let next = phrase.get(i + 1).map(|next| (next, said[i + 1]));
        let end_ms = next.map_or(notes[last_note].end_ms(), |(next, _)| next.start_ms);
        let mut held = start;
        if s.is_bare_ui()
            && let Some(glide) = first_of(bank, ["eu i".into(), "i".into()], tone)
        {
            let first_end_ms = sung.held_by.first().map_or(end_ms, |&note| notes[note].start_ms);
            out.push(placed(glide.clone(), sung.note, sung.start_ms + UI_GLIDE_MS.min((first_end_ms - sung.start_ms) / 3.0)));
            held = glide;
        }
        for &note in &sung.held_by {
            let mut on = placed(held.clone(), note, notes[note].start_ms);
            on.phone.holds = true;
            out.push(on);
        }

        // The way out of the syllable: its coda, the step from that (or from
        // the vowel) into the next consonant, or into silence.
        let out_tone = notes[last_note].tone;
        let tail = &[s.tail()][..];
        let codas = coda_names(s.coda);
        let from = if s.coda == coda::NONE { tail } else { codas };
        // Before a vowel ng runs on into it: the small one is the recording of
        // that.
        let runs_on = next.is_some_and(|(_, next)| next.onset == onset::NONE);
        let coda_alias = (s.coda != coda::NONE)
            .then(|| first_of(bank, steps(tail, if runs_on { &["ng", "NG"] } else { codas }), out_tone))
            .flatten();

        let mut lead_ms = 0.0;
        let mut step = None;
        if let Some((sung, next)) = next {
            let next_tone = notes[sung.note].tone;
            let next_start = start_of(bank, next, Some(s), next_tone);
            lead_ms = lead_for(bank, next_start.as_deref(), next_tone);
            if next.onset != onset::NONE {
                step = first_of(bank, into_consonant(from, next, s.coda == coda::L && next.onset == onset::R), out_tone);
            } else if s.coda == coda::NONE && !next.glide().is_empty() && !next_start.is_some_and(|start| start.contains(' ')) {
                step = first_of(bank, steps(tail, &[next.glide()]), out_tone);
            }
        }

        let room_ms = (end_ms - out.last().map_or(end_ms, |p| p.time_ms)) * 0.5;
        if let Some(coda_alias) = coda_alias {
            // The whole way out takes at most half of what is left, and a step
            // after the coda its share of that.
            let own_ms = if is_stop(s.coda) { STOP_MS } else { CODA_MS };
            let wanted_ms = if step.is_some() { lead_ms + own_ms } else { lead_ms.max(own_ms) };
            let fit = (room_ms / wanted_ms).min(1.0);
            out.push(placed(coda_alias, last_note, end_ms - wanted_ms * fit));
            out.extend(step.map(|step| placed(step, last_note, end_ms - lead_ms * fit)));
        } else if let Some(step) = step {
            out.push(placed(step, last_note, end_ms - lead_ms.min(room_ms)));
        }

        // A stop is its own end; the rest fade through a recording of it.
        if next.is_none()
            && !is_stop(s.coda)
            && let Some(alias) = first_of(bank, steps(from, &["R", "-"]), out_tone)
        {
            // "-": it ends with its own recording, where anything else last in
            // a phrase is held to the note's end (layout::lay_out_phones).
            let mut end = placed(alias, last_note, end_ms);
            end.phone.symbol = "-".into();
            out.push(end);
        }
    }
    give_to_notes(&out, notes, result);
}

/// Every note's recordings, the notes in singing order.
pub fn phones_for(bank: &Voicebank, notes: &[SungNote]) -> Vec<NotePhones> {
    let mut result = vec![NotePhones::default(); notes.len()];
    let mut phrase: Vec<Sung> = Vec::new();
    for (i, note) in notes.iter().enumerate() {
        if !note.follows_on {
            sing_phrase(bank, &std::mem::take(&mut phrase), notes, &mut result);
        }
        if is_extender(note.lyric) {
            // One with nothing before it to hold is silent.
            if let Some(held) = phrase.last_mut() {
                held.held_by.push(i);
            }
            continue;
        }

        let syllables = syllables_of(note.lyric);
        // A breath, or an alias typed out: sung as typed, by itself.
        if syllables.is_empty() {
            sing_phrase(bank, &std::mem::take(&mut phrase), notes, &mut result);
            if let Some(entry) = bank.resolve(note.lyric, "", note.tone) {
                let alias = bank.entries()[entry].alias.clone();
                result[i].phones.push(Phone { alias, ..Phone::default() });
            }
            continue;
        }
        let count = syllables.len() as f64;
        phrase.extend(syllables.into_iter().enumerate().map(|(k, syllable)| {
            Sung { syllable, note: i, start_ms: note.start_ms + note.length_ms * k as f64 / count, held_by: Vec::new() }
        }));
    }
    sing_phrase(bank, &phrase, notes, &mut result);
    result
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_lyric_is_syllables_however_it_is_written() {
        assert_eq!(syllables_of("강"), [Syllable { onset: 0, vowel: 0, coda: 21 }]);
        for same in ["\u{1100}\u{1161}\u{11bc}", "가\u{11bc}", "gang", " 강 "] {
            assert_eq!(syllables_of(same), syllables_of("강"), "{same}");
        }
        assert_eq!(syllables_of("nyeo"), syllables_of("녀"));
        assert_eq!((syllables_of(""), syllables_of("あ")), (syllables_of("아"), syllables_of("아")));
        assert_eq!(syllables_of("사 랑").len(), 2);
        for nothing in ["br", "ㅋㅋ", "か", "가x", "\u{1100}", "Ga"] {
            assert!(syllables_of(nothing).is_empty(), "{nothing}");
        }
    }

    #[test]
    fn syllables_are_sung_as_they_are_said() {
        for words in [
            "음악 으막 닭이 달기 값이 갑씨 있어 이써 강아지 강아지",               // liaison
            "좋다 조타 많아 마나 않는 안는 축하 추카 못해 모태 많소 만쏘",          // h
            "좋아 조아 전화 전화 앉히다 안치다 끓는 끌른",
            "같이 가치 굳이 구지 닫히다 다치다",                                    // palatals
            "학교 학꾜 앉다 안따 넓다 널따 없다 업따 국수 국쑤",                    // tensing
            "국물 궁물 합니다 함니다 독립 동닙 정류 정뉴 꽃말 꼰말",                // nasals
            "신라 실라 칼날 칼랄",                                                  // laterals
            "꽃 꼳 부엌 부억 앞 압 삶 삼 여덟 여덜",                                // last codas
        ] {
            for pair in words.split(' ').collect::<Vec<_>>().chunks(2) {
                assert_eq!(to_hangul(&pronounce(syllables_of(pair[0]))), pair[1], "{}", pair[0]);
            }
        }
    }

    /// Over every coda with every syllable after it.
    #[test]
    fn pronouncing_leaves_the_vowels_and_one_of_seven_codas() {
        let all = || (0..19).flat_map(|onset| (0..21).flat_map(move |vowel| (0..28).map(move |coda| Syllable { onset, vowel, coda })));
        for next in all() {
            assert_eq!(syllables_of(&to_hangul(&[next])), [next]);
            for coda in 0..28 {
                let said = pronounce(vec![Syllable { onset: 0, vowel: 0, coda }, next]);
                assert_eq!((said[0].onset, said[0].vowel, said[1].vowel), (0, 0, next.vowel));
                assert!(said[1].onset < 19);
                assert!(said.iter().all(|s| s.coda == coda::NONE || !coda_names(s.coda).is_empty()), "{said:?}");
            }
        }
    }

    #[test]
    fn a_phrase_is_sung_from_the_steps_between_its_sounds() {
        let aliases = "- eu|eu i|ga|geu|geo|kka|na|la|nga|chi|a g|eu g|eo g|a gw|gwa|a k|a t|a N|N g|a ng|a L|L l|a K|eu pcl|a kcl|a R|i R|N R|br|- n";
        let oto: String = aliases.split('|').map(|alias| format!("x.wav={alias},100,100,-300,60,20\n")).collect();
        let bank = Voicebank::new(&[("", &oto)], "", "");
        let sung = |lyrics: &str| {
            let notes: Vec<_> = (0..)
                .zip(lyrics.split(' '))
                .map(|(i, lyric)| SungNote { lyric, start_ms: 500.0 * f64::from(i), length_ms: 500.0, follows_on: i > 0, tone: 60.into() })
                .collect();
            let name = |p: &Phone| p.alias.clone() + if p.holds { "~" } else { "" };
            phones_for(&bank, &notes).iter().map(|n| n.phones.iter().map(name).collect::<Vec<_>>().join("|")).collect::<Vec<_>>()
        };
        assert_eq!(sung("가 과"), ["ga|a gw", "gwa|a R"]);
        assert_eq!(sung("가 까"), ["ga|a k", "kka|a R"]);
        assert_eq!(sung("간 - 가"), ["ga", "ga~|a N|N g", "ga|a R"]);
        assert_eq!(sung("강 아"), ["ga|a ng", "nga|a R"]);
        assert_eq!(sung("날 라"), ["- n|na|a L|L l", "la|a R"]);
        assert_eq!(sung("같 이"), ["ga|a t", "chi|i R"]);
        assert_eq!((sung("각"), sung("의"), sung("-")), (vec!["ga|a K".into()], vec!["- eu|eu i|i R".into()], vec![String::new()]));
        assert_eq!((sung("급"), sung("급 가")), (vec!["geu|eu pcl".into()], vec!["geu|eu pcl".into(), "kka|a R".into()]));
        assert_eq!(sung("가 br 뷁 가"), ["ga|a R", "br", "", "kka|a R"]); // 뷁 still tenses what follows
        assert!(sings(&bank, "갑", 60) && sings(&bank, "br", 60) && sings(&bank, "ー", 60));
        assert!(!sings(&bank, "뷁", 60) && !sings(&bank, "か", 60));
    }
}
