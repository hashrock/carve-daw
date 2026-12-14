//! carve-daw's sampler (kernels/sampler/Sampler.cpp), ported line for line:
//! the Sampler and Drum Kit generators. Each note plays every sound whose key
//! range holds it, repitched from the sound's root by four-point Hermite
//! interpolation, until the note ends (a 3 ms fade); quieter by up to 20 dB as
//! velocity falls; a balance pan; the same note again cutting the one before.
//!
//! The sounds are the host's: it reads the files and hands them over as
//! `effects::Sound`s (KernelEffect::set_sounds), pointers into audio it keeps
//! alive, the way the C++ kernel takes them from its Shared. Sample for sample
//! the same as the C++ (`carve-render --check-rust-ports`), whose source is
//! built without fused multiply-adds.
//!
//! Played natively (native.rs), the song's patch lists the sounds (`build`)
//! and the host lends each file's audio as it decoded it (hosted.rs's
//! `lend_audio`): the set built from them is handed over with `take_built`.

use serde::Deserialize;

use crate::effects::{Built, Context, KernelEffect, MidiMessage, Sound, db_to_gain, jlimit, jmax, round_to_int};
use crate::instruments::hosted::{self, CarveInstrumentHost, Lent};
use crate::native::Exact;

/// The parameters, in the order of the C++ table.
pub const LEVEL: usize = 0;
pub const NUM_PARAMS: usize = 1;

const MAX_VOICES: usize = 64;

/// The most sounds a set holds here (carve_effects.h): room made once, so the
/// audio thread never allocates for a new set.
pub const MAX_SOUNDS: usize = 1024;

#[derive(Clone, Copy)]
struct Voice {
    /// The file's identity; null for a free voice.
    audio: *const std::ffi::c_void,
    left: *const f32,
    right: *const f32,
    frames: i32,
    note: i32,
    age: u32,
    position: f64,
    step: f64,
    end: i32,
    gain_left: f32,
    gain_right: f32,
    /// Counting down to silence once stopped; -1 while it plays.
    fade_left: i32,
}

impl Voice {
    const FREE: Voice = Voice {
        audio: std::ptr::null(),
        left: std::ptr::null(),
        right: std::ptr::null(),
        frames: 0,
        note: -1,
        age: 0,
        position: 0.0,
        step: 1.0,
        end: 0,
        gain_left: 0.0,
        gain_right: 0.0,
        fade_left: -1,
    };

    fn playing(&self) -> bool {
        !self.audio.is_null()
    }
}

pub struct Sampler {
    sounds: Vec<Sound>,
    /// Played natively, the set `sounds` came from: it keeps their audio
    /// lent while they play.
    held: Option<Box<SoundSet>>,
    voices: [Voice; MAX_VOICES],
    sample_rate: f64,
    fade_samples: i32,
    next_age: u32,
    level_gain: f32,
}

// SAFETY: the voices' pointers borrow audio the host keeps alive for as long
// as a set holding it is the sampler's (effects::Sound); the sampler moves to
// the audio thread with them and only reads.
unsafe impl Send for Sampler {}

impl Default for Sampler {
    fn default() -> Self {
        Sampler {
            sounds: Vec::with_capacity(MAX_SOUNDS),
            held: None,
            voices: [Voice::FREE; MAX_VOICES],
            sample_rate: 44100.0,
            fade_samples: 128,
            next_age: 1,
            level_gain: -1.0,
        }
    }
}

/// A set of sounds built from a native sampler's patch, and the audio they
/// point into, lent by the host for as long as the set lives.
pub struct SoundSet {
    sounds: Vec<Sound>,
    _lent: Vec<Lent>,
}

// SAFETY: the sounds' pointers are into the lent audio, which nothing writes.
unsafe impl Send for SoundSet {}

