//! Editing a song while it plays: what carve-daw's EditSync must get right
//! for tracktion, checked here for the player.

use carve_core::player::{self, Reuse, Session, TempoMap};
use carve_core::song::Song;

const RATE: f64 = 44100.0;
const BLOCK: usize = 512;

fn song(json: &str) -> Song {
    Song::from_json(json).unwrap()
}

/// A song with every instrument type, so takeovers are checked on real DSP.
fn band(extra_pad_note: &str, kick_level: f64) -> Song {
    song(&format!(
        r#"{{ "bpm": 120, "tail": 1, "tracks": [
        {{ "id": "pad", "instrument": {{ "type": "wavetable", "oscA": {{ "voices": 3 }}, "filter": "lp24", "cutoff": 2000 }},
           "clips": [ {{ "start": 0, "length": 16, "notes": [
              {{ "beat": 0, "length": 8, "note": 60 }}, {{ "beat": 0, "length": 8, "note": 64 }} {extra_pad_note} ] }} ] }},
        {{ "id": "drums", "instrument": {{ "type": "drumSynth", "kickLevel": {kick_level} }},
           "clips": [ {{ "start": 0, "length": 16, "loop": 1, "notes": [
              {{ "beat": 0, "length": 0.25, "note": 36 }}, {{ "beat": 0.5, "length": 0.25, "note": 42 }} ] }} ] }},
        {{ "id": "kick", "instrument": {{ "type": "gabberKick", "preset": 0 }}, "volumeDb": -12,
           "clips": [ {{ "start": 0, "length": 16, "loop": 2, "notes": [ {{ "beat": 0, "length": 0.5, "note": 36 }} ] }} ] }},
        {{ "id": "tone", "instrument": {{ "type": "testTone", "release": 0.01 }},
           "clips": [ {{ "start": 0, "length": 16, "notes": [ {{ "beat": 1, "length": 6, "note": 72 }} ] }} ] }}
        ] }}"#
    ))
}

struct Rig {
    session: Session,
    player: player::Player,
}

fn rig(s: &Song) -> Rig {
    let (c, p) = player::new(BLOCK);
    let mut session = Session::new(c, RATE, BLOCK);
    session.load(s).unwrap();
    session.controller().play().unwrap();
    Rig { session, player: p }
}

impl Rig {
    /// `samples` of left channel, never allocating on the "audio thread".
    fn run(&mut self, samples: usize) -> Vec<f32> {
        let mut l = vec![0.0; samples];
        let mut r = vec![0.0; BLOCK];
        for chunk in l.chunks_mut(BLOCK) {
            let n = chunk.len();
            assert_no_alloc::assert_no_alloc(|| self.player.process(chunk, &mut r[..n]));
        }
        l
    }
}

#[test]
fn reloading_an_unchanged_song_every_block_changes_nothing() {
    let s = band("", 0.0);
    let reference = rig(&s).run(RATE as usize * 4);

    let mut r = rig(&s);
    let mut out = Vec::new();
    for _ in 0..(RATE as usize * 4).div_ceil(BLOCK) {
        assert_eq!(r.session.load(&s).unwrap(), Reuse { kept: 4, updated: 0, created: 0 });
        out.extend(r.run(BLOCK));
    }
    out.truncate(reference.len());
    // Every instrument kept, voices and all: not one sample differs.
    assert_eq!(out, reference);
    assert_eq!(r.session.controller().status().missing_instruments(), 0);
}

