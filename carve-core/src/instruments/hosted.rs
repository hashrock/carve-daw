//! An instrument the host provides: `{ "type": "hosted", ... }`, the rest of
//! the spec the host's to read. What lets a C++ host (carve-daw, with JUCE)
//! put a VST3 or AU plugin on a carve-core track without carve-core knowing
//! anything about plugin formats: the host hands a table of functions to
//! each engine it makes (carve_engine_new, carve_analysis_new,
//! carve_preview_new), and this calls them. A table per engine, not one per
//! process: an export, an analysis or a preview made while the song plays
//! has a host context of its own (its song, its transport), not playback's.
//!
//! Threads, as for every instrument: `create`, `prepare` and `destroy` run
//! where arrangements are prepared and freed (the UI thread), `render` on the
//! audio thread. Events reach the host as MIDI bytes at sample offsets.
//!
//! An external plugin is someone else's code: it may allocate, lock or take
//! its time on the audio thread, and nothing here can stop it. Debug builds'
//! allocation check is lifted around its calls only. Carve's own plugins are
//! hosted too (carve-daw's kernels, many of them carve-core's DSP again
//! through carve_fx_*), and stay under the check: the host says which is
//! which (`external`).

use std::ffi::{CString, c_char, c_void};

use crate::effect::Effect;
use crate::effects::HALT;
use crate::event::{Event, TimedEvent};
use crate::instrument::Instrument;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveHostEvent {
    pub offset: u32,
    /// One whole MIDI message, `size` bytes: a note, a controller, a SysEx
    /// (F0 ... F7). Valid for the call it is passed to.
    pub size: u32,
    pub data: *const u8,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveInstrumentHost {
    pub context: *mut c_void,
    /// The spec as JSON. Null on failure, with the reason in `err`.
    pub create: unsafe extern "C" fn(context: *mut c_void, spec_json: *const c_char, err: *mut c_char, err_len: usize) -> *mut c_void,
    pub prepare: unsafe extern "C" fn(instance: *mut c_void, sample_rate: f64, max_block: u32),
    /// Writes (not adds) `num_samples` to both channels.
    pub render: unsafe extern "C" fn(
        instance: *mut c_void,
        events: *const CarveHostEvent,
        num_events: usize,
        left: *mut f32,
        right: *mut f32,
        num_samples: u32,
    ),
    pub destroy: unsafe extern "C" fn(instance: *mut c_void),
    /// Samples the instance delays its output by, once prepared.
    pub latency: unsafe extern "C" fn(instance: *mut c_void) -> u32,
    /// An effect with a sidechain input: processes left and right in place,
    /// hearing the source's side channels too. None: `render` instead.
    pub render_sidechain: Option<
        unsafe extern "C" fn(instance: *mut c_void, left: *mut f32, right: *mut f32, side_left: *const f32, side_right: *const f32, num_samples: u32),
    >,
    /// Before every render: the song sample its first sample is at
    /// (`Instrument::locate`). None: the host counts samples itself, which
    /// is right only for a render that never jumps (an export).
    pub locate: Option<unsafe extern "C" fn(instance: *mut c_void, sample: i64)>,
    /// Once, after `create`: non-zero when the instance runs code that is not
    /// Carve's (a VST3 or AU), which may allocate on the audio thread. None:
    /// every instance is taken to be external.
    pub external: Option<unsafe extern "C" fn(instance: *mut c_void) -> i32>,
    /// For a native effect (`{ "type": "native", ... }`, see `native`): the
    /// host's live values of its parameters, and where its meters go, for
    /// the effect the spec names. Called where the effect is made; the
    /// binding lives until `unbind`. Null: the host has no such effect (it
    /// then passes its input through). None: native effects play the
    /// values their spec gives.
    pub bind: Option<unsafe extern "C" fn(context: *mut c_void, spec_json: *const c_char, out: *mut crate::native::CarveNativeBinding) -> *mut c_void>,
    pub unbind: Option<unsafe extern "C" fn(binding: *mut c_void)>,
    /// How late an effect's input is in the song, in samples (the latency
    /// of what comes before it, and its own): what its automation and the
    /// song time it is told trail the song by. Once prepared, and again when
    /// a new version of the song takes the effect over (on the audio thread
    /// then: it must only store the number). May be None.
    pub set_delay: Option<unsafe extern "C" fn(instance: *mut c_void, samples: i64)>,
    /// What a native instrument builds from may be the host's (native.rs's
    /// patch): a file's audio as the host decoded it (`lend_audio`: every
    /// format its codecs read), an SF2 font as it loaded it (`lend_font`).
    /// Lent, not copied: one copy in memory, shared with whatever else of
    /// the host's uses it (its windows, another track). Off the audio thread,
    /// where patches are built; the view stays valid until the handle is
    /// given back with `release`, also off the audio thread. Null: nothing
    /// to lend (no such file, one it cannot read). None: native instruments
    /// play without (a sampler is silent).
    pub lend_audio: Option<unsafe extern "C" fn(context: *mut c_void, path: *const c_char, out: *mut CarveLentAudio) -> *mut c_void>,
    pub lend_font: Option<unsafe extern "C" fn(context: *mut c_void, path: *const c_char, out: *mut crate::instruments::soundfont::FontView) -> *mut c_void>,
    pub release: Option<unsafe extern "C" fn(handle: *mut c_void)>,
    /// A break slicer's loop, lent as `lend_audio` lends a sound, but read
    /// the way the host's slicer reads loops (two channels, nothing past a
    /// loop's length), and shared with the slicer's window. None: a native
    /// slicer plays nothing.
    pub lend_loop: Option<unsafe extern "C" fn(context: *mut c_void, path: *const c_char, out: *mut CarveLentAudio) -> *mut c_void>,
    /// An SFZ instrument, as the host read it and decoded its samples, laid
    /// out for the player (`sfz::SourceView`), shared with the player's
    /// window. Lent as `lend_font` lends a font. None: a native SFZ Player
    /// plays nothing.
    pub lend_sfz: Option<unsafe extern "C" fn(context: *mut c_void, path: *const c_char, out: *mut crate::instruments::sfz::SourceView) -> *mut c_void>,
}

/// A file's audio as the host lends it (carve_engine.h's CarveLentAudio):
/// `frames` samples at `left` and `right` (the left again for a mono file),
/// at the file's own rate. `audio` is its identity: the same decoded audio
/// lent twice has the same one.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct CarveLentAudio {
    pub left: *const f32,
    pub right: *const f32,
    pub audio: *const c_void,
    pub sample_rate: f64,
    pub frames: i32,
}

