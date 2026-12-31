//! What the body does for a sung mora, and when: one note's moves
//! (`plan_note`) and the end of a phrase (`plan_release`). The live keys
//! (kernel.rs) and a part's notes (part.rs) are both planned by these.
//!
//! A mora is a consonant and a vowel. In singing the vowel starts on the
//! beat, so the consonant goes before it, into the end of the note before.
//! Every consonant is written as where the tongue or lips narrow the tract,
//! how far, when, and whether the glottis opens: the hiss and the bursts are
//! what the synth makes of that (synth.rs).
//!
//! From the web-voice prototype's voice-jp.js.

use super::synth::{ABD, AIR, C_LAB, Event, GAIN, KIND_CLOSE, KIND_OPEN, KIND_RAMP, KIND_VOWEL, PITCH, PS, VELUM, VIB};

/// One mora, as VocalScore.h's Mora lays it out (16 bytes, every field a
/// byte; the bools as 0 or 1): the consonant (a `cons` value), a contracted
/// sound, the vowel ('a' 'i' 'u' 'e' 'o', 'N' 'Q' '-', or an English vowel
/// 1..=13), and an English syllable's clusters, diphthong and stress.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Mora {
    pub c: u8,
    pub pal: u8,
    pub v: u8,
    pub en: u8,
    pub n_pre: u8,
    pub n_coda: u8,
    pub pre: [u8; 3],
    pub coda: [u8; 4],
    pub v2: u8,
    pub stress: u8,
    pub cont: u8,
}

impl Default for Mora {
    /// あ.
    fn default() -> Mora {
        Mora { c: cons::NONE, pal: 0, v: b'a', en: 0, n_pre: 0, n_coda: 0, pre: [0; 3], coda: [0; 4], v2: 0, stress: 1, cont: 0 }
    }
}

/// Consonants, by value (VocalScore.h's Cons). English adds v, th, dh, zh, ng,
/// l (air past the tongue's sides), rr (the English r: glides from the
/// r-coloured vowel), fl (the flap of little's t), and ek, eg (English k and
/// g, with a burst of their own).
pub mod cons {
    pub const NONE: u8 = 0;
    pub const K: u8 = 1;
    pub const G: u8 = 2;
    pub const T: u8 = 3;
    pub const D: u8 = 4;
    pub const P: u8 = 5;
    pub const B: u8 = 6;
    pub const S: u8 = 7;
    pub const Z: u8 = 8;
    pub const SH: u8 = 9;
    pub const HY: u8 = 10;
    pub const F: u8 = 11;
    pub const H: u8 = 12;
    pub const CH: u8 = 13;
    pub const TS: u8 = 14;
    pub const J: u8 = 15;
    pub const M: u8 = 16;
    pub const N: u8 = 17;
    pub const NY: u8 = 18;
    pub const R: u8 = 19;
    pub const Y: u8 = 20;
    pub const W: u8 = 21;
    pub const V: u8 = 22;
    pub const TH: u8 = 23;
    pub const DH: u8 = 24;
    pub const ZH: u8 = 25;
    pub const NG: u8 = 26;
    pub const L: u8 = 27;
    pub const RR: u8 = 28;
    pub const FL: u8 = 29;
    pub const EK: u8 = 30;
    pub const EG: u8 = 31;

    /// As a singer writes them: romaji to w, then ARPAbet.
    #[rustfmt::skip]
    pub const NAMES: [&str; 32] = [
        "", "k", "g", "t", "d", "p", "b", "s", "z", "sh", "hy", "f", "h", "ch", "ts", "j", "m", "n", "ny", "r", "y", "w",
        "v", "th", "dh", "zh", "ng", "l", "r", "dx", "k", "g",
    ];
}

/// The English vowels, as Mora's v and v2 have them (control characters, so
/// none collides with a Japanese vowel or N, Q, -), in ARPAbet.
pub mod vowel {
    pub const IY: u8 = 1;
    pub const IH: u8 = 2;
    pub const EY: u8 = 3;
    pub const EH: u8 = 4;
    pub const AE: u8 = 5;
    pub const AA: u8 = 6;
    pub const AO: u8 = 7;
    pub const OW: u8 = 8;
    pub const UH: u8 = 9;
    pub const UW: u8 = 10;
    pub const AH: u8 = 11;
    pub const AX: u8 = 12;
    pub const ER: u8 = 13;

    pub const NAMES: [&str; 13] = ["iy", "ih", "ey", "eh", "ae", "aa", "ao", "ow", "uh", "uw", "ah", "ax", "er"];
}

/// A gap longer than this [s] between two notes ends a phrase.
pub const PHRASE_GAP: f64 = 0.12;

/// How a phrase's end goes.
pub const END_NONE: u8 = 0;
pub const END_UP: u8 = 1;
pub const END_FALL: u8 = 2;

/// How a note is sung beyond its pitch (part.rs's auto_express makes one): a
/// scoop up from below and an overshoot past the pitch [semitones], an
/// accent, how the end of a phrase goes, the vibrato, and the dynamics.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Expression {
    pub scoop: f64,
    pub accent: f64,
    pub end: u8,
    pub end_depth: f64,
    pub vib: f64,
    pub g: f64,
    pub bounce: f64,
    pub over: f64,
}

impl Default for Expression {
    fn default() -> Expression {
        Expression { scoop: 0.0, accent: 0.0, end: END_NONE, end_depth: 1.0, vib: 0.0, g: 1.0, bounce: 1.0, over: 0.0 }
    }
}

/// One mora to sing, in seconds. `open` is a held key: it lasts until it is
/// let go of. Without an expression it is sung as a live key is. `speed` is
/// how quickly it moves into the note: 2 takes half the time.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SungNote {
    pub t: f64,
    pub dur: f64,
    pub midi: i32,
    pub mora: Mora,
    pub dyn_: f64,
    pub open: u8,
    pub speed: f64,
    pub has_expression: u8,
    pub x: Expression,
}

impl Default for SungNote {
    fn default() -> SungNote {
        SungNote {
            t: 0.0,
            dur: 0.0,
            midi: 60,
            mora: Mora::default(),
            dyn_: 1.0,
            open: 0,
            speed: 1.0,
            has_expression: 0,
            x: Expression::default(),
        }
    }
}

/// What carries over from one mora to the next: the vowel last sung and the
/// place a ん closed (-1 for none), and the places an English syllable's end
/// left closed or narrowed (an l, the d of a held nd, a final fricative),
/// opened at the next note's start.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PlanState {
    pub vowel: i32,
    pub nasal: i32,
    pub abd_open: u8,
    pub hold: [i8; 4],
}

impl Default for PlanState {
    fn default() -> PlanState {
        PlanState { vowel: -1, nasal: -1, abd_open: 0, hold: [-1; 4] }
    }
}

