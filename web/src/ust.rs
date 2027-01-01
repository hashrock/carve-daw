//! A UTAU sequence (.ust) as a UTAU singer's pattern: src/model/UstImport.cpp,
//! which says what of a UST is read and why. Rule for rule, so a cover begun
//! here is the one the app begins (scripts/check-web-song.sh).

use std::collections::HashMap;
use std::f64::consts::{PI, TAU};

use serde::Serialize;

use crate::clips::value_on;
use crate::line::{self, Segment};
use crate::singer::{Placed, Sing, Style};
use crate::tempo::{MAX_BPM, MIN_BPM};
use crate::tree::{Tree, read_double};

pub const TICKS_PER_BEAT: f64 = 480.0;
const SPACING: f64 = 1.0 / 64.0;
/// Ten thousand bars: a longer note is a broken number.
pub const MAX_LENGTH_TICKS: f64 = TICKS_PER_BEAT * 4.0 * 10000.0;
const MAX_POINTS_PER_NOTE: usize = 4096;
/// model::singing::joinBeats
const JOIN_BEATS: f64 = 1.0 / 16.0;
/// Pattern::maxSungPitchOffset, and the dynamics' range.
const MAX_PITCH: f32 = 12.0;
const DYNAMICS_DB: (f64, f64) = (-24.0, 12.0);

/// The oto.ini's preutterance and overlap for (a lyric, the one before it when
/// it follows on, a pitch).
pub type OtoTiming<'a> = &'a dyn Fn(&str, &str, i32) -> Option<(f64, f64)>;

/// A line's points: (beat, value).
type Curve = Vec<(f64, f64)>;

#[derive(Clone, Copy)]
pub struct PitchPoint {
    pub ms: f64,
    pub semitones: f64,
    /// PBM's letter: 's', 'r', 'j', or none for UTAU's S-curve.
    pub shape: Option<u8>,
}

#[derive(Clone, Copy)]
pub struct Vibrato {
    pub length: f64,
    pub cycle_ms: f64,
    pub depth_cents: f64,
    pub fade_in: f64,
    pub fade_out: f64,
    pub phase: f64,
    pub height: f64,
}

#[derive(Clone, Copy)]
pub struct Envelope {
    pub p: [f64; 5],
    pub v: [f64; 4],
    pub v5: Option<f64>,
    pub draws_fade_in: bool,
    pub draws_fade_out: bool,
}

#[derive(Clone, Default)]
pub struct Note {
    pub start: f64,
    pub length: f64,
    pub pitch: i32,
    pub velocity: i32,
    pub lyric: String,
    /// A .ustx's voice colour; empty for the singer's own.
    pub color: String,
    pub consonant: i32,
    pub preutter_ms: Option<f64>,
    pub overlap_ms: Option<f64>,
    pub start_point_ms: f64,
    /// Away from the oto.ini's: how a .ustx says it.
    pub preutter_delta: f64,
    pub overlap_delta: f64,
    pub points: Vec<PitchPoint>,
    pub vibrato: Option<Vibrato>,
    pub envelope: Option<Envelope>,
}

/// How many notes say something that is not read (app::describeUstLeftOut).
#[derive(Clone, Default, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LeftOut {
    pub flags: usize,
    pub modulation: usize,
    pub start_point: usize,
    /// A .ustx's, attack and decay; a .ust's is read.
    pub envelope: usize,
}

#[derive(Clone)]
pub struct Ust {
    pub notes: Vec<Note>,
    pub length: f64,
    /// VoiceDir: where the voicebank was on its maker's disk.
    pub singer: String,
    /// (beat, BPM), the first at beat 0.
    pub tempos: Vec<(f64, f64)>,
    pub left_out: LeftOut,
    /// A .ustx's drawn pitch, on top of what the notes say: (beat, semitones).
    pub deviation: Curve,
    /// Its drawn dynamics, in dB.
    pub dynamics: Curve,
}

fn finite(v: f64) -> f64 {
    if v.is_finite() { v } else { 0.0 }
}

/// juce::roundToInt
pub fn round(v: f64) -> i32 {
    v.round_ties_even() as i32
}

type Keys<'a> = HashMap<&'a str, &'a str>;

fn text_of<'a>(keys: &Keys<'a>, key: &str) -> &'a str {
    keys.get(key).copied().unwrap_or_default().trim()
}

