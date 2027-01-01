//! A UTAU singer: which recordings of its bank sing each note and where
//! (src/sync/TriggerContent.cpp's wantedTriggersFor and
//! src/plugins/UtauSinger.cpp's prepare, step for step), and the sounds made
//! of them. Those take far longer than a block, so they are made elsewhere:
//! what plays says what it is short of (`Snippets::asks`), a worker of the
//! page's sings it (`Singing`), and it is handed back (`Snippets::give`). The
//! song plays on meanwhile, a note that is not there yet silent.

use std::cell::Cell;
use std::collections::HashMap;
use std::ptr;
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicPtr, Ordering::SeqCst};

use carve_core::audio_clip::AudioFile;
use carve_core::effects::{SnippetHead, SnippetTable};
use carve_core::instruments::utau::{MAX_SNIPPETS, TRIGGER_HEADER};
use carve_core::singing::layout::{self, Next, Part, PhonesNote, Previous, Timing};
use carve_core::singing::phones::{NotePhones, SungNote, phones_for};
use carve_core::singing::pitch::{Line, Shape, hz_for_midi, midi_for_hz};
use carve_core::singing::utau::{self, PITCH_STEP_MS, Recording};
use carve_core::singing::voicebank::{Kind, Oto, Tone, Voicebank};
use serde::{Deserialize, Serialize};

use crate::clips::{EPSILON, Pattern, Placement, bits21, repeats, value_on};
use crate::tempo::Tempo;
use crate::tree::Tree;

/// Note::getDefaultLyric
const DEFAULT_LYRIC: &str = "あ";
/// Touching, or nearly (model::singing::joinBeats).
const JOIN_BEATS: f64 = 1.0 / 16.0;
/// UtauSinger::pitchLookBehindSec and pitchLookAheadSec
const PITCH_BEHIND: f64 = 3.0;
const PITCH_AHEAD: f64 = 1.0;
/// Sounds no note wants any more, kept for an undo.
const KEPT_SAMPLES: usize = 12 << 20;

/// A voicebank's text, as the page found it in the bank's folder.
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct BankText {
    /// (the oto.ini's folder from the bank's own, its text)
    otos: Vec<(String, String)>,
    prefix_map: String,
    character_yaml: String,
}

pub struct Bank {
    core: Voicebank,
    folders: Vec<String>,
}

impl Bank {
    pub fn read(json: &str) -> Result<Bank, String> {
        let text: BankText = serde_json::from_str(json).map_err(|e| e.to_string())?;
        let otos: Vec<(&str, &str)> = text.otos.iter().map(|(f, t)| (f.as_str(), t.as_str())).collect();
        let core = Voicebank::new(&otos, &text.prefix_map, &text.character_yaml);
        if core.entries().is_empty() {
            return Err("no oto.ini with any entries".into());
        }
        Ok(Bank { core, folders: text.otos.into_iter().map(|o| o.0).collect() })
    }

    /// An English one, whose words the app looks up in a dictionary this
    /// version does not have.
    pub fn is_english(&self) -> bool {
        self.core.kind() == Kind::Arpasing
    }

    /// The oto.ini's preutterance and overlap for a lyric in a voice colour
    /// (ust::otoTimingOf).
    pub fn oto_timing(&self, lyric: &str, previous: &str, midi: i32, color: &str) -> Option<(f64, f64)> {
        let tone = Tone { midi, color: self.core.color_named(color) };
        let times = self.core.entries()[self.core.resolve(lyric, previous, tone)?].times;
        Some((times.preutter_ms, times.overlap_ms))
    }

    fn sings_phones(&self) -> bool {
        self.core.kind() != Kind::Japanese
    }

    /// The recording's path from the bank's folder.
    fn path(&self, entry: usize) -> String {
        let e = &self.core.entries()[entry];
        let folder = &self.folders[e.oto];
        if folder.is_empty() || folder == "." { e.wav.clone() } else { format!("{folder}/{}", e.wav) }
    }
}

