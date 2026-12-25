//! Lyrics -> moras: kana and romaji, and English (words through the
//! pronouncing dictionary, or ARPAbet written out: singing/english.rs), a note
//! at a time (`read_lyric`) or a part's together (`read_part`). And back: a
//! sound's name, to show (`phone_name`).

use super::score::{Mora, PhoneSpan, SPAN_CONSONANT, cons, vowel};
use crate::singing::english;

/// Japanese: hiragana, katakana and romaji (a run of letters is one mora).
/// Anything it cannot read -- spaces, punctuation -- is skipped. Full-width
/// letters are read as letters; half-width katakana are not read.
///
/// English: each vowel is a syllable. An extender alone ("+", "+~", "+*") is
/// a single mora with `cont`: the rest of the word on the note before
/// (`read_part` shares it out).
pub fn read_lyric(lyric: &str, english: bool) -> Vec<Mora> {
    if english { read_english(lyric) } else { read_kana(lyric) }
}

/// The moras each note of a part is sung as. An empty lyric sings あ, or aa.
pub fn read_part(lyrics: &[&str], english: bool) -> Vec<Vec<Mora>> {
    let blank = if english { "aa1" } else { "あ" };
    let mut per: Vec<_> = lyrics.iter().map(|l| read_lyric(if l.is_empty() { blank } else { l }, english)).collect();
    if english {
        share_words(lyrics, &mut per);
    }
    per
}

// English: a word shared out over the "+" notes after it, a syllable each
// (english::share_out, as the UTAU singer does); a note that holds -- "+~", or
// a "+" past the word's syllables -- sings on the vowel before. An extender
// with no word before it sings nothing.
fn share_words(lyrics: &[&str], per: &mut [Vec<Mora>]) {
    let counted: Vec<_> = lyrics.iter().zip(per.iter()).map(|(l, moras)| (*l, moras.len())).collect();
    let shares = english::share_out(&counted);
    let words = per.to_vec();
    for (moras, share) in per.iter_mut().zip(&shares) {
        *moras = if !share.sung {
            Vec::new()
        } else if share.count == 0 {
            vec![Mora { v: b'-', ..Mora::default() }]
        } else {
            words[share.word as usize][share.first as usize..][..share.count as usize].to_vec()
        };
    }

    // A word that ends on held notes ends there: the last syllable's glide (a
    // diphthong's second vowel) and final consonants move from the note that
    // sang its vowel to the last held one (are +~: aa held, then the r).
    for e in 0..per.len() {
        if !shares[e].ends_word || !shares[e].holds || per[e].is_empty() {
            continue;
        }
        let word = shares[e].word as usize;
        let taker = (word..=e).rev().find(|&t| shares[t].count > 0).unwrap_or(word);
        let Some(last) = per[taker].last_mut() else { continue };
        let ending = Mora { en: 1, v2: last.v2, n_coda: last.n_coda, coda: last.coda, ..Mora::default() };
        last.v2 = 0;
        last.n_coda = 0;
        let tail = &mut per[e][0];
        *tail = Mora { v: tail.v, ..ending };
    }
}

//==============================================================================
// Japanese

const KANA: [(&str, &str); 15] = [
    ("あいうえお", "a i u e o"),
    ("かきくけこ", "ka ki ku ke ko"),
    ("がぎぐげご", "ga gi gu ge go"),
    ("さしすせそ", "sa shi su se so"),
    ("ざじずぜぞ", "za ji zu ze zo"),
    ("たちつてと", "ta chi tsu te to"),
    ("だぢづでど", "da ji zu de do"),
    ("なにぬねの", "na ni nu ne no"),
    ("はひふへほ", "ha hi fu he ho"),
    ("ばびぶべぼ", "ba bi bu be bo"),
    ("ぱぴぷぺぽ", "pa pi pu pe po"),
    ("まみむめも", "ma mi mu me mo"),
    ("やゆよ", "ya yu yo"),
    ("らりるれろ", "ra ri ru re ro"),
    ("わをんっーゔ", "wa o N Q - bu"),
];

fn romaji_of(kana: char) -> Option<&'static str> {
    KANA.iter().find_map(|(kanas, romaji)| romaji.split(' ').nth(kanas.chars().position(|k| k == kana)?))
}

