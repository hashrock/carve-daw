//! The web version of Carve DAW. The page (www/) reads a `.carve` into this,
//! which keeps the song as the app does (tree.rs), turns it into the song
//! carve-core plays (convert.rs, clips.rs) and plays it with the engine the
//! app plays it with. The same `App` runs natively in the tests; the C
//! interface at the end (`wa_*`) is what the page and its AudioWorklet call.
//! docs: web/README.md.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

pub mod clips;
pub mod convert;
pub mod live;
pub mod load;
pub mod tables;
pub mod tempo;
pub mod tree;
pub mod view;

use std::cell::RefCell;

use carve_core::player::{self, Player, Session, TempoMap};
use carve_core::render;
use live::LiveTable;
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

    /// Opens a `.carve`: stopped, at the start. The song that was open stays
    /// when this one cannot be.
    pub fn open(&mut self, xml: &str) -> Result<(), String> {
        let tree = load::song_from_xml(xml)?;
        self.live.clear();
        self.session.start_over();
        self.load(tree)?;
        self.session.controller().stop()?;
        self.session.controller().seek(0)
    }

    fn load(&mut self, tree: Tree) -> Result<(), String> {
        let converted = convert::convert(&tree, self.rate, &self.live)?;
        let map = TempoMap::new(&converted.song, self.rate);
        self.session.load(&converted.song)?;
        self.song = Some(Open { tree, map });
        Ok(())
    }

    pub fn play(&mut self) -> Result<(), String> {
        self.session.controller().play()
    }

    pub fn stop(&mut self) -> Result<(), String> {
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
        let live = Box::new(LiveTable::default());
        let mut converted = convert::convert(&song.tree, rate, &live)?;
        // To a second past the last placement, as the app does. carve-core
        // counts from the last clip with something in it: ask for more, and
        // cut.
        let tempo = tempo::Tempo::of(&song.tree);
        let end = tempo.to_seconds(view::length(&song.tree, &tempo));
        let clips = converted.song.tracks.iter().filter(|t| !t.mute).flat_map(|t| &t.clips).filter(|c| !c.midi.is_empty());
        let last = clips.map(|c| tempo.to_seconds(c.start + c.length)).fold(0.0, f64::max);
        converted.song.tail = (end - last).max(0.0) + EXPORT_TAIL + 0.1;
        let host = live.host();
        let mut out = render::render_hosted(&converted.song, Some(&host))?;
        let frames = ((end + EXPORT_TAIL) * rate).round() as usize;
        out.left.truncate(frames);
        out.right.truncate(frames);
        Ok(out.left.iter().zip(&out.right).flat_map(|(l, r)| [*l, *r]).collect())
    }
}

/// A `.carve` as the page draws it (view.rs).
pub fn read(xml: &str) -> Result<String, String> {
    let tree = load::song_from_xml(xml)?;
    // Converted for what it cannot play, not to be played: any rate does.
    let converted = convert::convert(&tree, 48000.0, &LiveTable::default())?;
    Ok(view::view(&tree, &converted.problems).to_string())
}

/// A `.carve` as the song handed to carve-core, for comparing with the app's
/// (carve-render's CARVE_DUMP_SONG).
pub fn core_song_json(xml: &str, rate: f64) -> Result<String, String> {
    let tree = load::song_from_xml(xml)?;
    let converted = convert::convert(&tree, rate, &LiveTable::default())?;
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
}

thread_local! {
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
/// A song for the page to draw, as JSON (wa_text_len long); null when it
/// cannot be read. Nothing is opened: the page draws, its worklet plays.
#[unsafe(no_mangle)]
pub extern "C" fn wa_read(xml: *const u8, len: usize) -> *const u8 {
    match read(text(xml, len)) {
        Ok(view) => give(view),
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
pub extern "C" fn wa_audio_len() -> usize {
    OUT.with_borrow(|o| o.audio.len())
}
