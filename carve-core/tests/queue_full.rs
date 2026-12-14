//! What the player does when its command queue fills: the audio thread has
//! stopped taking commands for a while (a device being switched, a machine
//! asleep, a rate change) while the UI kept sending them (a playhead dragged,
//! keys played on a MIDI keyboard). Once the device runs again, a stop and a
//! key's release sent during the stall must still take effect.

use carve_core::player::{self, Arrangement};
use carve_core::song::Song;

const RATE: f64 = 44100.0;
const BLOCK: usize = 512;

fn tone_song() -> Song {
    Song::from_json(
        r#"{ "bpm": 120, "tail": 0, "tracks": [ { "instrument": { "type": "testTone", "release": 0.001 },
              "clips": [ { "start": 0, "length": 64, "notes": [ { "beat": 0, "length": 128, "note": 69 } ] } ] } ] }"#,
    )
    .unwrap()
}

/// A song whose one track has no notes: only live keys sound.
fn silent_song() -> Song {
    Song::from_json(
        r#"{ "bpm": 120, "tail": 0, "tracks": [ { "instrument": { "type": "testTone", "release": 0.001 },
              "clips": [ { "start": 0, "length": 64, "notes": [] } ] } ] }"#,
    )
    .unwrap()
}

fn run(p: &mut player::Player, samples: usize) -> Vec<f32> {
    let mut out = vec![0.0; samples];
    let mut r = vec![0.0; BLOCK];
    for chunk in out.chunks_mut(BLOCK) {
        let n = chunk.len();
        p.process(chunk, &mut r[..n]);
    }
    out
}

/// The device running again, with the UI timer collecting after each block
/// (what `carve_engine_position` does in the app).
fn resume(c: &mut player::Controller, p: &mut player::Player, samples: usize) -> Vec<f32> {
    let mut out = Vec::with_capacity(samples);
    while out.len() < samples {
        out.extend(run(p, BLOCK.min(samples - out.len())));
        c.collect_garbage();
    }
    out
}

fn rms(s: &[f32]) -> f32 {
    (s.iter().map(|x| x * x).sum::<f32>() / s.len().max(1) as f32).sqrt()
}

/// Sends seeks, as a dragged playhead does, until the queue refuses one.
fn fill_with_seeks(c: &mut player::Controller) -> usize {
    let mut sent = 0;
    while c.waiting() == 0 {
        c.seek(sent as u64 * 100).unwrap();
        sent += 1;
    }
    sent
}

#[test]
fn a_stop_sent_while_the_queue_is_full_still_stops() {
    let (mut c, mut p) = player::new(BLOCK);
    c.replace(Arrangement::prepare(&tone_song(), RATE, BLOCK).unwrap()).unwrap();
    c.play().unwrap();
    assert!(rms(&run(&mut p, 4096)) > 0.01);

    // The device stalls; the playhead is dragged, then the user presses stop.
    fill_with_seeks(&mut c);
    let stop = c.stop();

    // The device comes back.
    let after = resume(&mut c, &mut p, 8192);
    assert!(!c.status().is_playing(), "still playing after a stop pressed during the stall (stop returned {stop:?})");
    assert!(after[4410..].iter().all(|s| *s == 0.0), "still sounding after the stop");
}

#[test]
fn a_live_release_sent_while_the_queue_is_full_still_releases() {
    let (mut c, mut p) = player::new(BLOCK);
    c.replace(Arrangement::prepare(&silent_song(), RATE, BLOCK).unwrap()).unwrap();

    // A key goes down and is heard.
    c.live(0, 60, Some(0.8)).unwrap();
    assert!(rms(&run(&mut p, 4096)) > 0.01, "the live key did not sound");

    // The device stalls; the playhead is dragged meanwhile (a seek leaves
    // live keys alone), then the key is let go.
    fill_with_seeks(&mut c);
    let release = c.live(0, 60, None);

    // The device comes back: nothing should be left sounding.
    let after = resume(&mut c, &mut p, 8192);
    assert!(rms(&after[4410..]) == 0.0, "key 60 is stuck on (its release returned {release:?})");
}

#[test]
fn the_backlog_keeps_only_what_still_changes_anything() {
    let (mut c, mut p) = player::new(BLOCK);
    c.replace(Arrangement::prepare(&tone_song(), RATE, BLOCK).unwrap()).unwrap();
    fill_with_seeks(&mut c);
    // A long drag of the playhead during the stall: one seek waits, not
    // thousands.
    for i in 0..10_000 {
        c.seek(i).unwrap();
    }
    assert_eq!(c.waiting(), 1);
    // Many edits, a seek after each: every song waits (the next was
    // prepared against it), each with its seek.
    for _ in 0..50 {
        c.replace(Arrangement::prepare(&tone_song(), RATE, BLOCK).unwrap()).unwrap();
        c.seek(44100).unwrap();
    }
    assert_eq!(c.waiting(), 101);

    // The device comes back and the UI timer runs: everything goes through,
    // in order, and the last seek wins.
    resume(&mut c, &mut p, 4 * BLOCK);
    assert_eq!(c.waiting(), 0);
    assert_eq!(c.status().position(), 44100);
    assert_eq!(c.status().leaked(), 0);
}

/// A song of testTone tracks with these ids, each with a long note.
fn tracks_song(ids: &[&str]) -> Song {
    let tracks: Vec<String> = ids
        .iter()
        .map(|id| {
            format!(
                r#"{{ "id": "{id}", "instrument": {{ "type": "testTone", "release": 0.001 }},
                     "clips": [ {{ "start": 0, "length": 64, "notes": [ {{ "beat": 0, "length": 128, "note": 69 }} ] }} ] }}"#
            )
        })
        .collect();
    Song::from_json(&format!(r#"{{ "bpm": 120, "tail": 0, "tracks": [ {} ] }}"#, tracks.join(","))).unwrap()
}

#[test]
fn an_edit_waiting_behind_another_takes_over_from_the_song_before_it() {
    // Each load is prepared against the one before it: the second edit's
    // new track takes over the instrument the first edit made for it. Both
    // wait while the device is stalled; neither may be lost in between.
    let (c, mut p) = player::new(BLOCK);
    let mut s = player::Session::new(c, RATE, BLOCK);
    s.load(&tracks_song(&["a"])).unwrap();
    s.controller().play().unwrap();
    run(&mut p, 4096);

    fill_with_seeks(s.controller());
    s.load(&tracks_song(&["a", "b"])).unwrap();
    s.load(&tracks_song(&["b", "a"])).unwrap();

    let mut out = Vec::new();
    for _ in 0..8 {
        out.extend(run(&mut p, BLOCK));
        s.controller().collect_garbage();
    }
    assert_eq!(s.controller().waiting(), 0);
    assert_eq!(s.controller().status().missing_instruments(), 0, "a track found no instrument to take over");
}
