//! A UTAU voicebank's text files, and which of its recordings sings a lyric.
//! No files are opened here: the app (src/voice/Voicebank.cpp) and the web
//! page (web/www/help/utau/voicebank.js) find them and decode their text
//! (Shift_JIS or UTF-8, with nothing in the file to say which).

use std::collections::BTreeMap;

use super::arpasing::close_to;
use super::kana::{consonants_of, is_blank, midi_note_from_name, note_number, number, romaji_to_kana, trim, vowel_of};

/// Where a recording's sounds lie in its file, in ms, as an oto.ini has it.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Oto {
    /// Where the sound begins, from the start of the file; the rest of them
    /// but the cutoff are from here.
    pub offset_ms: f64,
    /// How long the part is that must never be stretched: the consonant, in a
    /// CV sample; the vowel-to-consonant transition, in a VCV one.
    pub consonant_ms: f64,
    /// Where the sound ends: negative, that far after the offset; else that
    /// far before the end of the file.
    pub cutoff_ms: f64,
    /// Where the note itself begins: everything before it (the consonant)
    /// sounds before the note's start.
    pub preutter_ms: f64,
    /// Where this sound has faded in over the end of the one before.
    pub overlap_ms: f64,
}

/// What of a recording a note is sung from.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Region {
    /// In the file, ms.
    pub from_ms: f64,
    pub to_ms: f64,
    /// Of that, the part that is never stretched.
    pub consonant_ms: f64,
}

impl Oto {
    /// For a preutterance of `preutter_ms` as sung, the consonant `stretch`
    /// times as long. One shorter than the entry's own enters the recording
    /// later by the difference, and takes that much off the consonant, so the
    /// note still begins at the same point of it.
    pub fn region(&self, preutter_ms: f64, stretch: f64, end_limit_ms: f64, file_ms: f64) -> Region {
        const SHORTEST_MS: f64 = 10.0;
        let shift = (self.preutter_ms - preutter_ms / stretch).max(0.0);
        let from_ms = self.offset_ms + shift;
        let to_ms = self.end_ms(end_limit_ms, file_ms).max(from_ms + SHORTEST_MS);
        Region { from_ms, to_ms, consonant_ms: (self.consonant_ms - shift).max(0.0) }
    }

    /// Where in the file the sound ends. `end_limit_ms`: where it has to stop
    /// whatever its cutoff, 0 for nowhere.
    pub fn end_ms(&self, end_limit_ms: f64, file_ms: f64) -> f64 {
        let end = if self.cutoff_ms < 0.0 { self.offset_ms - self.cutoff_ms } else { file_ms - self.cutoff_ms };
        if end_limit_ms > 0.0 { end.min(end_limit_ms) } else { end }
    }
}

/// One line of an oto.ini: which stretch of which recording sings an alias.
#[derive(Clone, Debug, PartialEq)]
pub struct Entry {
    pub alias: String,
    /// The oto.ini it is from, and the recording by its name there: a path
    /// from that file's folder, with `/`.
    pub oto: usize,
    pub wav: String,
    pub times: Oto,
    /// Where in the file its sound has to stop, if before its cutoff: 0 for
    /// nowhere. An ARPAsing bank records a string of sounds to a file, and an
    /// entry whose cutoff runs on into the next one ("y uw" on into the d of
    /// "uw d") would sing that too.
    pub end_limit_ms: f64,
}

/// Which recordings of a bank a note is sung from: the register its pitch is
/// in, and the voice colour (`Voicebank::colors`), 0 for the bank's own voice.
/// A plain MIDI note is that note in the bank's own voice.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Tone {
    pub midi: i32,
    pub color: usize,
}

impl From<i32> for Tone {
    fn from(midi: i32) -> Tone {
        Tone { midi, color: 0 }
    }
}

/// By MIDI note: the prefix and suffix of the recordings for it.
type Registers = Vec<(String, String)>;

/// How a bank is sung.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub enum Kind {
    /// A recording for each lyric.
    #[default]
    Japanese,
    /// ARPAsing diphones ("- hh", "hh ah", "ow -"): English.
    Arpasing,
    /// Romanised syllables and the steps between them ("geu", "eu g").
    Korean,
}

/// Every oto.ini of a singer's folder, merged. It usually holds several banks
/// -- single-sound (CV), connected (VCV), extras -- each in a subfolder with
/// its own oto.ini, and a lyric is sung from whichever has the best alias for
/// it (see `resolve`). Entries are named by their number here.
pub struct Voicebank {
    entries: Vec<Entry>,
    aliases: BTreeMap<String, usize>,
    /// The bank's own voice's.
    registers: Registers,
    /// The voices to ask for by name (whisper, power), the bank's own first:
    /// its name is empty, unless every subbank has one.
    colors: Vec<(String, Registers)>,
    kind: Kind,
}

