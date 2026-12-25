//! An SFZ instrument read from its text (src/kernels/sfz/SfzFile.cpp, opcode
//! for opcode), and laid out as carve-core's player reads it (SfzKernel.cpp's
//! Source::index). The page finds the files: it is told which `#include`s and
//! samples the text names.

use std::cell::RefCell;
use std::collections::{BTreeMap, HashMap};
use std::sync::Arc;

use carve_core::audio_clip::AudioFile;
use carve_core::instruments::sfz::{ControllerView, ModulationView, RegionView, SourceView};
use serde::Deserialize;
use serde_json::{Value, json};

use crate::tree::{read_double, read_int};

const MAX_INCLUDE_DEPTH: usize = 8;
/// The longest line a #define may expand to, and the most text read, its
/// #includes and all.
const MAX_LINE: usize = 1 << 16;
const MAX_TEXT: usize = 16 << 20;
/// The format's own curves; an instrument's usually go on from here.
const BUILT_IN_CURVES: i32 = 7;
/// Past any file's length, and one more is no overflow.
const MAX_FRAME: i64 = 1 << 40;

// RegionView's enums.
const TRIGGERS: [&str; 4] = ["attack", "release", "first", "legato"];
const RELEASE: i32 = 1;
const LOOP_MODES: [&str; 5] = ["", "no_loop", "one_shot", "loop_continuous", "loop_sustain"];

/// What a controller can move, by ModulationView::target.
const TARGETS: [(&str, i32); 13] = [
    ("tune", 0),
    ("pitch", 0),
    ("volume", 1),
    ("gain", 1),
    ("amplitude", 2),
    ("pan", 3),
    ("width", 4),
    ("ampeg_delay", 5),
    ("ampeg_attack", 6),
    ("ampeg_hold", 7),
    ("ampeg_decay", 8),
    ("ampeg_sustain", 9),
    ("ampeg_release", 10),
];

type Curve = [f32; 128];
type Opcodes = Vec<(String, String)>;

struct Region {
    sample: String,
    /// All but where its audio and its lists are.
    view: RegionView,
    velocity_curve: Vec<(i32, f32)>,
    controllers: Vec<ControllerView>,
    /// `curve` as the file numbers them.
    modulations: Vec<ModulationView>,
}

impl Region {
    fn new() -> Region {
        let view = RegionView {
            left: std::ptr::null(),
            right: std::ptr::null(),
            frames: 0,
            sample_rate: 44100.0,
            channels: 0,
            lo_key: 0,
            hi_key: 127,
            lo_vel: 1,
            hi_vel: 127,
            key_center: 60,
            key_track: 100.0,
            transpose: 0,
            tune: 0.0,
            bend_up: 200.0,
            bend_down: -200.0,
            volume: 0.0,
            amplitude: 100.0,
            pan: 0.0,
            amp_vel_track: 100.0,
            offset: 0,
            end: -1,
            loop_start: -1,
            loop_end: -1,
            loop_mode: 0,
            trigger: 0,
            amp_delay: 0.0,
            amp_attack: 0.0,
            amp_hold: 0.0,
            amp_decay: 0.0,
            amp_sustain: 100.0,
            amp_release: 0.001,
            seq_length: 1,
            seq_position: 1,
            lo_rand: 0.0,
            hi_rand: 1.0,
            sw_last: -1,
            sw_down: -1,
            sw_up: -1,
            sw_previous: -1,
            group: 0,
            off_by: 0,
            off_mode: 0,
            first_controller: 0,
            num_controllers: 0,
            width: 100.0,
            velocity_curve: -1,
            first_modulation: 0,
            num_modulations: 0,
        };
        Region { sample: String::new(), view, velocity_curve: Vec::new(), controllers: Vec::new(), modulations: Vec::new() }
    }

    /// Sounds nothing: it is there for what its group stops.
    fn is_silence(&self) -> bool {
        self.sample == "*silence"
    }

