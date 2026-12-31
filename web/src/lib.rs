//! The web version of Carve DAW. The page (www/) reads a `.carve` into this,
//! which keeps the song as the app does (tree.rs), turns it into the song
//! carve-core plays (convert.rs, clips.rs) and plays it with the engine the
//! app plays it with. The same `App` runs natively in the tests; the C
//! interface at the end (`wa_*`) is what the page and its AudioWorklet call.
//! docs: web/README.md.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

pub mod breaks;
pub mod clipboard;
pub mod clips;
pub mod convert;
pub mod document;
pub mod files;
pub mod line;
pub mod live;
pub mod sfz;
pub mod singer;
pub mod load;
pub mod rows;
pub mod tables;
pub mod tempo;
pub mod tree;
pub mod ust;
pub mod ustx;
pub mod video;
pub mod view;

use std::cell::RefCell;
use std::rc::Rc;

use carve_core::player::{self, Player, Session, TempoMap};
use carve_core::render;
use document::Document;
use files::Files;
use live::LiveTable;
use singer::{Ask, Singing, Sung};
use tree::Tree;

/// The most frames one `process` makes. A worklet asks for 128.
pub const MAX_BLOCK: usize = 512;

/// Seconds an export goes on after the song, for what still sounds.
const EXPORT_TAIL: f64 = 1.0;

pub struct App {
    // Before `live`, which they read through the host: dropped first.
    session: Session,
    player: Player,
    live: Box<LiveTable>,
    rate: f64,
    song: Option<Open>,
}

struct Open {
    tree: Tree,
    map: TempoMap,
}

impl App {
    pub fn new(rate: f64) -> App {
        let live = Box::new(LiveTable::default());
        let (controller, player) = player::new(MAX_BLOCK);
        let session = Session::with_host(controller, rate, MAX_BLOCK, Some(live.host()));
        App { session, player, live, rate, song: None }
    }

    /// The files songs are played with. One given while a song is open is
    /// heard from the next `update`.
    pub fn files(&self) -> &Files {
        &self.live.files
    }

    /// Opens a `.carve`: stopped, at the start. The song that was open stays
    /// when this one cannot be.
    pub fn open(&mut self, xml: &str) -> Result<(), String> {
        let tree = load::song_from_xml(xml)?;
        self.live.clear();
        self.session.start_over();
        self.load(tree)?;
        self.stop()?;
        self.session.controller().seek(0)
    }

    /// The open song as it is after an edit: what plays goes on, on the
    /// instruments it is playing on.
    pub fn update(&mut self, xml: &str) -> Result<(), String> {
        let beat = self.rendered_beat();
        let tree = load::song_from_xml(xml)?;
        // The plans a voice may still be singing cannot be told from the old
        // ones: all go, and the instruments with them. A cut, but a rare one.
        if self.live.running_out() {
            self.live.clear();
            self.session.start_over();
            self.load(tree)?;
            return self.seek(beat);
        }
        self.load(tree)?;
        // The engine keeps the sample it is at. Another tempo puts another
        // beat there; the song goes on from the beat.
        if (self.rendered_beat() - beat).abs() > 1.0e-3 { self.seek(beat) } else { Ok(()) }
    }

    fn rendered_beat(&mut self) -> f64 {
        let at = self.session.controller().status().position();
        self.song.as_ref().map_or(0.0, |s| s.map.sample_to_beat(at))
    }

    /// A key on a row's instrument, down (how hard, 0 to 1) or up (None).
    pub fn key(&mut self, id: &str, note: u8, velocity: Option<f32>) -> Result<(), String> {
        self.session.live(id, note, velocity).map(|_| ())
    }

    fn load(&mut self, tree: Tree) -> Result<(), String> {
        let mut converted = convert::convert(&tree, self.rate, &self.live)?;
        files::host_clips(&mut converted.song, self.rate, &self.live.files);
        let map = TempoMap::new(&converted.song, self.rate);
        self.session.load(&converted.song)?;
        self.song = Some(Open { tree, map });
        Ok(())
    }