impl Voicebank {
    /// From the oto.ini files -- the folder each is in, from the bank's own,
    /// and its text -- the first of a repeated alias winning as
    /// in UTAU; prefix.map's; and character.yaml's, for what OpenUtau has in
    /// place of a prefix.map. The prefix.map where there is one, since it is
    /// what the bank sang from before subbanks were read.
    pub fn new(otos: &[(&str, &str)], prefix_map: &str, character_yaml: &str) -> Voicebank {
        let mut bank = Voicebank {
            entries: Vec::new(),
            aliases: BTreeMap::new(),
            registers: vec![Default::default(); 128],
            colors: Vec::new(),
            kind: Kind::default(),
        };
        for (oto, (_, text)) in otos.iter().enumerate() {
            for entry in lines(text).filter_map(|line| read_entry(oto, line)) {
                if !bank.aliases.contains_key(&entry.alias) {
                    bank.aliases.insert(entry.alias.clone(), bank.entries.len());
                    bank.entries.push(entry);
                }
            }
        }
        let mapped = bank.read_prefix_map(prefix_map);
        bank.use_subbanks(&read_subbanks(character_yaml), mapped);
        bank.kind = bank.find_kind(character_yaml);
        if bank.kind == Kind::Arpasing {
            let folders: Vec<_> = otos.iter().map(|(folder, _)| *folder).collect();
            bank.stop_steps_at_their_sounds(&folders);
        }
        bank
    }

    pub fn entries(&self) -> &[Entry] {
        &self.entries
    }

    pub fn kind(&self) -> Kind {
        self.kind
    }

    /// The prefix and suffix of the recordings for a note. A colour the bank
    /// does not have is its own voice.
    pub fn register(&self, tone: impl Into<Tone>) -> (&str, &str) {
        let Tone { midi, color } = tone.into();
        let registers = if color == 0 { &self.registers } else { self.colors.get(color).map_or(&self.registers, |c| &c.1) };
        let (prefix, suffix) = &registers[midi.clamp(0, 127) as usize];
        (prefix, suffix)
    }

    /// The voice colours to choose from, the bank's own voice first; nothing
    /// to choose with only that one.
    pub fn colors(&self) -> impl ExactSizeIterator<Item = &str> {
        self.colors.iter().map(|(name, _)| name.as_str())
    }

    /// A colour by its name: the bank's own voice for one it does not have, as
    /// a song keeps the name through a change of singer.
    pub fn color_named(&self, name: &str) -> usize {
        self.colors.iter().position(|(n, _)| n == name).unwrap_or(0)
    }

    fn read_prefix_map(&mut self, text: &str) -> bool {
        let mut says_anything = false;
        for line in lines(text) {
            let mut parts = line.split('\t');
            let (Some(name), Some(prefix)) = (parts.next(), parts.next()) else { continue };
            if let Some(note) = midi_note_from_name(name) {
                self.registers[note as usize] = (prefix.into(), parts.next().unwrap_or("").into());
                says_anything = true;
            }
        }
        says_anything
    }

    /// `mapped`: a prefix.map says what the bank's own voice is, and the
    /// subbanks only what else there is.
    fn use_subbanks(&mut self, banks: &[Subbank], mapped: bool) {
        // The plain one is the bank's own, or, where each has a name, the
        // first. With a prefix.map that is a voice of its own, without one.
        let own = match banks.first() {
            Some(first) if !mapped && banks.iter().all(|b| !b.color.is_empty()) => first.color.clone(),
            _ => String::new(),
        };
        if !mapped && !banks.is_empty() {
            self.registers = registers_of(banks, &own);
        }
        self.colors.push((own, Vec::new())); // `registers` is its
        for bank in banks {
            if !bank.color.is_empty() && !self.colors.iter().any(|(name, _)| *name == bank.color) {
                self.colors.push((bank.color.clone(), registers_of(banks, &bank.color)));
            }
        }
    }