    /// Every value inside the range the format gives it, and finite.
    fn clamp(&mut self) {
        let v = &mut self.view;
        for (value, low, high, fallback) in [
            (&mut v.key_track, -1200.0, 1200.0, 100.0),
            (&mut v.tune, -9600.0, 9600.0, 0.0),
            (&mut v.bend_up, -9600.0, 9600.0, 200.0),
            (&mut v.bend_down, -9600.0, 9600.0, -200.0),
            (&mut v.volume, -144.0, 24.0, 0.0),
            (&mut v.amplitude, 0.0, 100.0, 100.0),
            (&mut v.pan, -100.0, 100.0, 0.0),
            (&mut v.width, -100.0, 100.0, 100.0),
            (&mut v.amp_vel_track, -100.0, 100.0, 100.0),
            (&mut v.lo_rand, 0.0, 1.0, 0.0),
            (&mut v.hi_rand, 0.0, 1.0, 1.0),
            (&mut v.amp_delay, 0.0, 100.0, 0.0),
            (&mut v.amp_attack, 0.0, 100.0, 0.0),
            (&mut v.amp_hold, 0.0, 100.0, 0.0),
            (&mut v.amp_decay, 0.0, 100.0, 0.0),
            (&mut v.amp_release, 0.0, 100.0, 0.0),
            (&mut v.amp_sustain, 0.0, 100.0, 100.0),
        ] {
            *value = within(*value, low, high, fallback);
        }
        for key in [&mut v.lo_key, &mut v.hi_key, &mut v.lo_vel, &mut v.hi_vel, &mut v.key_center] {
            *key = (*key).clamp(0, 127);
        }
        v.transpose = v.transpose.clamp(-127, 127);
        v.offset = v.offset.clamp(0, MAX_FRAME);
        for frame in [&mut v.end, &mut v.loop_start, &mut v.loop_end] {
            *frame = if *frame < 0 { -1 } else { (*frame).min(MAX_FRAME) };
        }
        for m in &mut self.modulations {
            m.depth = within(m.depth, -12000.0, 12000.0, 0.0);
        }
    }

    fn controller(&mut self, cc: i32) -> &mut ControllerView {
        let at = self.controllers.iter().position(|c| c.cc == cc).unwrap_or_else(|| {
            self.controllers.push(ControllerView { cc, lo: 0, hi: 127 });
            self.controllers.len() - 1
        });
        &mut self.controllers[at]
    }

    fn modulation(&mut self, target: i32, cc: i32) -> &mut ModulationView {
        let at = self.modulations.iter().position(|m| m.target == target && m.cc == cc).unwrap_or_else(|| {
            self.modulations.push(ModulationView { target, cc, depth: 0.0, curve: 0 });
            self.modulations.len() - 1
        });
        &mut self.modulations[at]
    }
}

pub struct Instrument {
    regions: Vec<Region>,
    /// The keys that switch articulation rather than play; -1 when the file
    /// does not say.
    switch_keys: (i32, i32),
    default_switch: i32,
    /// Every key a region's sw_last names, low to high, with its label.
    articulations: Vec<(i32, String)>,
    initial_controllers: [f32; 128],
    /// The controllers named that something listens to.
    controls: Vec<(i32, String)>,
    curves: BTreeMap<i32, Curve>,
    unsupported: Vec<String>,
}

/// What the app's reader takes for a space: a wide one is part of a name.
fn space(c: char) -> bool {
    matches!(c, ' ' | '\t'..='\r')
}

fn within(value: f32, low: f32, high: f32, fallback: f32) -> f32 {
    if value.is_finite() { value.clamp(low, high) } else { fallback }
}

fn float(text: &str) -> f32 {
    read_double(text) as f32
}

fn long(text: &str) -> i64 {
    let t = text.trim_start();
    let (negative, body) = match t.strip_prefix('-') {
        Some(rest) => (true, rest),
        None => (false, t.strip_prefix('+').unwrap_or(t)),
    };
    let n = body.bytes().take_while(u8::is_ascii_digit).fold(0i64, |n, d| n.wrapping_mul(10).wrapping_add(i64::from(d - b'0')));
    if negative { n.wrapping_neg() } else { n }
}

/// The controller number `name` ends with after `prefix`: "locc64".
fn controller_in(name: &str, prefix: &str) -> Option<i32> {
    let digits = name.strip_prefix(prefix)?;
    let number = !digits.is_empty() && digits.bytes().all(|b| b.is_ascii_digit());
    Some(read_int(digits)).filter(|cc| number && (0..128).contains(cc))
}

