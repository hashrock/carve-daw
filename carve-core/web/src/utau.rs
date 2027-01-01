//! The UTAU help page's singer: a voicebank's text read, a phrase laid out on
//! its recordings, each one sung as a note, and the notes put together. The
//! page finds the files (www/help/utau/voicebank.js), on the visitor's own
//! disk; what is here takes their text and samples and never sees a file. All
//! of it is what the app sings by (carve_core::singing, and carve-core's own
//! UTAU instrument), so what the page sings is what the app does.

use std::cell::RefCell;

use carve_core::effects::{Context, KernelEffect, SnippetView};
use carve_core::instruments::utau::{Utau, create_trigger};
use carve_core::singing::layout::{self, Next, Note, Part, Previous, Timing};
use carve_core::singing::pitch::{Line, Shape, hz_for_midi, midi_for_hz, snapped};
use carve_core::singing::utau::{self, Recording};
use carve_core::singing::voicebank::{Kind, Oto, Voicebank, read_name};
use serde_json::{Value, json};

/// The page's request, read: a number it must have, or one that may be null.
struct Request<'a>(&'a Value);

impl Request<'_> {
    fn maybe(&self, key: &str) -> Option<f64> {
        self.0[key].as_f64()
    }

    fn number(&self, key: &str) -> Result<f64, String> {
        self.maybe(key).filter(|v| v.is_finite()).ok_or_else(|| format!("no {key}"))
    }

    // Through Hz and back, as the app's request goes: the last bit of the
    // pitch is then the app's too.
    fn pitch(&self, key: &str) -> Option<f64> {
        self.maybe(key).map(|midi| midi_for_hz(hz_for_midi(midi)))
    }

    fn line(&self) -> Result<Line, String> {
        let note = Shape {
            midi: self.pitch("midi").ok_or("no midi")?,
            from_midi: self.pitch("fromMidi"),
            glide_ms: self.number("portamento")?,
            vibrato: self.number("vibrato")?,
            vibrato_hz: self.number("vibratoRate")?,
            overshoot: self.number("overshoot")?,
            scoop: self.number("scoop")?,
            length_ms: self.number("noteLengthMs")?,
            before_midi: self.maybe("beforeMidi"),
            after_midi: self.maybe("afterMidi"),
            handover_ms: None,
        };
        let next = match self.pitch("nextMidi") {
            None => None,
            Some(midi) => Some((midi, self.number("nextStartMs")?, note.glide_ms)),
        };
        Ok(Line::new(note, next))
    }
}

/// The note a request asks for. The page cut the recording out already where a
/// shortened preutterance enters it.
pub fn sing(recording: &Recording, request: &Value) -> Result<Vec<f32>, String> {
    let r = Request(request);
    utau::sing(
        recording,
        &utau::Request {
            stretch: r.number("stretch")?,
            consonant_ms: r.number("consonantMs")?,
            length_ms: r.number("lengthMs")?.clamp(10.0, 30_000.0),
            preutter_ms: r.number("preutterMs")?,
            anchor_ms: r.number("anchorMs")?,
            fade_in_ms: r.number("fadeInMs")?,
            fade_out_ms: r.number("fadeOutMs")?,
            // The app's gain is a float.
            gain: f64::from(r.number("gain")? as f32),
            line: r.line()?,
            pitch_cents: &[],
            snap: r.number("snap")?,
            gender: r.number("gender")?,
            breath: r.number("breath")?,
            brightness: r.number("brightness")?,
            modulation: r.number("modulation")?,
            normalize: r.number("normalize")?,
        },
    )
}

//==============================================================================
// The voicebank, and a phrase on it

fn text_of<'a>(v: &'a Value, key: &str) -> &'a str {
    v[key].as_str().unwrap_or("")
}

fn list_of<'a>(v: &'a Value, key: &str) -> &'a [Value] {
    v[key].as_array().map_or(&[], Vec::as_slice)
}

/// `{ otos, prefixMap, characterYaml }`: the files' text, an oto.ini's as
/// `{ folder, text }`, the folder from the bank's own.
pub fn read_bank(files: &Value) -> Voicebank {
    let otos: Vec<_> = list_of(files, "otos").iter().map(|oto| (text_of(oto, "folder"), text_of(oto, "text"))).collect();
    Voicebank::new(&otos, text_of(files, "prefixMap"), text_of(files, "characterYaml"))
}