    // OpenUtau's word for how the bank is sung, or, without it, the bank's own
    // aliases: diphones only an ARPAsing bank names so; and the vowels eo and
    // eu, which are no other language's here.
    fn find_kind(&self, character_yaml: &str) -> Kind {
        let named = lines(character_yaml).filter(|l| l.trim_start_matches(is_blank).starts_with("default_phonemizer:")).last();
        let has = |alias, midi| self.lookup(alias, midi).is_some();
        let some_register = |test: &dyn Fn(i32) -> bool| [48, 55, 60, 67, 72].into_iter().any(test);
        if named.is_some_and(|l| l.to_ascii_lowercase().contains("arpasing"))
            || some_register(&|midi| has("hh ah", midi) || has("- hh", midi))
        {
            Kind::Arpasing
        } else if some_register(&|midi| ["geu", "geo", "eu g", "eo g"].iter().all(|a| has(a, midi))) {
            Kind::Korean
        } else {
            Kind::Japanese
        }
    }

    /// A step "x y" sings y on to its cutoff; in the same recording, the step
    /// out of y ("y d") starts where y gives way to the next sound. A cutoff
    /// set past that (Milk English's "y uw" runs 240 ms on into "uw d"'s d)
    /// would have a note sing the next sound too, so the step is stopped where
    /// the one out of it starts to cross into it: that one's start and overlap.
    fn stop_steps_at_their_sounds(&mut self, folders: &[&str]) {
        fn affixes_of<'a>(registers: impl Iterator<Item = &'a (String, String)>) -> Vec<&'a str> {
            let mut affixes: Vec<&str> = Vec::new();
            for affix in registers.flat_map(|(prefix, suffix)| [prefix, suffix]) {
                if !affix.is_empty() && !affixes.contains(&affix.as_str()) {
                    affixes.push(affix);
                }
            }
            affixes
        }
        let affixes = affixes_of(self.registers.iter());
        // A colour's are names like "W" and "_P", and a bank may have sounds
        // that end so: only what leaves another of the bank's aliases is one.
        let of_colors = affixes_of(self.colors.iter().flat_map(|(_, registers)| registers));
        let mut own: Vec<(&str, &str)> = self.registers.iter().map(|(prefix, suffix)| (prefix.as_str(), suffix.as_str())).collect();
        own.sort_unstable();
        own.dedup();
        let is_alias = |bare: &str| self.find(bare).is_some() || own.iter().any(|(prefix, suffix)| self.find(&[prefix, bare, suffix].concat()).is_some());
        // An alias's two sounds, without the register's prefix and suffix or a
        // take's number ("uw l5A3" -> uw, l).
        let sounds_of = |mut alias: &str| {
            for affix in &of_colors {
                let bare = alias.strip_suffix(affix).or_else(|| alias.strip_prefix(affix));
                alias = bare.filter(|bare| is_alias(bare)).unwrap_or(alias);
            }
            for affix in &affixes {
                alias = alias.strip_suffix(affix).unwrap_or(alias);
                alias = alias.strip_prefix(affix).unwrap_or(alias);
            }
            let (from, to) = alias.split_once(' ').filter(|(_, to)| !to.contains(' '))?;
            let bare = |sound: &str| sound.trim_end_matches(|c: char| c.is_ascii_digit()).to_owned();
            Some((bare(from), bare(to))).filter(|(_, to)| !to.is_empty())
        };

        let mut by_file: BTreeMap<String, Vec<(usize, String, String)>> = BTreeMap::new();
        for (i, entry) in self.entries.iter().enumerate() {
            if let Some((from, to)) = sounds_of(&entry.alias) {
                by_file.entry(path_of(folders[entry.oto], &entry.wav)).or_default().push((i, from, to));
            }
        }
        for steps in by_file.values() {
            for (i, _, to) in steps.iter().filter(|(_, _, to)| to != "-") {
                let anchor = |t: &Oto| t.offset_ms + t.preutter_ms;
                let own = self.entries[*i].times;
                let ways_out = steps.iter().filter(|(_, from, into)| from == to && into != to);
                let limit = ways_out
                    .map(|(other, ..)| &self.entries[*other].times)
                    .filter(|other| anchor(other) > anchor(&own))
                    .map(|other| other.offset_ms + other.overlap_ms.max(0.0))
                    .reduce(f64::min);
                // Only where it leaves the sound something to sing.
                if let Some(limit) = limit.filter(|limit| *limit > own.offset_ms + own.consonant_ms + 30.0) {
                    self.entries[*i].end_limit_ms = limit;
                }
            }
        }
    }

    pub fn find(&self, alias: &str) -> Option<usize> {
        self.aliases.get(alias).copied()
    }

    /// An alias in the note's register, or without one: in the colour asked
    /// for, or, where that has no recording of it, in the bank's own voice.
    pub fn lookup(&self, alias: &str, tone: impl Into<Tone>) -> Option<usize> {
        let tone = tone.into();
        let at = |tone: Tone| {
            let (prefix, suffix) = self.register(tone);
            self.find(&[prefix, alias, suffix].concat())
        };
        at(tone).or_else(|| if tone.color == 0 { None } else { at(tone.midi.into()) }).or_else(|| self.find(alias))
    }

    /// Which recording sings `lyric`, given the lyric of the note it follows
    /// on from -- empty when it starts a phrase. In order, the first alias the
    /// bank has:
    ///
    ///   - the lyric as written, when it is already an alias with a space in
    ///     it ("a か", "- か"): whoever typed that meant it
    ///   - following on: "<vowel of the previous lyric> <lyric>" -- the
    ///     connected sound, which is what makes a VCV bank sing legato
    ///   - starting a phrase: "- <lyric>"
    ///   - "<lyric>", then "- <lyric>", then "* <lyric>"
    ///
    /// A lyric in romaji that finds nothing is tried again as the kana it
    /// spells, which is what a Japanese bank names its recordings.
    pub fn resolve(&self, lyric: &str, previous: &str, tone: impl Into<Tone>) -> Option<usize> {
        let tone = tone.into();
        let lyric = trim(lyric);
        if lyric.is_empty() {
            return None;
        }
        let written = |lyric: &str| {
            let as_typed = || self.lookup(lyric, tone).filter(|_| lyric.contains(' '));
            let connected = || match previous {
                "" => self.lookup(&format!("- {lyric}"), tone),
                _ => self.lookup(&format!("{} {lyric}", vowel_of(previous)?), tone),
            };
            let plain = || ["", "- ", "* "].iter().find_map(|before| self.lookup(&[before, lyric].concat(), tone));
            as_typed().or_else(connected).or_else(plain)
        };
        written(lyric).or_else(|| written(&romaji_to_kana(lyric)?))
    }

    /// A CVVC bank's VC part: the recording that takes `lyric`'s vowel into
    /// the consonant `next` starts with ("a k" before か), sung at the end of a
    /// note that runs straight into the next. None when the bank has a
    /// connected (VCV) recording of the pair -- that already sings the
    /// consonant -- or no VC for it, or the next lyric starts on a vowel.
    pub fn resolve_vc(&self, lyric: &str, next: &str, tone: impl Into<Tone>) -> Option<usize> {
        let tone = tone.into();
        let (lyric, next) = (trim(lyric), trim(next));
        // An alias typed out is sung as typed, with nothing added.
        if next.is_empty() || lyric.contains(' ') || next.contains(' ') {
            return None;
        }
        let vowel = vowel_of(lyric)?;
        let into = |sound: &str| self.lookup(&format!("{vowel} {sound}"), tone);
        if into(next).or_else(|| into(&romaji_to_kana(next)?)).is_some() {
            return None;
        }
        consonants_of(next).into_iter().find_map(into)
    }

    /// The recording for the step from `previous` into `symbol` (ARPAbet; "-"
    /// for silence either side): "previous symbol", then the same with a vowel
    /// close to either one in its place, then "- symbol" -- for a step the
    /// bank did not record, the sound alone.
    pub fn resolve_diphone(&self, previous: &str, symbol: &str, tone: impl Into<Tone>) -> Option<usize> {
        let tone = tone.into();
        let befores = || std::iter::once(previous).chain(close_to(previous).iter().copied());
        let afters = || std::iter::once(symbol).chain(close_to(symbol).iter().copied());
        let step = || afters().find_map(|to| befores().find_map(|from| self.lookup(&format!("{from} {to}"), tone)));
        let alone = |to: &str| self.lookup(&format!("- {to}"), tone).or_else(|| self.lookup(to, tone));
        step().or_else(|| if symbol == "-" { None } else { afters().find_map(alone) })
    }

    /// The recording live notes (a keyboard, the piano roll's previews) are
    /// played from: the bank's plain あ (a Korean one's "a"), or failing that
    /// its first alias.
    pub fn preview(&self) -> Option<usize> {
        let korean = || ["a", "- a"].iter().find_map(|a| self.lookup(a, 60)).filter(|_| self.kind == Kind::Korean);
        korean().or_else(|| self.resolve("あ", "", 60)).or_else(|| self.aliases.values().next().copied())
    }
}