/// A key as SFZ writes it: a MIDI number or a note name (c4 is 60). -1 for
/// neither.
fn key_in(text: &str, offset: i32) -> i32 {
    let s = text.trim_matches(space).to_lowercase();
    let number = |s: &str| !s.is_empty() && s.bytes().all(|b| b == b'-' || b.is_ascii_digit());
    if number(&s) {
        return read_int(&s).wrapping_add(offset).clamp(-1, 127);
    }
    let b = s.as_bytes();
    let Some(letter @ b'a'..=b'g') = b.first().copied() else { return -1 };
    let mut note = [9, 11, 0, 2, 4, 5, 7][usize::from(letter - b'a')];
    let mut octave = &s[1..];
    if let Some(rest) = octave.strip_prefix('#') {
        (note, octave) = (note + 1, rest);
    } else if s.chars().count() > 2
        && let Some(rest) = octave.strip_prefix('b')
    {
        (note, octave) = (note - 1, rest);
    }
    if !number(octave) {
        return -1;
    }
    let key = read_int(octave).wrapping_add(1).wrapping_mul(12).wrapping_add(note).wrapping_add(offset);
    if (0..128).contains(&key) { key } else { -1 }
}

fn built_in_curve(index: i32) -> Curve {
    std::array::from_fn(|i| {
        let x = i as f32 / 127.0;
        match index {
            1 => 2.0 * x - 1.0,
            2 => 1.0 - x,
            3 => 1.0 - 2.0 * x,
            4 => x * x,
            5 => x.sqrt(),
            6 => (1.0 - x).sqrt(),
            _ => x,
        }
    })
}

/// Straight lines between the points; 0 at 0 and 1 at 127 unless one says
/// otherwise.
fn curve_through(points: &[(i32, f32)]) -> Curve {
    let mut at = BTreeMap::from([(0i32, 0.0f32), (127, 1.0)]);
    for &(x, y) in points.iter().filter(|p| (0..128).contains(&p.0)) {
        at.insert(x, within(y, -10.0, 10.0, 0.0));
    }
    let at: Vec<(i32, f32)> = at.into_iter().collect();
    let mut table = [0.0; 128];
    for pair in at.windows(2) {
        let ((from, a), (to, b)) = (pair[0], pair[1]);
        for x in from..=to {
            table[x as usize] = a + (b - a) * (x - from) as f32 / (to - from) as f32;
        }
    }
    table
}

// ---------------------------------------------------------------------------
// The text

/// The text of an #include, by its path as written; None when it is not here.
type Include<'a> = &'a dyn Fn(&str) -> Option<String>;

/// Line comments go line by line: a path may hold a slash, never two.
fn without_block_comments(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(at) = rest.find("/*") {
        out.push_str(&rest[..at]);
        out.push(' ');
        rest = rest[at + 2..].find("*/").map_or("", |end| &rest[at + 2 + end + 2..]);
    }
    out + rest
}

struct Lines<'a> {
    include: Include<'a>,
    defines: Vec<(String, String)>, // longest name first
    lines: Vec<String>,
    read: usize,
}

impl Lines<'_> {
    fn define(&mut self, name: &str, value: &str) {
        if let Some(d) = self.defines.iter_mut().find(|d| d.0 == name) {
            d.1 = value.into();
            return;
        }
        self.defines.push((name.into(), value.into()));
        self.defines.sort_by_key(|d| std::cmp::Reverse(d.0.chars().count()));
    }

    fn substitute(&self, line: &str) -> String {
        let mut line = line.to_string();
        if !line.contains('$') {
            return line;
        }
        for (name, value) in &self.defines {
            line = line.replace(name, value);
            // A define of defines can double a line at every step.
            if line.chars().count() > MAX_LINE {
                return String::new();
            }
        }
        line
    }

    fn read(&mut self, text: &str, depth: usize) {
        // A file that includes itself many times over would grow as a power.
        self.read += text.len();
        if self.read > MAX_TEXT {
            return;
        }
        for line in without_block_comments(text).split(['\n', '\r']) {
            let line = line.split("//").next().unwrap_or_default().trim_matches(space);
            if let Some(rest) = line.strip_prefix("#define") {
                let rest = rest.trim_matches(space);
                let (name, value) = rest.split_once(' ').unwrap_or((rest, ""));
                if name.starts_with('$') {
                    self.define(name.trim_matches(space), value.trim_matches(space));
                }
            } else if let Some(rest) = line.strip_prefix("#include") {
                let path = self.substitute(rest.trim_matches(space));
                let quoted = path.strip_prefix(['"', '\'']).map(|p| p.strip_suffix(['"', '\'']).unwrap_or(p));
                let path = quoted.unwrap_or(&path).trim_matches(space);
                if depth < MAX_INCLUDE_DEPTH
                    && !path.is_empty()
                    && let Some(included) = (self.include)(&path.replace('\\', "/"))
                {
                    self.read(&included, depth + 1);
                }
            } else if !line.is_empty() {
                self.lines.push(self.substitute(line));
            }
        }
    }
}