/// What `build` makes, for `Sampler::take_built`: the new set, and in its
/// place afterwards the one it replaced, which leaves the audio thread here.
struct BuiltSounds {
    set: Option<Box<SoundSet>>,
}

// The patch: the sounds as carve-daw's samplerSoundsOf lists them (seconds
// and gains with every digit). `modified` is the file's time, so a file
// rewritten makes another patch, and the host lends what it reads afresh.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct PatchSpec {
    sounds: Vec<SoundSpec>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SoundSpec {
    path: String,
    // Only to tell a rewritten file's patch from the last.
    #[serde(default, rename = "modified")]
    _modified: Exact,
    start: Exact,
    played: Exact,
    root: i32,
    min: i32,
    max: i32,
    gain: Exact,
    pan: Exact,
}

/// The port's `effects::Port::build`: the set the patch lists, each sound
/// cut from its file's audio as carve-daw's setSamplerSounds cuts it. A file
/// the host has nothing to lend for (missing, unreadable) is left out, as
/// there. Nothing when the patch is the one built already.
pub fn build(
    patch: &serde_json::Value,
    old: Option<&serde_json::Value>,
    _sample_rate: f64,
    host: Option<&CarveInstrumentHost>,
) -> Result<Option<Built>, String> {
    if old == Some(patch) {
        return Ok(None);
    }
    let spec: PatchSpec = serde_json::from_value(patch.clone()).map_err(|e| format!("sampler patch: {e}"))?;
    let mut set = SoundSet { sounds: Vec::new(), _lent: Vec::new() };
    for s in &spec.sounds {
        let Some((lent, audio)) = hosted::lend_audio(host, &s.path) else { continue };
        let total = audio.frames;
        let start = jlimit(0, total, round_to_int(s.start.0 * audio.sample_rate));
        let length = if s.played.0 > 0.0 { jlimit(0, total - start, round_to_int(s.played.0 * audio.sample_rate)) } else { total - start };
        set.sounds.push(Sound {
            left: audio.left,
            right: audio.right,
            audio: audio.audio,
            sample_rate: audio.sample_rate,
            frames: total,
            start,
            length,
            root_note: s.root,
            min_note: s.min,
            max_note: s.max,
            // Floats the host widened to doubles: narrowed back exactly.
            gain_db: s.gain.0 as f32,
            pan: s.pan.0 as f32,
        });
        set._lent.push(lent);
    }
    Ok(Some(Box::new(BuiltSounds { set: Some(Box::new(set)) })))
}

impl Sampler {
    fn stop(voice: &mut Voice, fade_samples: i32) {
        if voice.playing() && voice.fade_left < 0 {
            voice.fade_left = fade_samples;
        }
    }

    fn start(&mut self, sound: &Sound, note: i32, velocity: f32) {
        if sound.audio.is_null() || sound.length <= 0 {
            return;
        }

        // A free voice, else the one nearest its end.
        let chosen = match self.voices.iter().position(|v| !v.playing()) {
            Some(i) => i,
            None => {
                let mut c = 0;
                for (i, v) in self.voices.iter().enumerate() {
                    let best = &self.voices[c];
                    if f64::from(v.end) - v.position < f64::from(best.end) - best.position {
                        c = i;
                    }
                }
                c
            }
        };

        let voice = &mut self.voices[chosen];
        voice.audio = sound.audio;
        voice.left = sound.left;
        voice.right = sound.right;
        voice.frames = sound.frames;
        voice.note = note;
        voice.age = self.next_age;
        voice.position = f64::from(sound.start);
        voice.end = sound.start + sound.length;
        voice.step = (f64::from(note - sound.root_note) / 12.0).exp2() * sound.sample_rate / self.sample_rate;
        voice.fade_left = -1;

        // Quieter by up to 20 dB as velocity falls; a balance pan, full level
        // on both sides in the middle.
        let gain = db_to_gain(sound.gain_db - 20.0 * (1.0 - velocity));
        let pan = jlimit(-1.0f32, 1.0, sound.pan);
        voice.gain_left = gain * if pan > 0.0 { 1.0 - pan } else { 1.0 };
        voice.gain_right = gain * if pan < 0.0 { 1.0 + pan } else { 1.0 };
    }

