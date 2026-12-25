//! The Wavetable as a song drives it: no allocation while rendering (debug
//! builds check), the same samples every time, voices that end. How it sounds
//! (pitch, aliasing, the filter) is tests/WavetableTests.cpp's.

use carve_core::event::{Event, TimedEvent};
use carve_core::instrument::Instrument;
use carve_core::instruments::wavetable::{Wavetable, settings};

const BLOCK: usize = 512;

fn on(offset: usize, note: u8) -> TimedEvent {
    TimedEvent { offset, event: Event::NoteOn { note, velocity: Event::velocity_from_midi(100) } }
}
fn off(offset: usize, note: u8) -> TimedEvent {
    TimedEvent { offset, event: Event::NoteOff { note } }
}
fn cc(offset: usize, number: u8, value: u8) -> TimedEvent {
    TimedEvent { offset, event: Event::Controller { number, value } }
}

/// Renders `blocks` blocks, `events(b)` the events of block b; returns the
/// left channel. The render runs under assert_no_alloc: in a debug build an
/// allocation aborts the test.
fn render(spec: serde_json::Value, blocks: usize, events: impl Fn(usize) -> Vec<TimedEvent>) -> (Vec<f32>, Wavetable) {
    let mut inst = Wavetable::new(&settings::from_spec(&spec).unwrap());
    inst.prepare(44100.0, BLOCK);
    let mut out = vec![0.0f32; blocks * BLOCK];
    let mut right = vec![0.0f32; BLOCK];
    for b in 0..blocks {
        let ev = events(b);
        let left = &mut out[b * BLOCK..(b + 1) * BLOCK];
        assert_no_alloc::assert_no_alloc(|| inst.render(&ev, left, &mut right));
    }
    (out, inst)
}

/// Everything at once: unison, both oscs, sub, noise, filter, the matrix,
/// mono and poly, the pedal, bend, the mod wheel, stealing.
fn busy(mono: bool) -> serde_json::Value {
    serde_json::json!({
        "type": "wavetable",
        "oscA": { "voices": 16, "warp": "fm", "warpAmount": 0.3 },
        "oscB": { "on": true, "table": "Hiss", "voices": 5, "warp": "feedback", "warpAmount": 0.5 },
        "subOn": true, "noiseOn": true, "filter": "lp24", "drive": 0.5,
        "lfo1": { "shape": "sampleHold", "rateHz": 20 },
        "mod": [ { "source": "lfo1", "dest": "cutoff", "amount": 0.2 }, { "source": "modWheel", "dest": "aPosition", "amount": 0.5 } ],
        "polyphony": if mono { 1 } else { 4 }, "legato": mono, "glide": 0.05,
        "amp": { "release": 0.2 }
    })
}

fn busy_events(b: usize) -> Vec<TimedEvent> {
    let note = 36 + (b * 5 % 48) as u8;
    let mut ev = vec![off(0, note.wrapping_sub(5).max(36)), on(3, note), on(100, note + 7)];
    if b % 4 == 1 {
        ev.push(cc(200, 64, 127));
    }
    if b % 4 == 3 {
        ev.push(cc(200, 64, 0));
    }
    ev.push(TimedEvent { offset: 300, event: Event::PitchBend((b % 7) as f32 / 7.0 - 0.5) });
    ev.push(cc(400, 1, (b * 13 % 128) as u8));
    ev.push(off(500, note + 7));
    ev
}

#[test]
fn renders_without_allocating() {
    for mono in [false, true] {
        let (out, _) = render(busy(mono), 60, busy_events);
        assert!(out.iter().all(|x| x.is_finite()));
        assert!(out.iter().any(|x| x.abs() > 0.01), "mono {mono}: silent");
    }
}

#[test]
fn same_samples_every_time() {
    let (a, _) = render(busy(false), 30, busy_events);
    let (b, _) = render(busy(false), 30, busy_events);
    assert!(a.iter().zip(&b).all(|(x, y)| x.to_bits() == y.to_bits()));
}

#[test]
fn voices_end_after_release() {
    let spec = serde_json::json!({ "type": "wavetable", "amp": { "release": 0.05 } });
    let (out, inst) = render(spec, 40, |b| match b {
        0 => vec![on(0, 60), on(0, 64)],
        4 => vec![off(10, 60), off(10, 64)],
        _ => vec![],
    });
    assert_eq!(inst.voice_count(), 0);
    assert!(out[..4 * BLOCK].iter().any(|x| x.abs() > 0.01));
    assert!(out[30 * BLOCK..].iter().all(|&x| x == 0.0));
}

#[test]
fn mono_keeps_one_voice() {
    let spec = serde_json::json!({ "type": "wavetable", "polyphony": 1, "legato": true, "glide": 0.1 });
    let (_, inst) = render(spec, 8, |b| vec![on(b * 7, 48 + b as u8)]);
    assert_eq!(inst.voice_count(), 1);
}

#[test]
fn polyphony_is_a_limit() {
    // Past the polyphony the oldest fades out in 4 ms: a block later only
    // the newest two remain.
    let spec = serde_json::json!({ "type": "wavetable", "polyphony": 2 });
    let (_, inst) = render(spec, 3, |b| if b == 0 { vec![on(0, 60), on(1, 64), on(2, 67), on(3, 71)] } else { vec![] });
    assert_eq!(inst.voice_count(), 2);
}

#[test]
fn sustain_pedal_holds_notes() {
    let spec = serde_json::json!({ "type": "wavetable", "amp": { "release": 0.01 } });
    let (_, held) = render(spec.clone(), 20, |b| match b {
        0 => vec![cc(0, 64, 127), on(1, 60)],
        1 => vec![off(0, 60)],
        _ => vec![],
    });
    assert_eq!(held.voice_count(), 1);
    let (_, released) = render(spec, 20, |b| match b {
        0 => vec![cc(0, 64, 127), on(1, 60)],
        1 => vec![off(0, 60)],
        2 => vec![cc(0, 64, 0)],
        _ => vec![],
    });
    assert_eq!(released.voice_count(), 0);
}

#[test]
fn registered_as_wavetable() {
    assert!(carve_core::instruments::type_names().any(|n| n == "wavetable"));
    assert!(carve_core::instruments::create(&serde_json::json!({ "type": "wavetable", "oscA": { "table": "Bell" } })).is_ok());
}