/// Where an opcode's value ends: at the next "name=" or "<header>", or the
/// line's end. A value may hold spaces (a sample's path, a label).
fn value_end(line: &[char], from: usize) -> usize {
    let mut i = from;
    while i < line.len() {
        if !space(line[i]) {
            i += 1;
            continue;
        }
        let word = (i..line.len()).find(|&j| !space(line[j])).unwrap_or(line.len());
        if line.get(word) == Some(&'<') {
            return i;
        }
        let after = (word..line.len()).find(|&k| !(line[k].is_ascii_alphanumeric() || matches!(line[k], '_' | '$'))).unwrap_or(line.len());
        if after > word && line.get(after) == Some(&'=') {
            return i;
        }
        // Neither the spaces nor the word after them start anything.
        i = after.max(word);
    }
    line.len()
}

/// Each header with the opcodes after it. What comes before the first is
/// under one with no name.
fn tokenize(lines: &[String]) -> Vec<(String, Opcodes)> {
    let mut headers: Vec<(String, Opcodes)> = Vec::new();
    for line in lines {
        let line: Vec<char> = line.chars().collect();
        let text = |from: usize, to: usize| line[from..to].iter().collect::<String>().trim_matches(space).to_string();
        let find = |c: char, from: usize| (from..line.len()).find(|&i| line[i] == c);
        let mut i = 0;
        while i < line.len() {
            if space(line[i]) {
                i += 1;
            } else if line[i] == '<' {
                let Some(close) = find('>', i) else { break };
                headers.push((text(i + 1, close).to_lowercase(), Vec::new()));
                i = close + 1;
            } else {
                let Some(equals) = find('=', i) else { break };
                let (name, end) = (text(i, equals), value_end(&line, equals + 1));
                if headers.is_empty() {
                    headers.push(Default::default());
                }
                if let Some(header) = headers.last_mut().filter(|_| !name.is_empty()) {
                    header.1.push((name.to_lowercase(), text(equals + 1, end)));
                }
                i = end;
            }
        }
    }
    headers
}

struct Reader {
    instrument: Instrument,
    default_path: String,
    note_offset: i32,
    labels: HashMap<i32, String>, // sw_label, by switch key
    /// A label written before the sw_last it names.
    pending_label: String,
    control_labels: BTreeMap<i32, String>,
}

impl Reader {
    fn unsupported(&mut self, what: &str) {
        if !self.instrument.unsupported.iter().any(|u| u == what) {
            self.instrument.unsupported.push(what.into());
        }
    }

    fn control(&mut self, opcodes: &Opcodes) {
        for (name, value) in opcodes {
            let start = |r: &mut Reader, cc: i32, value: f32| r.instrument.initial_controllers[cc as usize] = within(value, 0.0, 127.0, 0.0);
            if name == "default_path" {
                self.default_path = value.replace('\\', "/");
            } else if name == "note_offset" {
                self.note_offset = self.note_offset.wrapping_add(read_int(value));
            } else if name == "octave_offset" {
                self.note_offset = self.note_offset.wrapping_add(read_int(value).wrapping_mul(12));
            } else if let Some(cc) = controller_in(name, "set_cc") {
                start(self, cc, float(value));
            } else if let Some(cc) = controller_in(name, "set_hdcc") {
                start(self, cc, float(value) * 127.0);
            } else if let Some(cc) = controller_in(name, "label_cc") {
                self.control_labels.insert(cc, value.clone());
            } else if !name.starts_with("label_cc") && !name.starts_with("label_key") {
                self.unsupported(name);
            }
        }
    }

    fn curve(&mut self, opcodes: &Opcodes) {
        let mut index = self.instrument.curves.last_key_value().map_or(0, |c| c.0 + 1).max(BUILT_IN_CURVES);
        let mut points = Vec::new();
        for (name, value) in opcodes {
            if name == "curve_index" {
                index = read_int(value).clamp(0, 100_000);
            } else if let Some(at) = controller_in(name, "v") {
                points.push((at, float(value)));
            } else {
                self.unsupported(name);
            }
        }
        self.instrument.curves.insert(index, curve_through(&points));
    }

