//! Opening another document: its tracks may have the same ids as the song
//! playing now (the same file opened again, or a copy of it). Nothing the old
//! song still sounds may carry on into it.

use carve_core::player::{self, Session};
use carve_core::song::Song;

const RATE: f64 = 44100.0;
const BLOCK: usize = 512;

/// A track with this id and no notes: only live keys sound.
fn document() -> Song {
    Song::from_json(
        r#"{ "bpm": 120, "tail": 0, "tracks": [ { "id": "lead", "instrument": { "type": "testTone", "release": 0.001 },
              "clips": [ { "start": 0, "length": 64, "notes": [] } ] } ] }"#,
    )
    .unwrap()
}

fn run(c: &mut Session, p: &mut player::Player, samples: usize) -> Vec<f32> {
    let mut out = vec![0.0; samples];
    let mut r = vec![0.0; BLOCK];
    for chunk in out.chunks_mut(BLOCK) {
        let n = chunk.len();
        p.process(chunk, &mut r[..n]);
        c.controller().collect_garbage();
    }
    out
}

fn rms(s: &[f32]) -> f32 {
    (s.iter().map(|x| x * x).sum::<f32>() / s.len().max(1) as f32).sqrt()
}

/// A key struck and never released (its release lost), then the same
/// document loaded again, with or without `start_over` first.
fn stuck_key_after_reopening(start_over: bool) -> f32 {
    let (c, mut p) = player::new(BLOCK);
    let mut s = Session::new(c, RATE, BLOCK);
    s.load(&document()).unwrap();
    s.live("lead", 60, Some(0.8)).unwrap();
    assert!(rms(&run(&mut s, &mut p, 4096)) > 0.01, "the key did not sound");

    if start_over {
        s.start_over();
    }
    s.load(&document()).unwrap();
    let after = run(&mut s, &mut p, 8192);
    rms(&after[4410..])
}

#[test]
fn a_stuck_key_does_not_sound_on_into_another_document() {
    assert_eq!(stuck_key_after_reopening(true), 0.0, "the stuck key sounds on in the document opened next");
}

#[test]
fn an_edit_of_the_same_document_still_plays_on() {
    // The reason tracks are taken over at all: an edit must not cut what is
    // sounding. A held key carries on through a load without `start_over`.
    assert!(stuck_key_after_reopening(false) > 0.01);
}