fn number(keys: &Keys, key: &str) -> Option<f64> {
    let text = text_of(keys, key);
    (!text.is_empty()).then(|| read_double(text)).filter(|v| v.is_finite())
}

/// "1,2,,4": what is empty is 0.
fn numbers(text: &str) -> Vec<f64> {
    if text.is_empty() { Vec::new() } else { text.split(',').map(|n| finite(read_double(n.trim()))).collect() }
}

fn tempo_in(keys: &Keys) -> Option<f64> {
    number(keys, "Tempo").filter(|bpm| *bpm > 0.0 && *bpm <= 1000.0).map(|bpm| bpm.clamp(MIN_BPM, MAX_BPM))
}

fn envelope_in(text: &str) -> Option<Envelope> {
    let n = numbers(text);
    if n.len() < 7 {
        return None;
    }
    let ms = |i: usize| n.get(i).map_or(0.0, |v| v.max(0.0));
    let gain = |i: usize| (n[i] / 100.0).max(0.0);
    Some(Envelope {
        p: [ms(0), ms(1), ms(2), ms(8), ms(9)],
        v: [gain(3), gain(4), gain(5), gain(6)],
        v5: (n.len() > 10).then(|| gain(10)),
        draws_fade_in: false,
        draws_fade_out: false,
    })
}

const FULL_TOLERANCE: f64 = 0.05;
fn is_full(gain: f64) -> bool {
    (gain - 1.0).abs() <= FULL_TOLERANCE
}

impl Envelope {
    fn fade_in_ms(&self) -> f64 {
        if is_full(self.v[0]) { self.p[0] } else { self.p[0] + self.p[1] }
    }
    fn fade_out_ms(&self) -> f64 {
        if is_full(self.v[3]) { self.p[3] } else { self.p[3] + self.p[2] }
    }

    /// Over a sound this long: ms from its start, and gains.
    fn gains(&self, length: f64) -> Curve {
        let [p1, p2, p3, p4, p5] = self.p;
        let [v1, v2, v3, v4] = self.v;
        let first = p1.min(length);
        let second = (first + p2).min(length);
        let fourth = second.max(length - p4);
        let third = second.max(fourth - p3);
        let mut out = if self.draws_fade_in { vec![(0.0, 0.0), (first, v1)] } else { vec![(0.0, v2)] };
        out.push((second, v2));
        if let Some(v5) = self.v5 {
            out.push(((second + p5).min(third), v5));
        }
        out.push((third, v3));
        if self.draws_fade_out {
            out.extend([(fourth, v4), (length, 0.0)]);
        } else {
            out.push((length, v3));
        }
        out
    }
}

fn gain_at(gains: &Curve, ms: f64) -> f64 {
    let after = gains.partition_point(|p| p.0 <= ms);
    if after == 0 {
        return gains[0].1;
    }
    let a = gains[after - 1];
    match gains.get(after) {
        Some(b) => a.1 + (b.1 - a.1) * (ms - a.0) / (b.0 - a.0),
        None => a.1,
    }
}

pub fn follows_on(notes: &[Note], i: usize) -> bool {
    let Some([before, note]) = i.checked_sub(1).and_then(|h| notes.get(h..=i)) else { return false };
    before.start < note.start && before.start + before.length >= note.start - JOIN_BEATS
}

/// Leaves the notes only the envelopes that do more than the crossfades the
/// singer makes by itself (keepDrawnEnvelopes).
fn keep_drawn_envelopes(notes: &mut [Note]) {
    const PLAIN_FADE_MS: f64 = 35.0;
    const TOLERANCE_MS: f64 = 1.0;
    let is_crossfade = |ms: f64, overlap: Option<f64>, met: Option<f64>| {
        ms <= PLAIN_FADE_MS.max(overlap.unwrap_or(0.0)) + TOLERANCE_MS || met.is_some_and(|met| (ms - met).abs() <= TOLERANCE_MS)
    };
    for i in 0..notes.len() {
        let Some(mut e) = notes[i].envelope else { continue };
        let before = follows_on(notes, i).then(|| notes[i - 1].envelope).flatten().map(|e| e.fade_out_ms());
        let next = follows_on(notes, i + 1).then(|| &notes[i + 1]);
        let after = next.and_then(|n| n.envelope).map(|e| e.fade_in_ms());
        e.draws_fade_in = e.v[0] > 1.0 + FULL_TOLERANCE || !is_crossfade(e.fade_in_ms(), notes[i].overlap_ms, before);
        e.draws_fade_out = e.v[3] > 1.0 + FULL_TOLERANCE || !is_crossfade(e.fade_out_ms(), next.and_then(|n| n.overlap_ms), after);
        notes[i].envelope = Some(e);
    }
    for note in notes {
        note.envelope = note.envelope.filter(|e| e.draws_fade_in || e.draws_fade_out || !is_full(e.v[1]) || !is_full(e.v[2]) || !is_full(e.v5.unwrap_or(1.0)));
    }
}

