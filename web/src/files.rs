//! The files a song plays that are not in it: sounds, SF2 fonts and SFZ
//! instruments, given by whoever looks at the page. Kept by what the song calls them (`key_of`), and
//! lent to carve-core as the app lends its own (src/sync/CoreRender.cpp's
//! lendAudio, lendFont, lendLoop, lendSfz). An audio track's clips are played here,
//! by carve-core's own clip player: it would read them from a disk.

use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::ffi::{CStr, c_char, c_void};
use std::ptr;
use std::rc::Rc;
use std::sync::Arc;

use carve_core::audio_clip::{AudioFile, ClipPlayer};
use carve_core::instruments::hosted::CarveLentAudio;
use carve_core::instruments::sfz::SourceView;
use carve_core::instruments::soundfont::font::{self, Font, FontView};
use carve_core::player::TempoMap;
use carve_core::song::Song;
use serde_json::{Value, json};

use crate::live::LiveTable;
use crate::sfz::Source;
use crate::singer::Bank;
use crate::tree::Tree;

/// Past this a file is no loop (BreakPlugin.cpp's loadAudio).
const LOOP_MAX_SECONDS: f64 = 600.0;

#[derive(Clone)]
enum Media {
    Sound(Arc<AudioFile>),
    Font(Rc<Font>),
    Bank(Rc<Bank>),
    Sfz(Rc<Source>),
}

#[derive(Default)]
pub struct Files {
    held: RefCell<HashMap<String, (u64, Media)>>,
    given: Cell<u64>,
}

/// What a node that names a file calls it: its path, or in a song packed with
/// its files (SongBundle.h) its place beside the song. Empty for none.
pub fn key_of(node: &Tree) -> &str {
    let path = node.text("file");
    if path.is_empty() { node.text("relPath") } else { path }
}

/// Without its folders, whichever system wrote them.
pub fn name_of(key: &str) -> &str {
    key.rsplit(['/', '\\']).next().unwrap_or_default()
}

impl Files {
    fn give(&self, key: &str, media: Media) {
        self.given.set(self.given.get() + 1);
        self.held.borrow_mut().insert(key.into(), (self.given.get(), media));
    }

    pub fn give_sound(&self, key: &str, sound: AudioFile) {
        self.give(key, Media::Sound(Arc::new(sound)));
    }

    pub fn give_font(&self, key: &str, bytes: &[u8]) -> Result<(), String> {
        let font = font::parse(bytes).filter(|f| !f.presets().is_empty()).ok_or("not an SF2 font this can read (an SF3 is not)")?;
        self.give(key, Media::Font(Rc::new(font)));
        Ok(())
    }

    /// A voicebank, from its text (singer.rs).
    pub fn give_bank(&self, key: &str, text: &str) -> Result<(), String> {
        self.give(key, Media::Bank(Rc::new(Bank::read(text)?)));
        Ok(())
    }

    /// An SFZ, from its text (sfz.rs's Texts). Its samples have been given as
    /// sounds, each under the instrument's key, a line's end and its path; they
    /// are the instrument's from here on.
    pub fn give_sfz(&self, key: &str, texts: &str) -> Result<(), String> {
        let of = |path: &str| format!("{key}\n{path}");
        let source = Source::read(texts, |path| self.sound(&of(path)));
        self.held.borrow_mut().retain(|k, _| k.strip_prefix(key).is_none_or(|rest| !rest.starts_with('\n')));
        self.give(key, Media::Sfz(Rc::new(source?)));
        Ok(())
    }

    /// One no longer played, for the room it takes.
    pub fn drop_file(&self, key: &str) {
        self.held.borrow_mut().remove(key);
    }

    /// For another song.
    pub fn forget(&self) {
        self.held.borrow_mut().clear();
    }

    pub fn has(&self, key: &str) -> bool {
        self.held.borrow().contains_key(key)
    }

    /// Another one each time a file is given: what the app tells a rewritten
    /// file by its time for. As text, which every patch reads.
    pub fn version(&self, key: &str) -> String {
        self.held.borrow().get(key).map_or(0, |h| h.0).to_string()
    }

    fn get(&self, key: &str) -> Option<Media> {
        self.held.borrow().get(key).map(|h| h.1.clone())
    }

    fn sound(&self, key: &str) -> Option<Arc<AudioFile>> {
        match self.get(key)? {
            Media::Sound(sound) => Some(sound),
            _ => None,
        }
    }