    fn apply(&mut self, r: &mut Region, name: &str, value: &str) {
        let key = key_in(value, self.note_offset);
        let (number, whole) = (float(value), read_int(value));
        let v = &mut r.view;
        match name {
            "sample" => {
                // "*silence" and the player's other generators are in no folder.
                let path = if value.starts_with('*') { value.to_string() } else { format!("{}{}", self.default_path, value.replace('\\', "/")) };
                r.sample = path.trim_matches(space).trim_start_matches("./").into();
            }
            "lokey" => v.lo_key = key,
            "hikey" => v.hi_key = key,
            "key" => (v.lo_key, v.hi_key, v.key_center) = (key, key, key),
            "lovel" => v.lo_vel = whole,
            "hivel" => v.hi_vel = whole,
            "pitch_keycenter" => v.key_center = key,
            "pitch_keytrack" => v.key_track = number,
            "transpose" => v.transpose = whole,
            "tune" | "pitch" => v.tune = number,
            "bend_up" => v.bend_up = number,
            "bend_down" => v.bend_down = number,
            "volume" | "gain" => v.volume = number,
            "amplitude" => v.amplitude = number,
            "pan" => v.pan = number,
            "width" => v.width = number,
            "amp_veltrack" => v.amp_vel_track = number,
            "offset" => v.offset = long(value),
            "end" => v.end = long(value),
            "loop_mode" | "loopmode" => v.loop_mode = LOOP_MODES.iter().position(|m| *m == value).unwrap_or(0) as i32,
            "loop_start" | "loopstart" => v.loop_start = long(value),
            "loop_end" | "loopend" => v.loop_end = long(value),
            "ampeg_delay" => v.amp_delay = number,
            "ampeg_attack" => v.amp_attack = number,
            "ampeg_hold" => v.amp_hold = number,
            "ampeg_decay" => v.amp_decay = number,
            "ampeg_sustain" => v.amp_sustain = number,
            "ampeg_release" => v.amp_release = number,
            "trigger" => v.trigger = if value == "release_key" { RELEASE } else { TRIGGERS.iter().position(|t| *t == value).unwrap_or(0) as i32 },
            "seq_length" => v.seq_length = whole.max(1),
            "seq_position" => v.seq_position = whole.max(1),
            "lorand" => v.lo_rand = number,
            "hirand" => v.hi_rand = number,
            "sw_last" => v.sw_last = key,
            "sw_down" => v.sw_down = key,
            "sw_up" => v.sw_up = key,
            "sw_previous" => v.sw_previous = key,
            "sw_lokey" => self.instrument.switch_keys.0 = key,
            "sw_hikey" => self.instrument.switch_keys.1 = key,
            "sw_default" => self.instrument.default_switch = key,
            "sw_label" if v.sw_last >= 0 => drop(self.labels.insert(v.sw_last, value.into())),
            "sw_label" => self.pending_label = value.into(),
            "group" => v.group = whole,
            "off_by" => v.off_by = whole,
            "off_mode" => v.off_mode = i32::from(value == "normal"),
            "lochan" | "hichan" | "polyphony" | "note_polyphony" => {} // one channel; the player caps the voices
            _ => {
                if let Some(at) = controller_in(name, "amp_velcurve_") {
                    r.velocity_curve.push((at, number));
                } else if let Some(cc) = controller_in(name, "locc") {
                    r.controller(cc).lo = whole;
                } else if let Some(cc) = controller_in(name, "hicc") {
                    r.controller(cc).hi = whole;
                } else if !modulate(r, name, value) {
                    self.unsupported(name);
                }
            }
        }
    }

    /// Headers above a region are applied as its own are, in turn, before it.
    fn region(&mut self, levels: [&Opcodes; 4]) {
        let mut r = Region::new();
        self.pending_label.clear();
        for (name, value) in levels.into_iter().flatten() {
            self.apply(&mut r, name, value);
            if name == "sw_last" && !self.pending_label.is_empty() {
                self.labels.insert(r.view.sw_last, std::mem::take(&mut self.pending_label));
            }
        }
        r.clamp();
        if r.sample.starts_with('*') && !r.is_silence() {
            // "*sine" and the rest are the player's own generators.
            self.unsupported(&format!("sample={}", r.sample));
        } else if !r.sample.is_empty() {
            self.instrument.regions.push(r);
        }
    }