/// What the page shows of a bank and finds its recordings by.
pub fn describe(bank: &Voicebank) -> Value {
    let kind = match bank.kind() {
        Kind::Japanese => "japanese",
        Kind::Arpasing => "arpasing",
        Kind::Korean => "korean",
    };
    let entries: Vec<_> = bank
        .entries()
        .iter()
        .map(|e| {
            let t = &e.times;
            json!({ "alias": e.alias, "oto": e.oto, "wav": e.wav, "offset": t.offset_ms, "consonant": t.consonant_ms,
                    "cutoff": t.cutoff_ms, "preutter": t.preutter_ms, "overlap": t.overlap_ms })
        })
        .collect();
    json!({ "kind": kind, "entries": entries })
}

/// The parts that sing each of `notes` ([{ lyric, midi, lengthMs }], each
/// straight after the one before), in ms from the note's start; none for a
/// note the bank cannot sing.
pub fn lay_out(bank: &Voicebank, notes: &Value) -> Result<Value, String> {
    let read = |note: &Value| {
        let r = Request(note);
        Ok((note["lyric"].as_str().unwrap_or("").to_owned(), r.number("midi")? as i32, r.number("lengthMs")?))
    };
    let notes = notes.as_array().ok_or("no notes")?.iter().map(read).collect::<Result<Vec<_>, String>>()?;
    let laid = notes.iter().enumerate().map(|(i, (lyric, midi, length_ms))| {
        let previous = i.checked_sub(1).map(|p| Previous { lyric: &notes[p].0, length_ms: notes[p].2 });
        let next = notes.get(i + 1).map(|(lyric, midi, _)| Next { lyric, tone: (*midi).into(), start_ms: *length_ms, timing: Timing::default() });
        let note = Note { lyric, tone: (*midi).into(), length_ms: *length_ms, timing: Timing::default(), previous, next };
        let part = |(entry, p): (usize, Part)| {
            json!({ "entry": entry, "anchor": p.anchor_ms, "preutter": p.preutter_ms, "overlap": p.overlap_ms,
                    "end": p.end_ms, "fadeIn": p.fade_in_ms, "fadeOut": p.fade_out_ms })
        };
        layout::lay_out(bank, &note).into_iter().map(part).collect::<Value>()
    });
    Ok(laid.collect())
}

/// What note `i`'s pitch line depends on, of its neighbours and the knobs.
fn line_of(phrase: &Value) -> Result<Value, String> {
    let (notes, style) = (list_of(phrase, "notes"), &phrase["style"]);
    let i = phrase["i"].as_u64().ok_or("no i")? as usize;
    let note = notes.get(i).ok_or("no such note")?;
    let before = i.checked_sub(1).map_or(&Value::Null, |p| &notes[p]["midi"]);
    let after = notes.get(i + 1).map_or(&Value::Null, |n| &n["midi"]);
    Ok(json!({
        "midi": note["midi"], "fromMidi": before, "beforeMidi": before, "afterMidi": after, "nextMidi": after,
        "nextStartMs": note["lengthMs"], "noteLengthMs": note["lengthMs"],
        "portamento": style["portamento"], "vibrato": style["vibrato"], "vibratoRate": style["vibratoRate"],
        "overshoot": style["overshoot"], "scoop": style["scoop"], "snap": style["snap"],
    }))
}

