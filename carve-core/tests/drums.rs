//! Drum Synth and Gabber Kick: what can be checked without the C++ (that is
//! carve-daw's `carve-render --check-rust-ports`). Debug builds abort on allocation inside
//! `assert_no_alloc`, so rendering through it proves the audio path is
//! allocation-free.

use carve_core::event::{Event, TimedEvent};
use carve_core::instrument::Instrument;
use carve_core::instruments::{self, drum_synth, gabber_kick};
use serde_json::json;

const BLOCK: usize = 512;

/// Renders `total` samples with note-ons at absolute sample positions, inside
/// `assert_no_alloc` like the real render loop. Returns the left channel.
fn render(inst: &mut dyn Instrument, rate: f64, hits: &[(usize, u8, u8)], total: usize) -> Vec<f32> {
    inst.prepare(rate, BLOCK);
    let mut left = vec![0.0f32; total];
    let mut right = vec![0.0f32; BLOCK];
    let mut events = Vec::with_capacity(hits.len());
    let mut next = 0;
    for start in (0..total).step_by(BLOCK) {
        let n = BLOCK.min(total - start);
        events.clear();
        while next < hits.len() && hits[next].0 < start + n {
            let (at, note, v) = hits[next];
            events.push(TimedEvent { offset: at - start, event: Event::NoteOn { note, velocity: Event::velocity_from_midi(v) } });
            next += 1;
        }
        assert_no_alloc::assert_no_alloc(|| inst.render(&events, &mut left[start..start + n], &mut right[..n]));
        assert_eq!(left[start..start + n], right[..n]);
    }
    left
}

fn create(spec: serde_json::Value) -> Box<dyn Instrument> {
    instruments::create(&spec).unwrap()
}

fn energy(s: &[f32]) -> f64 {
    s.iter().map(|x| f64::from(*x).powi(2)).sum()
}

#[test]
fn every_drum_sounds_and_renders_without_allocating() {
    for note in [36, 37, 38, 39, 41, 42, 45, 46, 48, 56, 40, 43, 44, 47, 50] {
        let out = render(&mut *create(json!({ "type": "drumSynth" })), 44100.0, &[(100, note, 100)], 20000);
        assert!(out[..100].iter().all(|s| *s == 0.0), "note {note} sounded early");
        assert!(energy(&out[100..]) > 1.0, "note {note} is silent");
    }
    // No drum on the key, and a velocity-0 note-on (a note-off): silence.
    let out = render(&mut *create(json!({ "type": "drumSynth" })), 44100.0, &[(0, 60, 127), (10, 38, 0)], 4000);
    assert!(out.iter().all(|s| *s == 0.0));
}

#[test]
fn drum_synth_is_deterministic() {
    let hits = [(0, 36, 127), (700, 42, 90), (1500, 46, 100), (9000, 42, 80), (9100, 38, 110)];
    let a = render(&mut *create(json!({ "type": "drumSynth", "preset": 2 })), 48000.0, &hits, 30000);
    let b = render(&mut *create(json!({ "type": "drumSynth", "preset": "Punchy House" })), 48000.0, &hits, 30000);
    assert_eq!(a, b);
}

#[test]
fn closed_hat_chokes_open_hat() {
    let open = render(&mut *create(json!({ "type": "drumSynth" })), 44100.0, &[(0, 46, 100)], 40000);
    let choked = render(&mut *create(json!({ "type": "drumSynth" })), 44100.0, &[(0, 46, 100), (2000, 42, 100)], 40000);
    assert_eq!(open[..2000], choked[..2000]);
    // The closed hat (60ms to 1/e, silent by ~0.55s) is over long before the
    // open hat (500ms to 1/e) it cut.
    assert!(choked[30000..].iter().all(|s| *s == 0.0));
    assert!(energy(&open[30000..]) > 1.0);
}

