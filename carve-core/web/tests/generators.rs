//! Every factory preset of every generator the page offers plays, natively,
//! through the same `Player` the wasm runs.

use carve_web::{Player, patch, render_phrase};

fn peak(v: &[f32]) -> f32 {
    v.iter().fold(0.0f32, |m, x| m.max(x.abs()))
}

#[test]
fn every_preset_sounds() {
    for (app_type, _) in patch::TYPES {
        let g = patch::generator(app_type).expect("in generators.json");
        let presets = g["presets"].as_array().unwrap();
        assert!(!presets.is_empty(), "{app_type}: no presets");
        for p in presets {
            let out = render_phrase(app_type, &p["settings"], 48000.0).unwrap();
            let name = p["name"].as_str().unwrap();
            let pk = peak(&out);
            assert!(
                pk > 1e-3 && pk.is_finite(),
                "{app_type} / {name}: peak {pk}"
            );
        }
    }
}

#[test]
fn a_moved_knob_reaches_a_held_note() {
    let quiet = serde_json::json!({ "volume": 0.1 });
    let loud = serde_json::json!({ "volume": 1.0 });
    let mut p = Player::new("carveWavetable", &quiet, 48000.0, 120.0).unwrap();
    p.midi(0x90, 60, 100, 0);
    let mut before = 0.0f32;
    for _ in 0..40 {
        p.render(128);
        before = before.max(peak(&p.left()[..128]));
    }
    p.set_patch(&loud).unwrap();
    let mut after = 0.0f32;
    for _ in 0..40 {
        p.render(128);
        after = after.max(peak(&p.left()[..128]));
    }
    assert!(after > before * 5.0, "{before} -> {after}");
}

#[test]
fn bad_patches_are_errors() {
    assert!(Player::new("carveNope", &serde_json::json!({}), 48000.0, 120.0).is_err());
    assert!(
        Player::new(
            "carveGabberKick",
            &serde_json::json!({ "stages": "[{" }),
            48000.0,
            120.0
        )
        .is_err()
    );
    assert!(Player::new("carveWavetable", &serde_json::json!([1]), 48000.0, 120.0).is_err());
}

/// The Drum Synth presets the app ships (generators.json) are the ones
/// carve-core carries (drum_synth::PRESETS), and render the same.
#[test]
fn drum_presets_match_carve_core() {
    let g = patch::generator("carveDrumSynth").unwrap();
    let from_app: Vec<_> = g["presets"].as_array().unwrap().iter().skip(1).collect();
    let core = carve_core::instruments::drum_synth::PRESETS;
    assert_eq!(from_app.len(), core.len());
    for (app, &(name, knobs)) in from_app.iter().zip(core) {
        assert_eq!(app["name"], name);
        let mut m = serde_json::Map::new();
        for &(k, v) in knobs {
            m.insert(k.into(), v.into());
        }
        let a = render_phrase("carveDrumSynth", &app["settings"], 44100.0).unwrap();
        let b = render_phrase("carveDrumSynth", &serde_json::Value::Object(m), 44100.0).unwrap();
        assert!(a == b, "{name}");
    }
}

/// A Delay synced to a quarter note lands its first repeat a beat after the
/// hit, so it moves when the page's BPM does: the tempo reaches the effect.
#[test]
fn a_synced_delay_follows_the_bpm() {
    let first_repeat = |bpm: f64| {
        let mut p = Player::new("carveDrumSynth", &serde_json::json!({}), 48000.0, bpm).unwrap();
        let delay = p.add_effect("carveDelay").unwrap();
        // Sync 1/4, no modulation, all wet, no feedback.
        let params = [6.0, 375.0, 100.0, 0.0, 0.0, 20.0, 20000.0, 0.6, 0.0, 100.0, 100.0, 0.0];
        p.set_effect(delay, &params, false).unwrap();
        p.midi(0x90, 36, 110, 0);
        let mut out = Vec::new();
        for _ in 0..(48000 / 128) {
            p.render(128);
            out.extend_from_slice(&p.left()[..128]);
        }
        let threshold = peak(&out) * 0.5;
        out.iter().position(|x| x.abs() > threshold).unwrap()
    };
    let at_120 = first_repeat(120.0);
    let at_100 = first_repeat(100.0);
    // A beat: 24000 samples at 120, 28800 at 100 (give or take the glide).
    assert!((at_120 as i64 - 24000).abs() < 1200, "at 120 bpm: {at_120}");
    assert!((at_100 as i64 - 28800).abs() < 1200, "at 100 bpm: {at_100}");
}
