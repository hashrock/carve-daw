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

/// The song's note and a stuck key sound while it plays; the sound is reset
/// (the app's Reset Sound: `start_over`, then the same song loaded).
#[test]
fn a_reset_silences_what_sounds_without_a_click_and_plays_on() {
    let song = Song::from_json(
        r#"{ "bpm": 120, "tail": 0, "tracks": [ { "id": "lead", "instrument": { "type": "testTone", "release": 0.001 },
              "clips": [ { "start": 0, "length": 64, "notes": [ { "beat": 0, "length": 3, "note": 69 }, { "beat": 4, "length": 1, "note": 69 } ] } ] } ] }"#,
    )
    .unwrap();
    let (c, mut p) = player::new(BLOCK);
    let mut s = Session::new(c, RATE, BLOCK);
    s.load(&song).unwrap();
    s.controller().play().unwrap();
    s.live("lead", 60, Some(0.8)).unwrap();
    let before = run(&mut s, &mut p, 60 * BLOCK);
    let biggest_step = |x: &[f32]| x.windows(2).map(|w| (w[1] - w[0]).abs()).fold(0.0, f32::max);

    s.start_over();
    s.load(&song).unwrap();
    let at = s.controller().status().position();
    // To beat 4 (2 s), where the next note starts.
    let after = run(&mut s, &mut p, 2 * RATE as usize - 60 * BLOCK);
    assert!(rms(&before[40 * BLOCK..]) > 0.01);
    assert!(after[4 * BLOCK..].iter().all(|x| *x == 0.0), "something sounds on");
    let mut seam = before[before.len() - BLOCK..].to_vec();
    seam.extend(&after[..BLOCK]);
    assert!(biggest_step(&seam) < 1.2 * biggest_step(&before), "a click: {} against {}", biggest_step(&seam), biggest_step(&before));

    assert!(s.controller().status().is_playing());
    assert_eq!(s.controller().status().position(), at + after.len() as u64);
    assert!(rms(&run(&mut s, &mut p, 8192)) > 0.01, "the next note did not sound");
}