/// The Mode2 pitch: PBS is its first point ("ms;tenths"), PBW the widths to
/// the next ones, PBY their heights in tenths of a semitone, PBM their shapes.
/// `before`: from the note before, sung straight into this one.
fn pitch_points(keys: &Keys, before: Option<i32>) -> Vec<PitchPoint> {
    let pbs = text_of(keys, "PBS");
    if pbs.is_empty() {
        return Vec::new();
    }
    let (first, height) = pbs.split_once(';').unwrap_or((pbs, ""));
    let shapes: Vec<_> = text_of(keys, "PBM").split(',').map(|s| s.trim().bytes().next()).collect();
    let shape = |i: usize| shapes.get(i).copied().flatten();
    let mut ms = finite(read_double(first));
    let semitones = before.map_or(finite(read_double(height)) / 10.0, f64::from);
    let mut out = vec![PitchPoint { ms, semitones, shape: shape(0) }];
    let heights = numbers(text_of(keys, "PBY"));
    for (i, width) in numbers(text_of(keys, "PBW")).into_iter().enumerate() {
        if !(ms + width).is_finite() {
            break;
        }
        ms += width;
        out.push(PitchPoint { ms, semitones: heights.get(i).map_or(0.0, |h| h / 10.0), shape: shape(i + 1) });
    }
    out
}

/// The old Mode1 pitch: PitchBend is cents from the note's own pitch, one every
/// five ticks from PBStart (ms), without the vibrato. All 0 says nothing.
fn mode1_points(keys: &Keys, bpm: f64) -> Vec<PitchPoint> {
    let mut cents = numbers(text_of(keys, "PitchBend"));
    cents.truncate(MAX_POINTS_PER_NOTE);
    if cents.iter().all(|c| *c == 0.0) {
        return Vec::new();
    }
    cents.push(0.0); // what is not said
    let from = number(keys, "PBStart").unwrap_or(0.0);
    let step = 5.0 / TICKS_PER_BEAT * 60000.0 / bpm;
    let at = |i: usize| from + i as f64 * step;
    // At rest before the note's start, the note before is still sung.
    let first = (0..cents.len()).find(|&i| cents[i] != 0.0 || at(i) >= 0.0).unwrap_or(0);
    // Only where the line bends: a level stretch is two points.
    let bends = |i: usize| i == first || i + 1 == cents.len() || cents[i] - cents[i - 1] != cents[i + 1] - cents[i];
    (first..cents.len()).filter(|&i| bends(i)).map(|i| PitchPoint { ms: at(i), semitones: cents[i] / 100.0, shape: Some(b's') }).collect()
}