/// What a colour's subbanks say of every note.
fn registers_of(banks: &[Subbank], color: &str) -> Registers {
    let register = |note: i32| {
        // The one with the note in its ranges, or the nearest to it; the
        // first of equals. With no ranges at all, the first.
        let distance = |b: &&Subbank| b.tone_ranges.iter().map(|(low, high)| (low - note).max(note - high).max(0)).min().unwrap_or(i32::MAX);
        let best = banks.iter().filter(|b| b.color == color).min_by_key(distance);
        best.map(|b| (b.prefix.clone(), b.suffix.clone())).unwrap_or_default()
    };
    (0..128).map(register).collect()
}

/// The singer's name from character.txt, or None.
pub fn read_name(character: &str) -> Option<&str> {
    let named = |line| trim(line).get(..5).is_some_and(|start| start.eq_ignore_ascii_case("name="));
    lines(character).filter(|line| named(line)).filter_map(|line| line.split_once('=')).map(|(_, name)| trim(name)).find(|n| !n.is_empty())
}

/// A text's lines, whichever way they end: \n, \r\n or \r.
fn lines(text: &str) -> impl Iterator<Item = &str> {
    text.split('\n').flat_map(|line| line.strip_suffix('\r').unwrap_or(line).split('\r'))
}

/// A recording's file, however the oto.ini writes it, from the bank's folder.
fn path_of(folder: &str, wav: &str) -> String {
    let folder = if wav.starts_with('/') { "" } else { folder };
    let mut parts = Vec::new();
    for part in folder.split(['/', '\\']).chain(wav.split('/')) {
        match part {
            "" | "." => {}
            ".." if parts.last().is_some_and(|last| *last != "..") => _ = parts.pop(),
            _ => parts.push(part),
        }
    }
    parts.join("/")
}