    /// The sounds the song's UTAU singers are short of. A note without its
    /// own is silent: an export waits for all of them.
    pub fn asks(&self) -> Vec<Rc<Ask>> {
        self.live.asks()
    }
    pub fn give_sung(&self, serial: u32, sung: Sung) {
        self.live.give_sung(serial, sung);
    }

    pub fn play(&mut self) -> Result<(), String> {
        self.live.playing.set(true);
        self.session.controller().play()
    }

    pub fn stop(&mut self) -> Result<(), String> {
        self.live.playing.set(false);
        self.session.controller().stop()
    }

    pub fn seek(&mut self, beat: f64) -> Result<(), String> {
        let Some(song) = &self.song else { return Ok(()) };
        let at = song.map.beat_to_sample(beat.max(0.0));
        self.session.controller().seek(at)
    }

    /// Repeats from one beat to another; an empty range plays on through.
    pub fn set_loop(&mut self, from: f64, to: f64) -> Result<(), String> {
        let Some(song) = &self.song else { return Ok(()) };
        let range = (song.map.beat_to_sample(from.max(0.0)), song.map.beat_to_sample(to.max(0.0)));
        self.session.controller().set_loop((range.1 > range.0).then_some(range))
    }

    pub fn process(&mut self, left: &mut [f32], right: &mut [f32]) {
        self.player.process(left, right);
        self.session.controller().collect_garbage();
    }

    /// The beat being heard.
    pub fn position(&mut self) -> f64 {
        let at = self.session.controller().status().audible();
        self.song.as_ref().map_or(0.0, |s| s.map.sample_to_beat(at))
    }

    pub fn is_playing(&mut self) -> bool {
        self.session.controller().status().is_playing()
    }

    /// The highest level since the last look, left and right: of a track by
    /// its generator's id, or "master".
    pub fn peaks(&self, id: &str) -> (f32, f32) {
        self.session.take_peaks(id).unwrap_or_default()
    }

    /// The song as the app exports it, interleaved: rendered apart from what
    /// is playing.
    pub fn export(&self, rate: f64) -> Result<Vec<f32>, String> {
        let song = self.song.as_ref().ok_or("no song is open")?;
        // Its own live side: a render must not hear a knob turned meanwhile.
        let live = Box::new(self.live.rendered_beside());
        let mut converted = convert::convert(&song.tree, rate, &live)?;
        // To a second past the last placement, as the app does. carve-core
        // counts from the last event: ask for more, and cut.
        let tempo = tempo::Tempo::of(&song.tree);
        let end = tempo.to_seconds(view::length(&song.tree, &tempo));
        let clips = converted.song.tracks.iter().filter(|t| !t.mute).flat_map(|t| &t.clips);
        let last = clips.flat_map(|c| c.midi.iter().map(|(beat, _)| tempo.to_seconds(c.start + beat))).fold(0.0, f64::max);
        files::host_clips(&mut converted.song, rate, &live.files);
        converted.song.tail = (end - last).max(0.0) + EXPORT_TAIL + 0.1;
        let host = live.host();
        let mut out = render::render_hosted(&converted.song, Some(&host))?;
        let frames = ((end + EXPORT_TAIL) * rate).round() as usize;
        out.left.truncate(frames);
        out.right.truncate(frames);
        Ok(out.left.iter().zip(&out.right).flat_map(|(l, r)| [*l, *r]).collect())
    }
}

/// A song as the page draws it (view.rs).
pub fn describe(tree: &Tree) -> Result<String, String> {
    // Converted for what it cannot play, not to be played: any rate does.
    let converted = convert::convert(tree, 48000.0, &LiveTable::default())?;
    Ok(view::view(tree, &converted.problems).to_string())
}

/// A `.carve` as the song handed to carve-core, for comparing with the app's
/// (carve-render's CARVE_DUMP_SONG).
pub fn core_song_json(xml: &str, rate: f64, files: &Rc<Files>) -> Result<String, String> {
    let tree = load::song_from_xml(xml)?;
    let converted = convert::convert(&tree, rate, &LiveTable::to_render(files))?;
    serde_json::to_string(&converted.song).map_err(|e| e.to_string())
}