/// None for text that holds no notes.
pub fn parse(text: &str) -> Option<Ust> {
    let mut sections: Vec<(&str, Keys)> = Vec::new();
    for line in text.lines().map(str::trim) {
        if let Some(name) = line.strip_prefix('[').and_then(|l| l.strip_suffix(']')) {
            sections.push((name, Keys::new()));
        } else if let (Some((_, keys)), Some((key, value))) = (sections.last_mut(), line.split_once('=')) {
            keys.insert(key.trim(), value);
        }
    }

    let mut ust = Ust::new(vec![(0.0, 120.0)]);
    let (mut tick, mut tempo) = (0.0, 120.0);
    let mut pitch_before: Option<i32> = None;
    for (name, keys) in &sections {
        if *name == "#SETTING" {
            if let Some(bpm) = tempo_in(keys) {
                tempo = bpm;
                ust.tempos[0].1 = bpm;
            }
            ust.singer = text_of(keys, "VoiceDir").into();
            continue;
        }
        // [#0000]...; [#PREV], [#NEXT] and [#TRACKEND] are not notes.
        if !name.strip_prefix('#').is_some_and(|n| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit())) {
            continue;
        }
        let ticks = number(keys, "Length").unwrap_or(0.0).min(MAX_LENGTH_TICKS);
        let start = tick / TICKS_PER_BEAT;
        tick += ticks.max(0.0);
        if let Some(bpm) = tempo_in(keys).filter(|bpm| (bpm - tempo).abs() > 1.0e-6) {
            tempo = bpm;
            if start <= 1.0e-9 {
                ust.tempos[0].1 = bpm;
            } else {
                ust.tempos.push((start, bpm));
            }
        }
        let lyric = text_of(keys, "Lyric");
        if lyric.is_empty() || lyric.eq_ignore_ascii_case("R") || ticks <= 0.0 {
            pitch_before = None;
            continue;
        }
        let pitch = number(keys, "NoteNum").unwrap_or(60.0).clamp(0.0, 127.0) as i32;
        let mut points = pitch_points(keys, pitch_before.map(|before| before - pitch));
        if points.is_empty() {
            points = mode1_points(keys, tempo);
        }
        let vbr = numbers(text_of(keys, "VBR"));
        let at = |i: usize| vbr.get(i).copied().unwrap_or(0.0);
        let left = &mut ust.left_out;
        left.flags += usize::from(!text_of(keys, "Flags").is_empty());
        // UTAU spelled it so for years.
        let modulation = number(keys, "Modulation").or_else(|| number(keys, "Moduration")).unwrap_or(0.0);
        left.modulation += usize::from(modulation.abs() > 1.0e-9);
        let start_point = number(keys, "StartPoint").unwrap_or(0.0);
        let reads_start = start_point.abs() <= 150.0;
        left.start_point += usize::from(!reads_start);
        ust.notes.push(Note {
            start,
            length: ticks / TICKS_PER_BEAT,
            pitch,
            velocity: round(number(keys, "Intensity").unwrap_or(100.0)).clamp(1, 127),
            lyric: lyric.into(),
            color: String::new(),
            consonant: round(100.0 - number(keys, "Velocity").unwrap_or(100.0)).clamp(-100, 100),
            preutter_ms: number(keys, "PreUtterance"),
            overlap_ms: number(keys, "VoiceOverlap"),
            start_point_ms: if reads_start { start_point } else { 0.0 },
            preutter_delta: 0.0,
            overlap_delta: 0.0,
            points,
            vibrato: (vbr.len() >= 3 && vbr[0] > 0.0 && vbr[2] > 0.0).then(|| Vibrato {
                length: at(0),
                cycle_ms: at(1),
                depth_cents: at(2),
                fade_in: at(3),
                fade_out: at(4),
                phase: at(5),
                height: at(6),
            }),
            envelope: envelope_in(text_of(keys, "Envelope")),
        });
        pitch_before = Some(pitch);
    }
    if ust.notes.is_empty() {
        return None;
    }
    keep_drawn_envelopes(&mut ust.notes);
    ust.length = tick / TICKS_PER_BEAT;
    Some(ust)
}

/// How the line leaves a point for the next, `t` from 0 to 1.
fn eased(shape: Option<u8>, t: f64) -> f64 {
    match shape {
        Some(b's') => t,
        Some(b'r') => (t * PI / 2.0).sin(),
        Some(b'j') => 1.0 - (t * PI / 2.0).cos(),
        _ => 0.5 - 0.5 * (t * PI).cos(),
    }
}

impl Note {
    fn pitch_offset(&self, ms: f64) -> f64 {
        let (Some(first), Some(last)) = (self.points.first(), self.points.last()) else { return 0.0 };
        if ms <= first.ms {
            return first.semitones;
        }
        for pair in self.points.windows(2) {
            let (a, b) = (pair[0], pair[1]);
            if ms < b.ms {
                let t = if b.ms > a.ms { (ms - a.ms) / (b.ms - a.ms) } else { 1.0 };
                return a.semitones + (b.semitones - a.semitones) * eased(a.shape, t);
            }
        }
        last.semitones
    }