    pub fn bank(&self, key: &str) -> Option<Rc<Bank>> {
        match self.get(key)? {
            Media::Bank(bank) => Some(bank),
            _ => None,
        }
    }
}

// ---------------------------------------------------------------------------
// Lent to carve-core. A handle keeps what it lends alive, also when another
// file has taken its place meanwhile.

/// SAFETY: `context` is the LiveTable the host was made for, `path` carve-core's.
unsafe fn asked(context: *mut c_void, path: *const c_char) -> Option<Media> {
    let (live, path) = unsafe { (&*context.cast::<LiveTable>(), CStr::from_ptr(path)) };
    live.files.get(path.to_str().ok()?)
}

unsafe fn lend_sound(context: *mut c_void, path: *const c_char, out: *mut CarveLentAudio, longest: f64) -> *mut c_void {
    let Some(Media::Sound(sound)) = (unsafe { asked(context, path) }) else { return ptr::null_mut() };
    let (left, right) = (&sound.channels[0], sound.channels.get(1).unwrap_or(&sound.channels[0]));
    if left.len() as f64 > longest * sound.rate {
        return ptr::null_mut();
    }
    let lent = CarveLentAudio { left: left.as_ptr(), right: right.as_ptr(), audio: Arc::as_ptr(&sound).cast(), sample_rate: sound.rate, frames: left.len() as i32 };
    // SAFETY: carve-core's, for the length of the call.
    unsafe { out.write(lent) };
    Box::into_raw(Box::new(Media::Sound(sound))).cast()
}

pub unsafe extern "C" fn lend_audio(context: *mut c_void, path: *const c_char, out: *mut CarveLentAudio) -> *mut c_void {
    unsafe { lend_sound(context, path, out, f64::INFINITY) }
}

pub unsafe extern "C" fn lend_loop(context: *mut c_void, path: *const c_char, out: *mut CarveLentAudio) -> *mut c_void {
    unsafe { lend_sound(context, path, out, LOOP_MAX_SECONDS) }
}

pub unsafe extern "C" fn lend_font(context: *mut c_void, path: *const c_char, out: *mut FontView) -> *mut c_void {
    let Some(Media::Font(font)) = (unsafe { asked(context, path) }) else { return ptr::null_mut() };
    // SAFETY: as above.
    unsafe { out.write(font.view()) };
    Box::into_raw(Box::new(Media::Font(font))).cast()
}

pub unsafe extern "C" fn lend_sfz(context: *mut c_void, path: *const c_char, out: *mut SourceView) -> *mut c_void {
    let Some(Media::Sfz(source)) = (unsafe { asked(context, path) }) else { return ptr::null_mut() };
    // SAFETY: as above.
    unsafe { out.write(source.view()) };
    Box::into_raw(Box::new(Media::Sfz(source))).cast()
}

pub unsafe extern "C" fn release(handle: *mut c_void) {
    // SAFETY: from one of the above, once.
    drop(unsafe { Box::from_raw(handle.cast::<Media>()) });
}

// ---------------------------------------------------------------------------
// Audio tracks

/// Hands the tracks' audio clips to the host (`create`), which has the files.
pub fn host_clips(song: &mut Song, rate: f64, files: &Files) {
    let map = TempoMap::new(song, rate);
    for track in song.tracks.iter_mut().filter(|t| !t.audio_clips.is_empty()) {
        let clips: Vec<Value> = track
            .audio_clips
            .drain(..)
            // As bits: a number read back from JSON may be another in the last.
            .map(|c| json!([c.file, files.version(&c.file), map.beat_to_seconds(c.start).to_bits(), c.length.to_bits(), c.offset.to_bits()]))
            .collect();
        track.instrument = json!({ "type": "hosted", "clips": clips });
    }
}

struct Clips {
    live: *const LiveTable,
    clips: Vec<(Arc<AudioFile>, [f64; 3])>,
    players: Vec<ClipPlayer>,
    at: i64,
}

pub unsafe extern "C" fn create(context: *mut c_void, spec: *const c_char, _: *mut c_char, _: usize) -> *mut c_void {
    let live = context.cast::<LiveTable>().cast_const();
    // SAFETY: as in `asked`.
    let (files, spec) = unsafe { (&(*live).files, CStr::from_ptr(spec)) };
    let spec: Value = serde_json::from_slice(spec.to_bytes()).unwrap_or_default();
    let clips = spec["clips"].as_array().into_iter().flatten();
    let clips = clips.filter_map(|c| Some((files.sound(c[0].as_str()?)?, [2, 3, 4].map(|i| f64::from_bits(c[i].as_u64().unwrap_or(0)))))).collect();
    Box::into_raw(Box::new(Clips { live, clips, players: Vec::new(), at: 0 })).cast()
}

