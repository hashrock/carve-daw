//! An OpenUtau project (.ustx) as UTAU singers' parts: src/model/
//! UstxImport.cpp, rule for rule. What comes of a part from there on is a
//! UST's (ust.rs).

use std::collections::BTreeMap;

use carve_core::singing::kana::vowel_of;

use crate::tempo::{MAX_BPM, MIN_BPM};
use crate::tree::read_double;
use crate::ust::{self, MAX_LENGTH_TICKS as MAX_TICKS, Note, PitchPoint, TICKS_PER_BEAT, Ust, Vibrato, round};

pub struct Project {
    /// The tracks that have notes: a name, when its maker gave it one.
    pub parts: Vec<(String, Ust)>,
    /// (beat, numerator, denominator), the first at beat 0.
    pub signatures: Vec<(f64, i32, i32)>,
}

// ---------------------------------------------------------------------------
// As much of YAML as a .ustx is written in: mappings and lists by their
// indentation or in braces and brackets, and scalars plain, quoted or as a
// block. What it does not understand it steps over.

#[derive(Clone, Debug, Default, PartialEq)]
struct Node {
    scalar: String,
    fields: Vec<(String, Node)>,
    items: Vec<Node>,
}

static NONE: Node = Node { scalar: String::new(), fields: Vec::new(), items: Vec::new() };

impl Node {
    fn get(&self, key: &str) -> &Node {
        self.fields.iter().find(|f| f.0 == key).map_or(&NONE, |f| &f.1)
    }
    fn has(&self, key: &str) -> bool {
        self.fields.iter().any(|f| f.0 == key)
    }
    fn number_or(&self, otherwise: f64) -> f64 {
        Some(&self.scalar).filter(|s| !s.is_empty()).map(|s| read_double(s)).filter(|v| v.is_finite()).unwrap_or(otherwise)
    }
    fn number(&self) -> f64 {
        self.number_or(0.0)
    }
    fn ticks(&self) -> f64 {
        self.number().clamp(0.0, MAX_TICKS)
    }
    fn text(&self) -> &str {
        self.scalar.trim()
    }
}

struct Line {
    indent: usize,
    content: String,
}

/// A file made to run the stack out goes deeper than any OpenUtau writes.
const MAX_DEPTH: usize = 32;

struct Reader {
    lines: Vec<Line>,
    at: usize,
}

fn is_item(content: &str) -> bool {
    content == "-" || content.starts_with("- ")
}

/// Where a "key:" ends, for a line that has one.
fn end_of_key(content: &str) -> Option<usize> {
    let mut quote = content.chars().next().filter(|c| matches!(c, '"' | '\''));
    if content.starts_with(['{', '[']) {
        return None;
    }
    let mut chars = content.char_indices().skip(usize::from(quote.is_some())).peekable();
    while let Some((i, c)) = chars.next() {
        if quote.is_some() {
            quote = quote.filter(|q| *q != c);
        } else if c == ':' && chars.peek().is_none_or(|n| n.1 == ' ') {
            return Some(i);
        }
    }
    None
}

#[derive(Clone, Copy, Default)]
struct Open {
    brackets: i32,
    quote: Option<char>,
}

impl Open {
    fn is_open(self) -> bool {
        self.brackets > 0 || self.quote.is_some()
    }
    fn after(mut self, content: &str) -> Open {
        let mut chars = content.chars();
        while let Some(c) = chars.next() {
            match (self.quote, c) {
                (Some('"'), '\\') => drop(chars.next()),
                (Some(q), _) => self.quote = Some(q).filter(|q| *q != c),
                (None, '"' | '\'') => self.quote = Some(c),
                (None, '{' | '[') => self.brackets += 1,
                (None, '}' | ']') => self.brackets -= 1,
                _ => {}
            }
        }
        self
    }
}

impl Reader {
    fn new(text: &str) -> Reader {
        let lines = text.split('\n').flat_map(|l| l.strip_suffix('\r').unwrap_or(l).split('\r')).filter_map(|line| {
            let content = line.trim_start();
            let skipped = content.is_empty() || content.starts_with('#') || content == "---";
            (!skipped).then(|| Line { indent: line.chars().count() - content.chars().count(), content: content.trim_end().into() })
        });
        Reader { lines: lines.collect(), at: 0 }
    }