    fn vibrato_at(&self, length_ms: f64, ms: f64) -> f64 {
        let Some(v) = self.vibrato else { return 0.0 };
        let share = |percent: f64, of: f64| of * percent.clamp(0.0, 100.0) / 100.0;
        let long = share(v.length, length_ms);
        let t = ms - (length_ms - long);
        if long <= 0.0 || t < 0.0 || ms > length_ms || v.cycle_ms <= 0.0 {
            return 0.0;
        }
        let (fade_in, fade_out) = (share(v.fade_in, long), share(v.fade_out, long));
        let mut depth = 1.0;
        if fade_in > 0.0 && t < fade_in {
            depth = t / fade_in;
        }
        if fade_out > 0.0 && long - t < fade_out {
            depth = f64::min(depth, (long - t) / fade_out);
        }
        let phase = TAU * (t / v.cycle_ms + v.phase / 100.0);
        v.depth_cents / 100.0 * depth * (phase.sin() + v.height / 100.0)
    }
}

/// The line a new row's voice sings the notes at by itself.
fn own_line(notes: &[Note], ms_per_beat: f64) -> Vec<Segment> {
    let mut placed: Vec<Placed> = notes.iter().map(|n| Placed { start: n.start, length: n.length, pitch: n.pitch, velocity: 0, lyric: "", color: None, sing: Sing::default() }).collect();
    // Only a .ustx has chords.
    placed.sort_by(|a, b| a.start.total_cmp(&b.start).then(a.pitch.cmp(&b.pitch)));
    line::segments(&placed, &Style::of(&Tree::new("GENERATOR")), ms_per_beat)
}

impl Ust {
    pub fn new(tempos: Vec<(f64, f64)>) -> Ust {
        Ust { notes: Vec::new(), length: 0.0, singer: String::new(), tempos, left_out: LeftOut::default(), deviation: Vec::new(), dynamics: Vec::new() }
    }

    fn deviation_at(&self, beat: f64) -> f64 {
        if self.deviation.first().is_some_and(|p| beat >= p.0) && self.deviation.last().is_some_and(|p| beat <= p.0) { gain_at(&self.deviation, beat) } else { 0.0 }
    }

    pub fn count(&self) -> usize {
        self.notes.len()
    }

    fn ms_at(&self, beat: f64) -> f64 {
        let (mut ms, mut at, mut bpm) = (0.0, 0.0, self.tempos[0].1);
        for &(change, to) in self.tempos.iter().take_while(|t| t.0 < beat) {
            ms += (change - at) * 60000.0 / bpm;
            (at, bpm) = (change, to);
        }
        ms + (beat - at) * 60000.0 / bpm
    }

    fn beat_at(&self, ms: f64) -> f64 {
        let (mut so_far, mut at, mut bpm) = (0.0, 0.0, self.tempos[0].1);
        for &(change, to) in &self.tempos {
            let change_ms = so_far + (change - at) * 60000.0 / bpm;
            if change_ms >= ms {
                break;
            }
            (so_far, at, bpm) = (change_ms, change, to);
        }
        at + (ms - so_far) * bpm / 60000.0
    }

    /// Under other tempos, every note where it was in seconds.
    pub fn with_tempos(self, tempos: &[(f64, f64)]) -> Ust {
        if tempos.is_empty() || tempos == self.tempos {
            return self;
        }
        let mut out = Ust { tempos: tempos.to_vec(), ..self.clone() };
        let moved = |beat: f64| out.beat_at(self.ms_at(beat)).max(0.0);
        let places: Vec<_> = self.notes.iter().map(|n| (moved(n.start), moved(n.start + n.length))).collect();
        let length = moved(self.length);
        let along = |curve: &Curve| -> Curve { curve.iter().map(|p| (moved(p.0), p.1)).collect() };
        let (deviation, dynamics) = (along(&self.deviation), along(&self.dynamics));
        for (note, (start, end)) in out.notes.iter_mut().zip(places) {
            (note.start, note.length) = (start, end - start);
        }
        out.length = length;
        (out.deviation, out.dynamics) = (deviation, dynamics);
        out
    }

    fn previous_lyric(&self, i: usize) -> &str {
        if follows_on(&self.notes, i) { &self.notes[i - 1].lyric } else { "" }
    }