/// SAFETY (all below): `instance` is from `create`, used by one thread at a
/// time, and the LiveTable outlives it.
unsafe fn clips<'a>(instance: *mut c_void) -> &'a mut Clips {
    unsafe { &mut *instance.cast::<Clips>() }
}

pub unsafe extern "C" fn prepare(instance: *mut c_void, rate: f64, max_block: u32) {
    let c = unsafe { clips(instance) };
    let player = |(file, [start, length, offset]): &(Arc<AudioFile>, [f64; 3])| ClipPlayer::new(file.clone(), *start, start + length, *offset, rate, max_block as usize);
    c.players = c.clips.iter().map(player).collect();
}

pub unsafe extern "C" fn locate(instance: *mut c_void, sample: i64) {
    unsafe { clips(instance) }.at = sample;
}

pub unsafe extern "C" fn render(instance: *mut c_void, _: *const carve_core::instruments::hosted::CarveHostEvent, _: usize, left: *mut f32, right: *mut f32, frames: u32) {
    let c = unsafe { clips(instance) };
    let (left, right) = unsafe { (std::slice::from_raw_parts_mut(left, frames as usize), std::slice::from_raw_parts_mut(right, frames as usize)) };
    left.fill(0.0);
    right.fill(0.0);
    // Stopped, an instrument is still asked, for keys played by hand; it is
    // told where the song stands but not that it stands still.
    if unsafe { &*c.live }.playing.get() {
        for player in &mut c.players {
            player.add_into(c.at, left, right);
        }
    }
}

pub unsafe extern "C" fn destroy(instance: *mut c_void) {
    drop(unsafe { Box::from_raw(instance.cast::<Clips>()) });
}

pub unsafe extern "C" fn external(_: *mut c_void) -> i32 {
    0
}

// ---------------------------------------------------------------------------
// Sound files