fn read_entry(oto: usize, line: &str) -> Option<Entry> {
    let (wav, fields) = trim(line).split_once('=')?;
    if wav.is_empty() {
        return None;
    }
    let wav = wav.replace('\\', "/");
    let mut fields = fields.split(',');
    let mut alias = trim(fields.next().unwrap_or(""));
    // An empty alias means the file's own name, which is how a plain CV bank
    // names "あ.wav" as あ.
    if alias.is_empty() {
        let name = wav.trim_end_matches('/').rsplit('/').next().unwrap_or("");
        alias = name.rsplit_once('.').map_or(name, |(stem, _)| if stem.is_empty() { name } else { stem });
    }
    let alias = alias.to_owned();
    let mut ms = || number(fields.next().unwrap_or(""));
    let times = Oto { offset_ms: ms(), consonant_ms: ms(), cutoff_ms: ms(), preutter_ms: ms(), overlap_ms: ms() };
    Some(Entry { alias, oto, wav, times, end_limit_ms: 0.0 })
}

//==============================================================================
// character.yaml's subbanks

/// One register (or voice colour) of a bank, as OpenUtau describes it.
#[derive(Debug, Default, PartialEq)]
struct Subbank {
    color: String,
    prefix: String,
    suffix: String,
    /// MIDI notes, both ends in.
    tone_ranges: Vec<(i32, i32)>,
}

const BLANKS: [char; 3] = [' ', '\t', '\r'];

/// A line up to its comment: a # with a space before it, outside quotes. The
/// one in A#3 is the note's.
fn without_comment(line: &str) -> &str {
    let mut quote = None;
    let mut before = ' ';
    let mut chars = line.char_indices();
    while let Some((i, c)) = chars.next() {
        let starts_word = BLANKS.contains(&before);
        before = c;
        match quote {
            Some('"') if c == '\\' => before = chars.next().map_or(c, |(_, escaped)| escaped),
            Some(q) if c == q => quote = None,
            Some(_) => {}
            None if matches!(c, '"' | '\'') && (starts_word || line[..i].ends_with(['[', ','])) => quote = Some(c),
            None if c == '#' && starts_word => return &line[..i],
            None => {}
        }
    }
    line
}

/// A value as written, plain or in either kind of quotes.
fn scalar_of(written: &str) -> String {
    let text = written.trim_matches(BLANKS);
    if matches!(text, "~" | "null") {
        return String::new();
    }
    let Some(quote) = text.chars().next().filter(|c| matches!(c, '"' | '\'')) else { return text.into() };
    let mut out = String::new();
    let mut chars = text[1..].chars().peekable();
    while let Some(c) = chars.next() {
        if quote == '"' && c == '\\' {
            out.push(chars.next().unwrap_or(c));
        } else if c == quote {
            // '' is one ' inside single quotes.
            if quote == '"' || chars.next_if_eq(&quote).is_none() {
                break;
            }
            out.push(c);
        } else {
            out.push(c);
        }
    }
    out
}