    fn finish(mut self) -> Instrument {
        let i = &mut self.instrument;
        let mut keys: Vec<i32> = i.regions.iter().map(|r| r.view.sw_last).filter(|k| *k >= 0).collect();
        keys.sort_unstable();
        keys.dedup();
        i.articulations = keys.into_iter().map(|k| (k, self.labels.remove(&k).unwrap_or_default())).collect();
        for (cc, label) in self.control_labels {
            let listens = |r: &Region| r.controllers.iter().any(|c| c.cc == cc) || r.modulations.iter().any(|m| m.cc == cc && m.depth.abs() > 0.0);
            if !label.is_empty() && i.regions.iter().any(listens) {
                i.controls.push((cc, label));
            }
        }
        self.instrument
    }
}

/// "tune_oncc90" and the like: whether `name` is one. The depth is written
/// _onccN, or _ccN as some players also take it, or ccN alone (v1).
fn modulate(r: &mut Region, name: &str, value: &str) -> bool {
    for (target, id) in TARGETS {
        let Some(part) = name.strip_prefix(target) else { continue };
        if let Some(cc) = ["_oncc", "_cc", "cc"].iter().find_map(|p| controller_in(part, p)) {
            r.modulation(id, cc).depth = float(value);
        } else if let Some(cc) = controller_in(part, "_curvecc") {
            r.modulation(id, cc).curve = read_int(value);
        } else if controller_in(part, "_smoothcc").is_none() {
            // Every change is smoothed as it is.
            continue;
        }
        return true;
    }
    false
}

/// Never fails: what cannot be read is skipped.
pub fn parse(text: &str, include: Include) -> Instrument {
    let mut lines = Lines { include, defines: Vec::new(), lines: Vec::new(), read: 0 };
    lines.read(text, 0);
    let instrument = Instrument {
        regions: Vec::new(),
        switch_keys: (-1, -1),
        default_switch: -1,
        articulations: Vec::new(),
        initial_controllers: [0.0; 128],
        controls: Vec::new(),
        curves: BTreeMap::new(),
        unsupported: Vec::new(),
    };
    let mut reader = Reader {
        instrument,
        default_path: String::new(),
        note_offset: 0,
        labels: HashMap::new(),
        pending_label: String::new(),
        control_labels: BTreeMap::new(),
    };
    let (mut global, mut master, mut group) = (Opcodes::new(), Opcodes::new(), Opcodes::new());
    for (name, opcodes) in tokenize(&lines.lines) {
        match name.as_str() {
            "control" => reader.control(&opcodes),
            "curve" => reader.curve(&opcodes),
            "global" => (global, master, group) = (opcodes, Opcodes::new(), Opcodes::new()),
            "master" => (master, group) = (opcodes, Opcodes::new()),
            "group" => group = opcodes,
            "region" | "" => reader.region([&global, &master, &group, &opcodes]),
            _ => reader.unsupported(&format!("<{name}>")),
        }
    }
    reader.finish()
}

impl Instrument {
    fn is_switch(&self, key: i32) -> bool {
        match self.switch_keys {
            (low, high) if low >= 0 && high >= 0 => (low..=high).contains(&key),
            _ => self.articulations.iter().any(|a| a.0 == key),
        }
    }

    /// The switch in force before any is pressed.
    fn initial_switch(&self) -> i32 {
        if self.default_switch >= 0 { self.default_switch } else { self.articulations.first().map_or(-1, |a| a.0) }
    }

    /// Every file the regions name, once, in the order first met.
    fn samples(&self) -> Vec<&str> {
        let mut seen = std::collections::HashSet::new();
        self.regions.iter().filter(|r| !r.is_silence()).map(|r| r.sample.as_str()).filter(|s| seen.insert(*s)).collect()
    }

    /// Middle C where it plays that, or the middle of its range
    /// (SfzEditor::previewKey).
    fn preview_key(&self) -> i32 {
        let played = self.regions.iter().filter(|r| !r.is_silence() && (!self.is_switch(r.view.lo_key) || r.view.lo_key != r.view.hi_key));
        let (low, high) = played.fold((127, 0), |(low, high), r| (low.min(r.view.lo_key), high.max(r.view.hi_key)));
        if low > high || (low..=high).contains(&60) { 60 } else { (low + high) / 2 }
    }
}

// ---------------------------------------------------------------------------
// With its files

/// The .sfz, and its #includes by the paths they are named by.
#[derive(Deserialize)]
pub struct Texts {
    main: String,
    #[serde(default)]
    includes: HashMap<String, String>,
}