// ---------------------------------------------------------------------------
// The C interface. Strings are UTF-8, pointer and length; text and audio
// handed back stay where they are until the next call that hands some back.

#[derive(Default)]
struct Out {
    error: String,
    text: String,
    audio: Vec<f32>,
    rate: f64,
    hz: f64,
}

thread_local! {
    static SINGING: RefCell<Singing> = RefCell::default();
    static DOCUMENT: RefCell<Option<Document>> = const { RefCell::new(None) };
    static OUT: RefCell<Out> = RefCell::default();
    static BLOCK: RefCell<[[f32; MAX_BLOCK]; 2]> = const { RefCell::new([[0.0; MAX_BLOCK]; 2]) };
}

/// 1, or 0 with the reason for wa_error.
fn done(result: Result<(), String>) -> i32 {
    match result {
        Ok(()) => 1,
        Err(e) => {
            OUT.with_borrow_mut(|o| o.error = e);
            0
        }
    }
}

fn app<'a>(app: *mut App) -> &'a mut App {
    // SAFETY: from wa_new, not dropped, and one call at a time: a wasm
    // instance has one thread.
    unsafe { &mut *app }
}

fn text<'a>(ptr: *const u8, len: usize) -> &'a str {
    // SAFETY: the page wrote `len` bytes there (wa_alloc).
    std::str::from_utf8(unsafe { std::slice::from_raw_parts(ptr, len) }).unwrap_or_default()
}