/// The generator's own settings (Generator::getVoiceStyleFields): (its
/// property, from, to, unset).
pub const STYLE: [(&str, f64, f64, f64); 12] = [
    ("voiceGender", -100.0, 100.0, 0.0),
    ("voiceBreath", 0.0, 100.0, 50.0),
    ("voiceBrightness", -100.0, 100.0, 0.0),
    ("voiceModulation", 0.0, 100.0, 0.0),
    ("voiceNormalize", 0.0, 100.0, 86.0),
    ("voiceGain", -24.0, 24.0, 0.0),
    ("voiceVibrato", 0.0, 100.0, 0.0),
    ("voiceVibratoRate", 3.0, 8.0, 5.5),
    ("voicePortamento", 0.0, 200.0, 40.0),
    ("voiceSnap", 0.0, 100.0, 0.0),
    ("voiceOvershoot", 0.0, 100.0, 0.0),
    ("voiceScoop", 0.0, 100.0, 0.0),
];

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Style {
    gender: f64,
    breath: f64,
    brightness: f64,
    modulation: f64,
    normalize: f64,
    gain_db: f64,
    vibrato: f64,
    vibrato_rate: f64,
    portamento: f64,
    snap: f64,
    overshoot: f64,
    scoop: f64,
}

impl Style {
    pub fn of(g: &Tree) -> Style {
        let [gender, breath, brightness, modulation, normalize, gain_db, vibrato, vibrato_rate, portamento, snap, overshoot, scoop] =
            STYLE.map(|(name, low, high, unset)| g.number(name, unset).clamp(low, high));
        Style { gender, breath, brightness, modulation, normalize, gain_db, vibrato, vibrato_rate, portamento, snap, overshoot, scoop }
    }

    pub fn snap(&self) -> f64 {
        self.snap
    }

    /// What it, and a note's own adjustments, say of the note's pitch.
    pub fn shape(&self, sing: Sing) -> Shape {
        Shape {
            glide_ms: self.glide(sing),
            vibrato: self.vibrato_of(sing),
            vibrato_hz: self.vibrato_rate,
            overshoot: self.overshoot,
            scoop: self.scoop,
            ..Shape::default()
        }
    }
    fn glide(&self, sing: Sing) -> f64 {
        (self.portamento + f64::from(sing.portamento)).clamp(0.0, 200.0)
    }
    fn vibrato_of(&self, sing: Sing) -> f64 {
        (self.vibrato + f64::from(sing.vibrato)).clamp(0.0, 100.0)
    }

    /// The one that is the instrument's to apply as it plays.
    pub fn gain(&self) -> f32 {
        10f32.powf(self.gain_db as f32 * 0.05)
    }
}

/// A note's own adjustments (Note::SingParam).
#[derive(Clone, Copy, Debug, Default)]
pub struct Sing {
    vibrato: i32,
    portamento: i32,
    timing: Timing,
}

impl Sing {
    pub fn of(n: &Tree) -> Sing {
        let param = |name: &str, most: i32| n.int(name, 0).clamp(-most, most);
        Sing {
            vibrato: param("singVib", 100),
            portamento: param("singPorta", 200),
            timing: Timing { consonant: param("singCons", 100), preutter_ms: param("singPre", 150), overlap_ms: param("singOvl", 150) },
        }
    }
}

// ---------------------------------------------------------------------------
// What is asked of a worker

/// One recording as a note sings it (voice::NoteRender).
#[derive(Clone, Debug, Serialize, Deserialize)]
struct Render {
    times: [f64; 5],
    stretch: f64,
    preutter_ms: f64,
    anchor_ms: f64,
    length_ms: f64,
    fade_in_ms: f64,
    fade_out_ms: f64,
    midi: f64,
    from_midi: Option<f64>,
    gain: f64,
    style: [f64; 9],
    vibrato: f64,
    portamento: f64,
    note_length_ms: f64,
    before: Option<f64>,
    after: Option<f64>,
    /// The next note's pitch, start and glide.
    next: Option<(f64, f64, f64)>,
    cents: Vec<f32>,
}

/// None: the bank's recording for a key played by hand, as it is.
#[derive(Serialize, Deserialize)]
struct Request {
    times: [f64; 5],
    end_limit_ms: f64,
    render: Option<Render>,
}