/// One part of `{ part, entry, notes, i, style, fileMs }` as `sing` asks for
/// it: the stretch of the recording to cut out, and how to sing it.
pub fn request_for(asked: &Value) -> Result<Value, String> {
    let (part, entry, style) = (Request(&asked["part"]), Request(&asked["entry"]), &asked["style"]);
    let oto = Oto {
        offset_ms: entry.number("offset")?,
        consonant_ms: entry.number("consonant")?,
        cutoff_ms: entry.number("cutoff")?,
        preutter_ms: entry.number("preutter")?.max(0.0),
        overlap_ms: entry.number("overlap")?,
    };
    let preutter_ms = part.number("preutter")?;
    let region = oto.region(preutter_ms, 1.0, 0.0, Request(asked).number("fileMs")?);
    let length_ms = (preutter_ms + part.number("end")? - part.number("anchor")?).max(10.0);

    let mut request = line_of(asked)?;
    let more = json!({
        "stretch": 1, "consonantMs": region.consonant_ms, "lengthMs": length_ms,
        "preutterMs": preutter_ms, "anchorMs": part.number("anchor")?,
        "fadeInMs": part.number("fadeIn")?.max(0.0), "fadeOutMs": part.number("fadeOut")?.min(length_ms), "gain": 1,
        "gender": style["gender"], "breath": style["breath"], "brightness": style["brightness"],
        "modulation": style["modulation"], "normalize": style["normalize"],
    });
    if let (Value::Object(request), Value::Object(more)) = (&mut request, more) {
        request.extend(more);
    }
    Ok(json!({ "from": region.from_ms, "to": region.to_ms, "request": request }))
}

/// A note's sound and when it starts in the phrase.
pub struct Placed {
    pub audio: Vec<f32>,
    pub fs: f64,
    pub start_sec: f64,
}

/// The phrase, played by the app's UTAU instrument, `gain` its Gain knob.
pub fn play(notes: &[Placed], fs: f64, seconds: f64, gain: f32) -> Vec<f32> {
    const BLOCK: usize = 512;
    let views: Vec<SnippetView> = notes
        .iter()
        .enumerate()
        .map(|(id, n)| SnippetView {
            audio: n.audio.as_ptr(),
            frames: n.audio.len() as i32,
            id: id as i32,
            sample_rate: n.fs,
            hz: 0.0,
            handle: n.audio.as_ptr().cast(),
        })
        .collect();

    let mut singer = Utau::default();
    singer.prepare(fs, BLOCK);

    let mut out = vec![0.0f32; (seconds.clamp(0.0, 120.0) * fs) as usize];
    let mut right = [0.0f32; BLOCK];
    for (k, block) in out.chunks_mut(BLOCK).enumerate() {
        let from = (k * BLOCK) as f64 / fs;
        let to = ((k + 1) * BLOCK) as f64 / fs;
        let mut midi: Vec<_> = notes
            .iter()
            .enumerate()
            .filter(|(_, n)| (from..to).contains(&n.start_sec))
            .map(|(id, n)| (n.start_sec - from, id as i32))
            .collect();
        midi.sort_by(|a, b| a.0.total_cmp(&b.0));
        let triggers: Vec<_> = midi.iter().map(|&(time, id)| create_trigger(time, id, 0.0)).collect();
        // Handed over a block at a time, as the host does: it forgets them after.
        let named: Vec<SnippetView> = midi.iter().map(|&(_, id)| views[id as usize]).collect();
        singer.set_snippets(&named, None);
        let n = block.len();
        let context = Context { midi: &triggers, inputs: &[gain], ..Context::IDLE };
        singer.process_with(&mut [block, &mut right[..n]], &[], &context);
    }
    out
}

//==============================================================================
// The C interface www/help/utau/ calls. Errors go to cw_error_*.

thread_local! {
    static OUT: RefCell<Vec<f32>> = const { RefCell::new(Vec::new()) };
    static TEXT: RefCell<String> = const { RefCell::new(String::new()) };
    static PHRASE: RefCell<Vec<Placed>> = const { RefCell::new(Vec::new()) };
}

fn give(result: Result<Vec<f32>, String>) -> i32 {
    match result {
        Ok(audio) => OUT.with_borrow_mut(|o| {
            *o = audio;
            o.len() as i32
        }),
        Err(e) => {
            crate::fail(e);
            -1
        }
    }
}

/// JSON for the page, or -1.
fn tell(result: Result<Value, String>) -> i32 {
    match result {
        Ok(value) => TEXT.with_borrow_mut(|t| {
            *t = value.to_string();
            t.len() as i32
        }),
        Err(e) => {
            crate::fail(e);
            -1
        }
    }
}

/// What the last call that told something left, in UTF-8.
#[unsafe(no_mangle)]
pub extern "C" fn cu_text() -> *const u8 {
    TEXT.with_borrow(|t| t.as_ptr())
}