/// "C1-B7", or one note. None for anything else, or for a range with none of
/// MIDI's notes in it.
fn tone_range_of(text: &str) -> Option<(i32, i32)> {
    if text.chars().count() > 20 {
        return None;
    }
    // The dash between two notes rather than an octave's sign ("C-1-B7").
    let between = |(i, _)| Some((note_number(&text[..i])?, note_number(&text[i + 1..])?));
    let range = text.match_indices('-').filter(|(i, _)| *i > 0).find_map(between);
    let (a, b) = range.or_else(|| note_number(text).map(|note| (note, note)))?;
    let (low, high) = (a.min(b), a.max(b));
    (high >= 0 && low <= 127).then_some((low.max(0), high.min(127)))
}

/// The subbanks list of a character.yaml, as OpenUtau and the people who write
/// one by hand lay it out: a block list of block mappings, with the tone
/// ranges a list of either kind. Not a YAML parser; what it does not know it
/// steps over, so a broken file gives fewer subbanks, or none.
fn read_subbanks(yaml: &str) -> Vec<Subbank> {
    let mut banks: Vec<Subbank> = Vec::new();
    let (mut in_list, mut in_ranges, mut in_brackets) = (false, false, false);
    let mut item_indent = None;

    // "B4-B7, C8]": up to the bracket that closes it, which there may not be.
    let add_bracketed = |bank: &mut Subbank, text: &str| {
        let (inside, closed) = text.split_once(']').map_or((text, false), |(inside, _)| (inside, true));
        bank.tone_ranges.extend(inside.split(',').filter_map(|range| tone_range_of(&scalar_of(range))));
        !closed
    };

    for line in lines(yaml).map(without_comment) {
        let mut text = line.trim_matches(BLANKS);
        if text.is_empty() {
            continue;
        }
        let indent = line.find(|c| !matches!(c, ' ' | '\t')).unwrap_or(0);
        let item = text.strip_prefix('-').filter(|rest| rest.is_empty() || rest.starts_with(BLANKS));

        if !in_list {
            in_list = indent == 0 && text.starts_with("subbanks:");
            continue;
        }
        if indent == 0 && item.is_none() {
            break; // the next thing the file says
        }
        if in_brackets && let Some(bank) = banks.last_mut() {
            if item.is_none() && !text.contains(':') {
                in_brackets = add_bracketed(bank, text);
                continue;
            }
            in_brackets = false; // never closed
        }
        if let Some(rest) = item {
            text = rest.trim_matches(BLANKS);
            if indent > *item_indent.get_or_insert(indent) {
                if in_ranges && let Some(bank) = banks.last_mut() {
                    bank.tone_ranges.extend(tone_range_of(&scalar_of(text)));
                }
                continue;
            }
            banks.push(Subbank::default());
        }

        in_ranges = false;
        let (Some(bank), Some((key, value))) = (banks.last_mut(), text.split_once(':')) else { continue };
        let value = value.trim_matches(BLANKS);
        match key.trim_matches(BLANKS) {
            "color" => bank.color = scalar_of(value),
            "prefix" => bank.prefix = scalar_of(value),
            "suffix" => bank.suffix = scalar_of(value),
            "tone_ranges" => match value.strip_prefix('[') {
                _ if value.is_empty() => in_ranges = true,
                Some(inside) => in_brackets = add_bracketed(bank, inside),
                None => bank.tone_ranges.extend(tone_range_of(&scalar_of(value))),
            },
            _ => {}
        }
    }
    banks
}

#[cfg(test)]
mod tests {
    use super::*;

    fn alias(bank: &Voicebank, entry: Option<usize>) -> &str {
        entry.map_or("", |i| &bank.entries()[i].alias)
    }

    #[test]
    fn an_oto_is_read_field_by_field() {
        let otos = ["_かき.wav=a か, 12.5,80,-200,60,20\r\nsub\\い.wav=\r=x\n#junk\nか.wav=か,1", "k.wav=か,2\n.wav=,3"];
        let bank = Voicebank::new(&otos.map(|text| ("", text)), "", "");
        let got: Vec<_> = bank.entries().iter().map(|e| (e.alias.as_str(), e.oto, e.wav.as_str(), e.times.offset_ms)).collect();
        // The first か wins; no alias is the file's own name.
        assert_eq!(got, [("a か", 0, "_かき.wav", 12.5), ("い", 0, "sub/い.wav", 0.0), ("か", 0, "か.wav", 1.0), (".wav", 1, ".wav", 3.0)]);
        let first = Oto { offset_ms: 12.5, consonant_ms: 80.0, cutoff_ms: -200.0, preutter_ms: 60.0, overlap_ms: 20.0 };
        assert_eq!(bank.entries()[0].times, first);
    }