/// A WAV or AIFF as JUCE reads one: integers left-justified into 32 bits,
/// times 1 / 0x7fffffff. None for anything else, which the browser may read.
pub fn decode(bytes: &[u8]) -> Option<AudioFile> {
    let (kind, form) = (bytes.get(..4)?, bytes.get(8..12)?);
    let little = kind == b"RIFF" && form == b"WAVE";
    if !little && !(kind == b"FORM" && (form == b"AIFF" || form == b"AIFC")) {
        return None;
    }
    let size_at = |p: usize| -> Option<usize> {
        let b: [u8; 4] = bytes.get(p..p + 4)?.try_into().ok()?;
        Some(if little { u32::from_le_bytes(b) } else { u32::from_be_bytes(b) } as usize)
    };
    // How its samples are written: how many channels, at what rate, bytes
    // each, floats, low byte first, 8 bits without a sign.
    let mut format: Option<(usize, f64, usize, bool, bool, bool)> = None;
    let mut data: Option<&[u8]> = None;
    let mut at = 12;
    while let Some(size) = size_at(at + 4) {
        let body = &bytes[at + 8..bytes.len().min(at + 8 + size)];
        match (bytes.get(at..at + 4)?, little) {
            (b"fmt ", true) if body.len() >= 16 => {
                let u16_at = |p: usize| u16::from_le_bytes([body[p], body[p + 1]]);
                let tag = if u16_at(0) == 0xfffe && body.len() >= 26 { u16_at(24) } else { u16_at(0) };
                let bits = u16_at(14);
                if !matches!((tag, bits), (1, 8 | 16 | 24 | 32) | (3, 32)) {
                    return None;
                }
                format = Some((u16_at(2).into(), f64::from(u32::from_le_bytes(body[4..8].try_into().ok()?)), usize::from(bits / 8), tag == 3, true, bits == 8));
            }
            (b"COMM", false) if body.len() >= 18 => {
                let bits = u16::from_be_bytes([body[6], body[7]]);
                let written = if form == b"AIFC" { body.get(18..22)? } else { b"NONE" };
                let (float, low_first) = match written {
                    b"NONE" | b"twos" => (false, false),
                    b"sowt" => (false, true),
                    b"fl32" | b"FL32" if bits == 32 => (true, false),
                    _ => return None,
                };
                // An 80-bit float: sixteen of exponent, sixty-four of value.
                let exponent = i32::from(u16::from_be_bytes([body[8], body[9]]) & 0x7fff) - 16383 - 63;
                let rate = u64::from_be_bytes(body[10..18].try_into().ok()?) as f64 * 2f64.powi(exponent);
                format = Some((u16::from_be_bytes([body[0], body[1]]).into(), rate, usize::from(bits.div_ceil(8)), float, low_first, false));
            }
            (b"data", true) => data = Some(body),
            (b"SSND", false) if body.len() >= 8 => data = body.get(8 + u32::from_be_bytes(body[..4].try_into().ok()?) as usize..),
            _ => {}
        }
        at += 8 + size + (size & 1);
    }
    let ((count, rate, width, float, low_first, unsigned), data) = (format?, data?);
    if count == 0 || !(1..=4).contains(&width) || !(rate.is_finite() && rate > 0.0) || data.len() < width * count {
        return None;
    }
    let sample = |s: &[u8]| {
        let mut b = [0u8; 4];
        for (i, v) in s.iter().enumerate() {
            b[if low_first { 4 - width + i } else { 3 - i }] = *v;
        }
        if unsigned {
            b[3] ^= 0x80;
        }
        if float { f32::from_le_bytes(b) } else { i32::from_le_bytes(b) as f32 * (1.0 / 0x7fff_ffff as f32) }
    };
    // Two are all anything here plays.
    let channel = |c: usize| data.chunks_exact(width * count).map(|f| sample(&f[c * width..][..width])).collect();
    Some(AudioFile { rate, channels: (0..count.min(2)).map(channel).collect() })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn chunk(id: &[u8; 4], body: &[u8], little: bool) -> Vec<u8> {
        let size = body.len() as u32;
        let mut out = id.to_vec();
        out.extend(if little { size.to_le_bytes() } else { size.to_be_bytes() });
        out.extend(body);
        out.resize(out.len() + body.len() % 2, 0);
        out
    }

    #[test]
    fn a_wav_and_an_aiff_of_one_sound_are_the_same() {
        let wav = |bits: u16, data: &[u8]| {
            let mut format = vec![1, 0, 2, 0];
            format.extend(44100u32.to_le_bytes());
            format.extend([0; 6]);
            format.extend(bits.to_le_bytes());
            let body = [b"WAVE".to_vec(), chunk(b"fmt ", &format, true), chunk(b"junk", &[1, 2, 3], true), chunk(b"data", data, true)].concat();
            decode(&chunk(b"RIFF", &body, true)).unwrap()
        };
        let aiff = |form: &[u8; 4], kind: &[u8], bits: u16, data: &[u8]| {
            let mut comm = vec![0, 2, 0, 0, 0, 2];
            comm.extend(bits.to_be_bytes());
            comm.extend([0x40, 0x0e, 0xac, 0x44, 0, 0, 0, 0, 0, 0]);
            comm.extend(kind);
            let sound = [vec![0; 8], data.to_vec()].concat();
            decode(&chunk(b"FORM", &[form.to_vec(), chunk(b"COMM", &comm, false), chunk(b"SSND", &sound, false)].concat(), false)).unwrap()
        };
        let expected = [[i32::from(i16::MIN), 256], [0, -256]].map(|c| c.map(|v| (v << 16) as f32 * (1.0 / 0x7fff_ffff as f32)).to_vec());
        for (what, sound) in [
            ("16-bit wav", wav(16, &[0, 0x80, 0, 0, 0, 1, 0, 0xff])),
            ("24-bit wav", wav(24, &[0, 0, 0x80, 0, 0, 0, 0, 0, 1, 0, 0, 0xff])),
            ("8-bit wav", wav(8, &[0, 128, 129, 127])),
            ("16-bit aiff", aiff(b"AIFF", b"", 16, &[0x80, 0, 0, 0, 1, 0, 0xff, 0])),
            ("sowt", aiff(b"AIFC", b"sowt\0\0", 16, &[0, 0x80, 0, 0, 0, 1, 0, 0xff])),
        ] {
            assert_eq!((sound.rate, &sound.channels[..]), (44100.0, &expected[..]), "{what}");
        }
        for not in [&b"RIFF"[..], b"RIFF\x04\0\0\0WAVE", b"OggS\0\0\0\0\0\0\0\0\0\0\0\0", b"FORM\0\0\0\x20AIFFCOMM\xff\xff\xff\xff"] {
            assert!(decode(not).is_none());
        }
    }
}
