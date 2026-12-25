//! Kana and romaji, as a UTAU voicebank names its recordings by them; and the
//! note names and numbers its text files hold. (What the modelled voice reads
//! a lyric as is instruments/vocal_model/lyric.rs.)

use std::sync::LazyLock;

/// Longest first, so "kya" is tried before "ky" can go wrong: the five vowels
/// on every consonant row, the y-combinations, and the spellings a romaji
/// typist reaches for (shi, chi, tsu, fu, ji, ...).
const SYLLABLES: &str = "\
    bya:びゃ bye:びぇ byo:びょ byu:びゅ cha:ちゃ che:ちぇ chi:ち cho:ちょ chu:ちゅ cya:ちゃ cyo:ちょ cyu:ちゅ \
    dhi:でぃ dwu:どぅ dya:ぢゃ dyo:ぢょ dyu:ぢゅ gya:ぎゃ gye:ぎぇ gyo:ぎょ gyu:ぎゅ hya:ひゃ hye:ひぇ hyo:ひょ \
    hyu:ひゅ jya:じゃ jyo:じょ jyu:じゅ kya:きゃ kye:きぇ kyo:きょ kyu:きゅ mya:みゃ mye:みぇ myo:みょ myu:みゅ \
    nya:にゃ nye:にぇ nyo:にょ nyu:にゅ pya:ぴゃ pye:ぴぇ pyo:ぴょ pyu:ぴゅ rya:りゃ rye:りぇ ryo:りょ ryu:りゅ \
    sha:しゃ she:しぇ shi:し sho:しょ shu:しゅ sya:しゃ syo:しょ syu:しゅ thi:てぃ tsa:つぁ tse:つぇ tsi:つぃ \
    tso:つぉ tsu:つ twu:とぅ tya:ちゃ tyo:ちょ tyu:ちゅ zya:じゃ zyo:じょ zyu:じゅ ba:ば be:べ bi:び bo:ぼ \
    bu:ぶ da:だ de:で di:ぢ do:ど du:づ fa:ふぁ fe:ふぇ fi:ふぃ fo:ふぉ fu:ふ ga:が ge:げ gi:ぎ go:ご gu:ぐ \
    ha:は he:へ hi:ひ ho:ほ hu:ふ ja:じゃ je:じぇ ji:じ jo:じょ ju:じゅ ka:か ke:け ki:き ko:こ ku:く ma:ま \
    me:め mi:み mo:も mu:む na:な ne:ね ni:に no:の nu:ぬ pa:ぱ pe:ぺ pi:ぴ po:ぽ pu:ぷ ra:ら re:れ ri:り \
    ro:ろ ru:る sa:さ se:せ si:し so:そ su:す ta:た te:て ti:ち to:と tu:つ va:ゔぁ ve:ゔぇ vi:ゔぃ vo:ゔぉ \
    vu:ゔ wa:わ we:うぇ wi:うぃ wo:を ya:や ye:いぇ yo:よ yu:ゆ za:ざ ze:ぜ zi:じ zo:ぞ zu:ず a:あ e:え i:い \
    o:お u:う";

static TABLE: LazyLock<Vec<(&str, &str)>> =
    LazyLock::new(|| SYLLABLES.split_whitespace().filter_map(|s| s.split_once(':')).collect());

/// As juce::String::trim has it.
pub fn is_blank(c: char) -> bool {
    matches!(c, ' ' | '\t'..='\r')
}

pub fn trim(text: &str) -> &str {
    text.trim_matches(is_blank)
}

fn to_hiragana(c: char) -> char {
    match c {
        // Katakana sit 0x60 above their hiragana.
        'ァ'..='ヶ' => char::from_u32(c as u32 - 0x60).unwrap_or(c),
        _ => c,
    }
}

fn is_letters(text: &str, more: &str) -> bool {
    text.chars().all(|c| c.is_ascii_alphabetic() || more.contains(c))
}

const VOWELS: [(char, &str); 6] = [
    ('a', "あかさたなはまやらわがざだばぱぁゃゎゕ"),
    ('i', "いきしちにひみりゐぎじぢびぴぃ"),
    ('u', "うくすつぬふむゆるぐずづぶぷぅゅゔ"),
    ('e', "えけせてねへめれゑげぜでべぺぇゖ"),
    ('o', "おこそとのほもよろをごぞどぼぽぉょ"),
    ('n', "ん"),
];

/// The vowel a lyric ends on, as connected (VCV) voicebanks name it: a, i, u,
/// e, o, or n for ん. Kana (either script, small kana and ー included) and
/// romaji both work. None for anything else -- a rest, a breath, an alias the
/// table does not know.
pub fn vowel_of(lyric: &str) -> Option<char> {
    let text = trim(lyric);
    // Romaji: the last letter, if it is a vowel or n.
    if is_letters(text, "") {
        return text.chars().last().map(|c| c.to_ascii_lowercase()).filter(|c| "aeioun".contains(*c));
    }
    // Kana: the last character that has a vowel of its own. ー and っ only
    // lengthen or stop what came before, so they are stepped over.
    let last = text.chars().rev().map(to_hiragana).find(|c| !matches!(c, 'ー' | 'っ'))?;
    VOWELS.iter().find(|(_, kana)| kana.contains(last)).map(|(vowel, _)| *vowel)
}