    /// The note's preutterance and overlap offsets (writeTiming). A UST's own
    /// stand in for the oto.ini's, which only a voicebank can say.
    fn write_timing(&self, i: usize, note: &mut Tree, oto: Option<OtoTiming>) {
        let u = &self.notes[i];
        let states = u.preutter_ms.is_some() || u.overlap_ms.is_some();
        let (mut preutter, mut overlap) = if states { (u.preutter_delta, u.overlap_delta) } else { (u.preutter_delta + u.start_point_ms, u.overlap_delta + u.start_point_ms) };
        if let Some((oto_preutter, oto_overlap)) = oto.filter(|_| states).and_then(|oto| oto(&u.lyric, self.previous_lyric(i), u.pitch)) {
            let stretch = 2f64.powf(f64::from(u.consonant) / 100.0);
            preutter += u.start_point_ms + u.preutter_ms.map_or(0.0, |own| (own - oto_preutter) * stretch);
            overlap += u.start_point_ms + u.overlap_ms.map_or(0.0, |own| (own - oto_overlap) * stretch);
        }
        for (key, ms) in [("singPre", preutter), ("singOvl", overlap)] {
            set_offset(note, key, round(ms.clamp(-150.0, 150.0)));
        }
    }

    /// Writes those offsets into the pattern this was read into, once there is
    /// a voicebank. A note moved or given another lyric since is left as it is.
    pub fn time(&self, pattern: &mut Tree, oto: OtoTiming) {
        for (i, u) in self.notes.iter().enumerate().filter(|(_, u)| u.preutter_ms.is_some() || u.overlap_ms.is_some()) {
            let place = |start: f64| (start * 960.0).round() as i64;
            let note = pattern.children.iter_mut().find(|n| n.name == "NOTE" && place(n.number("start", 0.0)) == place(u.start) && n.int("pitch", 0) == u.pitch);
            if let Some(note) = note.filter(|n| n.text("lyric") == u.lyric) {
                self.write_timing(i, note, Some(oto));
            }
        }
    }

    /// Into an empty pattern (applyToPattern). `song_bpm`: what it is sung at.
    pub fn write(&self, pattern: &mut Tree, song_bpm: f64, beats_per_bar: f64, oto: Option<OtoTiming>) {
        let bar = beats_per_bar.max(0.25);
        let length = pattern.number("lengthBeats", 0.0).max(((self.length - 1.0e-9) / bar).ceil().max(1.0) * bar);
        pattern.set("lengthBeats", length);
        for (i, u) in self.notes.iter().enumerate() {
            let mut note = Tree::new("NOTE");
            note.set("start", u.start.max(0.0));
            note.set("length", u.length.max(1.0 / 128.0));
            note.set("pitch", u.pitch);
            note.set("velocity", u.velocity);
            note.set("lyric", &u.lyric);
            if !u.color.is_empty() {
                note.set("singColour", &u.color);
            }
            set_offset(&mut note, "singCons", u.consonant);
            // Drawn below as UTAU shapes it; the voice's own does not stack.
            if u.vibrato.is_some() {
                note.set("singVib", -100);
            }
            self.write_timing(i, &mut note, oto);
            pattern.children.push(note);
        }
        let pitch = self.pitch(60000.0 / song_bpm);
        if pitch.iter().any(|p| p.1.abs() >= 1.0e-4) {
            draw(pattern, "pitch", length, &pitch);
        }
        let mut dynamics: Vec<(f64, f32)> = (if self.dynamics.is_empty() { self.envelopes(oto) } else { self.dynamics.clone() }).iter().map(|p| (p.0, p.1.clamp(DYNAMICS_DB.0, DYNAMICS_DB.1) as f32)).collect();
        // The line on its way past the pattern's end still is.
        if dynamics.first().is_some_and(|p| p.0 < length) && dynamics.last().is_some_and(|p| p.0 > length) {
            let at_end = value_on(&dynamics, length);
            dynamics.retain(|p| p.0 < length);
            dynamics.push((length, at_end));
        }
        if dynamics.iter().any(|p| p.1.abs() >= 1.0e-4) {
            draw(pattern, "dyn", length, &dynamics);
        }
    }