fn give(text: String) -> *const u8 {
    OUT.with_borrow_mut(|o| {
        o.text = text;
        o.text.as_ptr()
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn wa_alloc(len: usize) -> *mut u8 {
    Box::into_raw(vec![0u8; len].into_boxed_slice()).cast()
}

#[unsafe(no_mangle)]
pub extern "C" fn wa_dealloc(ptr: *mut u8, len: usize) {
    // SAFETY: from wa_alloc with this length.
    drop(unsafe { Box::from_raw(std::ptr::slice_from_raw_parts_mut(ptr, len)) });
}

#[unsafe(no_mangle)]
pub extern "C" fn wa_error() -> *const u8 {
    OUT.with_borrow(|o| o.error.as_ptr())
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_error_len() -> usize {
    OUT.with_borrow(|o| o.error.len())
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_text_len() -> usize {
    OUT.with_borrow(|o| o.text.len())
}

#[unsafe(no_mangle)]
pub extern "C" fn wa_new(rate: f64) -> *mut App {
    Box::into_raw(Box::new(App::new(rate)))
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_drop(app: *mut App) {
    // SAFETY: from wa_new, once.
    drop(unsafe { Box::from_raw(app) });
}

#[unsafe(no_mangle)]
pub extern "C" fn wa_open(a: *mut App, xml: *const u8, len: usize) -> i32 {
    done(app(a).open(text(xml, len)))
}
/// Whether the next open or update plays through the mastering chain.
#[unsafe(no_mangle)]
pub extern "C" fn wa_mastering(a: *mut App, on: i32) {
    app(a).live.unmastered.set(on == 0);
}
/// Whether, from the next open or update, a UTAU row without its voicebank is
/// sung by a Modelled Voice.
#[unsafe(no_mangle)]
pub extern "C" fn wa_stand_in(a: *mut App, on: i32) {
    app(a).live.stand_in.set(on != 0);
}
/// The song as edited, playing on.
#[unsafe(no_mangle)]
pub extern "C" fn wa_update(a: *mut App, xml: *const u8, len: usize) -> i32 {
    done(app(a).update(text(xml, len)))
}
/// A key on a row's instrument: down at `velocity` (0 to 1), or up below 0.
#[unsafe(no_mangle)]
pub extern "C" fn wa_key(a: *mut App, id: *const u8, len: usize, note: u32, velocity: f32) -> i32 {
    done(app(a).key(text(id, len), note.min(127) as u8, (velocity >= 0.0).then_some(velocity)))
}

// The song being edited: one an instance, the page's.

fn document<T>(use_it: impl FnOnce(&mut Document) -> Result<T, String>) -> Result<T, String> {
    DOCUMENT.with_borrow_mut(|d| use_it(d.as_mut().ok_or("no song is open")?))
}

#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_open(xml: *const u8, len: usize) -> i32 {
    done(Document::open(text(xml, len)).and_then(|d| {
        // One that cannot be drawn is not opened either.
        describe(d.tree())?;
        DOCUMENT.set(Some(d));
        Ok(())
    }))
}
/// See document.rs.
#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_edit(ops: *const u8, ops_len: usize, step: *const u8, step_len: usize) -> i32 {
    done(document(|d| d.edit(text(ops, ops_len), text(step, step_len))))
}
/// 0: the gesture is over. 1: it is given up. 2: undo. 3: redo. 4: it is saved.
#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_do(what: i32) -> i32 {
    done(document(|d| {
        match what {
            0 => d.end(),
            1 => d.cancel(),
            2 => drop(d.undo()),
            3 => drop(d.redo()),
            _ => d.mark_saved(),
        }
        Ok(())
    }))
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_status() -> i32 {
    document(|d| Ok(d.status())).unwrap_or(0)
}
/// The pitch a singer's pattern is sung at, `count` beats from `from`,
/// `step` apart, as JSON: { own, sung, chords } (line.rs). Null for a pattern
/// there is not.
#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_line(generator: *const u8, generator_len: usize, pattern: *const u8, pattern_len: usize, from: f64, step: f64, count: usize) -> *const u8 {
    let line = document(|d| {
        let song = d.tree();
        let g = song.list("GENERATORS", "GENERATOR").find(|g| g.text("id") == text(generator, generator_len)).ok_or("no such row")?;
        let p = g.list("PATTERNS", "PATTERN").find(|p| p.text("id") == text(pattern, pattern_len)).ok_or("no such pattern")?;
        let own = line::Own::of(g).ok_or("no singer")?;
        Ok(line::Sung::new(&clips::Pattern::of(p), &own, tempo::song_bpm(song)).view(from, step, count))
    });
    line.map_or(std::ptr::null(), |l| give(l.to_string()))
}

/// Every part's notes over the song, and the pitch each of `sources`, a line
/// each, is sung at (video.rs); with `mouths`, what the singers' do.
#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_parts(sources: *const u8, len: usize, mouths: i32) -> *const u8 {
    document(|d| Ok(video::parts(d.tree(), &text(sources, len).lines().collect::<Vec<_>>(), mouths != 0))).map_or(std::ptr::null(), |p| give(p.to_string()))
}

/// A plugin's knobs that can be automated: [what a lane calls it, its
/// property, lowest, highest, default] each.
#[unsafe(no_mangle)]
pub extern "C" fn wa_params(kind: *const u8, len: usize) -> *const u8 {
    let params = tables::PluginType::of(text(kind, len)).into_iter().flat_map(tables::PluginType::params);
    give(serde_json::Value::from_iter(params.map(|p| serde_json::json!([p.id, p.property, p.min, p.max, p.default]))).to_string())
}

/// What to put on the clipboard (clipboard.rs), or null for nothing.
#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_copy(what: *const u8, len: usize) -> *const u8 {
    let copied = document(|d| clipboard::copy(d.tree(), serde_json::from_str(text(what, len)).map_err(|e| e.to_string())?));
    copied.map_or(std::ptr::null(), give)
}
/// The song to save packed with its files: `places` is a JSON object of where
/// each is put, by what the song calls it.
#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_packed(places: *const u8, len: usize) -> *const u8 {
    match document(|d| d.packed(text(places, len))) {
        Ok(xml) => give(xml),
        Err(e) => {
            done(Err(e));
            std::ptr::null()
        }
    }
}

// The files a song plays (files.rs).

fn bytes<'a>(ptr: *const u8, len: usize) -> &'a [u8] {
    // SAFETY: as in `text`.
    unsafe { std::slice::from_raw_parts(ptr, len) }
}