/// Hiragana for a lyric typed in romaji ("ka" -> か, "kya" -> きゃ, "nn" -> ん,
/// "kka" -> っか, "-" -> ー); None when it is not romaji.
pub fn romaji_to_kana(romaji: &str) -> Option<String> {
    let text = trim(romaji).to_ascii_lowercase();
    if text.is_empty() || !is_letters(&text, "'-") {
        return None;
    }
    let mut kana = String::new();
    let mut rest = text.as_str();
    while let Some(c) = rest.chars().next() {
        let next = rest[1..].chars().next();
        let taken = if let Some((spelled, k)) = TABLE.iter().find(|(r, _)| rest.starts_with(r)) {
            kana.push_str(k);
            spelled.len()
        } else if c == 'n' {
            // ん: nn, n', or n before a consonant or the end.
            kana.push('ん');
            if matches!(next, Some('n' | '\'')) { 2 } else { 1 }
        } else if next == Some(c) {
            kana.push('っ'); // a doubled consonant
            1
        } else if c == '-' {
            kana.push('ー');
            1
        } else {
            return None; // not romaji after all
        };
        rest = &rest[taken..];
    }
    Some(kana)
}

/// The names a lyric's first consonant goes by in a CVVC bank's VC aliases,
/// most likely first: "k" for か, "sh" then "s" for し, "ky" then "k" for きゃ,
/// "n" for ん. None for a lyric that starts on a vowel.
pub fn consonants_of(lyric: &str) -> Vec<&'static str> {
    let text = trim(lyric);
    let kana = if is_letters(text, "'-") { romaji_to_kana(text).unwrap_or_default() } else { text.to_owned() };

    // The syllable it starts with: a kana and the small ones after it.
    let mut chars = kana.chars().map(to_hiragana);
    let Some(first) = chars.next() else { return Vec::new() };
    let syllable: String = std::iter::once(first).chain(chars.take_while(|c| "ゃゅょぁぃぅぇぉ".contains(*c))).collect();
    if syllable == "ん" {
        return vec!["n"];
    }

    // Every romaji that spells it, less its vowel: the consonant's names. The
    // Hepburn ones first (sh, ch, ts, j, f -- what CVVC banks name their VC
    // parts by), then longer before shorter.
    let mut found: Vec<&str> = Vec::new();
    for (romaji, spelled) in TABLE.iter() {
        let consonant = &romaji[..romaji.len() - 1];
        if *spelled == syllable && !consonant.is_empty() && !found.contains(&consonant) {
            found.push(consonant);
        }
    }
    found.sort_by_key(|c| (!matches!(*c, "sh" | "ch" | "ts" | "j" | "f"), std::cmp::Reverse(c.len())));

    // A palatal one (ky) may be recorded as its plain consonant (k).
    let mut names = found.clone();
    for consonant in found {
        if let Some(plain) = consonant.strip_suffix('y')
            && !plain.is_empty()
            && !names.contains(&plain)
        {
            names.push(plain);
        }
    }
    names
}

/// "C4" is note 60, as UTAU has it. A note past either end of MIDI's 0-127
/// keeps its number ("B9" is 131): the end of a range may be written past the
/// notes there are.
pub fn note_number(name: &str) -> Option<i32> {
    let name = trim(name).to_ascii_uppercase();
    let mut octave = name.get(1..)?;
    let mut semitone = match name.as_bytes().first()? {
        b'C' => 0,
        b'D' => 2,
        b'E' => 4,
        b'F' => 5,
        b'G' => 7,
        b'A' => 9,
        b'B' => 11,
        _ => return None,
    };
    if let Some(rest) = octave.strip_prefix('#') {
        semitone += 1;
        octave = rest;
    }
    // The length, so that the sum below stays an i32.
    if octave.is_empty() || octave.len() > 7 || !octave.bytes().all(|b| b == b'-' || b.is_ascii_digit()) {
        return None;
    }
    // As far as it is a number: "1-2" is 1, "--1" and "-" are 0.
    let (sign, digits) = octave.strip_prefix('-').map_or((1, octave), |d| (-1, d));
    let digits = digits.split('-').next().unwrap_or("");
    Some((sign * digits.parse::<i32>().unwrap_or(0) + 1) * 12 + semitone)
}

pub fn midi_note_from_name(name: &str) -> Option<i32> {
    note_number(name).filter(|n| (0..=127).contains(n))
}

