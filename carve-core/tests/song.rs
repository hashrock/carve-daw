use carve_core::song::Song;

fn song(json: &str) -> Song {
    Song::from_json(json).unwrap()
}

#[test]
fn loop_repeats_and_cuts_at_clip_end() {
    let s = song(r#"{ "bpm": 120, "tracks": [ { "instrument": { "type": "testTone" }, "clips": [
        { "start": 4, "length": 5, "loop": 2, "notes": [
            { "beat": 0, "length": 1, "note": 60 },
            { "beat": 1.5, "length": 1, "note": 62 },
            { "beat": 2.5, "length": 1, "note": 64 } ] } ] } ] }"#);
    let notes = Song::clip_notes(&s.tracks[0].clips[0]);
    let got: Vec<(f64, f64, u8)> = notes.iter().map(|n| (n.beat, n.length, n.note)).collect();
    // The note at 2.5 is past the 2-beat loop and never plays; the third
    // repeat's 62 would start at 4+5.5, past the clip's end, so it is dropped.
    assert_eq!(got, vec![(4.0, 1.0, 60), (5.5, 1.0, 62), (6.0, 1.0, 60), (7.5, 1.0, 62), (8.0, 1.0, 60)]);
}

#[test]
fn rejects_bad_input() {
    for bad in [
        r#"{ "bpm": 0, "tracks": [] }"#,
        r#"{ "bpm": 120, "tracks": [], "extra": 1 }"#,
        r#"{ "bpm": 120, "tracks": [ { "instrument": {}, "clips": [ { "start": 0, "length": 1, "loop": 0, "notes": [] } ] } ] }"#,
        r#"{ "bpm": 120, "tracks": [ { "instrument": {}, "clips": [ { "start": 0, "length": 1, "notes": [ { "beat": 0, "length": 1, "note": 128 } ] } ] } ] }"#,
    ] {
        assert!(Song::from_json(bad).is_err(), "{bad}");
    }
}

#[test]
fn render_is_deterministic_and_note_lands_on_its_sample() {
    let json = r#"{ "bpm": 120, "tail": 0.1, "tracks": [ { "instrument": { "type": "testTone" }, "clips": [
        { "start": 1, "length": 1, "notes": [ { "beat": 0, "length": 0.5, "note": 69 } ] } ] } ] }"#;
    let a = carve_core::render::render(&song(json)).unwrap();
    let b = carve_core::render::render(&song(json)).unwrap();
    assert_eq!(a.left, b.left);
    // Beat 1 at 120 bpm / 44.1k is sample 22050: silent before, sound from there.
    assert!(a.left[..22050].iter().all(|s| *s == 0.0));
    assert!(a.left[22051] != 0.0);
}

#[test]
fn unknown_instrument_is_an_error() {
    let s = song(r#"{ "bpm": 120, "tracks": [ { "name": "X", "instrument": { "type": "nope" } } ] }"#);
    let err = carve_core::render::render(&s).err().unwrap();
    assert!(err.contains("unknown instrument type 'nope'"), "{err}");
}