/// A bank from its files' text (`read_bank`), or null.
#[unsafe(no_mangle)]
pub extern "C" fn cu_bank_new(files: *const u8, len: usize) -> *mut Voicebank {
    match crate::json(files, len) {
        Ok(files) => Box::into_raw(Box::new(read_bank(&files))),
        Err(e) => {
            crate::fail(e);
            std::ptr::null_mut()
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_bank_free(bank: *mut Voicebank) {
    if !bank.is_null() {
        // SAFETY: from cu_bank_new, given back once.
        drop(unsafe { Box::from_raw(bank) });
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_bank_describe(bank: *const Voicebank) -> i32 {
    // SAFETY: from cu_bank_new, not yet freed.
    tell(unsafe { bank.as_ref() }.map(describe).ok_or("no bank".into()))
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_bank_lay_out(bank: *const Voicebank, notes: *const u8, len: usize) -> i32 {
    // SAFETY: from cu_bank_new, not yet freed.
    let bank = unsafe { bank.as_ref() }.ok_or("no bank".to_owned());
    tell(bank.and_then(|bank| lay_out(bank, &crate::json(notes, len)?)))
}

/// The singer's name in a character.txt; "" for none.
#[unsafe(no_mangle)]
pub extern "C" fn cu_name(character: *const u8, len: usize) -> i32 {
    tell(crate::json(character, len).map(|text| read_name(text.as_str().unwrap_or("")).unwrap_or("").into()))
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_request(asked: *const u8, len: usize) -> i32 {
    tell(crate::json(asked, len).and_then(|asked| request_for(&asked)))
}

/// What the last call that gave a length left.
#[unsafe(no_mangle)]
pub extern "C" fn cu_output() -> *const f32 {
    OUT.with_borrow(|o| o.as_ptr())
}

/// `n` mono samples of a recording taken apart, or null.
#[unsafe(no_mangle)]
pub extern "C" fn cu_analyse(x: *const f64, n: usize, fs: f64) -> *mut Recording {
    // SAFETY: the page passes `n` doubles at `x`.
    let x = if x.is_null() { &[] } else { unsafe { std::slice::from_raw_parts(x, n) } };
    match Recording::new(x, fs) {
        Ok(r) => Box::into_raw(Box::new(r)),
        Err(e) => {
            crate::fail(e);
            std::ptr::null_mut()
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_free(r: *mut Recording) {
    if !r.is_null() {
        // SAFETY: from cu_analyse, given back once.
        drop(unsafe { Box::from_raw(r) });
    }
}

/// The note a JSON request asks for, sung: its length in samples, at the
/// recording's rate, or -1.
#[unsafe(no_mangle)]
pub extern "C" fn cu_sing(r: *const Recording, request: *const u8, len: usize) -> i32 {
    // SAFETY: from cu_analyse, not yet freed.
    let Some(r) = (unsafe { r.as_ref() }) else { return -1 };
    give(crate::json(request, len).and_then(|request| sing(r, &request)))
}

/// The line note `i` of a phrase (`{ notes, i, style }`) is sung on, as MIDI
/// notes, for drawing: `count` of them from `from_ms` (from the note's start), `step_ms` apart.
#[unsafe(no_mangle)]
pub extern "C" fn cu_line(phrase: *const u8, len: usize, from_ms: f64, step_ms: f64, count: usize) -> i32 {
    give(crate::json(phrase, len).and_then(|phrase| {
        let line = line_of(&phrase)?;
        let r = Request(&line);
        let (line, snap) = (r.line()?, r.number("snap")?);
        Ok((0..count).map(|i| snapped(line.at(from_ms + i as f64 * step_ms), snap) as f32).collect())
    }))
}

/// A phrase: cu_phrase_clear, cu_phrase_add for each note's sound, and
/// cu_phrase_play for the whole.
#[unsafe(no_mangle)]
pub extern "C" fn cu_phrase_clear() {
    PHRASE.with_borrow_mut(Vec::clear);
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_phrase_add(audio: *const f32, n: usize, fs: f64, start_sec: f64) {
    if !audio.is_null() {
        // SAFETY: the page passes `n` floats at `audio`.
        let audio = unsafe { std::slice::from_raw_parts(audio, n) }.to_vec();
        PHRASE.with_borrow_mut(|p| p.push(Placed { audio, fs, start_sec }));
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn cu_phrase_play(fs: f64, seconds: f64, gain: f32) -> i32 {
    give(Ok(PHRASE.with_borrow(|p| play(p, fs, seconds, gain))))
}

#[cfg(test)]
mod tests {
    use super::*;

    const FS: f64 = 44100.0;

    fn recording() -> Recording {
        let x: Vec<f64> = (0..(0.6 * FS) as usize)
            .map(|n| {
                let t = n as f64 / FS;
                (1..=8).map(|h| (std::f64::consts::TAU * 220.0 * f64::from(h) * t).sin() / f64::from(h)).sum::<f64>() * 0.05
            })
            .collect();
        Recording::new(&x, FS).unwrap()
    }

    fn request() -> Value {
        json!({ "stretch": 1, "consonantMs": 60, "lengthMs": 700, "preutterMs": 40, "anchorMs": 0,
                "fadeInMs": 5, "fadeOutMs": 30, "gain": 1, "midi": 64, "noteLengthMs": 660,
                "portamento": 40, "vibrato": 0, "vibratoRate": 5.5, "overshoot": 0, "scoop": 0, "snap": 0,
                "gender": 0, "breath": 50, "brightness": 0, "modulation": 0, "normalize": 100 })
    }

    #[test]
    fn a_request_without_a_number_says_which() {
        let mut r = request();
        r["gender"] = Value::Null;
        assert_eq!(sing(&recording(), &r).unwrap_err(), "no gender");
    }

    #[test]
    fn a_phrase_is_laid_out_and_asked_for() {
        let oto = "a.wav=か,20,80,-700,60,20\nb.wav=a か,20,120,-700,100,40";
        let bank = read_bank(&json!({ "otos": [{ "folder": "", "text": oto }] }));
        let notes = json!([{ "lyric": "か", "midi": 57, "lengthMs": 120 }, { "lyric": "ka", "midi": 64, "lengthMs": 400 },
                           { "lyric": "さ", "midi": 60, "lengthMs": 400 }]);
        let laid = lay_out(&bank, &notes).unwrap();
        assert_eq!((laid[0][0]["entry"].as_u64(), laid[1][0]["entry"].as_u64(), laid[2].as_array().unwrap().len()), (Some(0), Some(1), 0));
        // After 120 ms, its 100 ms of preutterance has all it asks for: 60.
        assert_eq!(laid[1][0]["preutter"], 100.0);

        let style = json!({ "gender": 0, "breath": 50, "brightness": 0, "modulation": 0, "normalize": 86, "vibrato": 0,
                            "vibratoRate": 5.5, "portamento": 40, "snap": 0, "overshoot": 0, "scoop": 0 });
        let entry = &describe(&bank)["entries"][1];
        let asked = json!({ "part": laid[1][0], "entry": entry, "notes": notes, "i": 1, "style": style, "fileMs": 800 });
        let cut = request_for(&asked).unwrap();
        assert_eq!((&cut["from"], &cut["to"], &cut["request"]["lengthMs"]), (&json!(20.0), &json!(720.0), &json!(500.0)));
        assert_eq!((&cut["request"]["fromMidi"], &cut["request"]["nextMidi"]), (&json!(57), &json!(60)));
        assert!(sing(&recording(), &cut["request"]).is_ok());
    }

    #[test]
    fn a_phrase_has_its_notes_where_they_were_placed() {
        let audio = sing(&recording(), &request()).unwrap();
        let notes = [Placed { audio: audio.clone(), fs: FS, start_sec: 0.1 }, Placed { audio, fs: FS, start_sec: 1.0 }];
        let y = play(&notes, FS, 2.0, 1.0);
        let loud = |from: f64, to: f64| y[(from * FS) as usize..(to * FS) as usize].iter().any(|v| v.abs() > 0.02);
        assert_eq!(y.len(), 88200);
        assert!(!loud(0.0, 0.099) && loud(0.2, 0.7) && !loud(0.82, 0.99) && loud(1.1, 1.6) && !loud(1.75, 2.0));
    }
}