fn small_y(c: char) -> Option<char> {
    match c {
        'ゃ' => Some('a'),
        'ゅ' => Some('u'),
        'ょ' => Some('o'),
        _ => None,
    }
}

fn small_vowel(c: char) -> Option<u8> {
    match c {
        'ぁ' => Some(b'a'),
        'ぃ' => Some(b'i'),
        'ぅ' => Some(b'u'),
        'ぇ' => Some(b'e'),
        'ぉ' => Some(b'o'),
        _ => None,
    }
}

fn read_kana(lyric: &str) -> Vec<Mora> {
    let shifted = |c: char, by: u32| char::from_u32(c as u32 - by).unwrap_or(c);
    let s: Vec<char> = lyric
        .chars()
        .map(|c| match c {
            '\u{ff01}'..='\u{ff5e}' => shifted(c, 0xfee0), // full-width ASCII (NFKC)
            '\u{30a1}'..='\u{30f6}' => shifted(c, 0x60),   // katakana -> hiragana
            _ => c,
        })
        .collect();

    let mut out = Vec::new();
    let mut i = 0;
    while i < s.len() {
        let ch = s[i];
        i += 1;

        // A run of letters is one mora.
        if ch.is_ascii_alphabetic() {
            let end = s[i..].iter().position(|c| !c.is_ascii_alphabetic()).map_or(s.len(), |n| i + n);
            out.extend(from_romaji(&s[i - 1..end].iter().collect::<String>().to_ascii_lowercase()));
            i = end;
            continue;
        }
        if ch == '-' {
            out.push(Mora { v: b'-', ..Mora::default() });
            continue;
        }

        let Some(base) = romaji_of(ch) else { continue };
        let next = s.get(i).copied().unwrap_or(' ');
        if let (Some(y), Some(c)) = (small_y(next), base.strip_suffix('i')) {
            // A contracted sound: きゃ しゅ ちょ ...
            let glide = if matches!(c, "sh" | "ch" | "j") { "" } else { "y" };
            out.extend(from_romaji(&format!("{c}{glide}{y}")));
            i += 1;
        } else if let Some(v) = small_vowel(next) {
            // ふぁ てぃ うぃ しぇ ...: the consonant as it is, the vowel replaced.
            out.extend(from_romaji(base).map(|m| Mora {
                v,
                c: match ch {
                    'て' | 'と' => cons::T,
                    'で' | 'ど' => cons::D,
                    'う' => cons::W,
                    _ => m.c,
                },
                ..m
            }));
            i += 1;
        } else {
            out.extend(from_romaji(base));
        }
    }
    out
}

// One mora of romaji -> consonant, contracted or not, vowel.
fn from_romaji(r: &str) -> Option<Mora> {
    let plain = |v| Some(Mora { v, ..Mora::default() });
    match r {
        "N" | "n" => return plain(b'N'),
        "Q" | "q" => return plain(b'Q'),
        "-" => return plain(b'-'),
        _ => {}
    }

    let v = *r.as_bytes().last().filter(|v| b"aiueo".contains(v))?;
    let mut c = &r[..r.len() - 1];
    let pal = matches!(c, "ky" | "gy" | "my" | "ry" | "by" | "py");
    if pal {
        c = &c[..1];
    }
    let c = match (c, v) {
        ("s", b'i') => "sh",
        ("t", b'i') => "ch",
        ("t", b'u') => "ts",
        ("z", b'i') => "j",
        ("h", b'u') => "f",
        ("h", b'i') => "hy", // ひ is a palatal fricative
        _ => c,
    };
    // The Japanese consonants, by their Cons.
    let c = cons::NAMES[..=usize::from(cons::W)].iter().position(|name| *name == c)?;
    Some(Mora { c: c as u8, pal: u8::from(pal), v, ..Mora::default() })
}

//==============================================================================
// English

enum Phone {
    /// A vowel shape (a diphthong two), as Mora's v and v2, and its stress.
    Vowel(u8, u8, u8),
    Consonant(u8),
}