#[test]
fn an_edit_elsewhere_does_not_disturb_held_notes() {
    // Add a note far ahead while the pad's chord is held: everything up to
    // that note must sound exactly as if nothing had been edited.
    let before = band("", 0.0);
    let after = band(r#", { "beat": 12, "length": 1, "note": 67 }"#, 0.0);
    let reference = rig(&before).run(RATE as usize * 5);

    let mut r = rig(&before);
    let mut out = r.run(RATE as usize * 2);
    assert_eq!(r.session.load(&after).unwrap(), Reuse { kept: 4, updated: 0, created: 0 });
    out.extend(r.run(RATE as usize * 3));
    assert_eq!(out, reference);
}

#[test]
fn deleting_a_held_note_releases_it() {
    // Only the tone track: its held note (beats 1..7) is deleted at 2 s.
    let held = song(r#"{ "bpm": 120, "tracks": [ { "id": "t", "instrument": { "type": "testTone", "release": 0.01 },
        "clips": [ { "start": 0, "length": 16, "notes": [ { "beat": 1, "length": 6, "note": 72 } ] } ] } ] }"#);
    let deleted = song(r#"{ "bpm": 120, "tracks": [ { "id": "t", "instrument": { "type": "testTone", "release": 0.01 },
        "clips": [ { "start": 0, "length": 16, "notes": [] } ] } ] }"#);
    let mut r = rig(&held);
    let sounding = r.run(RATE as usize * 2);
    assert!(sounding[RATE as usize..].iter().any(|s| s.abs() > 0.01));
    r.session.load(&deleted).unwrap();
    let after = r.run(RATE as usize);
    // 10 ms release, then silence: not a stuck note.
    assert!(after[RATE as usize / 50..].iter().all(|s| *s == 0.0), "the deleted note kept sounding");
}

#[test]
fn moving_a_held_note_releases_it_and_keeping_it_does_not() {
    let at = |len: f64| {
        song(&format!(
            r#"{{ "bpm": 120, "tracks": [ {{ "id": "t", "instrument": {{ "type": "testTone", "release": 0.01 }},
            "clips": [ {{ "start": 0, "length": 16, "notes": [ {{ "beat": 0, "length": {len}, "note": 72 }} ] }} ] }} ] }}"#
        ))
    };
    // Shortened to end before now (beat 4 = 2 s): released at once.
    let mut r = rig(&at(8.0));
    r.run(RATE as usize * 2);
    r.session.load(&at(3.0)).unwrap();
    assert!(r.run(RATE as usize)[RATE as usize / 50..].iter().all(|s| *s == 0.0));

    // Lengthened: keeps sounding past where it used to end (beat 8 = 4 s).
    let mut r = rig(&at(8.0));
    r.run(RATE as usize * 2);
    r.session.load(&at(12.0)).unwrap();
    let out = r.run(RATE as usize * 3);
    assert!(out[RATE as usize * 2 + 4410..].iter().any(|s| s.abs() > 0.01), "lengthened note ended at its old end");
}

#[test]
fn a_parameter_change_updates_without_rebuilding() {
    let quiet = band("", -24.0);
    let loud = band("", 6.0);
    let mut r = rig(&quiet);
    r.run(RATE as usize);
    assert_eq!(r.session.load(&loud).unwrap(), Reuse { kept: 3, updated: 1, created: 0 });

    // Same as playing `loud` from the start with the drums' voices carried:
    // the next kick (beat 2 = 1 s) is at the new level, so the louder version
    // must be louder from there.
    let after = r.run(RATE as usize);
    let mut q = rig(&quiet);
    q.run(RATE as usize);
    let quiet_after = q.run(RATE as usize);
    let peak = |s: &[f32]| s.iter().fold(0.0f32, |m, x| m.max(x.abs()));
    assert!(peak(&after[..4410]) > peak(&quiet_after[..4410]) * 2.0);
    assert_eq!(r.session.controller().status().missing_instruments(), 0);
}

#[test]
fn a_new_type_rebuilds_that_track_only() {
    let a = band("", 0.0);
    let mut json: serde_json::Value = serde_json::from_str(&serde_json::to_string(&serde_json::json!({
        "bpm": 120, "tracks": [ { "id": "pad", "instrument": { "type": "testTone" } }, { "id": "tone", "instrument": { "type": "testTone", "release": 0.01 } } ]
    })).unwrap()).unwrap();
    json["tail"] = 1.into();
    let b = Song::from_json(&json.to_string()).unwrap();
    let mut r = rig(&a);
    r.run(RATE as usize);
    // pad: wavetable -> testTone, rebuilt; tone: kept; drums and kick: gone.
    assert_eq!(r.session.load(&b).unwrap(), Reuse { kept: 1, updated: 0, created: 1 });
    r.run(RATE as usize);
}