/// Something the host lent (`lend_audio`, `lend_font`), given back when this
/// goes. Built and dropped off the audio thread: what a build makes holds
/// these, and leaves the audio thread with what a kernel replaces.
pub struct Lent {
    handle: *mut c_void,
    release: unsafe extern "C" fn(handle: *mut c_void),
}

// SAFETY: the handle is the host's to release from any thread but the audio
// thread (see `CarveInstrumentHost::release`); nothing here reads it.
unsafe impl Send for Lent {}

impl Drop for Lent {
    fn drop(&mut self) {
        // SAFETY: lent once, released once.
        unsafe { (self.release)(self.handle) }
    }
}

/// `path`'s audio, lent by `host`: None with no host that lends, or nothing
/// to lend (no such file).
pub fn lend_audio(host: Option<&CarveInstrumentHost>, path: &str) -> Option<(Lent, CarveLentAudio)> {
    lend_with(host, path, host.and_then(|h| h.lend_audio))
}

/// `path`'s loop, lent by `host` (`CarveInstrumentHost::lend_loop`), as
/// `lend_audio`.
pub fn lend_loop(host: Option<&CarveInstrumentHost>, path: &str) -> Option<(Lent, CarveLentAudio)> {
    lend_with(host, path, host.and_then(|h| h.lend_loop))
}

fn lend_with(
    host: Option<&CarveInstrumentHost>,
    path: &str,
    lend: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *mut CarveLentAudio) -> *mut c_void>,
) -> Option<(Lent, CarveLentAudio)> {
    let host = host?;
    let (lend, release) = (lend?, host.release?);
    let path = CString::new(path).ok()?;
    let mut out = CarveLentAudio { left: std::ptr::null(), right: std::ptr::null(), audio: std::ptr::null(), sample_rate: 0.0, frames: 0 };
    // SAFETY: the host's lend, a NUL-terminated path and a view to fill.
    let handle = unsafe { lend(host.context, path.as_ptr(), &mut out) };
    (!handle.is_null()).then(|| (Lent { handle, release }, out))
}

/// The SF2 font at `path`, lent by `host`, as `lend_audio`.
pub fn lend_font(host: Option<&CarveInstrumentHost>, path: &str) -> Option<(Lent, crate::instruments::soundfont::FontView)> {
    let host = host?;
    let (lend, release) = (host.lend_font?, host.release?);
    let path = CString::new(path).ok()?;
    let mut out = crate::instruments::soundfont::FontView { presets: std::ptr::null(), preset_count: 0, samples: std::ptr::null(), sample_count: 0 };
    // SAFETY: as lend_audio.
    let handle = unsafe { lend(host.context, path.as_ptr(), &mut out) };
    (!handle.is_null()).then(|| (Lent { handle, release }, out))
}