    fn read(mut self) -> Node {
        if self.lines.is_empty() { Node::default() } else { self.block(0) }
    }

    fn here(&self, wanted: impl Fn(&Line) -> bool) -> bool {
        self.lines.get(self.at).is_some_and(wanted)
    }

    fn skip_deeper(&mut self, indent: Option<usize>) {
        while self.here(|l| indent.is_none_or(|i| l.indent > i)) {
            self.at += 1;
        }
    }

    fn block(&mut self, depth: usize) -> Node {
        let mut node = Node::default();
        let indent = self.lines[self.at].indent;
        if depth > MAX_DEPTH {
            self.skip_deeper(indent.checked_sub(1));
            return node;
        }
        if is_item(&self.lines[self.at].content) {
            while self.here(|l| l.indent == indent && is_item(&l.content)) {
                let item = self.item(depth);
                node.items.push(item);
            }
            return node;
        }
        while self.here(|l| l.indent == indent && !is_item(&l.content)) {
            let content = self.lines[self.at].content.clone();
            self.at += 1;
            let Some(colon) = end_of_key(&content) else {
                // A scalar of its own, or a line that is neither.
                if node.fields.is_empty() && node.scalar.is_empty() {
                    node = self.value(content, indent, depth);
                }
                continue;
            };
            let value = self.value(content[colon + 1..].trim_start().into(), indent, depth);
            node.fields.push((unquoted(content[..colon].trim()), value));
        }
        self.skip_deeper(Some(indent));
        node
    }

    fn item(&mut self, depth: usize) -> Node {
        let line = &mut self.lines[self.at];
        let rest = line.content[1..].trim_start().to_string();
        let indent = line.indent;
        // "- key: value" starts a mapping whose other fields line up under
        // that key: the line is read again as its first.
        if !rest.is_empty() && (is_item(&rest) || end_of_key(&rest).is_some()) {
            line.indent += line.content.chars().count() - rest.chars().count();
            line.content = rest;
            return self.block(depth + 1);
        }
        self.at += 1;
        self.value(rest, indent, depth)
    }

    /// What follows a key or a dash, past its line.
    fn value(&mut self, mut value: String, indent: usize, depth: usize) -> Node {
        let mut node = Node::default();
        let Some(first) = value.chars().next() else {
            // On the lines under it: further in, or a list level with it.
            return if self.here(|l| l.indent > indent || (l.indent == indent && is_item(&l.content))) { self.block(depth + 1) } else { node };
        };
        if matches!(first, '|' | '>') {
            let from = self.at;
            self.skip_deeper(Some(indent));
            let lines: Vec<&str> = self.lines[from..self.at].iter().map(|l| l.content.as_str()).collect();
            node.scalar = lines.join(if first == '|' { "\n" } else { " " });
            return node;
        }
        // A brace, bracket or quote still open goes on over the next lines.
        if matches!(first, '{' | '[' | '"' | '\'') {
            let mut open = Open::default().after(&value);
            while open.is_open() && self.here(|l| l.indent > indent) {
                let line = &self.lines[self.at].content;
                open = open.after(line);
                value.push(' ');
                value.push_str(line);
                self.at += 1;
            }
            return Flow { text: value.chars().collect(), at: 0 }.read(depth + 1);
        }
        while self.here(|l| l.indent > indent) {
            value.push(' ');
            value.push_str(&self.lines[self.at].content);
            self.at += 1;
        }
        node.scalar = value.split(" #").next().unwrap_or_default().trim().into();
        node
    }
}

fn unquoted(text: &str) -> String {
    if !text.starts_with(['"', '\'']) {
        return text.into();
    }
    Flow { text: text.chars().collect(), at: 0 }.quoted()
}

/// What is written on one line.
struct Flow {
    text: Vec<char>,
    at: usize,
}

impl Flow {
    fn peek(&self) -> Option<char> {
        self.text.get(self.at).copied()
    }
    fn next(&mut self) -> Option<char> {
        let c = self.peek();
        self.at += usize::from(c.is_some());
        c
    }
    fn space(&mut self) {
        while self.peek().is_some_and(char::is_whitespace) {
            self.at += 1;
        }
    }