/// A sound as the body sings it, for showing where it is: from when the
/// tongue or lips start towards it to when the next takes over [s]. Recorded
/// by the planning from the same arithmetic that times its moves, so what is
/// shown is what is sung. VocalScore.h's PhoneSpan, the same layout.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PhoneSpan {
    pub kind: u8,
    /// A consonant's.
    pub c: u8,
    /// A vowel's (Mora's v, v2); a held one, the vowel held on; Q for っ.
    pub v: u8,
    pub v2: u8,
    pub start: f64,
    pub end: f64,
}

pub const SPAN_CONSONANT: u8 = 0;
pub const SPAN_VOWEL: u8 = 1;
pub const SPAN_HELD: u8 = 2;

fn consonant_span(c: u8, start: f64, end: f64) -> PhoneSpan {
    PhoneSpan { kind: SPAN_CONSONANT, c, v: 0, v2: 0, start, end }
}

/// A fixed list of events: what will not fit is dropped (an English syllable
/// with a cluster and a coda takes more than a mora, and fits).
pub struct EventList {
    pub events: [Event; EventList::CAPACITY],
    pub size: usize,
}

impl Default for EventList {
    fn default() -> EventList {
        EventList { events: [Event::default(); EventList::CAPACITY], size: 0 }
    }
}

impl EventList {
    pub const CAPACITY: usize = 128;

    fn push(&mut self, e: Event) {
        if self.size < Self::CAPACITY {
            self.events[self.size] = e;
            self.size += 1;
        }
    }

    pub fn as_slice(&self) -> &[Event] {
        &self.events[..self.size]
    }
}

// Places (VocalModel.h's Place).
const PAL: i32 = 4;
const APL: i32 = 3;
const DEN: i32 = 1;
const ALV: i32 = 2;
const VEL: i32 = 5;
const UVU: i32 = 6;
const LAB: i32 = 0;
const IDE: i32 = 7;
const LAT: i32 = 8;
const VEE: i32 = 9;

// Vowels (VocalModel.h's Vowel).
const VA: u8 = 0;
const VI: u8 = 1;
const VU: u8 = 2;
const VE: u8 = 3;
const VO: u8 = 4;
const VX: u8 = 5;
const V_IY: u8 = 6;
const V_IH: u8 = 7;
const V_UH: u8 = 14;
const V_UW: u8 = 15;
const V_AX: u8 = 17;
const V_ER: u8 = 18;

/// VocalScore.h's enVowelChar, as an int (it is never negative where it is
/// stored).
fn en_vowel_char(v: u8) -> i32 {
    1 + i32::from(v) - i32::from(V_IY)
}

// std::min and std::max, which keep the first on a tie and treat NaN as the
// C++ does.
fn smin(a: f64, b: f64) -> f64 {
    if b < a { b } else { a }
}

fn smax(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}