/// A number as juce::String::getDoubleValue reads it, which oto.ini's always
/// have been: as much of the text as is one, 0 for none.
pub fn number(text: &str) -> f64 {
    let text = text.trim_start_matches(is_blank);
    let (negative, rest) = match text.as_bytes().first() {
        Some(b'-') => (true, &text[1..]),
        Some(b'+') => (false, &text[1..]),
        _ => (false, text),
    };
    let signed = |v: f64| if negative { -v } else { v };
    match rest.as_bytes() {
        [b'n' | b'N', b'a' | b'A', b'n' | b'N', ..] => return f64::NAN,
        [b'i' | b'I', b'n' | b'N', b'f' | b'F', ..] => return signed(f64::INFINITY),
        _ => {}
    }

    // Eighteen digits of it: more than a double has, and juce's own limit.
    const MOST_DIGITS: usize = 18;
    let (mut digits, mut count, mut dropped, mut point) = (String::new(), 0, 0, false);
    let mut end = 0;
    for b in rest.bytes() {
        match b {
            b'0'..=b'9' if count == MOST_DIGITS => dropped += i32::from(!point),
            b'0' if count == 0 && !point => {}
            b'0'..=b'9' => {
                digits.push(char::from(b));
                count += 1;
            }
            b'.' if !point => {
                digits.push('.');
                point = true;
            }
            _ => break,
        }
        end += 1;
    }
    if count == 0 {
        return 0.0;
    }

    let mut exponent = dropped;
    if let [b'e' | b'E', after @ ..] = &rest.as_bytes()[end..] {
        let (down, after) = match after {
            [b'-', after @ ..] => (true, after),
            [b'+', after @ ..] => (false, after),
            _ => (false, after),
        };
        // Held down: past any exponent a double has, more changes nothing.
        let written = after.iter().take_while(|b| b.is_ascii_digit()).fold(0i32, |e, b| (e * 10 + i32::from(b - b'0')).min(100_000));
        exponent += if down { -written } else { written };
        if exponent < f64::MIN_10_EXP - 1 {
            return signed(0.0);
        }
    }
    if exponent > f64::MAX_10_EXP + 1 {
        return signed(f64::INFINITY);
    }
    signed(format!("{digits}e{exponent}").parse().unwrap_or(0.0))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_lyric_ends_on_a_vowel() {
        for (lyric, vowel) in [("か", 'a'), ("きゃ", 'a'), ("ん", 'n'), ("カ", 'a'), ("かー", 'a'), (" ka ", 'a'), ("N", 'n'), ("おっ", 'o')] {
            assert_eq!(vowel_of(lyric), Some(vowel), "{lyric}");
        }
        for lyric in ["", "k", "息", "ー", "a R2"] {
            assert_eq!(vowel_of(lyric), None, "{lyric}");
        }
    }

    #[test]
    fn romaji_spells_kana() {
        for (romaji, kana) in [("kyattonn", "きゃっとん"), ("KA-", "かー"), ("hon'ya", "ほんや"), ("shi", "し"), ("n", "ん"), ("vu", "ゔ"), ("--", "っー")] {
            assert_eq!(romaji_to_kana(romaji).as_deref(), Some(kana));
        }
        for other in ["", "か", "x1", "hello!", "x"] {
            assert_eq!(romaji_to_kana(other), None);
        }
    }

    #[test]
    fn a_consonant_goes_by_its_names() {
        assert_eq!(consonants_of("か"), ["k"]);
        assert_eq!(consonants_of("シ"), ["sh", "s"]);
        assert_eq!(consonants_of("きゃあ"), ["ky", "k"]);
        assert_eq!(consonants_of("tsu"), ["ts", "t"]);
        assert_eq!(consonants_of("ん"), ["n"]);
        assert!(consonants_of("あ").is_empty() && consonants_of("").is_empty());
    }

    #[test]
    fn notes_have_names() {
        for (name, note) in [("C4", 60), (" a#4 ", 70), ("C-1", 0), ("G9", 127), ("B9", 131), ("C--1", 12), ("C1-2", 24)] {
            assert_eq!(note_number(name), Some(note), "{name}");
        }
        for name in ["", "C", "H4", "C#", "Cx", "C12345678", "ド4"] {
            assert_eq!(note_number(name), None, "{name}");
        }
        assert_eq!((midi_note_from_name("G9"), midi_note_from_name("B9")), (Some(127), None));
    }

    #[test]
    fn a_number_is_as_much_as_is_one() {
        for (text, value) in [
            ("12.5", 12.5), (" -7ms", -7.0), ("", 0.0), ("x", 0.0), (".5", 0.5), ("5.", 5.0), ("007", 7.0), ("1e3", 1000.0),
            ("1e", 1.0), ("2.5e-1x", 0.25), ("1e999999999999", f64::INFINITY), ("-1e-999", 0.0), ("-inf", f64::NEG_INFINITY),
            ("1.2.3", 1.2), ("+4", 4.0), ("--4", 0.0), ("12345678901234567890", 1.234567890123456789e19),
        ] {
            assert_eq!(number(text), value, "{text}");
        }
        assert!(number("nan").is_nan());
    }
}