    /// What the notes' own lines are away from the singer's.
    fn pitch(&self, ms_per_beat: f64) -> Vec<(f64, f32)> {
        let line = own_line(&self.notes, ms_per_beat);
        let drawn = self.deviation.first().zip(self.deviation.last());
        let has_line = |n: &Note| !n.points.is_empty() || n.vibrato.is_some() || drawn.is_some_and(|(first, last)| n.start <= last.0 && n.start + n.length >= first.0);
        let mut points: Vec<(f64, f32)> = Vec::new();
        for (i, u) in self.notes.iter().enumerate().filter(|(_, u)| has_line(u)) {
            let start_ms = self.ms_at(u.start);
            let length_ms = self.ms_at(u.start + u.length) - start_ms;
            // From its first point, which may reach back into the note before,
            // to where the next one's line starts.
            let mut from = u.points.first().map_or(u.start, |p| u.start.min(self.beat_at(start_ms + p.ms)));
            let mut to = u.start + u.length;
            let next = follows_on(&self.notes, i + 1).then(|| &self.notes[i + 1]);
            if let Some(next) = next {
                to = next.points.first().map_or(next.start, |p| next.start.min(self.beat_at(self.ms_at(next.start) + p.ms)));
            }
            if let Some(last) = points.last().filter(|p| from < p.0) {
                from = last.0 + SPACING;
            }
            from = from.max(0.0);
            if to <= from {
                continue;
            }
            let value = |beat: f64| {
                let Some(own) = line::pitch_at(&line, beat, ms_per_beat, false) else { return 0.0 };
                let ms = self.ms_at(beat) - start_ms;
                let base = if u.points.is_empty() { own } else { f64::from(u.pitch) + u.pitch_offset(ms) };
                ((base + u.vibrato_at(length_ms, ms) + self.deviation_at(beat) - own) as f32).clamp(-MAX_PITCH, MAX_PITCH)
            };
            // Back to the singer's own line either side.
            if points.last().is_none_or(|p| p.0 < from - 2.0 * SPACING) {
                points.push(((from - SPACING).max(0.0), 0.0));
            }
            let spacing = SPACING.max((to - from) / MAX_POINTS_PER_NOTE as f64);
            let even = (0..MAX_POINTS_PER_NOTE).map(|k| from + k as f64 * spacing).take_while(|b| *b < to - 1.0e-9);
            let own = u.points.iter().map(|p| self.beat_at(start_ms + p.ms)).filter(|b| *b > from && *b < to - 1.0e-9);
            let mut beats: Vec<f64> = even.chain(own).collect();
            beats.sort_by(f64::total_cmp);
            for beat in beats {
                if points.last().is_none_or(|p| beat > p.0 + 1.0e-6) {
                    points.push((beat, value(beat)));
                }
            }
            points.push((to, value(to - 1.0e-6)));
            if !next.is_some_and(has_line) {
                points.push((to + SPACING, 0.0));
            }
        }
        points
    }