fn oto(t: [f64; 5]) -> Oto {
    Oto { offset_ms: t[0], consonant_ms: t[1], cutoff_ms: t[2], preutter_ms: t[3], overlap_ms: t[4] }
}

fn times(o: &Oto) -> [f64; 5] {
    [o.offset_ms, o.consonant_ms, o.cutoff_ms, o.preutter_ms, o.overlap_ms]
}

impl Render {
    /// UtauSinger::keyOf: what the sound depends on, as finely as is heard.
    fn key(&self, path: &str, alias: &str) -> String {
        use std::fmt::Write;
        let of = |v: Option<f64>, digits: usize| v.map_or("-".to_string(), |v| format!("{v:.digits$}"));
        let glides = self.from_midi.is_some();
        let s = &self.style;
        let mut key = format!(
            "{path}|{alias}|{:.2}|{:.2}|{:.2}|{:.4}|{:.3}|{}|{:.3}|{:.2}|{:.2}|{:.1}|{:.1}|{:.1}|{:.1}|{:.1}|{:.1}|{:.1}|{:.1}|{:.1}|{}|{}|{:.1}|{}|{}|",
            self.preutter_ms, self.length_ms, self.times[3], self.stretch, self.midi, of(self.from_midi, 3), self.gain, self.fade_in_ms, self.fade_out_ms,
            s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7], self.note_length_ms, of(self.before, 1), of(self.after, 1), self.vibrato,
            of((self.vibrato > 0.0).then_some(s[8]), 2), of(glides.then_some(self.portamento), 1),
        );
        for c in &self.cents {
            write!(key, "{},", c.round()).unwrap();
        }
        match self.next {
            Some((midi, start, glide)) => write!(key, "|vc {:.2} {midi:.3} {start:.2} {glide:.1}", self.anchor_ms).unwrap(),
            None if self.anchor_ms != 0.0 => write!(key, "|at {:.2}", self.anchor_ms).unwrap(),
            None => {}
        }
        key
    }
}

/// A sound made: a note's, or the recording for keys, with its pitch.
#[derive(Debug)]
pub struct Sung {
    pub audio: Vec<f32>,
    pub rate: f64,
    pub hz: f64,
}

/// What a worker keeps between notes: the recordings it was given and what
/// was made of the stretches sung lately (VoiceSynth.cpp's analyseCached),
/// the least used let go.
#[derive(Default)]
pub struct Singing {
    recordings: Vec<(String, Rc<(Vec<f64>, f64)>)>,
    analyses: Vec<(String, Rc<Recording>)>,
}

/// The one named, now the last; the first go while there is more than room for.
fn recent<T>(list: &mut Vec<(String, Rc<T>)>, name: &str) -> Option<Rc<T>> {
    let at = list.iter().position(|r| r.0 == name)?;
    let found = list.remove(at);
    list.push(found);
    list.last().map(|r| r.1.clone())
}
fn keep<T>(list: &mut Vec<(String, Rc<T>)>, name: String, item: Rc<T>, size: impl Fn(&T) -> usize, most: usize) {
    list.retain(|r| r.0 != name);
    list.push((name, item));
    let mut total: usize = list.iter().map(|r| size(&r.1)).sum();
    while total > most && list.len() > 1 {
        total -= size(&list.remove(0).1);
    }
}

impl Singing {
    pub fn has(&self, path: &str) -> bool {
        self.recordings.iter().any(|r| r.0 == path)
    }

    pub fn give(&mut self, path: &str, sound: &AudioFile) {
        let scale = 1.0 / sound.channels.len() as f64;
        let mut mono = vec![0.0; sound.channels[0].len()];
        for channel in &sound.channels {
            for (to, v) in mono.iter_mut().zip(channel) {
                *to += f64::from(*v) * scale;
            }
        }
        self.analyses.retain(|a| !a.0.starts_with(&format!("{path}|")));
        keep(&mut self.recordings, path.into(), Rc::new((mono, sound.rate)), |r| r.0.len() * 8, 40 << 20);
    }