/// The SFZ instrument at `path`, lent by `host`, as `lend_font`.
pub fn lend_sfz(host: Option<&CarveInstrumentHost>, path: &str) -> Option<(Lent, crate::instruments::sfz::SourceView)> {
    let host = host?;
    let (lend, release) = (host.lend_sfz?, host.release?);
    let path = CString::new(path).ok()?;
    let mut out = crate::instruments::sfz::SourceView::EMPTY;
    // SAFETY: as lend_audio.
    let handle = unsafe { lend(host.context, path.as_ptr(), &mut out) };
    (!handle.is_null()).then(|| (Lent { handle, release }, out))
}

// SAFETY: the host promises its functions may be called from any thread the
// threading rules above allow; `context` is its to guard.
unsafe impl Send for CarveInstrumentHost {}
unsafe impl Sync for CarveInstrumentHost {}

/// The most events one render passes on; more in one block are dropped.
pub(crate) const MAX_EVENTS: usize = 512;

pub struct Hosted {
    host: CarveInstrumentHost,
    instance: *mut c_void,
    /// Someone else's code (`CarveInstrumentHost::external`): its audio
    /// calls are let allocate.
    external: bool,
    events: Vec<CarveHostEvent>,
    /// Where the short messages (notes, controllers) are written out as bytes.
    short: Box<[[u8; 3]; MAX_EVENTS]>,
}

// SAFETY: the instance is only touched through `&mut self`, on one thread at
// a time, as the host's threading rules allow.
unsafe impl Send for Hosted {}

/// `host`: the table of the engine the instrument is made for; none, and a
/// hosted instrument is an error.
pub fn create(spec: &serde_json::Value, host: Option<&CarveInstrumentHost>) -> Result<Box<dyn Instrument>, String> {
    Ok(Box::new(create_hosted(spec, host)?))
}

/// An effect the host provides. The same table as an instrument: `render`
/// gets no events and the block's audio in place, and the spec tells the
/// host which it is.
pub fn create_effect(spec: &serde_json::Value, host: Option<&CarveInstrumentHost>) -> Result<Box<dyn Effect>, String> {
    Ok(Box::new(create_hosted(spec, host)?))
}

fn create_hosted(spec: &serde_json::Value, host: Option<&CarveInstrumentHost>) -> Result<Hosted, String> {
    let host = *host.ok_or("no instrument host: this program cannot play hosted instruments")?;
    let json = CString::new(spec.to_string()).map_err(|e| e.to_string())?;
    let mut err = [0 as c_char; 512];
    // SAFETY: the host's create, with a NUL-terminated spec and an error buffer of the size given.
    let instance = unsafe { (host.create)(host.context, json.as_ptr(), err.as_mut_ptr(), err.len()) };
    if instance.is_null() {
        // SAFETY: the host wrote a NUL-terminated message (or left it zeroed).
        let msg = unsafe { std::ffi::CStr::from_ptr(err.as_ptr()) }.to_string_lossy().into_owned();
        return Err(if msg.is_empty() { "the host could not create the instrument".into() } else { msg });
    }
    // SAFETY: an instance the host just created.
    let external = host.external.is_none_or(|f| unsafe { f(instance) } != 0);
    Ok(Hosted { host, instance, external, events: Vec::with_capacity(MAX_EVENTS), short: Box::new([[0; 3]; MAX_EVENTS]) })
}

/// An audio-thread call into the host: under the caller's allocation check
/// for Carve's own plugins, outside it for an external one's.
fn on_audio_thread<R>(external: bool, f: impl FnOnce() -> R) -> R {
    if external { assert_no_alloc::permit_alloc(f) } else { f() }
}

/// A decoded event as MIDI bytes; None for `Raw`, which is bytes already.
pub(crate) fn midi(event: &Event) -> Option<([u8; 3], u8)> {
    Some(match *event {
        Event::Raw(_) | Event::Halt => return None,
        Event::NoteOn { note, velocity } => ([0x90, note, ((velocity * 127.0).round() as u8).clamp(1, 127)], 3),
        Event::NoteOff { note } => ([0x80, note, 0], 3),
        Event::Controller { number, value } => ([0xb0, number, value], 3),
        Event::AllNotesOff => ([0xb0, 123, 0], 3),
        Event::PitchBend(v) => {
            let b = (((v.clamp(-1.0, 1.0) + 1.0) * 8192.0).round() as u32).min(16383);
            ([0xe0, (b & 0x7f) as u8, (b >> 7) as u8], 3)
        }
    })
}