    fn quoted(&mut self) -> String {
        let quote = self.next();
        let mut out = String::new();
        while let Some(c) = self.next() {
            if Some(c) == quote {
                // '' inside single quotes is one of them.
                if c != '\'' || self.peek() != Some('\'') {
                    break;
                }
                self.at += 1;
                out.push('\'');
            } else if c == '\\' && quote == Some('"') && self.peek().is_some() {
                self.escape(&mut out);
            } else {
                out.push(c);
            }
        }
        out
    }

    fn escape(&mut self, out: &mut String) {
        let digits = match self.next() {
            Some('x') => 2,
            Some('u') => 4,
            Some('U') => 8,
            Some('n') => return out.push('\n'),
            Some('t') => return out.push('\t'),
            c => return out.extend(c),
        };
        let mut code = 0u32;
        for _ in 0..digits {
            let Some(digit) = self.peek().and_then(|c| c.to_digit(16)) else { break };
            code = code.wrapping_mul(16).wrapping_add(digit);
            self.at += 1;
        }
        out.extend(char::from_u32(code).filter(|_| code > 0));
    }

    fn read(&mut self, depth: usize) -> Node {
        let mut node = Node::default();
        self.space();
        if depth > MAX_DEPTH {
            self.at = self.text.len();
            return node;
        }
        match self.peek() {
            Some(open @ ('{' | '[')) => {
                self.at += 1;
                loop {
                    self.space();
                    match self.peek() {
                        None => return node,
                        Some(c) if c == if open == '{' { '}' } else { ']' } => {
                            self.at += 1;
                            return node;
                        }
                        Some(',' | '}' | ']') => {
                            self.at += 1;
                            continue;
                        }
                        _ => {}
                    }
                    let mut value = self.read(depth + 1);
                    self.space();
                    let colon = self.peek() == Some(':');
                    self.at += usize::from(colon);
                    if open == '[' {
                        node.items.push(value);
                        continue;
                    }
                    let key = std::mem::take(&mut value.scalar);
                    value = Node::default();
                    if colon {
                        self.space();
                        if !matches!(self.peek(), Some(',' | '}')) {
                            value = self.read(depth + 1);
                        }
                    }
                    node.fields.push((key, value));
                }
            }
            Some('"' | '\'') => node.scalar = self.quoted(),
            _ => {
                let from = self.at;
                while let Some(c) = self.peek().filter(|c| !matches!(c, ',' | '{' | '}' | '[' | ']')) {
                    if c == ':' && self.text.get(self.at + 1).is_none_or(|n| *n == ' ') {
                        break;
                    }
                    self.at += 1;
                }
                node.scalar = self.text[from..self.at].iter().collect::<String>().trim().into();
            }
        }
        node
    }
}

// ---------------------------------------------------------------------------
// The project

/// `colors`: the track's voice_color_names, which a note's voice colour (CLR)
/// is a place in.
fn note_in(from: &Node, part_tick: f64, colors: &[Node]) -> Note {
    let mut points: Vec<PitchPoint> = from
        .get("pitch")
        .get("data")
        .items
        .iter()
        .map(|p| {
            // OpenUtau's names as UTAU's PBM letters.
            let shape = match p.get("shape").scalar.as_str() {
                "l" => Some(b's'),
                "o" => Some(b'r'),
                "i" => Some(b'j'),
                _ => None,
            };
            PitchPoint { ms: p.get("x").number(), semitones: p.get("y").number() / 10.0, shape }
        })
        .collect();
    points.sort_by(|a, b| a.ms.total_cmp(&b.ms));
    let v = from.get("vibrato");
    let mut note = Note {
        start: (part_tick + from.get("position").ticks()) / TICKS_PER_BEAT,
        length: from.get("duration").ticks() / TICKS_PER_BEAT,
        pitch: from.get("tone").number_or(60.0).clamp(0.0, 127.0) as i32,
        velocity: 100,
        lyric: from.get("lyric").text().into(),
        points,
        vibrato: (v.get("length").number() > 0.0 && v.get("depth").number() > 0.0).then(|| Vibrato {
            length: v.get("length").number(),
            cycle_ms: v.get("period").number_or(175.0),
            depth_cents: v.get("depth").number(),
            fade_in: v.get("in").number(),
            fade_out: v.get("out").number(),
            phase: v.get("shift").number(),
            height: v.get("drift").number(),
        }),
        ..Note::default()
    };
    // A note is several phonemes where its bank records them apart; the first
    // is the note's own.
    let own = |list: &'static str| from.get(list).items.iter().filter(|e| e.get("index").number() == 0.0);
    for e in own("phoneme_expressions") {
        let value = e.get("value").number_or(100.0);
        match e.get("abbr").scalar.as_str() {
            "vol" => note.velocity = round(value.clamp(0.0, 200.0)).clamp(1, 127),
            "vel" => note.consonant = round((100.0 - value).clamp(-100.0, 100.0)),
            "clr" if e.get("value").number() >= 0.0 => {
                note.color = colors.get(e.get("value").number() as usize).map(|c| c.scalar.clone()).unwrap_or_default();
            }
            _ => {}
        }
    }
    for change in own("phoneme_overrides") {
        let delta = |key: &str| f64::from(round(change.get(key).number().clamp(-1000.0, 1000.0)));
        (note.preutter_delta, note.overlap_delta) = (delta("preutter_delta"), delta("overlap_delta"));
    }
    note
}

