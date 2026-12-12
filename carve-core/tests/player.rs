use carve_core::player::{self, Arrangement};
use carve_core::song::Song;

const RATE: f64 = 44100.0;

fn tone_song(notes: &str) -> Song {
    Song::from_json(&format!(
        r#"{{ "bpm": 120, "tail": 0, "tracks": [ {{ "instrument": {{ "type": "testTone", "release": 0.001 }},
              "clips": [ {{ "start": 0, "length": 64, "notes": [ {notes} ] }} ] }} ] }}"#
    ))
    .unwrap()
}

fn arrangement(song: &Song, max_block: usize) -> Arrangement {
    Arrangement::prepare(song, RATE, max_block).unwrap()
}

/// Runs the player for `samples` in blocks of `block`, with no allocation
/// allowed (debug builds abort if any happens).
fn run(p: &mut player::Player, samples: usize, block: usize) -> Vec<f32> {
    let mut out = vec![0.0; samples];
    let mut r = vec![0.0; block];
    for chunk in out.chunks_mut(block) {
        let n = chunk.len();
        assert_no_alloc::assert_no_alloc(|| p.process(chunk, &mut r[..n]));
    }
    out
}

fn rms(s: &[f32]) -> f32 {
    (s.iter().map(|x| x * x).sum::<f32>() / s.len().max(1) as f32).sqrt()
}