/// What the page shows of it and looks for, from `Texts` as JSON. `includes`:
/// those named and not given.
pub fn describe(json: &str) -> Result<Value, String> {
    let texts: Texts = serde_json::from_str(json).map_err(|e| e.to_string())?;
    let missing = RefCell::new(Vec::new());
    let i = parse(&texts.main, &|path| {
        let text = texts.includes.get(path).cloned();
        if text.is_none() && !missing.borrow().iter().any(|m| m == path) {
            missing.borrow_mut().push(path.to_string());
        }
        text
    });
    Ok(json!({
        "includes": missing.take(),
        "samples": i.samples(),
        "regions": i.regions.len(),
        "articulations": i.articulations,
        "controls": i.controls.iter().map(|(cc, label)| json!([cc, label, i.initial_controllers[*cc as usize]])).collect::<Vec<_>>(),
        "unsupported": i.unsupported,
        "previewKey": i.preview_key(),
    }))
}

/// An instrument laid out for the player. `view` points into the rest, which
/// is never changed after.
pub struct Source {
    view: SourceView,
    _regions: Vec<RegionView>,
    _controllers: Vec<ControllerView>,
    _modulations: Vec<ModulationView>,
    _curves: Vec<Curve>,
    _audio: HashMap<String, Arc<AudioFile>>,
}

impl Source {
    /// `sound`: a sample's audio; its regions stay silent without.
    pub fn read(json: &str, sound: impl Fn(&str) -> Option<Arc<AudioFile>>) -> Result<Source, String> {
        let texts: Texts = serde_json::from_str(json).map_err(|e| e.to_string())?;
        let instrument = parse(&texts.main, &|path| texts.includes.get(path).cloned());
        if instrument.regions.is_empty() {
            return Err("no regions to play".into());
        }
        let audio = instrument.samples().into_iter().filter_map(|s| Some((s.to_string(), sound(s)?))).collect();
        Ok(Source::of(&instrument, audio))
    }

    fn of(instrument: &Instrument, audio: HashMap<String, Arc<AudioFile>>) -> Source {
        let (mut regions, mut controllers, mut modulations) = (Vec::new(), Vec::new(), Vec::new());
        // The format's curves at their own numbers, then each other one
        // something goes through, once.
        let mut curves: Vec<Curve> = (0..BUILT_IN_CURVES).map(built_in_curve).collect();
        let mut places: HashMap<i32, i32> = HashMap::new();
        let mut velocities: HashMap<Vec<(i32, u32)>, i32> = HashMap::new();
        let mut view = SourceView { initial_controllers: instrument.initial_controllers, initial_switch: instrument.initial_switch(), ..SourceView::EMPTY };
        for r in &instrument.regions {
            let mut v = r.view;
            if let Some(sound) = audio.get(&r.sample).filter(|s| s.channels.first().is_some_and(|c| !c.is_empty())) {
                let left = &sound.channels[0];
                v.left = left.as_ptr();
                v.right = sound.channels.get(1).unwrap_or(left).as_ptr();
                v.frames = left.len() as i64;
                v.sample_rate = sound.rate;
                v.channels = sound.channels.len() as i32;
            }
            v.first_controller = controllers.len() as u32;
            v.num_controllers = r.controllers.len() as u32;
            controllers.extend_from_slice(&r.controllers);
            if !r.velocity_curve.is_empty() {
                let points = r.velocity_curve.iter().map(|p| (p.0, p.1.to_bits())).collect();
                v.velocity_curve = *velocities.entry(points).or_insert_with(|| {
                    curves.push(curve_through(&r.velocity_curve));
                    curves.len() as i32 - 1
                });
            }
            v.first_modulation = modulations.len() as u32;
            for m in r.modulations.iter().filter(|m| m.depth.abs() > 0.0) {
                let curve = match instrument.curves.get(&m.curve) {
                    Some(curve) => *places.entry(m.curve).or_insert_with(|| {
                        curves.push(*curve);
                        curves.len() as i32 - 1
                    }),
                    None if (0..BUILT_IN_CURVES).contains(&m.curve) => m.curve,
                    None => 0,
                };
                modulations.push(ModulationView { curve, ..*m });
            }
            v.num_modulations = modulations.len() as u32 - v.first_modulation;
            regions.push(v);
            if v.trigger == RELEASE {
                for key in v.lo_key..=v.hi_key {
                    view.release_keys[key as usize] = 1;
                }
            }
        }
        for key in 0..128 {
            view.switch_keys[key as usize] = instrument.is_switch(key).into();
        }
        (view.regions, view.num_regions) = (regions.as_ptr(), regions.len());
        (view.controllers, view.num_controllers) = (controllers.as_ptr(), controllers.len());
        (view.modulations, view.num_modulations) = (modulations.as_ptr(), modulations.len());
        (view.curves, view.num_curves) = (curves.as_ptr(), curves.len());
        Source { view, _regions: regions, _controllers: controllers, _modulations: modulations, _curves: curves, _audio: audio }
    }