/// Whether a note states one of these away from what OpenUtau starts it at.
fn states(note: &Node, defaults: &[(&str, f64)]) -> bool {
    note.get("phoneme_expressions")
        .items
        .iter()
        .any(|e| defaults.iter().any(|d| e.get("abbr").scalar == d.0 && (e.get("value").number_or(d.1) - d.1).abs() > 1.0e-9))
}

type Curve = Vec<(f64, f64)>;

fn curve_in(part: &Node, part_tick: f64, abbr: &str, low: f64, high: f64) -> Curve {
    let curves = part.get("curves").items.iter().filter(|c| c.get("abbr").scalar == abbr);
    curves
        .flat_map(|c| c.get("xs").items.iter().zip(&c.get("ys").items))
        .map(|(x, y)| ((part_tick + x.ticks()) / TICKS_PER_BEAT, y.number().clamp(low, high)))
        .collect()
}

/// In beat order, one point a beat.
fn put_in_order(curve: &mut Curve) {
    curve.sort_by(|a, b| a.0.total_cmp(&b.0));
    curve.dedup_by(|b, a| b.0 - a.0 < 1.0e-9);
}

/// DYN, in tenths of a dB. OpenUtau sings at 0 dB either side of a part's
/// curve; the track's is one line through all of its parts', so each is put
/// to rest a tick away.
fn dynamics_in(part: &Node, part_tick: f64, out: &mut Curve) {
    const TICK: f64 = 1.0 / TICKS_PER_BEAT;
    let mut curve = curve_in(part, part_tick, "dyn", -240.0, 120.0);
    put_in_order(&mut curve);
    let (Some(first), Some(last)) = (curve.first().copied(), curve.last().copied()) else { return };
    if first.1 != 0.0 && first.0 >= TICK {
        out.push((first.0 - TICK, 0.0));
    }
    out.extend(curve.iter().map(|p| (p.0, p.1 / 10.0)));
    if last.1 != 0.0 {
        out.push((last.0 + TICK, 0.0));
    }
}

/// A held note as a Japanese bank sings one: the vowel it is held on. A bank
/// that sings whole phrases knows "+" itself.
fn held_lyric(before: &str) -> &'static str {
    // Letters could be a word or a syllable of another language.
    let kana = before.chars().last().is_some_and(|c| ('\u{3001}'..'\u{3100}').contains(&c));
    match vowel_of(before).filter(|_| kana) {
        Some('a') => "あ",
        Some('i') => "い",
        Some('u') => "う",
        Some('e') => "え",
        Some('o') => "お",
        Some('n') => "ん",
        _ => "+",
    }
}