#[test]
fn tempo_changes_schedule_notes_and_keep_the_beat_across_an_edit() {
    let s = song(r#"{ "bpm": 120, "tempoChanges": [ { "beat": 4, "bpm": 60 } ], "tracks": [] }"#);
    let map = TempoMap::new(&s, RATE);
    assert_eq!(map.beat_to_sample(4.0), 88200); // 4 beats at 120 = 2 s
    assert_eq!(map.beat_to_sample(5.0), 88200 + 44100); // then a beat a second
    assert!((map.sample_to_beat(88200 + 22050) - 4.5).abs() < 1e-12);

    // Playing at beat 2 (1 s at 120 bpm), the tempo halves from beat 0:
    // the player must be at beat 2 of the new map (2 s), not at 1 s.
    let tone = |bpm: u32| {
        song(&format!(
            r#"{{ "bpm": {bpm}, "tracks": [ {{ "id": "t", "instrument": {{ "type": "testTone" }},
            "clips": [ {{ "start": 0, "length": 64, "notes": [ {{ "beat": 0, "length": 64, "note": 60 }} ] }} ] }} ] }}"#
        ))
    };
    let mut r = rig(&tone(120));
    r.run(44100);
    r.session.load(&tone(60)).unwrap();
    r.run(BLOCK);
    assert_eq!(r.session.controller().status().position(), 88200 + BLOCK as u64);
}

#[test]
fn a_wavetable_knob_moves_under_held_notes_without_a_restart() {
    let pad = |volume: f64| {
        song(&format!(
            r#"{{ "bpm": 120, "tracks": [ {{ "id": "pad",
            "instrument": {{ "type": "wavetable", "oscA": {{ "voices": 5, "table": "Vowels" }}, "lfo1": {{ "shape": "smoothRandom" }},
                            "mod": [ {{ "source": "lfo1", "dest": "aPosition", "amount": 0.5 }} ], "volume": {volume} }},
            "clips": [ {{ "start": 0, "length": 16, "notes": [ {{ "beat": 0, "length": 8, "note": 60 }}, {{ "beat": 0, "length": 8, "note": 67 }} ] }} ] }} ] }}"#
        ))
    };
    // The swap lands on a block boundary: Wavetable's output depends on where
    // blocks split (in the C++ too), so a reference split elsewhere would
    // differ for that reason alone.
    let at = BLOCK * 86;
    let reference = rig(&pad(0.5)).run(at * 2);

    let mut r = rig(&pad(0.5));
    let mut out = r.run(at);
    assert_eq!(r.session.load(&pad(0.25)).unwrap(), Reuse { kept: 0, updated: 1, created: 0 });
    out.extend(r.run(at));
    // Same voices, same phases, same random LFO: the second half is the
    // reference at exactly half the level. A rebuild would restart the notes.
    assert_eq!(&out[..at], &reference[..at]);
    assert!(out[at..].iter().any(|s| *s != 0.0));
    for (a, b) in out[at..].iter().zip(&reference[at..]) {
        assert_eq!(*a, *b * 0.5);
    }
}

/// A song whose one track plays nothing of its own: only what is played live.
fn silent_tone() -> Song {
    song(r#"{ "bpm": 120, "tail": 0, "tracks": [
        { "id": "keys", "instrument": { "type": "testTone", "release": 0.001 }, "clips": [] } ] }"#)
}