/// A WAV or AIFF read: how many channels it has (0: it is neither), one after
/// the other at wa_audio, wa_audio_len floats in all, at wa_audio_rate.
#[unsafe(no_mangle)]
pub extern "C" fn wa_sound_read(data: *const u8, len: usize) -> usize {
    let Some(sound) = files::decode(bytes(data, len)) else { return 0 };
    OUT.with_borrow_mut(|o| {
        o.audio = sound.channels.concat();
        o.rate = sound.rate;
    });
    sound.channels.len()
}
/// A sound for `key`: channels one after the other, floats (at any address).
#[unsafe(no_mangle)]
pub extern "C" fn wa_file_sound(a: *mut App, key: *const u8, key_len: usize, data: *const u8, len: usize, channels: usize, rate: f64) {
    let samples: Vec<f32> = bytes(data, len).chunks_exact(4).map(|b| f32::from_le_bytes([b[0], b[1], b[2], b[3]])).collect();
    let frames = samples.len() / channels.max(1);
    if frames > 0 {
        let channels = samples.chunks_exact(frames).map(<[f32]>::to_vec).collect();
        app(a).files().give_sound(text(key, key_len), carve_core::audio_clip::AudioFile { rate, channels });
    }
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_file_font(a: *mut App, key: *const u8, key_len: usize, data: *const u8, len: usize) -> i32 {
    done(app(a).files().give_font(text(key, key_len), bytes(data, len)))
}
/// The app's English dictionary (assets/voice/en-dict.txt), for every singer
/// from here on.
#[unsafe(no_mangle)]
pub extern "C" fn wa_dictionary(data: *const u8, len: usize) {
    carve_core::singing::english::set_dictionary(text(data, len).to_owned().leak());
}
/// A voicebank for `key`: its text, as JSON (singer.rs's BankText).
#[unsafe(no_mangle)]
pub extern "C" fn wa_file_bank(a: *mut App, key: *const u8, key_len: usize, bank: *const u8, len: usize) -> i32 {
    done(app(a).files().give_bank(text(key, key_len), text(bank, len)))
}
/// An SFZ for `key`: its text, as JSON, its samples given before it (files.rs).
#[unsafe(no_mangle)]
pub extern "C" fn wa_file_sfz(a: *mut App, key: *const u8, key_len: usize, texts: *const u8, len: usize) -> i32 {
    done(app(a).files().give_sfz(text(key, key_len), text(texts, len)))
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_file_drop(a: *mut App, key: *const u8, len: usize) {
    app(a).files().drop_file(text(key, len));
}
/// What such a text says, as JSON (sfz.rs's describe).
#[unsafe(no_mangle)]
pub extern "C" fn wa_sfz(texts: *const u8, len: usize) -> *const u8 {
    match sfz::describe(text(texts, len)) {
        Ok(about) => give(about.to_string()),
        Err(e) => {
            done(Err(e));
            std::ptr::null()
        }
    }
}
/// What a .ust, or with `project` a .ustx, is, as JSON: { parts: [{ name,
/// singer, notes, tempos, leftOut }], signatures }; null for text that is none.
#[unsafe(no_mangle)]
pub extern "C" fn wa_ust(data: *const u8, len: usize, project: i32) -> *const u8 {
    let text = text(data, len);
    let read = if project != 0 { ustx::parse(text) } else { ust::parse(text).map(|u| ustx::Project { parts: vec![(String::new(), u)], signatures: Vec::new() }) };
    let Some(read) = read else { return std::ptr::null() };
    let parts: Vec<_> = read.parts.iter().map(|(name, u)| serde_json::json!({ "name": name, "singer": u.singer, "notes": u.count(), "tempos": u.tempos, "leftOut": u.left_out })).collect();
    give(serde_json::json!({ "parts": parts, "signatures": read.signatures }).to_string())
}
/// What that says the bank is: "english", "" for one that sings here, or null
/// for none at all.
#[unsafe(no_mangle)]
pub extern "C" fn wa_bank_problem(bank: *const u8, len: usize) -> *const u8 {
    match singer::Bank::read(text(bank, len)) {
        Ok(bank) => give(if bank.is_english() { "english".into() } else { String::new() }),
        Err(e) => {
            done(Err(e));
            std::ptr::null()
        }
    }
}

// The UTAU singers' notes: what plays asks (wa_asks) and is given
// (wa_sung); in a worker of its own, an instance that only sings makes them.

/// [[serial, bank, recording, request]...], as JSON.
#[unsafe(no_mangle)]
pub extern "C" fn wa_asks(a: *mut App) -> *const u8 {
    let asks: Vec<_> = app(a).asks().iter().map(|a| serde_json::json!([a.serial, a.bank, a.path, a.request])).collect();
    give(serde_json::Value::from(asks).to_string())
}
/// Samples as floats (at any address).
#[unsafe(no_mangle)]
pub extern "C" fn wa_sung(a: *mut App, serial: u32, data: *const u8, len: usize, rate: f64, hz: f64) {
    let audio = bytes(data, len).chunks_exact(4).map(|b| f32::from_le_bytes([b[0], b[1], b[2], b[3]])).collect();
    app(a).give_sung(serial, Sung { audio, rate, hz });
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_sing_has(path: *const u8, len: usize) -> i32 {
    SINGING.with_borrow(|s| s.has(text(path, len))).into()
}
/// A recording, from its file's bytes.
#[unsafe(no_mangle)]
pub extern "C" fn wa_sing_give(path: *const u8, path_len: usize, data: *const u8, len: usize) -> i32 {
    let sound = files::decode(bytes(data, len)).filter(|s| !s.channels[0].is_empty()).ok_or("not a WAV this can read");
    done(sound.map_err(String::from).map(|sound| SINGING.with_borrow_mut(|s| s.give(text(path, path_len), &sound))))
}
/// The sound of a request, at wa_audio as wa_audio_len floats, with
/// wa_audio_rate and wa_audio_hz. 0 on failure.
#[unsafe(no_mangle)]
pub extern "C" fn wa_sing(path: *const u8, path_len: usize, request: *const u8, len: usize) -> i32 {
    done(SINGING.with_borrow_mut(|s| s.sing(text(path, path_len), text(request, len))).map(|sung| {
        OUT.with_borrow_mut(|o| (o.audio, o.rate, o.hz) = (sung.audio, sung.rate, sung.hz));
    }))
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_audio_hz() -> f64 {
    OUT.with_borrow(|o| o.hz)
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_files_forget(a: *mut App) {
    app(a).files().forget();
}

/// The song to draw, as JSON, or to save, as XML (wa_text_len long); null on
/// failure.
#[unsafe(no_mangle)]
pub extern "C" fn wa_doc_text(xml: i32) -> *const u8 {
    match document(|d| if xml != 0 { Ok(d.tree().to_xml()) } else { describe(d.tree()) }) {
        Ok(text) => give(text),
        Err(e) => {
            done(Err(e));
            std::ptr::null()
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn wa_play(a: *mut App) -> i32 {
    done(app(a).play())
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_stop(a: *mut App) -> i32 {
    done(app(a).stop())
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_seek(a: *mut App, beat: f64) -> i32 {
    done(app(a).seek(beat))
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_set_loop(a: *mut App, from: f64, to: f64) -> i32 {
    done(app(a).set_loop(from, to))
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_position(a: *mut App) -> f64 {
    app(a).position()
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_is_playing(a: *mut App) -> i32 {
    app(a).is_playing().into()
}
/// The louder side's peak since the last look.
#[unsafe(no_mangle)]
pub extern "C" fn wa_peak(a: *mut App, id: *const u8, len: usize) -> f32 {
    let (l, r) = app(a).peaks(text(id, len));
    l.max(r)
}

/// Renders up to MAX_BLOCK frames; they are at wa_block(0) and wa_block(1).
#[unsafe(no_mangle)]
pub extern "C" fn wa_process(a: *mut App, frames: usize) {
    BLOCK.with_borrow_mut(|[l, r]| {
        let n = frames.min(MAX_BLOCK);
        app(a).process(&mut l[..n], &mut r[..n]);
    });
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_block(side: usize) -> *const f32 {
    BLOCK.with_borrow(|b| b[side.min(1)].as_ptr())
}

/// The song rendered at `rate`, interleaved stereo: null on failure, else
/// wa_audio_len floats.
#[unsafe(no_mangle)]
pub extern "C" fn wa_export(a: *mut App, rate: f64) -> *const f32 {
    match app(a).export(rate) {
        Ok(audio) => OUT.with_borrow_mut(|o| {
            o.audio = audio;
            o.audio.as_ptr()
        }),
        Err(e) => {
            done(Err(e));
            std::ptr::null()
        }
    }
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_audio() -> *const f32 {
    OUT.with_borrow(|o| o.audio.as_ptr())
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_audio_rate() -> f64 {
    OUT.with_borrow(|o| o.rate)
}
#[unsafe(no_mangle)]
pub extern "C" fn wa_audio_len() -> usize {
    OUT.with_borrow(|o| o.audio.len())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A last clip with nothing at its end, and a song of nothing but a file.
    #[test]
    fn an_export_goes_on_to_a_second_past_the_last_placement() {
        let mut app = App::new(48000.0);
        app.files().give_sound("a", carve_core::audio_clip::AudioFile { rate: 48000.0, channels: vec![vec![0.5; 96000]] });
        let notes = r#"<GENERATOR id="g" type="piano"><PATTERNS><PATTERN id="p" lengthBeats="8"><NOTE start="0.25" length="0.25" pitch="60" velocity="100"/></PATTERN></PATTERNS></GENERATOR>"#;
        let clip = r#"<CLIP id="c" generatorId="g" patternId="p" start="0"/>"#;
        let audio = r#"<AUDIOCLIP id="x" generatorId="a" file="a" start="10" length="1.5"/>"#;
        for (clips, seconds) in [(clip.to_string(), 4.0), (audio.into(), 6.5), (format!("{clip}{audio}"), 6.5)] {
            app.open(&format!(r#"<SONG tempo="120"><GENERATORS>{notes}<GENERATOR id="a" type="audio"/></GENERATORS><PLAYLIST>{clips}</PLAYLIST></SONG>"#)).unwrap();
            assert_eq!(app.export(48000.0).unwrap().len(), ((seconds + 1.0) * 96000.0) as usize, "{clips}");
        }
    }

    /// Turning a singer's knob plans every note again, and there is room for only
    /// so many plans. None may go
    /// without one: it would lose its lyric.
    #[test]
    fn a_singers_knob_turned_for_long_leaves_room_for_its_plans() {
        let xml = |speed: f64| {
            let notes: String = (0..64).map(|i| format!(r#"<NOTE start="{}" length="0.25" pitch="{}" velocity="100" lyric="ら"/>"#, i as f64 * 0.25, 60 + i % 5)).collect();
            format!(
                r#"<SONG tempo="120" loopStart="0" loopEnd="16"><GENERATORS><GENERATOR id="v" type="vocal-model"><INSTRUMENT><PLUGIN type="carveVocalModel" speed="{speed}"/></INSTRUMENT>
                <PATTERNS><PATTERN id="p" lengthBeats="16">{notes}</PATTERN></PATTERNS></GENERATOR></GENERATORS><PLAYLIST><CLIP id="c" generatorId="v" patternId="p" start="0"/></PLAYLIST></SONG>"#
            )
        };
        let mut app = App::new(48000.0);
        app.open(&xml(0.5)).unwrap();
        app.set_loop(0.0, 16.0).unwrap();
        app.play().unwrap();
        let mut quietest = f32::MAX;
        for turn in 0..1500 {
            app.update(&xml(0.5 + f64::from(turn) * 0.001)).unwrap();
            let mut peak: f32 = 0.0;
            for _ in 0..if turn % 100 == 99 { 100 } else { 1 } {
                let (mut l, mut r) = ([0.0; 256], [0.0; 256]);
                app.process(&mut l, &mut r);
                peak = l.iter().fold(peak, |p, x| p.max(x.abs()));
            }
            if turn % 100 == 99 {
                quietest = quietest.min(peak);
            }
        }
        assert!(!app.live.running_out());
        assert!(app.is_playing() && quietest > 0.01, "at its quietest {quietest}");
    }
}