impl Instrument for Hosted {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        // SAFETY: an instance the host created, off the audio thread.
        unsafe { (self.host.prepare)(self.instance, sample_rate, max_block as u32) };
    }

    fn render(&mut self, events: &[TimedEvent], left: &mut [f32], right: &mut [f32]) {
        self.events.clear();
        for (i, e) in events.iter().take(MAX_EVENTS).enumerate() {
            let offset = e.offset as u32;
            if let Event::Raw(raw) = e.event {
                self.events.push(CarveHostEvent { offset, size: raw.len() as u32, data: raw.as_ptr() });
            } else if matches!(e.event, Event::Halt) {
                // Carve's own kernels, hosted, hear it as they do natively;
                // a plugin from elsewhere is not sent bytes it does not know.
                if !self.external {
                    self.events.push(CarveHostEvent { offset, size: HALT.len() as u32, data: HALT.as_ptr() });
                }
            } else if let Some((bytes, size)) = midi(&e.event) {
                self.short[i] = bytes;
                self.events.push(CarveHostEvent { offset, size: u32::from(size), data: self.short[i].as_ptr() });
            }
        }
        let n = left.len().min(right.len());
        let (host, instance, ev) = (self.host, self.instance, &self.events);
        on_audio_thread(self.external, || {
            // SAFETY: the instance, events that outlive the call, and two
            // buffers of `n` samples.
            unsafe { (host.render)(instance, ev.as_ptr(), ev.len(), left.as_mut_ptr(), right.as_mut_ptr(), n as u32) }
        });
    }

    fn latency(&self) -> usize {
        // SAFETY: a prepared instance the host created.
        unsafe { (self.host.latency)(self.instance) as usize }
    }

    fn locate(&mut self, sample: i64) {
        if let Some(locate) = self.host.locate {
            let instance = self.instance;
            on_audio_thread(self.external, || {
                // SAFETY: an instance the host created, on the audio thread.
                unsafe { locate(instance, sample) }
            });
        }
    }
}

impl Effect for Hosted {
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        Instrument::prepare(self, sample_rate, max_block);
    }

    fn process(&mut self, left: &mut [f32], right: &mut [f32]) {
        self.render(&[], left, right);
    }

    fn process_sidechain(&mut self, left: &mut [f32], right: &mut [f32], side_left: &[f32], side_right: &[f32]) {
        let Some(render) = self.host.render_sidechain else {
            return self.process(left, right);
        };
        let n = left.len().min(right.len()).min(side_left.len()).min(side_right.len());
        let instance = self.instance;
        on_audio_thread(self.external, || {
            // SAFETY: the instance and four buffers of at least `n` samples.
            unsafe { render(instance, left.as_mut_ptr(), right.as_mut_ptr(), side_left.as_ptr(), side_right.as_ptr(), n as u32) }
        });
    }

    fn locate(&mut self, sample: i64) {
        Instrument::locate(self, sample);
    }

    fn latency(&self) -> usize {
        // SAFETY: a prepared instance the host created.
        unsafe { (self.host.latency)(self.instance) as usize }
    }

    fn set_shift(&mut self, samples: i64) {
        if let Some(set_delay) = self.host.set_delay {
            // SAFETY: an instance the host created; the host only stores the number.
            unsafe { set_delay(self.instance, samples) };
        }
    }
}

impl Drop for Hosted {
    fn drop(&mut self) {
        // SAFETY: created by this host, destroyed once; arrangements are
        // dropped off the audio thread.
        unsafe { (self.host.destroy)(self.instance) };
    }
}

/// A host that only lends (for the tests of what native instruments build):
/// `context` and the three lending functions, the rest doing nothing.
#[cfg(test)]
pub(crate) fn lending_host(
    context: *mut c_void,
    lend_audio: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *mut CarveLentAudio) -> *mut c_void>,
    lend_font: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *mut crate::instruments::soundfont::FontView) -> *mut c_void>,
    release: unsafe extern "C" fn(*mut c_void),
) -> CarveInstrumentHost {
    unsafe extern "C" fn create(_: *mut c_void, _: *const c_char, _: *mut c_char, _: usize) -> *mut c_void {
        std::ptr::null_mut()
    }
    unsafe extern "C" fn prepare(_: *mut c_void, _: f64, _: u32) {}
    unsafe extern "C" fn render(_: *mut c_void, _: *const CarveHostEvent, _: usize, _: *mut f32, _: *mut f32, _: u32) {}
    unsafe extern "C" fn destroy(_: *mut c_void) {}
    unsafe extern "C" fn latency(_: *mut c_void) -> u32 {
        0
    }
    CarveInstrumentHost {
        context,
        create,
        prepare,
        render,
        destroy,
        latency,
        render_sidechain: None,
        locate: None,
        external: None,
        bind: None,
        unbind: None,
        set_delay: None,
        lend_audio,
        lend_font,
        release: Some(release),
        lend_loop: None,
        lend_sfz: None,
    }
}