#[test]
fn drum_synth_settings() {
    let p = drum_synth::params_from_json(&json!({ "type": "drumSynth", "preset": "Trap Boom", "kickTune": 60 })).unwrap();
    assert_eq!(p.kick_tune, 60.0); // the override wins
    assert_eq!(p.kick_decay, 1.6); // the preset's
    assert_eq!(p.tom_decay, 0.35); // the default, which the preset does not mention
    // Clipped to the parameter's range, as tracktion clips it.
    let p = drum_synth::params_from_json(&json!({ "kickTune": 500, "snareLevel": -100 })).unwrap();
    assert_eq!((p.kick_tune, p.snare_level), (90.0, -24.0));
    for bad in [json!({ "kickTun": 50 }), json!({ "preset": 8 }), json!({ "preset": "Nope" })] {
        assert!(drum_synth::params_from_json(&bad).is_err(), "{bad}");
    }
}

#[test]
fn gabber_root_note_plays_the_rendered_kick_and_allocates_nothing() {
    let mut kick = gabber_kick::GabberKick::new(gabber_kick::patch_from_json(&json!({ "preset": 3 })).unwrap());
    let out = render(&mut kick, 44100.0, &[(0, 36, 127)], 40000);
    let n = kick.kick().len();
    assert_eq!(out[..n], *kick.kick());
    assert!(out[n..].iter().all(|s| *s == 0.0));
    // Normalised to -1 dBFS.
    let peak = kick.kick().iter().fold(0.0f32, |m, s| m.max(s.abs()));
    assert!((f64::from(peak) - 10f64.powf(-1.0 / 20.0)).abs() < 1e-6);
}

#[test]
fn gabber_is_deterministic_and_cuts_and_repitches() {
    let hits = [(0, 36, 127), (5000, 48, 100), (9000, 24, 127), (9001, 37, 60)];
    let a = render(&mut *create(json!({ "type": "gabberKick", "preset": "Industrial" })), 48000.0, &hits, 60000);
    let b = render(&mut *create(json!({ "type": "gabberKick", "preset": 1 })), 48000.0, &hits, 60000);
    assert_eq!(a, b);
    // Up an octave the kick is over in half the time.
    let mut k = create(json!({ "type": "gabberKick", "duration": 0.4 }));
    let up = render(&mut *k, 44100.0, &[(0, 48, 127)], 44100);
    let len = |s: &[f32]| s.iter().rposition(|x| *x != 0.0).unwrap();
    let root = render(&mut *k, 44100.0, &[(0, 36, 127)], 44100);
    assert!((len(&up) as f64 - len(&root) as f64 / 2.0).abs() < 4.0);
}

#[test]
fn gabber_settings() {
    let p = gabber_kick::patch_from_json(&json!({ "preset": 4, "base": 40, "stages": [
        { "shape": "Wavefold", "drive": 3 }, { "points": [[-1, -1], [1, 0.5]], "enabled": false } ] })).unwrap();
    assert_eq!(p.base, 40.0);
    assert_eq!(p.sweep, 220.0); // preset 4's
    assert_eq!(p.stages.len(), 2);
    assert_eq!(p.stages[0].points.len(), 9);
    assert_eq!(p.stages[1].points.len(), 2);
    assert!(!p.stages[1].enabled);
    for bad in [json!({ "preset": 8 }), json!({ "stages": [{ "shape": "Squiggle" }] }), json!({ "stages": [{ "drve": 1 }] }), json!({ "bass": 50 })] {
        assert!(gabber_kick::patch_from_json(&bad).is_err(), "{bad}");
    }
}

#[test]
fn json_round_trip_rounds_like_juce() {
    use gabber_kick::dsp::juce_json_round_trip as r;
    assert_eq!(r(0.85), 0.85);
    assert_eq!(r(650.0), 650.0);
    let y = (0.25f64 * 2.5).tanh(); // a soft-clip curve point: 16 significant digits
    assert_ne!(r(y), y);
    assert_eq!(r(y), format!("{y:.15}").parse::<f64>().unwrap());
}