    #[test]
    fn a_lyric_finds_its_recording() {
        let bank = Voicebank::new(&[("", "1=- か\n2=a か\n3=か\n4=u k\n5=く\n6=* さ\n7=か_H\n8=え")], "C5\t\t_H\n", "");
        let sung = |lyric, previous, midi| alias(&bank, bank.resolve(lyric, previous, midi));
        assert_eq!((sung("か", "", 60), sung("か", "さ", 60), sung("か", "く", 60)), ("- か", "a か", "か"));
        assert_eq!((sung("ka", "sa", 60), sung("さ", "", 60), sung("u k", "", 60)), ("a か", "* さ", "u k"));
        assert_eq!((sung("か", "く", 72), sung("た", "", 60), sung(" ", "", 60)), ("か_H", "", ""));

        let vc = |lyric, next| alias(&bank, bank.resolve_vc(lyric, next, 60));
        assert_eq!((vc("く", "け"), vc("ku", "ke"), vc("く", "あ")), ("u k", "u k", ""));
        assert_eq!((vc("さ", "か"), vc("さ", "ka"), vc("く", "u け")), ("", "", "")); // a connected one, or typed out
        assert_eq!(alias(&bank, bank.preview()), "* さ"); // the first by name, with no あ
    }

    #[test]
    fn registers_come_from_subbanks_without_a_prefix_map() {
        let yaml = "name: X\nsubbanks:\n- color: ''\n  suffix: \"_L\"  # low\n  tone_ranges:\n  - C1-B3\n- suffix: _H\n  tone_ranges: [C4-A#4,\n    C5-B9]\n\
                    - color: Whisper\n  suffix: _W\n  tone_ranges: [C1-B7]\nother: 1\n- suffix: _X\n";
        let suffix = |bank: &Voicebank, midi| bank.register(midi).1.to_owned();
        let bank = Voicebank::new(&[], "", yaml);
        assert_eq!([20, 59, 60, 71, 127].map(|midi| suffix(&bank, midi)), ["_L", "_L", "_H", "_H", "_H"]);
        let mapped = Voicebank::new(&[], "C4\tp\t_M", yaml);
        assert_eq!((mapped.register(60), mapped.register(61)), (("p", "_M"), ("", "")));
    }

    #[test]
    fn a_colour_is_sung_from_its_own_subbanks() {
        let yaml = "subbanks:\n- color: Power\n  suffix: _P\n  tone_ranges: [C1-B3]\n- color: Power\n  suffix: _PH\n  tone_ranges: [C4-B7]\n\
                    - suffix: _N\n- color: Whisper\n  suffix: _W\n";
        let otos = [("", "1=か_N\n2=か_P\n3=か_PH\n4=か_W\n5=さ_N\n6=た\n7=a か_P\n8=u k_P\n9=u k_N")];
        let bank = Voicebank::new(&otos, "", yaml);
        assert_eq!(bank.colors().collect::<Vec<_>>(), ["", "Power", "Whisper"]);
        let sung = |color, lyric, previous, midi| alias(&bank, bank.resolve(lyric, previous, Tone { midi, color: bank.color_named(color) }));
        assert_eq!([("", 50), ("Power", 50), ("Power", 60), ("Whisper", 60), ("Gone", 60)].map(|(color, midi)| sung(color, "か", "", midi)),
                   ["か_N", "か_P", "か_PH", "か_W", "か_N"]);
        // Nothing recorded in the colour: the bank's own voice, then the bare alias.
        assert_eq!((sung("Power", "さ", "", 50), sung("Power", "た", "", 50), sung("Power", "か", "さ", 50)), ("さ_N", "た", "a か_P"));
        assert_eq!(alias(&bank, bank.resolve_vc("く", "か", Tone { midi: 50, color: 1 })), "u k_P");
        assert_eq!(bank.register(Tone { midi: 60, color: 99 }), ("", "_N"));

        // A prefix.map is the bank's own voice, with the colours beside it.
        let mapped = Voicebank::new(&otos, "C4\t\t_W\n", yaml);
        assert_eq!((mapped.register(60), mapped.register(Tone { midi: 60, color: 1 })), (("", "_W"), ("", "_PH")));
        // Every subbank named: the first is the bank's own.
        let named = Voicebank::new(&otos, "", "subbanks:\n- color: Power\n  suffix: _P\n- color: Whisper\n  suffix: _W\n");
        assert_eq!((named.colors().collect::<Vec<_>>(), named.register(60)), (vec!["Power", "Whisper"], ("", "_P")));
        assert_eq!(Voicebank::new(&otos, "", "").colors().len(), 1);
    }