    fn render(&mut self, left: &mut [f32], mut right: Option<&mut [f32]>, from: usize, to: usize) {
        let fade_samples = self.fade_samples;
        for voice in self.voices.iter_mut() {
            if !voice.playing() {
                continue;
            }

            let last = voice.end.min(voice.frames) - 1;
            // SAFETY: the host keeps `frames` samples alive at both pointers
            // while the voice plays (effects::Sound); none are read past
            // `last`, which is below `frames`.
            let (in_l, in_r): (&[f32], &[f32]) = if voice.frames > 0 && !voice.left.is_null() && !voice.right.is_null() {
                unsafe {
                    (
                        std::slice::from_raw_parts(voice.left, voice.frames as usize),
                        std::slice::from_raw_parts(voice.right, voice.frames as usize),
                    )
                }
            } else {
                (&[], &[])
            };

            for s in from..to {
                if voice.position >= f64::from(last) || voice.fade_left == 0 {
                    voice.audio = std::ptr::null();
                    break;
                }

                // Four-point Hermite between the samples either side.
                let i = voice.position as i32;
                let t = (voice.position - f64::from(i)) as f32;
                let at = |data: &[f32], k: i32| data[jlimit(0, last, k) as usize];
                let hermite = |data: &[f32]| {
                    let (y0, y1, y2, y3) = (at(data, i - 1), at(data, i), at(data, i + 1), at(data, i + 2));
                    let c1 = 0.5 * (y2 - y0);
                    let c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3;
                    let c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
                    ((c3 * t + c2) * t + c1) * t + y1
                };

                let mut fade = 1.0f32;
                if voice.fade_left > 0 {
                    fade = voice.fade_left as f32 / fade_samples as f32;
                    voice.fade_left -= 1;
                }

                left[s] += hermite(in_l) * voice.gain_left * fade;
                if let Some(r) = right.as_deref_mut() {
                    r[s] += hermite(in_r) * voice.gain_right * fade;
                }

                voice.position += voice.step;
            }
        }
    }

    fn render_span(&mut self, channels: &mut [&mut [f32]], from: usize, to: usize) {
        if to <= from {
            return;
        }
        let (first, rest) = channels.split_at_mut(1);
        let right = rest.first_mut().map(|r| &mut **r);
        self.render(first[0], right, from, to);
    }

    /// One message, decoded as juce::MidiMessage's predicates decode it.
    fn handle(&mut self, m: &MidiMessage) {
        let [d0, d1, d2] = [m.data[0], m.data[1], m.data[2]];
        let kind = d0 & 0xf0;
        let note = i32::from(d1);
        let fade_samples = self.fade_samples;

        if kind == 0x90 && d2 != 0 {
            // The same note again cuts the one before.
            for voice in self.voices.iter_mut() {
                if voice.playing() && voice.note == note {
                    Self::stop(voice, fade_samples);
                }
            }

            // Every sound a note starts shares its age: the note-off that
            // ends it ends them all, and nothing struck after.
            let velocity = f32::from(d2) * (1.0f32 / 127.0);
            for k in 0..self.sounds.len() {
                let sound = self.sounds[k];
                if note >= sound.min_note && note <= sound.max_note {
                    self.start(&sound, note, velocity);
                }
            }
            self.next_age = self.next_age.wrapping_add(1);
        } else if kind == 0x80 || (kind == 0x90 && d2 == 0) {
            // The oldest note on this key still playing, and only it.
            let mut oldest = 0u32;
            for voice in self.voices.iter() {
                if voice.playing() && voice.fade_left < 0 && voice.note == note && (oldest == 0 || voice.age < oldest) {
                    oldest = voice.age;
                }
            }
            for voice in self.voices.iter_mut() {
                if voice.playing() && voice.age == oldest && voice.note == note {
                    Self::stop(voice, fade_samples);
                }
            }
        } else if kind == 0xb0 && (d1 == 123 || d1 == 120) {
            for voice in self.voices.iter_mut() {
                Self::stop(voice, fade_samples);
            }
        }
    }
}