    /// voice::renderNote, and readRawSample.
    pub fn sing(&mut self, path: &str, request: &str) -> Result<Sung, String> {
        let request: Request = serde_json::from_str(request).map_err(|e| e.to_string())?;
        let recording = recent(&mut self.recordings, path).ok_or_else(|| format!("no {path}"))?;
        let (samples, rate) = (&recording.0, recording.1);
        let file_ms = 1000.0 * samples.len() as f64 / rate;
        let entry = oto(request.times);
        let cut = |from: f64, to: f64| {
            let at = |ms: f64| ((ms * 0.001 * rate).round().max(0.0) as usize).min(samples.len());
            let (from, to) = (at(from), if to <= 0.0 { samples.len() } else { at(to) });
            &samples[from..to.max(from)]
        };
        let Some(r) = request.render else {
            let x = cut(entry.offset_ms, entry.end_ms(request.end_limit_ms, file_ms));
            if x.is_empty() {
                return Err(format!("nothing at that place in {path}"));
            }
            return Ok(Sung { audio: x.iter().map(|v| *v as f32).collect(), rate, hz: utau::median_pitch(x, rate) });
        };
        let stretch = r.stretch.clamp(0.25, 4.0);
        let region = entry.region(r.preutter_ms, stretch, request.end_limit_ms, file_ms);
        let name = format!("{path}|{:.3}|{:.3}", region.from_ms, region.to_ms);
        let analysis = match recent(&mut self.analyses, &name) {
            Some(analysis) => analysis,
            None => {
                let x = cut(region.from_ms, region.to_ms);
                if (x.len() as f64) < (rate * 3.0 * 5.0 / 1000.0).trunc() {
                    return Err(format!("too short a stretch of {path}"));
                }
                let made = Rc::new(Recording::new(x, rate)?);
                keep(&mut self.analyses, name, made.clone(), Recording::bytes, 40 << 20);
                made
            }
        };
        let [gender, breath, brightness, modulation, normalize, snap, overshoot, scoop, vibrato_hz] = r.style;
        let note = Shape {
            midi: r.midi,
            from_midi: r.from_midi,
            glide_ms: r.portamento,
            vibrato: r.vibrato,
            vibrato_hz,
            overshoot,
            scoop,
            length_ms: r.note_length_ms,
            before_midi: r.before,
            after_midi: r.after,
            handover_ms: None,
        };
        let audio = utau::sing(
            &analysis,
            &utau::Request {
                stretch,
                consonant_ms: region.consonant_ms,
                length_ms: r.length_ms,
                preutter_ms: r.preutter_ms,
                anchor_ms: r.anchor_ms,
                fade_in_ms: r.fade_in_ms,
                fade_out_ms: r.fade_out_ms,
                gain: r.gain,
                line: Line::new(note, r.next),
                pitch_cents: &r.cents,
                snap,
                gender,
                breath,
                brightness,
                modulation,
                normalize,
            },
        )?;
        Ok(Sung { audio, rate, hz: 0.0 })
    }
}

// ---------------------------------------------------------------------------
// The sounds a singer plays, by the ids its triggers name

struct Lent {
    head: SnippetHead,
    sung: Rc<Sung>,
}

impl Lent {
    fn new(sung: Rc<Sung>) -> Box<Lent> {
        let head = SnippetHead {
            ready: AtomicBool::new(true),
            playing: AtomicI32::new(0),
            audio: sung.audio.as_ptr(),
            frames: sung.audio.len() as i32,
            sample_rate: sung.rate,
            hz: sung.hz,
        };
        Box::new(Lent { head, sung })
    }

    fn sounding(&self) -> bool {
        self.head.playing.load(SeqCst) > 0
    }
}

struct Slot {
    key: String,
    /// The last pass that wanted it.
    pass: u64,
    ask: Rc<Ask>,
    lent: Option<Box<Lent>>,
}

/// What a worker is to make.
pub struct Ask {
    /// No other ask's, of any singer: an answer to one given up finds nobody.
    pub serial: u32,
    pub bank: String,
    pub path: String,
    pub request: String,
}

pub struct Snippets {
    slots: Vec<AtomicPtr<u8>>,
    table: Box<SnippetTable>,
    live: Box<AtomicPtr<SnippetHead>>,
    bank: String,
    ids: HashMap<String, i32>,
    held: HashMap<i32, Slot>,
    /// Nobody's any more, but maybe still sounding.
    gone: Vec<Box<Lent>>,
    next: i32,
    pass: u64,
    preview: Option<Rc<Ask>>,
    preview_lent: Option<Box<Lent>>,
}