#[test]
fn silent_until_play_and_stop_releases() {
    // One long note from beat 0.
    let song = tone_song(r#"{ "beat": 0, "length": 32, "note": 69 }"#);
    let (mut c, mut p) = player::new(512);
    c.replace(arrangement(&song, 512)).unwrap();

    assert!(run(&mut p, 2048, 512).iter().all(|s| *s == 0.0), "nothing before play");
    assert_eq!(c.status().position(), 0);

    c.play().unwrap();
    let playing = run(&mut p, 4096, 512);
    assert!(rms(&playing) > 0.01);
    assert!(c.status().is_playing());
    assert_eq!(c.status().position(), 4096);

    c.stop().unwrap();
    // 1 ms release: silent well within the next 0.1 s.
    let after = run(&mut p, 8192, 512);
    assert!(after[4410..].iter().all(|s| *s == 0.0), "stop leaves the note ringing");
    assert_eq!(c.status().position(), 4096, "stop keeps the position");
}

#[test]
fn loop_repeats_exactly_and_releases_at_the_jump() {
    // A note held over the loop's end: it must be released at the jump, and
    // each pass must sound the same.
    let song = tone_song(r#"{ "beat": 0, "length": 0.25, "note": 69 }, { "beat": 0.5, "length": 4, "note": 72 }"#);
    let loop_len = 22050; // one beat at 120 bpm
    let (mut c, mut p) = player::new(512);
    c.replace(arrangement(&song, 512)).unwrap();
    c.set_loop(Some((0, loop_len))).unwrap();
    c.play().unwrap();

    // An odd block size, so the loop's end falls mid-block.
    let out = run(&mut p, loop_len as usize * 4, 300);
    let pass = loop_len as usize;
    // Passes 2..4 start from the same state (everything released, tone
    // phases reset by the new note-on), so they are identical.
    assert_eq!(&out[pass..2 * pass], &out[2 * pass..3 * pass]);
    assert_eq!(&out[2 * pass..3 * pass], &out[3 * pass..4 * pass]);
    assert!(c.status().position() < loop_len);
}

#[test]
fn loop_shorter_than_a_block_does_not_allocate() {
    let song = tone_song(r#"{ "beat": 0, "length": 0.001, "note": 60 }"#);
    let (mut c, mut p) = player::new(512);
    c.replace(arrangement(&song, 512)).unwrap();
    c.set_loop(Some((0, 7))).unwrap();
    c.play().unwrap();
    run(&mut p, 512 * 20, 512); // many wraps a block: must neither allocate nor panic
}

#[test]
fn seek_strikes_the_notes_under_way() {
    // As tracktion's MIDI clips do: a note sounding where playback starts is
    // struck again 0.1 ms in (4 samples at 44.1 kHz); one ending within that
    // is not.
    let song = tone_song(
        r#"{ "beat": 0, "length": 8, "note": 60 }, { "beat": 1, "length": 1.00005, "note": 62 }, { "beat": 4, "length": 1, "note": 64 }"#,
    );
    let (mut c, mut p) = player::new(512);
    c.replace(arrangement(&song, 512)).unwrap();
    c.seek(22050 * 2).unwrap(); // beat 2: inside the first note; the second ends 1 sample on
    c.play().unwrap();
    let out = run(&mut p, 22050 * 3, 512);
    assert!(out[..4].iter().all(|s| *s == 0.0), "struck before tracktion would");
    assert!(rms(&out[4..22050]) > 0.01, "the note under way was not struck again");

    // Only one note: the same as playing it from its start, on a fresh player.
    let alone = tone_song(r#"{ "beat": 0, "length": 8, "note": 60 }"#);
    let (mut c, mut p) = player::new(512);
    c.replace(arrangement(&alone, 512)).unwrap();
    c.play().unwrap();
    let from_start = run(&mut p, 22050, 512);
    assert_eq!(&out[4..2048], &from_start[..2044]);

    // Stopping and playing again strikes it again too.
    let (mut c, mut p) = player::new(512);
    c.replace(arrangement(&alone, 512)).unwrap();
    c.seek(22050).unwrap();
    c.play().unwrap();
    run(&mut p, 512, 512);
    c.stop().unwrap();
    run(&mut p, 512 * 8, 512);
    c.play().unwrap();
    let again = run(&mut p, 2048, 512);
    assert_eq!(&again[4..2048], &from_start[..2044]);
}

#[test]
fn replace_while_playing_hands_the_old_song_back() {
    let song = tone_song(r#"{ "beat": 0, "length": 32, "note": 69 }"#);
    let (mut c, mut p) = player::new(512);
    c.replace(arrangement(&song, 512)).unwrap();
    c.play().unwrap();
    run(&mut p, 4096, 512);
    for _ in 0..200 {
        // More swaps than either queue holds: the controller must keep
        // collecting, and the player must never free one.
        c.replace(arrangement(&song, 512)).unwrap();
        run(&mut p, 512, 512);
    }
    c.collect_garbage();
    assert_eq!(c.status().leaked(), 0);
    assert_eq!(c.status().position(), 4096 + 200 * 512, "the swap kept the position");
}

#[test]
fn device_block_size_does_not_change_the_sound() {
    // Every instrument but the test tone has control-rate work keyed to block
    // boundaries, as in the C++; the tone has none, so any block size the
    // device asks for gives the export's samples.
    let song = tone_song(r#"{ "beat": 0, "length": 1, "note": 60 }, { "beat": 0.75, "length": 1, "note": 67 }"#);
    let reference = {
        let (mut c, mut p) = player::new(512);
        c.replace(arrangement(&song, 512)).unwrap();
        c.play().unwrap();
        run(&mut p, 50000, 512)
    };
    for block in [1, 64, 441, 512] {
        let (mut c, mut p) = player::new(512);
        c.replace(arrangement(&song, 512)).unwrap();
        c.play().unwrap();
        assert_eq!(run(&mut p, 50000, block), reference, "block {block}");
    }
}

#[test]
fn an_audio_clip_is_silent_while_the_song_is_stopped() {
    // A second of a 441 Hz sine as a 16-bit WAV, played from the song's start.
    let wav = std::env::temp_dir().join(format!("carve-core-stopped-{}.wav", std::process::id()));
    let frames: Vec<i16> = (0..44100).map(|i| ((i as f32 * 0.0628).sin() * 12000.0) as i16).collect();
    let data = (frames.len() * 2) as u32;
    let mut bytes = Vec::new();
    for chunk in [&b"RIFF"[..], &(36 + data).to_le_bytes(), b"WAVEfmt ", &16u32.to_le_bytes(), &1u16.to_le_bytes(), &1u16.to_le_bytes(), &44100u32.to_le_bytes(), &88200u32.to_le_bytes(), &2u16.to_le_bytes(), &16u16.to_le_bytes(), b"data", &data.to_le_bytes()] {
        bytes.extend_from_slice(chunk);
    }
    for f in &frames {
        bytes.extend_from_slice(&f.to_le_bytes());
    }
    std::fs::write(&wav, bytes).unwrap();
    let song = Song::from_json(&format!(
        r#"{{ "bpm": 120, "tail": 0, "tracks": [ {{ "instrument": {{ "type": "silence" }}, "clips": [],
              "audioClips": [ {{ "start": 0, "length": 1, "file": {:?} }} ] }} ] }}"#,
        wav.to_str().unwrap()
    ))
    .unwrap();
    let (mut c, mut p) = player::new(512);
    c.replace(arrangement(&song, 512)).unwrap();

    // Stopped half way into the clip: the playhead does not move, and the
    // clip must not repeat the block under it.
    c.seek(22050).unwrap();
    let stopped = run(&mut p, 4096, 512);
    c.play().unwrap();
    let playing = run(&mut p, 4096, 512);
    c.stop().unwrap();
    let after = run(&mut p, 4096, 512);
    let _ = std::fs::remove_file(&wav);
    assert!(stopped.iter().all(|s| *s == 0.0), "the clip sounds while stopped");
    assert!(rms(&playing) > 0.01, "the clip did not play");
    assert!(after.iter().all(|s| *s == 0.0), "the clip sounds after the stop");
}