impl KernelEffect for Sampler {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = sample_rate;
        // A short fade at a note's end, where the old sampler cut it dead.
        self.fade_samples = jmax(1, round_to_int(0.003 * sample_rate));
    }

    fn set_sounds(&mut self, sounds: &[Sound]) {
        self.sounds.clear();
        let n = sounds.len().min(self.sounds.capacity());
        self.sounds.extend_from_slice(&sounds[..n]);

        // What the new set does not hold is about to be freed: stopped now,
        // without a fade, before anything reads it again.
        for voice in self.voices.iter_mut() {
            if voice.playing() && !self.sounds.iter().any(|s| s.audio == voice.audio) {
                voice.audio = std::ptr::null();
            }
        }
    }

    fn take_built(&mut self, built: &mut Built) {
        let Some(b) = built.downcast_mut::<BuiltSounds>() else { return };
        let Some(new) = b.set.as_deref() else { return };
        // Voices of audio the new set does not hold stop here, before the
        // old set (and the audio it keeps lent) leaves with `built`.
        self.set_sounds(&new.sounds);
        std::mem::swap(&mut self.held, &mut b.set);
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], p: &[f32], ctx: &Context) {
        if channels.is_empty() || p.len() < NUM_PARAMS {
            return;
        }
        let num_samples = channels[0].len();
        for c in channels.iter_mut() {
            c.fill(0.0);
        }

        if ctx.all_notes_off {
            let fade_samples = self.fade_samples;
            for voice in self.voices.iter_mut() {
                Self::stop(voice, fade_samples);
            }
        }

        let mut done = 0usize;
        for message in ctx.midi {
            let at = jlimit(done as i32, num_samples as i32, round_to_int(message.time * self.sample_rate)) as usize;
            self.render_span(channels, done, at);
            done = at;
            self.handle(message);
        }
        self.render_span(channels, done, num_samples);

        let target = db_to_gain(p[LEVEL]);
        let from = if self.level_gain < 0.0 { target } else { self.level_gain };
        let slope = (target - from) / jmax(1, num_samples as i32) as f32;
        for c in channels.iter_mut().take(2) {
            for (s, x) in c.iter_mut().enumerate() {
                *x *= from + slope * (s + 1) as f32;
            }
        }
        self.level_gain = target;

        // Any further channels follow the first two.
        for c in 2..channels.len() {
            let (src, dst) = channels.split_at_mut(c);
            dst[0].copy_from_slice(src[c % 2]);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sound(audio: &[f32], root: i32, min: i32, max: i32) -> Sound {
        Sound {
            left: audio.as_ptr(),
            right: audio.as_ptr(),
            audio: audio.as_ptr().cast(),
            sample_rate: 48000.0,
            frames: audio.len() as i32,
            start: 0,
            length: audio.len() as i32,
            root_note: root,
            min_note: min,
            max_note: max,
            gain_db: 0.0,
            pan: 0.0,
        }
    }

    fn play(s: &mut Sampler, midi: &[MidiMessage], n: usize) -> (Vec<f32>, Vec<f32>) {
        let (mut l, mut r) = (vec![0.0; n], vec![0.0; n]);
        let ctx = Context { midi, ..Context::IDLE };
        s.process_with(&mut [&mut l, &mut r], &[0.0], &ctx);
        (l, r)
    }

    #[test]
    fn plays_a_sound_at_its_root_for_its_length() {
        let audio = vec![0.5f32; 4000];
        let mut s = Sampler::default();
        s.prepare(48000.0, 8192);
        s.set_sounds(&[sound(&audio, 60, 48, 72)]);
        let (l, r) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 60, 127])], 8192);
        assert!((l[100] - 0.5).abs() < 1.0e-4);
        assert_eq!(l[100], r[100]);
        assert!(l[3990] != 0.0);
        assert!(l[4100..].iter().all(|&x| x == 0.0));
    }

    #[test]
    fn an_octave_up_plays_half_as_long_and_out_of_range_not_at_all() {
        let audio = vec![0.5f32; 4000];
        let mut s = Sampler::default();
        s.prepare(48000.0, 8192);
        s.set_sounds(&[sound(&audio, 60, 48, 72)]);
        let (l, _) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 72, 127])], 8192);
        assert!(l[1900] != 0.0);
        assert!(l[2100..].iter().all(|&x| x == 0.0));
        let (l, _) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 80, 127])], 512);
        assert!(l.iter().all(|&x| x == 0.0));
    }

    #[test]
    fn a_new_set_without_the_audio_stops_its_voices_at_once() {
        let audio = vec![0.5f32; 48000];
        let other = vec![0.25f32; 48000];
        let mut s = Sampler::default();
        s.prepare(48000.0, 512);
        s.set_sounds(&[sound(&audio, 60, 0, 127)]);
        let (l, _) = play(&mut s, &[MidiMessage::short(0.0, [0x90, 60, 127])], 512);
        assert!(l[511] != 0.0);
        s.set_sounds(&[sound(&other, 60, 0, 127)]);
        let (l, _) = play(&mut s, &[], 512);
        assert!(l.iter().all(|&x| x == 0.0));
    }

    // Files a fake host lends: mono audio at a rate, by path; how many
    // lends were given back.
    struct Library {
        files: Vec<(&'static str, Vec<f32>, f64)>,
        released: std::sync::atomic::AtomicUsize,
    }

    unsafe extern "C" fn lend(context: *mut std::ffi::c_void, path: *const std::ffi::c_char, out: *mut hosted::CarveLentAudio) -> *mut std::ffi::c_void {
        let library = unsafe { &*context.cast::<Library>() };
        let path = unsafe { std::ffi::CStr::from_ptr(path) }.to_str().unwrap();
        let Some((_, audio, rate)) = library.files.iter().find(|f| f.0 == path) else { return std::ptr::null_mut() };
        unsafe {
            *out = hosted::CarveLentAudio { left: audio.as_ptr(), right: audio.as_ptr(), audio: audio.as_ptr().cast(), sample_rate: *rate, frames: audio.len() as i32 };
        }
        (&library.released as *const std::sync::atomic::AtomicUsize).cast_mut().cast()
    }

    unsafe extern "C" fn release(handle: *mut std::ffi::c_void) {
        unsafe { &*handle.cast::<std::sync::atomic::AtomicUsize>() }.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
    }

    #[test]
    fn a_native_patch_plays_the_lent_audio_cut_as_the_host_cut_it_and_gives_it_back() {
        use std::sync::atomic::Ordering;
        let library = Library {
            files: vec![
                ("/a.wav", (0..30000).map(|i| ((i as f32) * 0.01).sin() * 0.5).collect(), 44100.0),
                ("/b.aiff", (0..20000).map(|i| ((i as f32) * 0.003).cos() * 0.4).collect(), 32000.0),
            ],
            released: Default::default(),
        };
        let host = hosted::lending_host((&library as *const Library).cast_mut().cast(), Some(lend), None, release);
        let x = |v: f64| serde_json::json!(format!("{v:?}"));
        let sound = |path: &str, start: f64, played: f64, root: i32, min: i32, max: i32, gain: f32, pan: f32| {
            serde_json::json!({ "path": path, "modified": "1", "start": x(start), "played": x(played), "root": root,
                                "min": min, "max": max, "gain": x(f64::from(gain)), "pan": x(f64::from(pan)) })
        };
        let patch = serde_json::json!({ "sounds": [
            sound("/a.wav", 0.0123, 0.0, 60, 0, 64, -3.5, 0.25),
            sound("/missing.wav", 0.0, 0.0, 60, 0, 127, 0.0, 0.0),
            sound("/b.aiff", 0.05, 0.2, 67, 62, 127, 1.5, -0.7),
        ] });
        assert!(build(&patch, Some(&patch), 48000.0, Some(&host)).unwrap().is_none(), "nothing new");

        // As setSamplerSounds cuts them, the missing file left out.
        let (a, b) = (&library.files[0].1, &library.files[1].1);
        let start_a = round_to_int(0.0123 * 44100.0);
        let start_b = round_to_int(0.05 * 32000.0);
        let mut expected = [sound_of(a, 44100.0, 60, 0, 64), sound_of(b, 32000.0, 67, 62, 127)];
        expected[0].start = start_a;
        expected[0].length = a.len() as i32 - start_a;
        (expected[0].gain_db, expected[0].pan) = (-3.5, 0.25);
        expected[1].start = start_b;
        expected[1].length = round_to_int(0.2 * 32000.0);
        (expected[1].gain_db, expected[1].pan) = (1.5, -0.7);

        let mut native = Sampler::default();
        native.prepare(48000.0, 4096);
        let mut built = build(&patch, None, 48000.0, Some(&host)).unwrap().unwrap();
        native.take_built(&mut built);
        drop(built);
        assert_eq!(library.released.load(Ordering::SeqCst), 0, "the set taken keeps both lent");
        let mut reference = Sampler::default();
        reference.prepare(48000.0, 4096);
        reference.set_sounds(&expected);
        let notes = [MidiMessage::short(0.0, [0x90, 60, 100]), MidiMessage::short(0.01, [0x90, 63, 80]), MidiMessage::short(0.02, [0x90, 70, 127])];
        let played = play(&mut native, &notes, 4096);
        assert!(played.0.iter().any(|v| v.abs() > 0.05), "it sounds");
        assert_eq!(played, play(&mut reference, &notes, 4096));

        // A new set without `a`: its voice stops at once, and the old set
        // (both lends) goes back with what is left of the build.
        let fewer = serde_json::json!({ "sounds": [ sound("/b.aiff", 0.05, 0.2, 67, 62, 127, 1.5, -0.7) ] });
        let mut built = build(&fewer, Some(&patch), 48000.0, Some(&host)).unwrap().unwrap();
        native.take_built(&mut built);
        reference.set_sounds(&expected[1..]);
        assert_eq!(library.released.load(Ordering::SeqCst), 0, "not on the audio thread");
        drop(built);
        assert_eq!(library.released.load(Ordering::SeqCst), 2);
        assert_eq!(play(&mut native, &[], 4096), play(&mut reference, &[], 4096));
        drop(native);
        assert_eq!(library.released.load(Ordering::SeqCst), 3, "and the last with the sampler");
    }

    fn sound_of(audio: &[f32], rate: f64, root: i32, min: i32, max: i32) -> Sound {
        Sound { sample_rate: rate, ..sound(audio, root, min, max) }
    }

    #[test]
    fn a_note_off_fades_its_note_out() {
        let audio = vec![0.5f32; 48000];
        let mut s = Sampler::default();
        s.prepare(48000.0, 1024);
        s.set_sounds(&[sound(&audio, 60, 0, 127)]);
        play(&mut s, &[MidiMessage::short(0.0, [0x90, 60, 127])], 256);
        let (l, _) = play(&mut s, &[MidiMessage::short(0.0, [0x80, 60, 0])], 1024);
        assert!(l[0] > 0.0 && l[0] <= 0.5);
        assert!(l[200..].iter().all(|&x| x == 0.0));
    }
}