/// In singing order, with what a note's line owes the one before it.
fn finish(track: &mut Ust, snaps: Vec<bool>) {
    let mut notes: Vec<(Note, bool)> = std::mem::take(&mut track.notes).into_iter().zip(snaps).collect();
    notes.sort_by(|a, b| a.0.start.total_cmp(&b.0.start));
    for (note, snaps) in notes {
        track.notes.push(note);
        let i = track.notes.len() - 1;
        if !ust::follows_on(&track.notes, i) {
            continue;
        }
        let [before, note] = &mut track.notes[i - 1..] else { continue };
        if note.lyric.starts_with('+') {
            note.lyric = held_lyric(&before.lyric).into();
        }
        if let Some(first) = note.points.first_mut().filter(|_| snaps) {
            first.semitones = f64::from(before.pitch - note.pitch);
        }
    }
    track.length = track.notes.iter().map(|n| n.start + n.length).fold(0.0, f64::max);
    put_in_order(&mut track.deviation);
    put_in_order(&mut track.dynamics);
}

/// What `tempos:` says; the `bpm:` at the top is only where older versions
/// kept it, and newer ones leave it at 120.
fn tempos_in(root: &Node) -> Vec<(f64, f64)> {
    let tempo = |n: &Node| Some(n.get("bpm").number()).filter(|bpm| *bpm > 0.0 && *bpm <= 1000.0).map(|bpm| bpm.clamp(MIN_BPM, MAX_BPM));
    let mut tempos: Vec<(f64, f64)> = root.get("tempos").items.iter().filter_map(|t| Some((t.get("position").ticks() / TICKS_PER_BEAT, tempo(t)?))).collect();
    if tempos.is_empty() {
        tempos.push((0.0, tempo(root).unwrap_or(120.0)));
    }
    tempos.sort_by(|a, b| a.0.total_cmp(&b.0));
    // The last one said for a beat is the one that plays.
    let mut kept: Vec<(f64, f64)> = Vec::new();
    for t in tempos {
        match kept.last_mut() {
            Some(last) if t.0 - last.0 < 1.0e-9 => last.1 = t.1,
            Some(last) if (t.1 - last.1).abs() <= 1.0e-9 => {}
            _ => kept.push(t),
        }
    }
    kept[0].0 = 0.0;
    kept
}

fn signatures_in(root: &Node) -> Vec<(f64, i32, i32)> {
    let mut stated: Vec<&Node> = root.get("time_signatures").items.iter().collect();
    if stated.is_empty() && root.has("beat_per_bar") {
        stated.push(root);
    }
    stated.sort_by(|a, b| a.get("bar_position").number().total_cmp(&b.get("bar_position").number()));
    let mut out: Vec<(f64, i32, i32)> = Vec::new();
    let (mut beat, mut bar, mut numerator, mut denominator) = (0.0, 0, 4, 4);
    for s in stated {
        let at = s.get("bar_position").number().clamp(0.0, 10000.0) as i32;
        beat += f64::from((at - bar) * numerator) * 4.0 / f64::from(denominator);
        bar = at;
        numerator = s.get("beat_per_bar").number_or(4.0).clamp(1.0, 32.0) as i32;
        let unit = s.get("beat_unit").number_or(4.0).clamp(0.0, 64.0) as i32;
        denominator = if (1..=32).contains(&unit) && unit.count_ones() == 1 { unit } else { 4 };
        if out.last().is_some_and(|l| beat - l.0 < 1.0e-9) {
            out.pop();
        }
        out.push((beat, numerator, denominator));
    }
    out
}