/// The preview's place among the ids, which start at 0.
const PREVIEW: i32 = -1;

impl Default for Snippets {
    fn default() -> Snippets {
        let slots: Vec<AtomicPtr<u8>> = (0..MAX_SNIPPETS).map(|_| AtomicPtr::new(ptr::null_mut())).collect();
        let live = Box::new(AtomicPtr::new(ptr::null_mut()));
        let table = Box::new(SnippetTable { slots: slots.as_ptr(), count: slots.len(), head_offset: 0, live: &*live });
        Snippets {
            slots,
            table,
            live,
            bank: String::new(),
            ids: HashMap::new(),
            held: HashMap::new(),
            gone: Vec::new(),
            next: 0,
            pass: 0,
            preview: None,
            preview_lent: None,
        }
    }
}

impl Snippets {
    pub fn table(&self) -> *const SnippetTable {
        &*self.table
    }

    /// Before the notes are gone through; `bank` names it and which reading
    /// of it.
    fn begin(&mut self, name: &str, version: &str, bank: &Bank, making: &Making) {
        self.pass += 1;
        let version = format!("{name}|{version}");
        if self.bank == version {
            return;
        }
        for id in self.held.keys().copied().collect::<Vec<_>>() {
            self.let_go(id);
        }
        self.live.store(ptr::null_mut(), SeqCst);
        self.gone.extend(self.preview_lent.take());
        self.bank = version;
        self.preview = bank.core.preview().map(|entry| {
            let e = &bank.core.entries()[entry];
            let request = Request { times: times(&e.times), end_limit_ms: e.end_limit_ms, render: None };
            Rc::new(Ask { serial: making.serial(), bank: name.into(), path: bank.path(entry), request: serde_json::to_string(&request).unwrap_or_default() })
        });
    }

    /// The id of the sound for `render`: the one it has, or a new one to be
    /// made -- unless it was already, for a song like this one (`made`).
    fn id_for(&mut self, name: &str, bank: &Bank, entry: usize, render: Render, of: &Making) -> Option<i32> {
        let path = bank.path(entry);
        let key = render.key(&path, &bank.core.entries()[entry].alias);
        if let Some(id) = self.ids.get(&key) {
            self.held.get_mut(id)?.pass = self.pass;
            return Some(*id);
        }
        let id = (0..MAX_SNIPPETS).map(|i| (self.next + i) % MAX_SNIPPETS).find(|id| !self.held.contains_key(id))?;
        self.next = (id + 1) % MAX_SNIPPETS;
        let request = Request { times: render.times, end_limit_ms: bank.core.entries()[entry].end_limit_ms, render: Some(render) };
        let ask = Ask { serial: of.serial(), bank: name.into(), path, request: serde_json::to_string(&request).unwrap_or_default() };
        let made = of.made.get(&(self.bank.clone(), key.clone())).cloned();
        self.held.insert(id, Slot { key: key.clone(), pass: self.pass, ask: Rc::new(ask), lent: None });
        self.ids.insert(key, id);
        if let Some(sung) = made {
            self.publish(id, sung);
        }
        Some(id)
    }

    fn publish(&mut self, id: i32, sung: Rc<Sung>) {
        let mut lent = Lent::new(sung);
        let head: *mut SnippetHead = &mut lent.head;
        if id == PREVIEW {
            self.live.store(head, SeqCst);
            self.gone.extend(self.preview_lent.replace(lent));
        } else if let Some(slot) = self.held.get_mut(&id) {
            self.slots[id as usize].store(head.cast(), SeqCst);
            self.gone.extend(slot.lent.replace(lent));
        }
    }

    fn let_go(&mut self, id: i32) {
        self.slots[id as usize].store(ptr::null_mut(), SeqCst);
        if let Some(slot) = self.held.remove(&id) {
            self.ids.remove(&slot.key);
            self.gone.extend(slot.lent);
        }
    }