fn same(a: f64, b: f64) -> bool {
    !(a < b) && !(a > b)
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Kind {
    Stop,
    Fric,
    Aff,
    H,
    Nas,
    Tap,
    Gl,
    Lat,
}

#[derive(Clone, Copy)]
struct ConsInfo {
    exists: bool,
    place: i32,
    kind: Kind,
    voiceless: bool,
    area: f64,
    glide: u8,
    lead: f64,
    vz: bool,
}

const NO_CONS: ConsInfo =
    ConsInfo { exists: false, place: -1, kind: Kind::Stop, voiceless: false, area: 0.0, glide: VA, lead: 1.0, vz: false };

const fn ci(place: i32, kind: Kind, voiceless: bool, area: f64, glide: u8, lead: f64, vz: bool) -> ConsInfo {
    ConsInfo { exists: true, place, kind, voiceless, area, glide, lead, vz }
}

// Consonants, by the Cons's value: where, what kind, voiceless or not, the
// area it narrows to (a fricative's; は's glottal opening; what a ら's flick
// leaves open) and how long it takes against its kind's (lead). The areas
// and leads were tuned by ear in the prototype's phoneme lab. English's
// voiced fricatives keep their voicing (vz): opened a little, as ざ is, the
// air behind the narrowing soon stops the folds and v, dh, zh come out as
// f, th, sh.
fn cons_info(c: u8) -> ConsInfo {
    use Kind::*;
    match c {
        1 => ci(VEL, Stop, true, 0.0, VA, 1.25, false),      // k
        2 => ci(VEL, Stop, false, 0.0, VA, 1.0, false),      // g
        3 => ci(ALV, Stop, true, 0.0, VA, 1.1, false),       // t
        4 => ci(ALV, Stop, false, 0.0, VA, 1.0, false),      // d
        5 => ci(LAB, Stop, true, 0.0, VA, 1.0, false),       // p
        6 => ci(LAB, Stop, false, 0.0, VA, 1.0, false),      // b
        7 => ci(DEN, Fric, true, 0.12e-4, VA, 0.7, false),   // s
        8 => ci(DEN, Fric, false, 0.12e-4, VA, 1.0, false),  // z
        9 => ci(APL, Fric, true, 0.295e-4, VA, 0.95, false), // sh
        10 => ci(PAL, Fric, true, 0.22e-4, VA, 0.65, false), // hy
        11 => ci(LAB, Fric, true, 0.16e-4, VA, 1.0, false),  // f
        12 => ci(-1, H, false, 0.795e-4, VA, 1.0, false),    // h
        13 => ci(APL, Aff, true, 0.08e-4, VA, 0.5, false),   // ch
        14 => ci(DEN, Aff, true, 0.095e-4, VA, 0.5, false),  // ts
        15 => ci(APL, Aff, false, 0.13e-4, VA, 1.0, false),  // j
        16 => ci(LAB, Nas, false, 0.0, VA, 1.35, false),     // m
        17 => ci(ALV, Nas, false, 0.0, VA, 1.35, false),     // n
        18 => ci(APL, Nas, false, 0.0, VA, 1.0, false),      // ny
        19 => ci(ALV, Tap, false, 0.0, VA, 1.45, false),     // r
        20 => ci(-1, Gl, false, 0.0, VI, 1.0, false),        // y
        21 => ci(-1, Gl, false, 0.0, VU, 1.0, false),        // w
        22 => ci(LAB, Fric, false, 0.25e-4, VA, 1.0, true),  // v
        23 => ci(IDE, Fric, true, 0.2e-4, VA, 1.0, false),   // th
        24 => ci(IDE, Fric, false, 0.3e-4, VA, 1.0, true),   // dh
        25 => ci(APL, Fric, false, 0.2e-4, VA, 1.0, true),   // zh
        26 => ci(VEL, Nas, false, 0.0, VA, 1.0, false),      // ng
        27 => ci(LAT, Lat, false, 0.15e-4, VA, 1.0, false),  // l
        28 => ci(-1, Gl, false, 0.0, V_ER, 1.0, false),      // rr
        29 => ci(ALV, Tap, false, 0.03e-4, VA, 0.5, false),  // fl
        30 => ci(VEE, Stop, true, 0.0, VA, 1.25, false),     // ek
        31 => ci(VEE, Stop, false, 0.0, VA, 1.0, false),     // eg
        _ => NO_CONS,
    }
}

// How long each kind of consonant takes before the vowel [s]: a little longer
// than in speech, to be heard.
fn lead_of(k: Kind) -> f64 {
    match k {
        Kind::Stop => 0.1,
        Kind::Fric => 0.17,
        Kind::Aff => 0.17,
        Kind::H => 0.12,
        Kind::Nas => 0.115,
        Kind::Tap => 0.055,
        Kind::Gl => 0.12,
        Kind::Lat => 0.08,
    }
}

// The glottis [m^2]: voicing, a voiceless consonant.
const ADD: f64 = 0.05e-4;
const OPEN: f64 = 0.30e-4;
// The velum, for a nasal, and the little of it a voiced closure lets through.
const VELUM_AREA: f64 = 1.0e-4;
const VOICED_LEAK: f64 = 0.02;

// How a phrase ends (voice -> breathy -> breath).
const TAIL_FO: f64 = 0.5;
const TAIL_FO0: f64 = 0.07;
const TAIL_ABD: f64 = 0.085e-4;
const TAIL_AIR: f64 = 5.0;
const TAIL_AIR_NARROW: f64 = 1.0;
const TAIL_PS_AT: f64 = 0.45;
const TAIL_OVER: f64 = 0.1;

// A consonant further from the vowel in a cluster (st, tw) is a little shorter.
const CLUSTER_LEAD: f64 = 0.7;

fn vowel_of(v: u8) -> u8 {
    match v {
        b'a' => VA,
        b'i' => VI,
        b'u' => VU,
        b'e' => VE,
        b'o' => VO,
        _ if v >= 1 && i32::from(v) <= en_vowel_char(V_ER) => V_IY + v - 1,
        _ => VX,
    }
}

// The narrow vowels: a phrase on one ends without a breathy tail.
fn is_narrow(v: u8) -> bool {
    let v = i32::from(v);
    v == i32::from(b'i')
        || v == i32::from(b'u')
        || v == en_vowel_char(V_IY)
        || v == en_vowel_char(V_UW)
        || v == en_vowel_char(V_IH)
        || v == en_vowel_char(V_UH)
        || v == en_vowel_char(V_ER)
}

// Live keys, where what comes next is unknown.
fn live_expr(phrase_start: bool, up: f64) -> Expression {
    Expression {
        scoop: if phrase_start {
            1.0
        } else if up >= 3.0 {
            smin(1.2, 0.35 + 0.13 * up)
        } else {
            0.0
        },
        accent: if phrase_start { 0.6 } else { 0.0 },
        end: END_NONE,
        end_depth: 1.0,
        vib: 0.8,
        g: 1.0,
        bounce: 1.0,
        over: if up.abs() >= 3.0 {
            smin(0.8, 0.2 + 0.07 * up.abs()) * if up < 0.0 { 0.6 } else { 1.0 }
        } else {
            0.08 * up.abs()
        },
    }
}

fn ramp(t: f64, p: usize, v: f64, d: f64) -> Event {
    Event { t, kind: KIND_RAMP, target: p as u8, value: v, duration: d }
}

fn vowel_event(t: f64, v: u8, d: f64, midi: f64) -> Event {
    Event { t, kind: KIND_VOWEL, target: v, value: midi, duration: d }
}

// A place of -1 is stored as the C++'s (uint8_t) -1.
fn close_event(t: f64, place: i32, area: f64, d: f64) -> Event {
    Event { t, kind: KIND_CLOSE, target: place as u8, value: area, duration: d }
}

fn open_event(t: f64, place: i32, d: f64) -> Event {
    Event { t, kind: KIND_OPEN, target: place as u8, value: 0.0, duration: d }
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum CodaMode {
    None,
    Coda,
    Held,
}

struct GestureContext<'a> {
    phrase_start: bool,
    ps_note: f64,
    narrow_v: bool,
    m: i32,
    into: Option<&'a ConsInfo>,
    coda: CodaMode,
}

// One consonant's moves. t0 is when it opens into what follows (the vowel, or
// the next consonant of a cluster), sc its time scale against its kind's
// lead. `into` is a consonant straight after it (st, ts): then it holds its
// narrowing until that one closes, and between two voiceless ones the glottis
// stays open -- no vowel slips in between. `coda` is an English syllable's
// end: no extra push of breath, a gentle release, and the last one neither
// opens nor voices again (this, love: opened, it falls back into a vowel);
// held is a stop after a nasal at its place (nd, mb): the mouth is shut
// already, so the velum only rises.
fn cons_gesture(ev: &mut EventList, c: &ConsInfo, t0: f64, sc: f64, o: &GestureContext) {
    let tt = |dt: f64| t0 - dt * sc;
    let dd = |d: f64| d * sc;
    let pl = c.place;
    let keep_open = o.into.is_some_and(|i| i.voiceless);
    let last = o.coda != CodaMode::None && o.into.is_none();

    match c.kind {
        Kind::Stop => {
            if o.coda == CodaMode::Held {
                ev.push(ramp(tt(0.1), VELUM, 0.0, dd(0.03)));
                return;
            }
            // Close, let the pressure build, and the release bursts. Pushed
            // harder while closed, for a clearer release.
            ev.push(close_event(tt(0.1), pl, 0.0, dd(0.028)));
            let coda = o.coda != CodaMode::None;
            ev.push(open_event(if coda { tt(0.03) } else { tt(0.016) }, pl, if coda { 0.06 } else { dd(0.018) }));
            if c.voiceless {
                ev.push(ramp(tt(0.105), ABD, 0.26e-4, dd(0.035)));
                if !keep_open && !last {
                    ev.push(ramp(t0 + if o.narrow_v { -0.006 } else { 0.004 }, ABD, ADD, 0.04));
                }
            }
            if !o.phrase_start && o.coda == CodaMode::None {
                ev.push(ramp(tt(0.085), PS, o.ps_note * 1.3, dd(0.04)));
            }
            // A voiced one keeps voicing through the closure, as a singer
            // does: closed off, the air behind the lips or tongue soon pushes
            // as hard as the lungs, the folds stop, and だ・ば・が came out as
            // a gap as silent as た・ぱ・か's -- every such note cut off from
            // the one before. A little air let out through the nose keeps it
            // flowing, a hum under the closure (and in が, the [ŋ] Japanese
            // sings it with between vowels). Shut as the closure opens: shut
            // any sooner, the pressure it traps pops.
            if !c.voiceless && !o.phrase_start {
                ev.push(ramp(tt(0.1), VELUM, VELUM_AREA * VOICED_LEAK, dd(0.03)));
                ev.push(ramp(t0, VELUM, 0.0, dd(0.015)));
            }
        }
        Kind::Fric => {
            // Narrow with the air flowing. Voiced (ざ) opens the glottis a
            // little; an English voiced one (vz) keeps it shut.
            ev.push(close_event(tt(0.17), pl, c.area, 0.028));
            if !last {
                ev.push(if o.into.is_some() { open_event(t0 + 0.005, pl, 0.03) } else { open_event(tt(0.024), pl, dd(0.035)) });
            }
            if c.voiceless {
                ev.push(ramp(tt(0.18), ABD, OPEN, dd(0.045)));
                if !keep_open && !last {
                    ev.push(ramp(if o.into.is_some() { t0 } else { tt(0.042) }, ABD, ADD, 0.045));
                }
            } else if !c.vz {
                ev.push(ramp(tt(0.17), ABD, 0.11e-4, dd(0.04)));
                ev.push(ramp(tt(0.032), ABD, ADD, 0.04));
            }
        }
        Kind::Aff => {
            // Close, then open part way and hiss.
            ev.push(close_event(tt(0.17), pl, 0.0, dd(0.03)));
            ev.push(ramp(tt(0.1), (C_LAB as i32 + pl) as usize, c.area, 0.012));
            ev.push(open_event(tt(0.02), pl, dd(0.03)));
            if c.voiceless {
                ev.push(ramp(tt(0.175), ABD, OPEN, dd(0.04)));
                if !keep_open {
                    ev.push(ramp(tt(0.038), ABD, ADD, 0.045));
                }
            } else {
                ev.push(ramp(tt(0.1), ABD, 0.1e-4, 0.02));
                ev.push(ramp(tt(0.03), ABD, ADD, 0.04));
                // じ: hum through the closure, as a voiced stop does, until
                // it opens into its hiss.
                if !o.phrase_start {
                    ev.push(ramp(tt(0.17), VELUM, VELUM_AREA * VOICED_LEAK, dd(0.03)));
                    ev.push(ramp(tt(0.1), VELUM, 0.0, 0.02));
                }
            }
        }
        Kind::H => {
            // は: the mouth keeps the vowel's shape, the glottis opens,
            // breath only.
            ev.push(ramp(tt(0.12), ABD, c.area, dd(0.045)));
            ev.push(ramp(tt(0.028), ABD, ADD, 0.05));
        }
        Kind::Nas => {
            // な・ま: close the mouth and lower the velum.
            ev.push(ramp(tt(0.12), VELUM, VELUM_AREA, dd(0.035)));
            ev.push(close_event(tt(0.11), pl, 0.0, dd(0.03)));
            ev.push(open_event(tt(0.012), pl, 0.022));
            ev.push(ramp(t0 - 0.005, VELUM, 0.0, 0.04));
        }
        Kind::Tap => {
            // ら: the tongue tip flicks the ridge, shut (tuned by ear; the
            // voice carrying through it is checked by the app's song tests).
            ev.push(close_event(tt(0.055), pl, c.area, dd(0.018)));
            ev.push(open_event(tt(0.022), pl, 0.02));
        }
        Kind::Gl => {
            // や・わ: glide from い or う into the vowel.
            ev.push(vowel_event(tt(0.12), c.glide, 0.05, f64::from(o.m)));
        }
        Kind::Lat => {
            // l: the tongue tip on the ridge, air past its sides; the voice
            // goes on.
            ev.push(close_event(tt(0.08), pl, c.area, dd(0.03)));
            ev.push(open_event(if o.into.is_some() { t0 + 0.005 } else { tt(0.025) }, pl, 0.04));
        }
    }
}

fn hold(st: &mut PlanState, place: i32) {
    if st.hold.iter().any(|&h| i32::from(h) == place) {
        return;
    }
    if let Some(h) = st.hold.iter_mut().find(|h| **h < 0) {
        *h = place as i8;
    }
}

fn open_held(st: &mut PlanState, t: f64, d: f64, ev: &mut EventList) {
    for h in st.hold.iter_mut() {
        if *h >= 0 {
            ev.push(open_event(t, i32::from(*h), d));
            *h = -1;
        }
    }
}

/// The lung pressure for a note [Pa]: higher notes push harder.
pub fn pressure_for(midi: i32, vowel: u8, center: f64, dyn_: f64) -> f64 {
    // Per vowel: the factor at the middle of the range, the least pressure
    // that keeps a low note going, its increase per semitone below the
    // middle. The last is a, and the fallback.
    let (k, lo, slope) = match vowel {
        b'o' => (1.0, 900.0, 50.0),
        b'e' => (0.92, 1500.0, 130.0),
        b'i' => (1.08, 850.0, 40.0),
        b'u' => (1.08, 900.0, 80.0),
        _ => (0.8, 950.0, 60.0),
    };
    let midi = f64::from(midi);
    smin(2400.0, smax((880.0 + 30.0 * (midi - center)) * k, lo + slope * smax(0.0, center - midi))) * dyn_
}

/// How long before the vowel the consonant takes.
pub fn lead_time(mora: &Mora) -> f64 {
    let c = cons_info(mora.c);
    let mut t = if c.exists { lead_of(c.kind) * c.lead } else { 0.03 };
    for j in 0..usize::from(mora.n_pre).min(3) {
        let p = cons_info(mora.pre[j]);
        t += lead_of(p.kind) * p.lead * CLUSTER_LEAD;
    }
    t
}

// An English syllable's second half: where a diphthong goes, and the
// consonants at the end, put at the end of the note (before the next note's
// consonants), the vowel held until then. A nasal hums on into the next
// note, as ん does; an l stays on the ridge; a nd's d is not released; the
// last consonant neither opens nor voices again.
#[allow(clippy::too_many_arguments)]
fn plan_coda(
    n: &SungNote,
    next: Option<&SungNote>,
    phrase_end: bool,
    st: &mut PlanState,
    ps_note: f64,
    narrow_v: bool,
    ev: &mut EventList,
    mut sounds: Option<&mut Vec<PhoneSpan>>,
) {
    let mora = &n.mora;
    let t0 = n.t;
    let te = t0 + n.dur;
    let m = n.midi;
    let n_coda = usize::from(mora.n_coda).min(4);
    let open = n.open != 0;

    let mut span0 = 0.0;
    for k in 0..n_coda {
        let c = cons_info(mora.coda[k]);
        span0 += lead_of(c.kind) * c.lead;
    }

    let scd = if span0 > 0.0 { smin(1.0, 0.45 * n.dur / span0) } else { 1.0 };
    let next_lead = match next {
        Some(next) if !phrase_end && !open => smin(lead_time(&next.mora), 0.5 * n.dur),
        _ => 0.0,
    };
    let coda_end = te - next_lead - if phrase_end { 0.02 } else { 0.0 };
    // Where the vowel ends.
    let mut tv = if open { t0 + 0.35 } else { coda_end - span0 * scd };

    // The reduced vowel and an l (little, twinkle's -le): the syllable is the l.
    if i32::from(mora.v) == en_vowel_char(V_AX) && n_coda > 0 && cons_info(mora.coda[0]).kind == Kind::Lat {
        tv = smin(tv, t0 + 0.06);
    }

    if mora.v2 != 0 {
        let vd = smax(0.05, tv - t0);
        ev.push(vowel_event(tv - smin(0.15, 0.35 * vd), vowel_of(mora.v2), smin(0.12, 0.3 * vd), f64::from(m)));
        st.vowel = i32::from(mora.v2);
    }

    if let Some(sounds) = sounds.as_deref_mut() {
        let kind = if mora.v == b'-' { SPAN_HELD } else { SPAN_VOWEL };
        sounds.push(PhoneSpan { kind, c: cons::NONE, v: mora.v, v2: mora.v2, start: t0, end: if open { te } else { tv } });
    }

    // A live key: what comes after is unknown, so no final consonants.
    if open {
        return;
    }

    let mut cur = tv;
    for k in 0..n_coda {
        let c = cons_info(mora.coda[k]);
        let csc = scd * c.lead;
        let span = lead_of(c.kind) * csc;
        let has_next = k + 1 < n_coda;
        let next_c = if has_next { cons_info(mora.coda[k + 1]) } else { NO_CONS };

        match c.kind {
            Kind::Nas => {
                ev.push(ramp(cur, VELUM, VELUM_AREA, 0.04));
                ev.push(close_event(cur + 0.005, c.place, 0.0, 0.04));
                st.nasal = c.place;
            }
            Kind::Lat => {
                ev.push(close_event(cur, c.place, c.area, 0.05));
                hold(st, c.place);
            }
            Kind::Gl => {
                ev.push(vowel_event(cur, c.glide, 0.1, f64::from(m)));
                if en_vowel_char(c.glide) > 0 && c.glide >= V_IY {
                    st.vowel = en_vowel_char(c.glide);
                }
            }
            _ => {
                let prev_c = if k > 0 { cons_info(mora.coda[k - 1]) } else { NO_CONS };
                let held = c.kind == Kind::Stop && prev_c.exists && prev_c.kind == Kind::Nas && prev_c.place == c.place;
                let o = GestureContext {
                    phrase_start: false,
                    ps_note,
                    narrow_v,
                    m,
                    into: if has_next { Some(&next_c) } else { None },
                    coda: if held { CodaMode::Held } else { CodaMode::Coda },
                };
                cons_gesture(ev, &c, cur + span, csc, &o);

                if held {
                    // The nose shut here; the mouth opens at the next note.
                    st.nasal = -1;
                    hold(st, c.place);
                } else if !has_next {
                    if c.voiceless {
                        st.abd_open = 1;
                    }
                    if c.kind == Kind::Fric {
                        hold(st, c.place);
                    }
                }
            }
        }
        if let Some(sounds) = sounds.as_deref_mut() {
            sounds.push(consonant_span(mora.coda[k], cur, cur + span));
        }
        cur += span;
    }
}

/// One mora's moves into `ev`: `prev` and `next` the notes around it, if
/// any; `center` the voice's (Synth::center). Allocates nothing: a live key
/// is planned on the audio thread.
pub fn plan_note(n: &SungNote, prev: Option<&SungNote>, next: Option<&SungNote>, st: &mut PlanState, center: f64, ev: &mut EventList) {
    plan_and_describe(n, prev, next, st, center, ev, None);
}

/// `plan_note`, the note's sounds added to `sounds` in time order when it is
/// given (off the audio thread only: it allocates).
pub fn plan_and_describe(
    n: &SungNote,
    prev: Option<&SungNote>,
    next: Option<&SungNote>,
    st: &mut PlanState,
    center: f64,
    ev: &mut EventList,
    mut sounds: Option<&mut Vec<PhoneSpan>>,
) {
    let mora = &n.mora;
    let t0 = n.t;
    let m = n.midi;
    let mf = f64::from(m);
    let dyn_ = n.dyn_;
    let open = n.open != 0;
    let n_pre = usize::from(mora.n_pre).min(3);
    let r = |ev: &mut EventList, t: f64, p: usize, v: f64, d: f64| ev.push(ramp(t, p, v, d));
    // The moves into the note start here (see `speed`), and the sounds.
    let onset_from = ev.size;
    let sounds_from = sounds.as_deref().map_or(0, Vec::len);

    let gap_before = match prev {
        Some(p) => t0 - (p.t + p.dur),
        None => 9.0,
    };
    let gap_after = if open {
        0.0
    } else {
        match next {
            Some(nx) => nx.t - (t0 + n.dur),
            None => 9.0,
        }
    };
    let phrase_start = gap_before > PHRASE_GAP;
    let phrase_end = !open && gap_after > PHRASE_GAP;
    let special = mora.v == b'N' || mora.v == b'Q' || mora.v == b'-';
    let vowel = if special { 0 } else { mora.v };
    let mut c = if special { NO_CONS } else { cons_info(mora.c) };

    // English: a t or d between vowels, starting a weak syllable, is a flap
    // (little: the tongue flicks the ridge).
    let flapped = mora.en != 0
        && (mora.c == cons::T || mora.c == cons::D)
        && mora.stress == 0
        && mora.n_pre == 0
        && prev.is_some_and(|p| p.mora.en != 0 && p.mora.n_coda == 0)
        && gap_before <= 0.12;
    if flapped {
        c = cons_info(cons::FL);
    }

    // An English weak syllable: softer, unaccented.
    let weak = mora.en != 0 && mora.stress == 0;
    // The vowel sounding in this mora.
    let sung = if vowel != 0 {
        vowel
    } else if st.vowel >= 0 {
        st.vowel as u8
    } else {
        b'a'
    };
    let narrow_v = is_narrow(sung);
    let up = match prev {
        Some(p) if !phrase_start => m - p.midi,
        _ => 0,
    };
    let x = if n.has_expression != 0 { n.x } else { live_expr(phrase_start, f64::from(up)) };
    // English stress: a primary-stressed syllable gets at least a middling
    // accent. (A held note that ends an English word carries its end, not a
    // syllable: no accent of its own.)
    let accent = if weak {
        0.0
    } else if mora.en != 0 && mora.stress == 1 && !special {
        smax(x.accent, 0.5)
    } else {
        x.accent
    };
    let ps_note = pressure_for(m, sung, center, dyn_) * if weak { 0.85 } else { 1.0 + 0.12 * accent };

    // After a short note the consonant shrinks (half of the vowel before is
    // kept). The sibilants dig deep into the note before instead, to keep
    // their hiss: a quarter longer after a long one, all but 75ms of a short
    // one. After a consonant, a w, y or r glides quickly (tw, pl, fr): drawn
    // out, it sounds as a vowel of its own.
    let lk = if c.exists { c.lead * if mora.n_pre > 0 && c.kind == Kind::Gl { 0.5 } else { 1.0 } } else { 1.0 };
    let mut lead = if c.exists { lead_of(c.kind) * lk } else { 0.03 };
    let sib = c.exists && (c.kind == Kind::Fric || c.kind == Kind::Aff);
    let sc0 = match prev {
        Some(p) if c.exists && !phrase_start => {
            if sib {
                if p.dur >= 0.5 { 1.25 } else { smin(1.0, smax(0.55, smin(p.dur * 0.85, p.dur - 0.075) / lead)) }
            } else {
                smin(1.0, smax(0.55, p.dur * 0.6 / lead))
            }
        }
        _ => 1.0,
    };
    lead *= sc0;
    // The times within the consonant shrink from its kind's lead.
    let sc = sc0 * lk;

    // With the consonants of a cluster before it, how long before t0 each
    // opens, and how long before the vowel it all starts.
    let mut pre_at = [0.0f64; 4];
    let mut lead_all = lead;
    for j in (0..n_pre).rev() {
        let pc = cons_info(mora.pre[j]);
        pre_at[j] = lead_all;
        lead_all += lead_of(pc.kind) * sc0 * CLUSTER_LEAD * pc.lead;
    }

    // The consonant that comes first.
    let first = if n_pre > 0 { cons_info(mora.pre[0]) } else { c };

    // Reopen what a ん closed (or carry on, into a nasal at the same place).
    if st.nasal >= 0 && mora.v != b'N' {
        let tn = t0 - lead_all - 0.01;
        if !(c.exists && c.kind == Kind::Nas && c.place == st.nasal) {
            ev.push(open_event(tn, st.nasal, 0.03));
        }
        if !(c.exists && c.kind == Kind::Nas) {
            r(ev, tn, VELUM, 0.0, 0.04);
        }
        st.nasal = -1;
    }

    // Open what an English syllable's end left closed (an l, a held nd, a
    // final fricative).
    open_held(st, t0 - lead_all - 0.01, 0.04, ev);

    // Close the glottis a っ or a voiceless consonant opened.
    if st.abd_open != 0 && !(first.exists && first.voiceless) && mora.v != b'Q' {
        r(ev, t0 - smax(lead_all, 0.04), ABD, ADD, 0.04);
        st.abd_open = 0;
    }

    // Consonants before the vowel's own (English st, tw): the furthest from
    // the vowel first, a little shorter.
    for j in (0..n_pre).rev() {
        let pc = cons_info(mora.pre[j]);
        let psc = sc0 * CLUSTER_LEAD * pc.lead;
        let next_c = if j + 1 < n_pre { cons_info(mora.pre[j + 1]) } else { c };
        let o = GestureContext {
            phrase_start,
            ps_note,
            narrow_v,
            m,
            into: if next_c.exists { Some(&next_c) } else { None },
            coda: CodaMode::None,
        };
        cons_gesture(ev, &pc, t0 - pre_at[j], psc, &o);
        if let Some(sounds) = sounds.as_deref_mut() {
            sounds.push(consonant_span(mora.pre[j], t0 - pre_at[j] - lead_of(pc.kind) * psc, t0 - pre_at[j]));
        }
    }

    if let Some(sounds) = sounds.as_deref_mut()
        && c.exists
    {
        sounds.push(consonant_span(if flapped { cons::FL } else { mora.c }, t0 - lead, t0));
    }

    if c.exists {
        let o = GestureContext { phrase_start, ps_note, narrow_v, m, into: None, coda: CodaMode::None };
        cons_gesture(ev, &c, t0, sc, &o);
        if c.voiceless {
            st.abd_open = 0;
        }
    }

    // The vowel: the tongue heads for it during the consonant. A contracted
    // sound passes through い.
    if vowel != 0 {
        if c.exists && c.kind == Kind::Gl {
            ev.push(vowel_event(t0 - 0.035, vowel_of(vowel), 0.1, mf));
        } else if mora.pal != 0 && vowel != b'i' {
            ev.push(vowel_event(t0 - smax(lead, 0.07), VI, 0.06, mf));
            ev.push(vowel_event(t0 - 0.03, vowel_of(vowel), 0.1, mf));
        } else {
            // The same vowel again: ease the breath for a moment and say it anew.
            if !c.exists && !phrase_start && st.vowel == i32::from(vowel) && prev.is_some_and(|p| p.mora.v != b'Q') {
                r(ev, t0 - 0.085, PS, pressure_for(m, vowel, center, dyn_) * 0.6, 0.04);
            }
            ev.push(vowel_event(t0 - smin(lead, 0.07), vowel_of(vowel), 0.09, mf));
        }

        st.vowel = i32::from(vowel);

        if mora.en != 0 {
            plan_coda(n, next, phrase_end, st, ps_note, narrow_v, ev, sounds.as_deref_mut());
        } else if let Some(sounds) = sounds.as_deref_mut() {
            sounds.push(PhoneSpan { kind: SPAN_VOWEL, c: cons::NONE, v: vowel, v2: 0, start: t0, end: t0 + n.dur });
        }
    } else if mora.v == b'-' {
        // An English word's last held note sings the end of the word too.
        let ends_word = mora.en != 0 && (mora.v2 != 0 || mora.n_coda > 0);
        if let Some(sounds) = sounds.as_deref_mut()
            && !ends_word
        {
            sounds.push(PhoneSpan { kind: SPAN_HELD, c: cons::NONE, v: sung, v2: 0, start: t0, end: t0 + n.dur });
        }
        // ー: refit the mouth to the pitch.
        ev.push(vowel_event(t0 - 0.03, vowel_of(sung), 0.08, mf));
        if ends_word {
            plan_coda(n, next, phrase_end, st, ps_note, narrow_v, ev, sounds.as_deref_mut());
        }
    } else if mora.v == b'N' {
        if let Some(sounds) = sounds.as_deref_mut() {
            sounds.push(PhoneSpan { kind: SPAN_VOWEL, c: cons::NONE, v: b'N', v2: 0, start: t0, end: t0 + n.dur });
        }
        // ん: close the mouth, into the nose, at the next consonant's place
        // (さんぽ m, ほんと n, げんき ng).
        let mut pl = UVU;
        if let Some(nx) = next
            && !phrase_end
        {
            let nc = cons_info(nx.mora.c);
            if nc.exists && nc.place >= 0 {
                pl = if nc.place == PAL || nc.place == APL || nc.place == DEN { ALV } else { nc.place };
            }
        }
        r(ev, t0 - 0.04, VELUM, VELUM_AREA, 0.045);
        ev.push(close_event(t0 - 0.03, pl, 0.0, 0.045));
        st.nasal = pl;
    } else if mora.v == b'Q' {
        if let Some(sounds) = sounds.as_deref_mut() {
            sounds.push(PhoneSpan { kind: SPAN_CONSONANT, c: cons::NONE, v: b'Q', v2: 0, start: t0, end: t0 + n.dur });
        }
        // っ: the next consonant lengthened by the beat. A fricative hisses
        // through it (いっしょ), a stop holds its closure silent, anything
        // else holds the breath.
        let nc = match next {
            Some(nx) => cons_info(nx.mora.c),
            None => NO_CONS,
        };
        if nc.exists && nc.kind == Kind::Fric {
            ev.push(close_event(t0 - 0.035, nc.place, nc.area, 0.04));
            r(ev, t0 - 0.045, ABD, if nc.voiceless { OPEN } else { 0.11e-4 }, 0.045);
            st.abd_open = u8::from(nc.voiceless);
        } else if nc.exists && nc.kind == Kind::H {
            r(ev, t0 - 0.045, ABD, nc.area, 0.045);
            st.abd_open = 1;
        } else {
            if nc.exists && (nc.kind == Kind::Stop || nc.kind == Kind::Aff) {
                ev.push(close_event(t0 - 0.02, nc.place, 0.0, 0.03));
            } else {
                r(ev, t0 - 0.02, PS, 250.0, 0.05);
            }
            if !nc.exists || nc.voiceless {
                r(ev, t0 - 0.02, ABD, 0.22e-4, 0.04);
                st.abd_open = 1;
            }
        }
    }

    // Pitch: a scoop from below, an overshoot on a leap, both done within
    // about 0.1s of the note's start.
    if mora.v == b'Q' {
        r(ev, t0 - 0.045, PITCH, mf, 0.075);
    } else if x.scoop > 0.0 && mora.v != b'-' {
        if phrase_start {
            r(ev, t0 - lead_all - 0.12, PITCH, mf - x.scoop, 0.0);
        } else {
            r(ev, t0 - 0.09, PITCH, mf - x.scoop * 0.85, 0.05);
        }
        r(ev, t0 - 0.04, PITCH, mf + x.over, 0.085);
        if x.over > 0.0 {
            r(ev, t0 + 0.05, PITCH, mf, 0.08);
        }
    } else {
        let ov = if up < 0 { -1.0 } else { 1.0 } * x.over;
        r(ev, t0 - 0.05, PITCH, mf + ov, 0.065);
        if !same(ov, 0.0) {
            r(ev, t0 + 0.02, PITCH, mf, 0.08);
        }
    }

    // Dynamics: a short note leans on its start, a long one swells.
    if mora.v != b'Q' {
        let g = x.g * if weak { 0.85 } else { 1.0 };
        let bo = x.bounce;
        if mora.v == b'-' {
            r(ev, t0 - 0.03, GAIN, g, 0.08);
        } else if open || n.dur < 0.5 {
            r(ev, t0 - 0.035, GAIN, g * (1.0 + 0.14 * bo), 0.04);
            r(ev, t0 + 0.06, GAIN, g * (1.0 - 0.1 * bo), smin(0.2, smax(0.05, n.dur * 0.6)));
        } else {
            // And swells, below.
            r(ev, t0 - 0.035, GAIN, g * (1.0 - 0.06 * bo), 0.04);
        }
    }

    // Breath.
    if mora.v != b'Q' {
        let psv = ps_note;
        if phrase_start {
            if gap_before > 0.7 && !open {
                // A breath in before the phrase: glottis open, the pressure
                // negative.
                let tb = t0 - lead_all - 0.42;
                r(ev, tb, ABD, 0.5e-4, 0.08);
                r(ev, tb + 0.02, PS, -260.0, 0.08);
                r(ev, tb + 0.2, PS, 0.0, 0.09);
                r(ev, tb + 0.26, ABD, if first.exists && first.voiceless { OPEN } else { ADD }, 0.08);
                ev.push(vowel_event(tb, vowel_of(sung), 0.25, mf));
            }
            // Starting on a consonant that closes or narrows the mouth, push
            // only once it has: before, the vowel sounds first (measure as
            // "i-measure"), and a flow cut off half way through closing
            // clicks.
            let stop_start = first.exists
                && (first.kind == Kind::Stop || first.kind == Kind::Aff || first.kind == Kind::Nas || first.kind == Kind::Lat || first.vz);
            r(
                ev,
                if stop_start { t0 - lead_all + 0.035 } else { t0 - lead_all - 0.035 },
                PS,
                psv,
                if stop_start { 0.04 } else { 0.07 },
            );
        } else if mora.v == b'-' {
            r(ev, t0 - 0.03, PS, psv, 0.09);
        } else {
            // A push on the start, to bounce.
            r(ev, t0 - 0.03, PS, psv * 1.1, 0.06);
            r(ev, t0 + 0.07, PS, psv, 0.14);
        }
    }

    // Everything so far is the move into the note: the consonant, the
    // tongue heading for the vowel, the pitch's scoop and settle, the push
    // of breath and the accent on the start. `speed` makes all of it quicker
    // (or slower) about the note's start, together, so a fast song can have
    // crisp consonants and quick slurs. Slowed, a consonant digs no further
    // into the note before than 60% of it.
    if !same(n.speed, 1.0) && n.speed > 0.0 {
        let mut k = 1.0 / n.speed;
        if let Some(p) = prev
            && k > 1.0
            && !phrase_start
        {
            let mut earliest = t0;
            for e in &ev.events[onset_from..ev.size] {
                earliest = smin(earliest, e.t);
            }
            if t0 - earliest > 0.0 {
                k = smin(k, smax(t0 - earliest, p.dur * 0.6) / (t0 - earliest));
            }
        }
        for e in &mut ev.events[onset_from..ev.size] {
            e.t = t0 + (e.t - t0) * k;
            e.duration *= k;
        }
        if let Some(sounds) = sounds.as_deref_mut() {
            for span in &mut sounds[sounds_from..] {
                if span.start < t0 {
                    span.start = t0 + (span.start - t0) * k;
                }
                if span.end <= t0 {
                    span.end = t0 + (span.end - t0) * k;
                }
            }
        }
    }

    // A long note swells and eases off, over its own length.
    if mora.v != b'Q' && mora.v != b'-' && !open && n.dur >= 0.5 {
        let gw = x.g * if weak { 0.85 } else { 1.0 };
        r(ev, t0 + 0.1, GAIN, gw * (1.0 + 0.12 * x.bounce), n.dur * 0.5);
        r(ev, t0 + n.dur * 0.68, GAIN, gw * (1.0 - 0.08 * x.bounce), n.dur * 0.3);
    }

    // Vibrato, from part way through a held note.
    r(ev, t0 - 0.03, VIB, 0.0, 0.07);
    if !open && x.vib > 0.0 && mora.v != b'Q' {
        r(ev, t0 + 0.24, VIB, if n.dur > 1.2 { 30.0 } else { 20.0 } * x.vib, 0.4);
    }
    if open {
        r(ev, t0 + 0.4, VIB, 24.0 * x.vib, 0.6);
    }

    if phrase_end {
        let te = t0 + n.dur;
        let d = x.end_depth;
        if x.end == END_UP {
            // Flick the pitch up at the very end and stop.
            let w = smin(0.11, n.dur * 0.4);
            r(ev, te - w, PITCH, mf + 2.4 * d, w + 0.02);
            r(ev, te - w * 0.6, GAIN, 0.25, w * 0.6 + 0.03);
        } else if x.end == END_FALL {
            // Fall away as the voice fades.
            let w = smin(0.24, n.dur * 0.3);
            r(ev, te - w, PITCH, mf - 3.0 * d, w + 0.08);
            r(ev, te - w, GAIN, 0.5, w + 0.05);
        }
        let narrow = narrow_v || (st.vowel >= 0 && is_narrow(st.vowel as u8));
        plan_release_with(te, n.dur, gap_after, st, narrow, x.end == END_UP, ev);
    }

    if let Some(sounds) = sounds {
        sounds[sounds_from..].sort_by(|a, b| a.start.total_cmp(&b.start));
    }
}

/// The end of a phrase: the folds slacken into breath and the voice fades.
pub fn plan_release_with(te: f64, dur: f64, gap_after: f64, st: &mut PlanState, narrow: bool, quick: bool, ev: &mut EventList) {
    let r = |ev: &mut EventList, t: f64, p: usize, v: f64, d: f64| ev.push(ramp(t, p, v, d));

    let rel = if quick { 0.06 } else { smin(0.5, smax(0.12, dur * 0.25)) };
    let fo = if quick { 0.05 } else { TAIL_FO * rel + TAIL_FO0 };
    // Clear of the next breath or consonant.
    let over = smax(0.08, smin(TAIL_OVER, gap_after - if gap_after > 0.7 { 0.6 } else { 0.2 }));

    r(ev, te - fo, ABD, if narrow { 0.07e-4 } else { TAIL_ABD }, fo + over);
    r(ev, te - fo, AIR, if narrow { TAIL_AIR_NARROW } else { TAIL_AIR }, fo);
    r(ev, te - fo * TAIL_PS_AT, PS, 0.0, fo * TAIL_PS_AT + over);
    r(ev, te - rel * 0.3, VIB, 0.0, rel * 0.6);

    let t2 = te + over;
    r(ev, t2, AIR, 1.0, 0.02);
    r(ev, t2 + 0.05, GAIN, 1.0, 0.02);

    if gap_after <= 0.7 || gap_after >= 9.0 {
        r(ev, t2, ABD, ADD, 0.06);
    }

    if st.nasal >= 0 {
        ev.push(open_event(t2, st.nasal, 0.08));
        r(ev, t2, VELUM, 0.0, 0.08);
        st.nasal = -1;
    }

    open_held(st, t2, 0.08, ev);

    // A narrow vowel relaxes the mouth before the voice has gone.
    ev.push(vowel_event(if narrow { te - fo * 0.6 } else { te + rel * 0.5 }, VX, if narrow { 0.2 } else { 0.25 }, 0.0));
    st.abd_open = 0;
}

/// The end of a phrase, narrow from the last vowel.
pub fn plan_release(te: f64, dur: f64, gap_after: f64, st: &mut PlanState, ev: &mut EventList) {
    let narrow = st.vowel >= 0 && is_narrow(st.vowel as u8);
    plan_release_with(te, dur, gap_after, st, narrow, false, ev);
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A live あ on its own: a breath-less start (a live key), the vowel
    /// shaped ahead of the beat, the pitch scooped up to the note.
    #[test]
    fn a_live_vowel_is_planned_as_the_app_plans_it() {
        let n = SungNote { t: 1.0, dur: 1.0, midi: 60, open: 1, ..SungNote::default() };
        let mut st = PlanState::default();
        let mut ev = EventList::default();
        plan_note(&n, None, None, &mut st, 60.0, &mut ev);
        let events = ev.as_slice();
        assert!(events.iter().any(|e| e.kind == KIND_VOWEL && e.target == VA && e.t < 1.0));
        assert!(events.iter().any(|e| e.kind == KIND_RAMP && usize::from(e.target) == PITCH && e.value < 60.0));
        assert_eq!(st.vowel, i32::from(b'a'));
        // A key held: no release.
        assert!(!events.iter().any(|e| e.kind == KIND_VOWEL && e.target == VX));
    }

    /// The consonant's lead: か's is a stop's, longer; a cluster adds to it.
    #[test]
    fn a_consonant_leads_its_vowel() {
        assert_eq!(lead_time(&Mora::default()), 0.03);
        let ka = Mora { c: 1, ..Mora::default() };
        assert_eq!(lead_time(&ka), 0.1 * 1.25);
        let sta = Mora { c: 3, n_pre: 1, pre: [7, 0, 0], ..Mora::default() };
        assert_eq!(lead_time(&sta), 0.1 * 1.1 + 0.17 * 0.7 * 0.7);
    }

    /// A release ends the voice and relaxes the mouth, and opens what a ん
    /// closed.
    #[test]
    fn a_release_lets_go_of_what_is_closed() {
        let mut st = PlanState { vowel: i32::from(b'a'), nasal: ALV, abd_open: 1, hold: [-1; 4] };
        let mut ev = EventList::default();
        plan_release(2.0, 0.6, 9.0, &mut st, &mut ev);
        assert_eq!(st.nasal, -1);
        assert_eq!(st.abd_open, 0);
        assert!(ev.as_slice().iter().any(|e| e.kind == KIND_OPEN && i32::from(e.target) == ALV));
        assert_eq!(ev.as_slice().last().map(|e| (e.kind, e.target)), Some((KIND_VOWEL, VX)));
    }
}