/// None for text that is no project, or holds no notes.
pub fn parse(text: &str) -> Option<Project> {
    let root = Reader::new(text).read();
    if !root.has("voice_parts") && !root.has("tracks") {
        return None;
    }
    let tempos = tempos_in(&root);
    let mut made: BTreeMap<usize, (String, Ust, Vec<bool>)> = BTreeMap::new();
    for part in &root.get("voice_parts").items {
        let part_tick = part.get("position").ticks();
        let number = part.get("track_no").number().clamp(0.0, 9999.0) as usize;
        let (name, track, snaps) = made.entry(number).or_insert_with(|| (String::new(), Ust::new(tempos.clone()), Vec::new()));
        let colors = root.get("tracks").items.get(number).map_or(&[][..], |t| &t.get("voice_color_names").items);
        for from in &part.get("notes").items {
            let note = note_in(from, part_tick, colors);
            // OpenUtau has no rests: a note with nothing to sing is a slip.
            if note.length <= 0.0 || note.lyric.is_empty() || note.lyric.eq_ignore_ascii_case("R") {
                continue;
            }
            let left = &mut track.left_out;
            left.flags += usize::from(states(from, &[("gen", 0.0), ("bre", 0.0), ("lpf", 0.0), ("norm", 86.0)]));
            left.modulation += usize::from(states(from, &[("mod", 0.0)]));
            left.envelope += usize::from(states(from, &[("atk", 100.0), ("dec", 0.0)]));
            track.notes.push(note);
            snaps.push(from.get("pitch").get("snap_first").scalar != "false");
        }
        // PITD, in cents.
        track.deviation.extend(curve_in(part, part_tick, "pitd", -2400.0, 2400.0).iter().map(|p| (p.0, p.1 / 100.0)));
        dynamics_in(part, part_tick, &mut track.dynamics);
        if name.is_empty() {
            *name = part.get("name").text().into();
        }
    }
    let mut parts = Vec::new();
    for (number, (mut name, mut track, snaps)) in made {
        if track.notes.is_empty() {
            continue;
        }
        finish(&mut track, snaps);
        if let Some(of) = root.get("tracks").items.get(number) {
            if !of.get("track_name").text().is_empty() {
                name = of.get("track_name").text().into();
            }
            track.singer = of.get("singer").text().into();
        }
        // One OpenUtau gave it says nothing.
        if name == "New Part" {
            name.clear();
        }
        parts.push((name, track));
    }
    (!parts.is_empty()).then(|| Project { parts, signatures: signatures_in(&root) })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn as_much_yaml_as_a_project_is_written_in() {
        let n = Reader::new("a: 1 # one\r\n\"b: c\": 'it''s'\nlist:\n- x: 1\n  y: \"\\u3042\\n\"\n- [1, {p: q}, ' ,']\n- - 5\ntext: >-\n  two\n  lines\nflow: {k: [1,\n  2], e: , \"z\": 3}\nlong: one\n  more\nnone:\nlast: x").read();
        assert_eq!((n.get("a").scalar.as_str(), n.get("b: c").scalar.as_str(), n.get("text").scalar.as_str()), ("1", "it's", "two lines"));
        let list = &n.get("list").items;
        assert_eq!((list[0].get("y").scalar.as_str(), list[1].items[1].get("p").scalar.as_str(), list[1].items[2].scalar.as_str(), list[2].items[0].scalar.as_str()), ("あ\n", "q", " ,", "5"));
        let flow = n.get("flow");
        assert_eq!((flow.get("k").items.len(), flow.has("e"), flow.get("z").number()), (2, true, 3.0));
        assert_eq!((n.get("long").scalar.as_str(), n.has("none"), n.get("last").scalar.as_str()), ("one more", true, "x"));
        // Neither of these ends in a stack run out.
        Reader::new(&"[".repeat(100_000)).read();
        Reader::new(&(0..5000).map(|i| format!("{}a:\n", " ".repeat(i))).collect::<String>()).read();
    }

    #[test]
    fn a_project_of_two_tracks() {
        let p = parse(include_str!("../../fuzz/corpus/ustx/two-tracks.ustx")).unwrap();
        assert_eq!(p.parts.iter().map(|t| (t.0.as_str(), t.1.count())).collect::<Vec<_>>(), [("lead: main", 2), ("talk", 1)]);
        assert_eq!(p.signatures, [(0.0, 3, 4), (6.0, 4, 4)]);
        let lead = &p.parts[0].1;
        assert_eq!((lead.tempos.as_slice(), lead.singer.as_str()), (&[(0.0, 170.0), (4.0, 180.0)][..], "Someone"));
        assert_eq!((lead.notes[1].lyric.as_str(), lead.notes[1].points[0].semitones, lead.notes[0].consonant), ("あ", -3.0, -20));
        let coloured = parse("tracks:\n- voice_color_names: ['', Power]\nvoice_parts:\n- notes:\n  - {duration: 480, lyric: a, phoneme_expressions: [{index: 0, abbr: clr, value: 1}]}\n  - {position: 480, duration: 480, lyric: a, phoneme_expressions: [{index: 0, abbr: clr, value: 9}]}\n").unwrap();
        assert_eq!(coloured.parts[0].1.notes.iter().map(|n| n.color.as_str()).collect::<Vec<_>>(), ["Power", ""]);
        assert!(parse("name: x").is_none() && parse("tracks: []").is_none() && parse("").is_none());
    }
}