#[test]
fn a_key_played_live_sounds_stopped_or_playing_until_it_is_released() {
    let s = silent_tone();
    let (c, p) = player::new(BLOCK);
    let mut session = Session::new(c, RATE, BLOCK);
    session.load(&s).unwrap();
    let mut rig = Rig { session, player: p };
    let rms = |x: &[f32]| (x.iter().map(|v| v * v).sum::<f32>() / x.len() as f32).sqrt();

    assert!(rig.run(BLOCK * 4).iter().all(|v| *v == 0.0));
    assert!(!rig.session.live("nobody", 69, Some(1.0)).unwrap(), "a track the song has not");

    // Stopped: the key sounds from the next block.
    assert!(rig.session.live("keys", 69, Some(1.0)).unwrap());
    assert!(rms(&rig.run(BLOCK * 4)) > 0.01, "a key played while stopped is silent");

    // Play, stop and seek leave it held: it is the player's, not the song's.
    rig.session.controller().play().unwrap();
    rig.session.controller().stop().unwrap();
    rig.session.controller().seek(RATE as u64).unwrap();
    assert!(rms(&rig.run(BLOCK * 4)[BLOCK * 3..]) > 0.01, "a stop or a seek let go of a held key");

    // A new version of the song keeps the instrument, and the key with it.
    rig.session.load(&s).unwrap();
    assert!(rms(&rig.run(BLOCK * 4)[BLOCK * 3..]) > 0.01, "a reload let go of a held key");

    // Its release ends it (1 ms of release, so silent within the next block).
    assert!(rig.session.live("keys", 69, None).unwrap());
    let after = rig.run(BLOCK * 4);
    assert!(after[BLOCK..].iter().all(|v| *v == 0.0), "the release did not end the key");
}

#[test]
fn a_release_sent_in_the_block_a_new_version_arrives_reaches_the_instrument() {
    let s = silent_tone();
    let (c, p) = player::new(BLOCK);
    let mut session = Session::new(c, RATE, BLOCK);
    session.load(&s).unwrap();
    let mut rig = Rig { session, player: p };

    rig.session.live("keys", 60, Some(1.0)).unwrap();
    rig.run(BLOCK * 2);
    // The release, then the new version, both handled before the next block:
    // the release must follow the instrument into the new version.
    rig.session.live("keys", 60, None).unwrap();
    rig.session.load(&s).unwrap();
    let after = rig.run(BLOCK * 4);
    assert!(after[BLOCK..].iter().all(|v| *v == 0.0), "the key was left held");
}

#[test]
fn meters_take_each_tracks_bus_and_the_masters_peaks_since_the_last_look() {
    let s = song(r#"{ "bpm": 120, "tail": 0,
        "groups": [ { "id": "g" } ],
        "tracks": [
        { "id": "loud", "group": "g", "instrument": { "type": "testTone", "release": 0.001 },
          "clips": [ { "start": 0, "length": 16, "notes": [ { "beat": 0, "length": 8, "note": 69 } ] } ] },
        { "id": "quiet", "volumeDb": -24, "instrument": { "type": "testTone", "release": 0.001 },
          "clips": [ { "start": 0, "length": 16, "notes": [ { "beat": 0, "length": 8, "note": 69 } ] } ] },
        { "id": "muted", "mute": true, "instrument": { "type": "testTone", "release": 0.001 },
          "clips": [ { "start": 0, "length": 16, "notes": [ { "beat": 0, "length": 8, "note": 69 } ] } ] } ] }"#);
    let mut rig = rig(&s);
    assert_eq!(rig.session.take_peaks("nobody"), None);
    rig.run(BLOCK * 8);

    let peak = |rig: &Rig, id: &str| {
        let (l, r) = rig.session.take_peaks(id).unwrap();
        l.max(r)
    };
    // A muted track is not played at all (unless a sidechain hears it).
    assert_eq!(rig.session.take_peaks("muted"), None);
    let (loud, quiet) = (peak(&rig, "loud"), peak(&rig, "quiet"));
    assert!(loud > 0.01, "{loud}");
    // 24 dB down: a sixteenth, give or take the pan law.
    assert!(quiet > 0.0 && (quiet / loud - 0.063).abs() < 0.01, "{quiet} against {loud}");
    let (group, master) = (peak(&rig, "group:g"), peak(&rig, "master"));
    assert!(group > 0.01 && master >= group, "group {group}, master {master}");

    // Taken: nothing until the next block.
    assert_eq!(peak(&rig, "loud"), 0.0);
    rig.run(BLOCK);
    assert!(peak(&rig, "loud") > 0.01);
}