// One ARPAbet symbol as the body sings it. The syllabic el, em, en are the
// reduced vowel and the consonant; q, the glottal stop, has nothing of its own
// (the vowel after it starts afresh anyway) and is left out. None for a
// symbol it cannot sing.
fn phones_of(symbol: &english::Symbol, out: &mut Vec<Phone>) -> Option<()> {
    use vowel::*;
    let name = symbol.name.as_str();
    let shapes = match name {
        "aa" => (AA, 0),
        "ae" => (AE, 0),
        // A weak AH is the reduced vowel.
        "ah" if symbol.stress == Some(0) => (AX, 0),
        "ah" => (AH, 0),
        "ao" => (AO, 0),
        "aw" => (AA, UH),
        "ay" => (AA, IH),
        "eh" => (EH, 0),
        "er" | "axr" => (ER, 0),
        "ey" => (EY, IY),
        "ih" | "ix" => (IH, 0),
        "iy" => (IY, 0),
        "ow" => (OW, UH),
        "oy" => (AO, IY),
        "uh" => (UH, 0),
        "uw" | "ux" => (UW, 0),
        "ax" => (AX, 0),
        _ => (0, 0),
    };
    if shapes.0 != 0 {
        let unwritten = u8::from(!matches!(name, "ax" | "ix" | "axr"));
        out.push(Phone::Vowel(shapes.0, shapes.1, symbol.stress.unwrap_or(unwritten)));
        return Some(());
    }

    let c = match name {
        "p" => cons::P,
        "b" => cons::B,
        "t" => cons::T,
        "d" => cons::D,
        "k" => cons::EK,
        "g" => cons::EG,
        "ch" => cons::CH,
        "jh" => cons::J,
        "f" => cons::F,
        "v" => cons::V,
        "th" => cons::TH,
        "dh" => cons::DH,
        "s" => cons::S,
        "z" => cons::Z,
        "sh" => cons::SH,
        "zh" => cons::ZH,
        "hh" => cons::H,
        "m" | "em" => cons::M,
        "n" | "en" => cons::N,
        "ng" => cons::NG,
        "l" | "el" => cons::L,
        "r" => cons::RR,
        "w" => cons::W,
        "y" => cons::Y,
        "dx" => cons::FL,
        "q" => return Some(()),
        _ => return None,
    };
    if matches!(name, "el" | "em" | "en") {
        out.push(Phone::Vowel(AX, 0, 0));
    }
    out.push(Phone::Consonant(c));
    Some(())
}

// A word's sounds -> syllables: each vowel one; a single consonant between two
// vowels starts the second, of two or more the first ends the first. None for
// a word with a sound the body cannot sing; a word with no vowel has no
// syllables.
fn syllables_of(word: &english::Word) -> Option<Vec<Mora>> {
    let mut phones = Vec::new();
    for symbol in word {
        phones_of(symbol, &mut phones)?;
    }

    let mut out: Vec<Mora> = Vec::new();
    let mut run = Vec::new();
    for phone in phones {
        match phone {
            Phone::Consonant(c) => run.push(c),
            Phone::Vowel(v, v2, stress) => {
                let mut before = std::mem::take(&mut run);
                if let Some(last) = out.last_mut()
                    && before.len() > 1
                {
                    end_syllable(last, &before[..1]);
                    before.remove(0);
                }
                let mut m = Mora { en: 1, v, v2, stress, ..Mora::default() };
                m.c = before.pop().unwrap_or(cons::NONE);
                m.n_pre = before.len().min(m.pre.len()) as u8;
                for (slot, c) in m.pre.iter_mut().zip(before) {
                    *slot = c;
                }
                out.push(m);
            }
        }
    }
    if let Some(last) = out.last_mut() {
        end_syllable(last, &run);
    }
    Some(out)
}

fn end_syllable(m: &mut Mora, coda: &[u8]) {
    m.n_coda = coda.len().min(m.coda.len()) as u8;
    for (slot, c) in m.coda.iter_mut().zip(coda) {
        *slot = *c;
    }
}

fn read_english(lyric: &str) -> Vec<Mora> {
    if english::is_extender(lyric) {
        return vec![Mora { v: b'-', cont: 1, ..Mora::default() }];
    }
    // A word at a time: no consonant moves across a word's edge.
    let words: Option<Vec<_>> = english::pronounce(lyric).iter().map(syllables_of).collect();
    words.unwrap_or_default().concat()
}

//==============================================================================