    #[test]
    fn a_step_stops_in_every_colour() {
        let yaml = "default_phonemizer: ARPAsing\nsubbanks:\n- suffix: ''\n- color: Warm\n  suffix: w\n";
        let otos = [("", "1.wav=y uw,100,80,-700,60,20\n1.wav=uw d,400,90,-300,70,30\n\
                          2.wav=y uww,100,80,-700,60,20\n2.wav=uw dw,400,90,-300,70,30\n\
                          3.wav=b aw,100,80,-700,60,20\n3.wav=aw d,400,90,-300,70,30")];
        let bank = Voicebank::new(&otos, "", yaml);
        let limits: Vec<_> = bank.entries().iter().map(|e| e.end_limit_ms).collect();
        assert_eq!(limits, [430.0, 0.0, 430.0, 0.0, 430.0, 0.0]);
    }

    #[test]
    fn a_bank_says_how_it_is_sung() {
        let kind = |oto, yaml| Voicebank::new(&[("", oto)], "C4\t\tC4", yaml).kind();
        assert_eq!(kind("1=か", ""), Kind::Japanese);
        assert_eq!(kind("1=- hhC4", ""), Kind::Arpasing);
        assert_eq!(kind("1=か", "  default_phonemizer: OpenUtau.EnArpasingPhonemizer"), Kind::Arpasing);
        assert_eq!(kind("1=geu\n1=geo\n1=eu g\n1=eo gC4", ""), Kind::Korean);
    }

    /// One recording of "- y uw d": "y uw"'s cutoff runs on past where "uw d"
    /// starts to cross into the d. A held "uw" (no step out) is no limit.
    #[test]
    fn a_step_stops_where_the_step_out_of_its_sound_starts() {
        let top = "a/1.wav=- yA3,0,60,-200,50,0\na/1.wav=y uwA3,100,80,-700,60,20\n2.wav=uw zA3,300,1,-9,9,0";
        let sub = "1.wav=uw dA3,400,90,-300,70,30\n.\\1.wav=uw3A3,300,40,-500,20,20";
        let bank = Voicebank::new(&[("", top), ("a", sub)], "C4\t\tA3", "default_phonemizer: ARPAsing");
        let limits: Vec<_> = bank.entries().iter().map(|e| e.end_limit_ms).collect();
        assert_eq!(limits, [120.0, 430.0, 0.0, 0.0, 0.0]);
        assert_eq!((path_of(".", "../x/./b.wav"), path_of("a", "/b.wav")), ("../x/b.wav".into(), "b.wav".into()));
    }

    #[test]
    fn a_vowel_close_by_stands_in() {
        let bank = Voicebank::new(&[("", "1=ao l\n2=- hh\n3=b")], "", "");
        let step = |from, to| alias(&bank, bank.resolve_diphone(from, to, 60));
        assert_eq!((step("ow", "l"), step("s", "hh"), step("s", "b")), ("ao l", "- hh", "b"));
        assert_eq!((step("-", "ao"), step("b", "-")), ("", ""));
    }

    #[test]
    fn a_name_is_read() {
        assert_eq!(read_name("image=a.bmp\r\n Name= 春 \r\nname=x"), Some("春"));
        assert_eq!(read_name("name=\nauthor=y"), None);
    }

    #[test]
    fn a_shortened_preutterance_enters_later() {
        let oto = Oto { offset_ms: 100.0, consonant_ms: 80.0, cutoff_ms: -400.0, preutter_ms: 60.0, overlap_ms: 20.0 };
        let region = |from_ms, to_ms, consonant_ms| Region { from_ms, to_ms, consonant_ms };
        assert_eq!(oto.region(60.0, 1.0, 0.0, 900.0), region(100.0, 500.0, 80.0));
        assert_eq!(oto.region(40.0, 1.0, 450.0, 900.0), region(120.0, 450.0, 60.0));
        assert_eq!(Oto { cutoff_ms: 850.0, ..oto }.region(120.0, 2.0, 0.0, 900.0), region(100.0, 110.0, 80.0));
    }
}