    /// After them: what no note wants goes, but for the sounds of late, which
    /// an undo brings back.
    fn end(&mut self) {
        let mut unwanted: Vec<(u64, i32, usize)> = Vec::new();
        for (id, slot) in &self.held {
            // The arrangement before this one plays on for a block.
            if slot.pass < self.pass {
                unwanted.push((slot.pass, *id, slot.lent.as_ref().map_or(usize::MAX, |l| l.sung.audio.len())));
            }
        }
        unwanted.sort_unstable_by(|a, b| b.cmp(a));
        let mut room = KEPT_SAMPLES;
        for (_, id, size) in unwanted {
            if size <= room {
                room -= size;
            } else {
                self.let_go(id);
            }
        }
        self.gone.retain(|l| l.sounding());
    }

    /// What is still to be made, in the order of the song.
    pub fn asks(&self) -> Vec<Rc<Ask>> {
        let mut asks: Vec<Rc<Ask>> = self.held.values().filter(|s| s.lent.is_none()).map(|s| s.ask.clone()).collect();
        asks.extend(self.preview.iter().filter(|_| self.preview_lent.is_none()).cloned());
        asks.sort_unstable_by_key(|a| a.serial);
        asks
    }

    /// Whether `serial` was one of these.
    pub fn give(&mut self, serial: u32, sung: &Rc<Sung>) -> bool {
        let id = if self.preview.as_ref().is_some_and(|a| a.serial == serial) {
            PREVIEW
        } else {
            let Some(id) = self.held.iter().find(|(_, s)| s.ask.serial == serial).map(|(id, _)| *id) else { return false };
            id
        };
        self.publish(id, sung.clone());
        true
    }

    /// What is made, for another player of the same song.
    pub fn made(&self) -> impl Iterator<Item = ((String, String), Rc<Sung>)> + '_ {
        self.held.values().filter_map(|s| Some(((self.bank.clone(), s.key.clone()), s.lent.as_ref()?.sung.clone())))
    }
}

/// What the singers of a song share.
pub struct Making<'a> {
    /// The last ask's number.
    pub asked: &'a Cell<u32>,
    pub made: &'a HashMap<(String, String), Rc<Sung>>,
}

impl Making<'_> {
    fn serial(&self) -> u32 {
        self.asked.set(self.asked.get().wrapping_add(1));
        self.asked.get()
    }
}

// ---------------------------------------------------------------------------
// The notes

/// One generator's singer, for a pass over its clips.
pub struct Voice<'a> {
    name: &'a str,
    bank: Rc<Bank>,
    style: Style,
    /// Of the notes with no voice colour of their own (Generator::getVoiceColour).
    color: &'a str,
    snippets: &'a mut Snippets,
    making: Making<'a>,
}

pub struct Placed<'a> {
    pub start: f64,
    pub length: f64,
    pub pitch: i32,
    pub velocity: i32,
    pub lyric: &'a str,
    /// Note::getSingColour: None as the generator is set.
    pub color: Option<&'a str>,
    pub sing: Sing,
}

/// model::singing::Link
#[derive(Clone, Default)]
pub struct Link {
    /// Under the top of its chord.
    pub chord: bool,
    pub previous: Option<usize>,
    pub next: Option<usize>,
    pub before: Option<usize>,
    pub after: Option<usize>,
}

pub fn links_of(notes: &[Placed]) -> Vec<Link> {
    let mut links = vec![Link::default(); notes.len()];
    let mut last: Option<usize> = None;
    for i in 0..notes.len() {
        // A chord's top is on the line; the rest is sung on its own.
        if notes.get(i + 1).is_some_and(|n| n.start == notes[i].start) {
            links[i].chord = true;
            continue;
        }
        if let Some(l) = last {
            links[i].before = last;
            links[l].after = Some(i);
            if notes[l].start < notes[i].start && notes[l].start + notes[l].length >= notes[i].start - JOIN_BEATS {
                links[i].previous = last;
                links[l].next = Some(i);
            }
        }
        last = Some(i);
    }
    links
}