/// What it sings, in ARPAbet for the English singer ("hh", "ow"; a diphthong
/// as one) and in romaji for the Japanese one.
pub fn phone_name(span: &PhoneSpan, english: bool) -> String {
    use vowel::*;
    if span.kind == SPAN_CONSONANT {
        return match span.c {
            cons::NONE if span.v == b'Q' => "q",
            cons::H if english => "hh",
            cons::J if english => "jh",
            c => cons::NAMES.get(usize::from(c)).copied().unwrap_or(""),
        }
        .to_owned();
    }

    // English vowels, by their shape; a diphthong by both.
    match (span.v, span.v2) {
        (AA, UH) => "aw",
        (IY..=ER, UH) => "ow",
        (IY..=ER, IH) => "ay",
        (AO, IY) => "oy",
        (IY..=ER, IY) => "ey",
        (v @ IY..=ER, _) => NAMES[usize::from(v - IY)],
        (b'N', _) => "n",
        (v, _) => return char::from(v).to_string(),
    }
    .to_owned()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn kana(lyric: &str) -> String {
        let name = |m: &Mora| format!("{}{}{}", cons::NAMES[usize::from(m.c)], if m.pal != 0 { "y" } else { "" }, m.v as char);
        read_lyric(lyric, false).iter().map(name).collect::<Vec<_>>().join(" ")
    }

    #[test]
    fn kana_katakana_and_romaji_read_alike() {
        assert_eq!(kana("さくら"), "sa ku ra");
        assert_eq!(kana("サクラ"), "sa ku ra");
        assert_eq!(kana("ｋａ kyo SHI n"), "ka kyo shi N");
        assert_eq!(kana("きゃしゅちょじゃ"), "kya shu cho ja");
        assert_eq!(kana("ふぁてぃうぃしぇヴぁ"), "fa ti wi she ba");
        assert_eq!(kana("がっこー、ひん"), "ga Q ko - hyi N");
        assert_eq!(kana("? 漢 xyz"), "");
    }

    #[test]
    fn a_word_is_syllables() {
        english::use_test_dictionary();
        let twinkle = read_lyric("twinkle", true);
        assert_eq!(twinkle.len(), 2);
        // The ng ends the first syllable, the k starts the second.
        assert_eq!((twinkle[0].n_pre, twinkle[0].c, twinkle[0].n_coda, twinkle[0].coda[0]), (1, cons::W, 1, cons::NG));
        assert_eq!((twinkle[1].c, twinkle[1].v, twinkle[1].stress), (cons::EK, vowel::AX, 0));
        assert_eq!(read_lyric("my friends", true).len(), 2);
        assert_eq!(read_lyric("+", true)[0].cont, 1);
        assert!(read_lyric("xyzzy", true).is_empty());
    }

    /// are +~: the aa held on, and its r at the end of the held note.
    #[test]
    fn a_held_word_ends_on_its_last_note() {
        english::use_test_dictionary();
        let per = read_part(&["are", "+~", "", "+", "xyzzy", "+"], true);
        assert_eq!((per[0][0].v, per[0][0].n_coda), (vowel::AA, 0));
        assert_eq!((per[1][0].v, per[1][0].n_coda, per[1][0].coda[0]), (b'-', 1, cons::RR));
        assert_eq!(per[2][0].v, vowel::AA);
        assert_eq!(per[3][0].v, b'-');
        assert!(per[4].is_empty() && per[5].is_empty());
        assert_eq!(read_part(&["", "?"], false).iter().map(Vec::len).collect::<Vec<_>>(), [1, 0]);
    }

    #[test]
    fn a_sound_is_named_as_it_is_written() {
        let vowel = |v, v2| phone_name(&PhoneSpan { kind: 1, c: 0, v, v2, start: 0.0, end: 0.0 }, true);
        assert_eq!([vowel(vowel::OW, vowel::UH), vowel(vowel::AA, vowel::IH), vowel(vowel::ER, 0), vowel(b'a', 0)], ["ow", "ay", "er", "a"]);
        let h = PhoneSpan { kind: SPAN_CONSONANT, c: cons::H, v: 0, v2: 0, start: 0.0, end: 0.0 };
        assert_eq!((phone_name(&h, true), phone_name(&h, false)), ("hh".into(), "h".into()));
    }
}