    pub fn view(&self) -> SourceView {
        self.view
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn read(text: &str) -> Instrument {
        parse(text, &|path| (path == "a/more.sfz").then(|| "<region> sample=$Name.wav key=c5".into()))
    }

    #[test]
    fn headers_hand_down_and_values_hold_spaces() {
        let i = read("<control> default_path=Dir\\ note_offset=1\n#define $Name x\n<global> volume=-3 /* no\nmatter */ <group> lokey=c3 hikey=70 // key=1\n<region> sample=.\\a b.wav pan=20 <region> sample=c.wav volume=2\n<group>\n#include \"a\\more.sfz\"\n");
        let what: Vec<_> = i.regions.iter().map(|r| (r.sample.as_str(), r.view.lo_key, r.view.hi_key, r.view.volume, r.view.pan)).collect();
        assert_eq!(what, [("Dir/.\\a b.wav".replace('\\', "/").as_str(), 49, 71, -3.0, 20.0), ("Dir/c.wav", 49, 71, 2.0, 0.0), ("Dir/x.wav", 73, 73, -3.0, 0.0)]);
    }

    #[test]
    fn what_is_not_a_number_or_a_file_harms_nothing() {
        let i = read("<region> sample=a.wav tune=1e30 pan=nan key=h2 lovel=-4 end=-7 loop_mode=x cutoff=3 <region> sample=*sine <region> key=3 <effect> a=1");
        let v = &i.regions[0].view;
        assert_eq!((i.regions.len(), v.tune, v.pan, v.lo_key, v.lo_vel, v.end, v.loop_mode), (1, 9600.0, 0.0, 0, 0, -1, 0));
        assert_eq!(i.unsupported, ["cutoff", "sample=*sine", "<effect>"]);
        // Includes itself, and doubles at every line.
        let again = parse("#include \"x\"\n#include \"x\"\n<region> sample=a.wav", &|_| Some("#include \"x\"\n#include \"x\"\n<region> sample=b.wav".into()));
        assert!(again.regions.len() < 2000);
        let doubling: String = (0..64).map(|_| "#define $a $a$a\n").chain(["<region> sample=$a.wav"]).collect();
        read(&doubling);
    }

    #[test]
    fn a_player_is_told_where_everything_is() {
        let texts = json!({ "main": "<control> label_cc7=Tone set_cc7=9\n<curve> v064=0.1\n<global> sw_label=Mute sw_last=c1\n<region> sample=a.wav tune_oncc7=50 tune_curvecc7=7 locc1=3 amp_velcurve_1=1\n<region> sample=b.wav trigger=release key=40 amp_velcurve_1=1\n#include \"n.sfz\"" }).to_string();
        let about = describe(&texts).unwrap();
        assert_eq!((&about["includes"], &about["samples"], &about["articulations"], &about["controls"]), (&json!(["n.sfz"]), &json!(["a.wav", "b.wav"]), &json!([[24, "Mute"]]), &json!([[7, "Tone", 9.0]])));
        let sound = Arc::new(AudioFile { rate: 8000.0, channels: vec![vec![0.5; 3]] });
        let source = Source::read(&texts, |path| (path == "a.wav").then(|| sound.clone())).unwrap();
        let (a, b, m) = (&source._regions[0], &source._regions[1], &source._modulations[0]);
        assert_eq!((a.frames, a.sample_rate, a.left, a.right, b.frames), (3, 8000.0, sound.channels[0].as_ptr(), sound.channels[0].as_ptr(), 0));
        assert_eq!((a.velocity_curve, b.velocity_curve, m.curve, a.num_controllers, b.first_controller), (7, 7, 8, 1, 1));
        let view = source.view();
        assert_eq!((view.initial_switch, view.switch_keys[24], view.release_keys[40], view.initial_controllers[7]), (24, 1, 1, 9.0));
        assert!(Source::read(r#"{"main":"<group> key=1"}"#, |_| None).is_err());
    }
}