/// model::singing::placePhones
fn phones_of(bank: &Voicebank, sung: Vec<SungNote>, links: &[Link]) -> Vec<NotePhones> {
    let mut out = vec![NotePhones::default(); sung.len()];
    let (mut line, mut at) = (Vec::new(), Vec::new());
    for (i, (note, link)) in sung.into_iter().zip(links).enumerate() {
        let note = SungNote { follows_on: link.previous.is_some(), ..note };
        if link.chord {
            out[i] = phones_for(Some(bank), &[note]).into_iter().next().unwrap_or_default();
        } else {
            line.push(note);
            at.push(i);
        }
    }
    for (i, phones) in at.into_iter().zip(phones_for(Some(bank), &line)) {
        out[i] = phones;
    }
    out
}

fn or_default(lyric: &str) -> &str {
    let lyric = lyric.trim();
    if lyric.is_empty() { DEFAULT_LYRIC } else { lyric }
}

impl<'a> Voice<'a> {
    pub fn new(name: &'a str, version: &str, bank: Rc<Bank>, style: Style, color: &'a str, snippets: &'a mut Snippets, making: Making<'a>) -> Voice<'a> {
        snippets.begin(name, version, &bank, &making);
        Voice { name, bank, style, color, snippets, making }
    }

    fn tone(&self, note: &Placed) -> Tone {
        Tone { midi: note.pitch, color: self.bank.core.color_named(note.color.unwrap_or(self.color)) }
    }

    pub fn end(self) {
        self.snippets.end();
    }

    pub fn triggers(&mut self, pattern: &Pattern, place: &Placement, tempo: &Tempo) -> Vec<(f64, Vec<u8>)> {
        let mut notes: Vec<_> = pattern.notes.iter().collect();
        notes.sort_by(|a, b| a.start.total_cmp(&b.start).then(a.pitch.cmp(&b.pitch)));
        let seconds = |beat: f64| tempo.to_seconds(place.start + beat);
        let clip_start = seconds(0.0);
        let mut out = Vec::new();
        for (_, offset) in repeats(place) {
            let placed: Vec<Placed> = notes
                .iter()
                .map(|n| (offset + n.start, n))
                .filter(|(start, _)| *start < place.length - EPSILON)
                .map(|(start, n)| Placed {
                    start,
                    length: n.length.min(place.length - start),
                    pitch: (n.pitch + place.transpose).clamp(0, 127),
                    velocity: n.velocity,
                    lyric: &n.lyric,
                    color: n.color.as_deref(),
                    sing: n.sing,
                })
                .collect();
            let links = links_of(&placed);
            let phones = self.bank.sings_phones().then(|| {
                let sung = placed.iter().map(|n| {
                    let start_ms = seconds(n.start) * 1000.0;
                    SungNote { lyric: n.lyric, start_ms, length_ms: seconds(n.start + n.length) * 1000.0 - start_ms, follows_on: false, tone: self.tone(n) }
                });
                phones_of(&self.bank.core, sung.collect(), &links)
            });
            for i in 0..placed.len() {
                let start = seconds(placed[i].start);
                let drawn = |sec: f64| f64::from(value_on(&pattern.pitch, tempo.to_beats(start + sec) - place.start - offset));
                let drawn: Option<&dyn Fn(f64) -> f64> = if pattern.pitch.is_empty() { None } else { Some(&drawn) };
                for (id, at) in self.note(&placed, &links[i], i, phones.as_ref().map(|p| &p[i]), &seconds, drawn) {
                    // A lead-in from before the clip starts with it, that far in.
                    let sound = start + at;
                    let (beat, skip) = if sound < clip_start { (0.0, clip_start - sound) } else { (tempo.to_beats(sound) - place.start, 0.0) };
                    let mut data = TRIGGER_HEADER.to_vec();
                    data.extend(bits21(id));
                    data.extend(bits21(((skip * 10000.0).round() as i32).clamp(0, (1 << 21) - 1)));
                    out.push((beat.max(0.0), data));
                }
            }
        }
        out.sort_by(|a, b| a.0.total_cmp(&b.0));
        out
    }

    /// UtauSinger::prepareAfresh: the sounds of note `i`, and when each
    /// starts from its start in seconds.
    fn note(&mut self, notes: &[Placed], link: &Link, i: usize, phones: Option<&NotePhones>, seconds: &dyn Fn(f64) -> f64, drawn: Option<&dyn Fn(f64) -> f64>) -> Vec<(i32, f64)> {
        let n = &notes[i];
        let bank = self.bank.clone();
        let entries = bank.core.entries();
        let start = seconds(n.start);
        let length_ms = (seconds(n.start + n.length) - start) * 1000.0;
        let previous = link.previous.map(|p| &notes[p]);
        // (the note straight after, and its start from this one's, in ms)
        let next = link.next.map(|p| (&notes[p], (seconds(notes[p].start) - start) * 1000.0));

        let parts: Vec<(usize, Oto, Part)> = match phones {
            Some(phones) => {
                let (next_tone, next_timing) = next.map_or((60.into(), Timing::default()), |(n, _)| (self.tone(n), n.sing.timing));
                let note = PhonesNote { phones, tone: self.tone(n), length_ms, timing: n.sing.timing, next_tone, next_timing };
                layout::lay_out_phones(&bank.core, &note).into_iter().map(|s| (s.entry as usize, s.times, s.part)).collect()
            }
            None => {
                let note = layout::Note {
                    lyric: or_default(n.lyric),
                    tone: self.tone(n),
                    length_ms,
                    timing: n.sing.timing,
                    previous: previous.map(|p| Previous { lyric: or_default(p.lyric), length_ms: (seconds(p.start + p.length) - seconds(p.start)) * 1000.0 }),
                    next: next.map(|(n, start_ms)| Next { lyric: or_default(n.lyric), tone: self.tone(n), start_ms, timing: n.sing.timing }),
                };
                layout::lay_out(&bank.core, &note).into_iter().map(|(entry, part)| (entry, entries[entry].times, part)).collect()
            }
        };

        // Through Hz and back, as the app's request goes: the last bit is
        // then the app's too.
        let pitch = |midi: i32| midi_for_hz(hz_for_midi(f64::from(midi)));
        let s = self.style;
        let window_end = (length_ms / 1000.0).max(next.map_or(0.0, |n| n.1 / 1000.0)) + PITCH_AHEAD;
        let mut out = Vec::new();
        for (entry, mut from, part) in parts {
            from.preutter_ms = part.asked_preutter_ms / part.stretch;
            let sound_ms = (part.preutter_ms + part.end_ms - part.anchor_ms).max(10.0);
            let mut cents = Vec::new();
            if let Some(drawn) = drawn {
                let steps = (sound_ms / PITCH_STEP_MS).ceil() as usize + 1;
                cents.extend((0..steps).map(|k| {
                    let sec = (k as f64 * PITCH_STEP_MS - part.preutter_ms) / 1000.0 + part.anchor_ms / 1000.0;
                    if sec >= -PITCH_BEHIND && sec <= window_end { (drawn(sec) * 100.0) as f32 } else { 0.0 }
                }));
                // A note with nothing drawn near keeps its sound.
                if cents.iter().all(|c: &f32| c.round() == 0.0) {
                    cents.clear();
                }
            }
            let render = Render {
                times: times(&from),
                stretch: part.stretch,
                preutter_ms: part.preutter_ms,
                anchor_ms: part.anchor_ms,
                length_ms: sound_ms,
                fade_in_ms: part.fade_in_ms,
                fade_out_ms: part.fade_out_ms.min(sound_ms),
                midi: pitch(n.pitch),
                from_midi: previous.map(|p| pitch(p.pitch)),
                gain: f64::from(n.velocity as f32 / 100.0),
                style: [s.gender, s.breath, s.brightness, s.modulation, s.normalize, s.snap, s.overshoot, s.scoop, s.vibrato_rate],
                vibrato: s.vibrato_of(n.sing),
                portamento: s.glide(n.sing),
                note_length_ms: length_ms,
                before: link.before.map(|b| f64::from(notes[b].pitch)),
                after: link.after.map(|a| f64::from(notes[a].pitch)),
                next: next.map(|(next, start_ms)| (pitch(next.pitch), start_ms, s.glide(next.sing))),
                cents,
            };
            if let Some(id) = self.snippets.id_for(self.name, &bank, entry, render, &self.making) {
                out.push((id, (part.anchor_ms - part.preutter_ms) / 1000.0));
            }
        }
        out
    }
}