    /// The notes' envelopes as one line of dynamics, in dB
    /// (dynamicsOfEnvelopes).
    fn envelopes(&self, oto: Option<OtoTiming>) -> Curve {
        let notes = &self.notes;
        let mut line = Line(Vec::new());
        if notes.iter().all(|n| n.envelope.is_none()) {
            return line.0;
        }
        // Where each note's sound starts, and its overlap with the one before.
        let heads: Vec<(f64, f64)> = (0..notes.len())
            .map(|i| {
                let n = &notes[i];
                let follows = follows_on(notes, i);
                let stated = n.preutter_ms.is_some() && n.overlap_ms.is_some();
                let of_bank = oto.filter(|_| !stated).and_then(|oto| oto(&n.lyric, self.previous_lyric(i), n.pitch)).unwrap_or_default();
                let stretch = 2f64.powf(f64::from(n.consonant) / 100.0);
                let mut preutter = (n.preutter_ms.unwrap_or(of_bank.0) * stretch).max(0.0);
                let mut overlap = n.overlap_ms.unwrap_or(of_bank.1) * stretch;
                let start_ms = self.ms_at(n.start);
                // UTAU's rule: at most half of the note before is taken.
                if follows {
                    let (taken, allowed) = (preutter - overlap, (start_ms - self.ms_at(notes[i - 1].start)) * 0.5);
                    if taken > allowed && taken > 0.0 {
                        preutter *= allowed / taken;
                        overlap *= allowed / taken;
                    }
                }
                (start_ms - preutter, if follows { overlap.max(0.0) } else { 0.0 })
            })
            .collect();

        for (i, n) in notes.iter().enumerate() {
            let (start_ms, overlap) = heads[i];
            let next = follows_on(notes, i + 1).then(|| heads[i + 1]);
            let end_ms = next.map_or_else(|| self.ms_at(n.start + n.length), |(start, overlap)| start + overlap);
            let length = (end_ms - start_ms).max(1.0);
            let from = overlap.min(length);
            let to = from.max(length - next.map_or(0.0, |n| n.1));
            let beat = |ms: f64| self.beat_at(start_ms + ms);
            let Some(envelope) = n.envelope else {
                // At rest, where the line would go on to or from one beside it.
                if follows_on(notes, i) && notes[i - 1].envelope.is_some() {
                    line.put(beat(from), 0.0);
                }
                if next.is_some() && notes[i + 1].envelope.is_some() {
                    line.put(beat(to), 0.0);
                }
                continue;
            };
            if !follows_on(notes, i) {
                let rest = beat(from) - SPACING;
                if rest > line.0.last().map_or(0.0, |p| p.0) {
                    line.put(rest, 0.0);
                }
            }
            let gains = envelope.gains(length);
            let mut drawn = vec![(from, gain_at(&gains, from))];
            drawn.extend(gains.iter().filter(|p| p.0 > from && p.0 < to));
            if to > from {
                drawn.push((to, gain_at(&gains, to)));
            }
            line.put(beat(from), db_of(drawn[0].1));
            for pair in drawn.windows(2) {
                line.slope(pair[0], pair[1], &beat);
            }
            if next.is_none() {
                line.put(beat(to) + SPACING, 0.0);
            }
        }
        line.0
    }
}

fn db_of(gain: f64) -> f64 {
    if gain > 0.0 { (gain.log10() * 20.0).clamp(DYNAMICS_DB.0, DYNAMICS_DB.1) } else { DYNAMICS_DB.0 }
}

struct Line(Curve);

impl Line {
    /// One after another whatever the numbers: a jump is two points a tick
    /// apart. What is before the pattern leaves only what it comes to there.
    fn put(&mut self, mut beat: f64, db: f64) {
        if beat <= 0.0 && self.0.last().is_none_or(|p| p.0 <= 0.0) {
            self.0.clear();
        } else if let Some(last) = self.0.last() {
            beat = beat.max(last.0 + 1.0 / TICKS_PER_BEAT);
        }
        self.0.push((beat.max(0.0), db));
    }

    /// UTAU goes from one gain to the next in a straight line, and the
    /// dynamics from one dB to the next: a point every few dB keeps the two
    /// together, and one where it leaves or meets the lowest.
    fn slope(&mut self, a: (f64, f64), b: (f64, f64), beat: &dyn Fn(f64) -> f64) {
        const STEP_DB: f64 = 3.0;
        let (from, to) = (db_of(a.1), db_of(b.1));
        let mut on_the_way = |db: f64| {
            let t = (10f64.powf(db * 0.05) - a.1) / (b.1 - a.1);
            if t > 0.0 && t < 1.0 {
                self.put(beat(a.0 + (b.0 - a.0) * t), db);
            }
        };
        let steps = ((to - from).abs() / STEP_DB).ceil() as i32;
        for step in 0..steps {
            on_the_way(from + (to - from) * f64::from(step) / f64::from(steps));
        }
        if b.1 < a.1 && to <= DYNAMICS_DB.0 {
            on_the_way(DYNAMICS_DB.0);
        }
        self.put(beat(b.0), to);
    }
}

fn set_offset(note: &mut Tree, key: &str, value: i32) {
    if value == 0 { note.remove(key) } else { note.set(key, value) }
}

pub fn draw(pattern: &mut Tree, kind: &str, length: f64, points: &[(f64, f32)]) {
    for (beat, value) in points.iter().filter(|p| p.0 >= 0.0 && p.0 <= length) {
        let mut point = Tree::new("CTRL");
        point.set("kind", kind);
        point.set("beat", beat);
        point.set("value", f64::from(*value));
        pattern.children.push(point);
    }
}
