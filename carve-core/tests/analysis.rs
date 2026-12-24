//! The mix analysis: stems that add up to the mix, and the clipping and
//! low-band overlaps it should (and should not) report.

use carve_core::analysis::{self, Settings};
use carve_core::render::{self, render_stems};
use carve_core::song::Song;
use serde_json::{Value, json};

fn demo() -> Value {
    serde_json::from_str(&std::fs::read_to_string("songs/all-demo.json").unwrap()).unwrap()
}

fn song(v: &Value) -> Song {
    Song::from_json(&v.to_string()).unwrap()
}

fn track<'a>(v: &'a mut Value, name: &str) -> &'a mut Value {
    v["tracks"].as_array_mut().unwrap().iter_mut().find(|t| t["name"] == name).unwrap()
}

#[test]
fn stems_add_up_to_the_mix_bit_for_bit() {
    let mut v = demo();
    v["masterVolumeDb"] = json!(-2.0);
    track(&mut v, "Pluck")["mute"] = json!(true);
    let s = song(&v);

    let plain = render::render(&s).unwrap();
    let (mix, stems) = render_stems(&s).unwrap();
    assert!(plain.left == mix.left && plain.right == mix.right, "keeping stems changed the mix");

    // Muted tracks have no stem; the others are in song order.
    assert_eq!(stems.iter().map(|s| s.track).collect::<Vec<_>>(), vec![0, 1, 3]);

    // Summed in track order, as the mixer does, then the master: the same bits.
    let master = carve_core::mixer::fader_gain(-2.0);
    for i in (0..mix.left.len()).step_by(7) {
        let mut l = 0.0f32;
        for s in &stems {
            l += s.left[i];
        }
        assert_eq!(l * master, mix.left[i], "sample {i}");
    }
}

#[test]
fn a_track_pushed_over_full_scale_is_named_with_its_notes() {
    let mut v = demo();
    track(&mut v, "808")["volumeDb"] = json!(-4.0); // +7 dB: its peaks over full scale
    v["masterVolumeDb"] = json!(-12.0); // the master itself stays clean
    let s = song(&v);
    let (mix, stems) = render_stems(&s).unwrap();
    let report = analysis::analyse(&s, &mix, &stems, &Settings::default());

    assert!(report.master.clips.is_empty(), "master peak {}", report.master.peak_db);
    for t in &report.tracks {
        assert_eq!(t.levels.clips.is_empty(), t.name != "808", "{}: {} clips", t.name, t.levels.clips.len());
    }
    let clips = &report.tracks.iter().find(|t| t.name == "808").unwrap().levels.clips;
    // Every clipping comes with the note that started it.
    assert!(clips.iter().all(|c| !c.notes.is_empty() && c.peak_db >= 0.0), "{clips:?}");
}

#[test]
fn two_tracks_on_the_same_bass_line_overlap_and_a_lone_one_does_not() {
    let mut v = demo();
    let mut copy = track(&mut v, "Bass").clone();
    copy["name"] = json!("Bass 2");
    copy["id"] = json!("bass-2");
    let alone = analysis::analyse(&song(&v), &render_stems(&song(&v)).unwrap().0, &render_stems(&song(&v)).unwrap().1, &Settings::default());
    assert!(!alone.overlaps.iter().any(|o| o.tracks.contains(&"Bass 2".to_string())));

    v["tracks"].as_array_mut().unwrap().push(copy);
    let s = song(&v);
    let (mix, stems) = render_stems(&s).unwrap();
    let report = analysis::analyse(&s, &mix, &stems, &Settings::default());

    let doubled: f64 = report
        .overlaps
        .iter()
        .filter(|o| o.tracks == ["Bass".to_string(), "Bass 2".to_string()])
        .map(|o| o.end_beat - o.start_beat)
        .sum();
    // A double is on the bass for every note it holds up loud (a third of
    // the song: it is short and plucky), far more than any other pair.
    assert!(doubled > 10.0, "Bass + Bass 2 overlap {doubled} beats");
}

#[test]
fn the_same_song_gives_the_same_report() {
    let s = song(&demo());
    let a = {
        let (m, st) = render_stems(&s).unwrap();
        serde_json::to_string(&analysis::analyse(&s, &m, &st, &Settings::default())).unwrap()
    };
    let b = {
        let (m, st) = render_stems(&s).unwrap();
        serde_json::to_string(&analysis::analyse(&s, &m, &st, &Settings::default())).unwrap()
    };
    assert_eq!(a, b);
}

#[test]
fn replaying_the_dry_signals_renders_the_same_and_follows_a_fader() {
    use carve_core::player::Arrangement;
    use carve_core::render::{BLOCK_SIZE, Keep, render_prepared_stems_with};
    use std::sync::Arc;

    let v = demo();
    let s = song(&v);
    let (mix, stems, _, kept) = render_prepared_stems_with(&s, Arrangement::prepare(&s, s.sample_rate, BLOCK_SIZE).unwrap(), Keep { dry: true, wet: false }).unwrap();
    let dry = kept.dry;
    assert_eq!(dry.len(), stems.len());
    let dry = Arc::new(dry);

    // The same song from the dry signals: the same bits, no instrument run.
    let mut a = Arrangement::prepare(&s, s.sample_rate, BLOCK_SIZE).unwrap();
    a.replay_dry(&dry).unwrap();
    let (again, again_stems, _, _) = render_prepared_stems_with(&s, a, Keep::default()).unwrap();
    assert!(again.left == mix.left && again.right == mix.right);
    assert!(again_stems.iter().zip(&stems).all(|(a, b)| a.left == b.left && a.right == b.right));

    // A fader moved after the dry render: as a full render of the new song.
    let mut moved = v.clone();
    track(&mut moved, "Bass")["volumeDb"] = json!(-9.0);
    let m = song(&moved);
    let full = render::render(&m).unwrap();
    let mut a = Arrangement::prepare(&m, m.sample_rate, BLOCK_SIZE).unwrap();
    a.replay_dry(&dry).unwrap();
    let (fast, _, _, _) = render_prepared_stems_with(&m, a, Keep::default()).unwrap();
    assert!(fast.left == full.left && fast.right == full.right, "a fader change differs from a full render");
}

#[test]
fn a_cancelled_render_stops_between_blocks_and_hands_back_what_played() {
    use carve_core::player::Arrangement;
    use carve_core::render::{BLOCK_SIZE, Keep, render_prepared_stems_until};
    use std::cell::Cell;

    let s = song(&demo());
    let prepare = || Arrangement::prepare(&s, s.sample_rate, BLOCK_SIZE).unwrap();
    let asked = Cell::new(0);
    let (result, _played) = render_prepared_stems_until(&s, prepare(), Keep::default(), || {
        asked.set(asked.get() + 1);
        asked.get() == 3
    })
    .unwrap();
    assert!(result.is_none());
    assert_eq!(asked.get(), 3, "went on after it was cancelled");

    let (result, _played) = render_prepared_stems_until(&s, prepare(), Keep::default(), || false).unwrap();
    assert!(result.is_some());
}
