//! What the synthesised instruments promise, asked of their models directly:
//! in tune, bounded whatever the settings, silent once let go of. Measured
//! rather than compared with stored samples, so a change to the sound passes
//! and a mistake in it does not.

use std::f64::consts::PI;

const FS: f64 = 48000.0;

fn rms(x: &[f32]) -> f64 {
    (x.iter().map(|&s| f64::from(s) * f64::from(s)).sum::<f64>() / x.len() as f64).sqrt()
}

fn peak(x: &[f32]) -> f32 {
    x.iter().fold(0.0f32, |p, s| p.max(s.abs()))
}

fn seconds(t: f64) -> usize {
    (t * FS) as usize
}

/// How many cents off `expected` the strongest frequency within `range`
/// cents of it is, by a fine DFT scan. The partials are stretched by the
/// strings' stiffness, so the fundamental is what is measured.
fn cents_off(x: &[f32], expected: f64, range: f64, step: f64) -> f64 {
    let n = x.len() as f64;
    let mut best = (0.0, -1.0);
    let mut cents = -range;
    while cents <= range {
        let w = 2.0 * PI * expected * 2.0f64.powf(cents / 1200.0) / FS;
        let (mut re, mut im) = (0.0, 0.0);
        for (i, &s) in x.iter().enumerate() {
            let i = i as f64;
            let windowed = (0.5 - 0.5 * (2.0 * PI * i / n).cos()) * f64::from(s);
            re += windowed * (w * i).cos();
            im += windowed * (w * i).sin();
        }
        let power = re * re + im * im;
        if power > best.1 {
            best = (cents, power);
        }
        cents += step;
    }
    best.0
}

mod bass {
    use super::*;
    use carve_core::instruments::bass_model::{Model, NUM_FRETS, NUM_STRINGS, Options, TUNING, midi_to_hz};

    fn bass(o: &Options) -> Model {
        let mut b = Model::default();
        b.set_options(o);
        b.prepare(FS, 1);
        b
    }

    fn render(b: &mut Model, t: f64) -> Vec<f32> {
        let mut out = vec![0.0; seconds(t)];
        b.process(&mut out);
        out
    }

    fn off_pitch(x: &[f32], midi: i32) -> f64 {
        cents_off(x, midi_to_hz(f64::from(midi)), 15.0, 0.25).abs()
    }

    #[test]
    fn every_string_sounds_in_tune_up_the_neck() {
        let mut heard = [0; NUM_STRINGS];
        for (string, &open) in TUNING.iter().enumerate() {
            for fret in (0..=NUM_FRETS).step_by(5) {
                let midi = open + fret;
                let mut b = bass(&Options::default());
                b.note_on(midi, 0.7, false, false);
                let out = render(&mut b, 1.2);
                let off = off_pitch(&out[seconds(0.3)..seconds(1.1)], midi);
                assert!(off < 2.0, "string {string} fret {fret}: {off} cents");
                heard[b.place(midi).string as usize] += 1;
            }
        }
        assert!(heard.iter().all(|&n| n > 0), "strings played: {heard:?}");
    }

    #[test]
    fn no_style_or_extreme_setting_blows_up() {
        for style in 0..=4 {
            for action in [0.0, 1.0] {
                for height in [0.0, 1.0] {
                    let mut b = bass(&Options { style, action, height, drive: 1.0, volume: 1.5, ..Options::default() });
                    b.note_on(28, 1.0, false, false);
                    let mut out = render(&mut b, 0.3);
                    b.note_on(40, 1.0, false, false);
                    b.note_on(55, 1.0, false, false);
                    out.extend(render(&mut b, 0.5));
                    let p = peak(&out);
                    assert!(out.iter().all(|x| x.is_finite()), "style {style} action {action} height {height}");
                    assert!(p > 0.01 && p <= 1.0, "style {style} action {action} height {height}: peak {p}");
                }
            }
        }
    }

    #[test]
    fn hammer_ons_and_slides_land_in_tune_without_a_new_pluck() {
        for (what, target, slide, fretless) in
            [("hammer-on", 35, false, false), ("fretted slide", 38, true, false), ("fretless slide", 38, true, true)]
        {
            let mut b = bass(&Options { fretless, ..Options::default() });
            b.note_on(33, 0.8, false, false);
            render(&mut b, 0.45);
            b.note_on(target, 0.8, !slide, slide);
            b.note_off(33);
            let out = render(&mut b, 1.5);
            let off = off_pitch(&out[seconds(0.3)..seconds(1.2)], target);
            assert!(off < 3.0, "{what}: {off} cents");
            // The same string carried on: only one is sounding.
            assert_eq!(b.sounding_count(), 1, "{what}");
        }
    }

    #[test]
    fn a_note_let_go_dies_quickly_and_one_held_rings_on() {
        let (mut let_go, mut held) = (bass(&Options::default()), bass(&Options::default()));
        let_go.note_on(33, 0.8, false, false);
        held.note_on(33, 0.8, false, false);
        let mut a = render(&mut let_go, 0.55);
        let_go.note_off(33);
        a.extend(render(&mut let_go, 0.8));
        let h = render(&mut held, 3.0);
        let db = |x: &[f32], from: f64, to: f64| {
            20.0 * (rms(&x[seconds(from)..seconds(to)]) / rms(&x[seconds(0.05)..seconds(0.45)]) + 1e-30).log10()
        };
        assert!(db(&a, 0.85, 0.95) < -40.0);
        assert!(db(&h, 2.5, 2.9) > -30.0);
    }
}

mod piano {
    use super::*;
    use carve_core::instruments::piano::{LOWEST_KEY, Model, Options};

    fn piano() -> Model {
        let mut p = Model::default();
        p.prepare(FS);
        p
    }

    fn render(p: &mut Model, t: f64) -> (Vec<f32>, Vec<f32>) {
        let (mut l, mut r) = (vec![0.0; seconds(t)], vec![0.0; seconds(t)]);
        p.process(&mut l, &mut r);
        (l, r)
    }

    fn level(p: &mut Model, t: f64) -> f64 {
        let (l, r) = render(p, t);
        ((rms(&l).powi(2) + rms(&r).powi(2)) / 2.0).sqrt()
    }

    #[test]
    fn keys_sound_at_their_stretched_pitch() {
        for key in [33, 48, 60, 69, 84] {
            let mut p = piano();
            p.set_options(&Options { reverb: 0.0, board: 0.0, detune: 0.0, ..Options::default() });
            p.note_on(key, 0.6);
            let (l, _) = render(&mut p, 1.0);
            let from_a4 = f64::from(key - 69);
            let stretch = 20.0 * (from_a4 / 39.0) * (from_a4 / 39.0).abs();
            let expected = 440.0 * 2.0f64.powf(from_a4 / 12.0 + stretch / 1200.0);
            let off = cents_off(&l[seconds(0.3)..], expected, 30.0, 0.1);
            assert!(off.abs() < 1.5, "key {key} is off by {off} cents");
        }
    }

    #[test]
    fn forty_keys_struck_as_hard_as_possible_stay_bounded() {
        let mut p = piano();
        for k in 0..40 {
            p.note_on(LOWEST_KEY + k * 2, 1.0);
        }
        let (l, r) = render(&mut p, 2.0);
        assert!(l.iter().chain(&r).all(|x| x.is_finite()));
        let loudest = peak(&l).max(peak(&r));
        assert!(loudest > 0.1 && loudest <= 1.0, "peak {loudest}");
    }

    #[test]
    fn a_released_key_dies_away_and_its_voice_is_freed() {
        let mut p = piano();
        p.note_on(60, 0.8);
        assert!(level(&mut p, 0.5) > 1e-3);
        p.note_off(60);
        render(&mut p, 6.5);
        assert!(level(&mut p, 1.0) < 1e-5);
        assert_eq!(p.voice_count(), 0);
    }

    #[test]
    fn the_pedal_keeps_a_released_key_ringing() {
        let after_release = |pedal: bool| {
            let mut p = piano();
            p.set_pedal(pedal);
            p.note_on(48, 0.8);
            render(&mut p, 0.3);
            p.note_off(48);
            render(&mut p, 1.2);
            level(&mut p, 0.5)
        };
        assert!(after_release(true) > 10.0 * after_release(false));
    }

    #[test]
    fn harder_strikes_are_louder() {
        let struck = |velocity: f64| {
            let mut p = piano();
            p.note_on(60, velocity);
            level(&mut p, 0.5)
        };
        let (soft, medium, hard) = (struck(0.2), struck(0.5), struck(0.9));
        assert!(soft < medium && medium < hard, "{soft} {medium} {hard}");
    }

    #[test]
    fn keys_outside_the_keyboard_are_ignored() {
        let mut p = piano();
        p.note_on(20, 1.0);
        p.note_on(109, 1.0);
        assert_eq!(p.voice_count(), 0);
    }

    #[test]
    fn a_key_wakes_it_from_sleep() {
        let mut p = piano();
        assert!(p.is_silent());
        p.note_on(60, 0.8);
        assert!(!p.is_silent());
        p.note_off(60);
        // The key's damped decay, then the room's tail.
        render(&mut p, 8.0);
        assert!(p.is_silent());
        assert_eq!(level(&mut p, 0.01), 0.0);
        p.note_on(60, 0.8);
        assert!(level(&mut p, 0.2) > 1e-3);
    }
}

mod gabber_kick {
    use super::*;
    use carve_core::instruments::gabber_kick::dsp::{FACTORY_PRESET_NAMES, factory_preset, render};

    #[test]
    fn every_factory_preset_sounds_at_its_ceiling() {
        for (i, name) in FACTORY_PRESET_NAMES.iter().enumerate() {
            let kick = render(&factory_preset(i), 44100.0);
            assert!(kick.samples.iter().all(|x| x.is_finite()), "{name}");
            assert!((peak(&kick.samples) - 10.0f32.powf(-1.0 / 20.0)).abs() < 1.0e-3, "{name}");
            assert!(!kick.limited, "{name}");
        }
    }

    #[test]
    fn the_same_patch_renders_the_same_samples() {
        let patch = factory_preset(2);
        assert_eq!(render(&patch, FS).samples, render(&patch, FS).samples);
    }

    #[test]
    fn its_length_follows_the_output_rate() {
        let mut patch = factory_preset(0);
        patch.duration = 0.5;
        assert_eq!(render(&patch, 44100.0).samples.len(), 22050);
        assert_eq!(render(&patch, 96000.0).samples.len(), 48000);
    }

    #[test]
    fn a_bypassed_stage_is_the_same_as_no_stage() {
        let mut bypassed = factory_preset(0);
        let mut removed = bypassed.clone();
        bypassed.stages[1].enabled = false;
        removed.stages.remove(1);
        assert_eq!(render(&bypassed, 44100.0).samples, render(&removed, 44100.0).samples);
    }

    #[test]
    fn stage_order_changes_the_sound() {
        let patch = factory_preset(1);
        let mut swapped = patch.clone();
        swapped.stages.swap(0, 1);
        assert_ne!(render(&patch, 44100.0).samples, render(&swapped, 44100.0).samples);
    }

    #[test]
    fn extreme_settings_stay_under_the_ceiling() {
        let mut patch = factory_preset(3);
        patch.gain = 12.0;
        for stage in &mut patch.stages {
            stage.start_gain = 24.0;
            stage.end_gain = -24.0;
            stage.start_freq = 20.0;
            stage.end_freq = 18000.0;
            stage.q = 10.0;
            stage.drive = 36.0;
            stage.output = 12.0;
        }
        let kick = render(&patch, 44100.0);
        assert!(kick.limited);
        assert!(kick.samples.iter().all(|x| x.is_finite()));
        assert!(f64::from(peak(&kick.samples)) <= 10.0f64.powf(-0.1 / 20.0) + 1.0e-6);
    }

    #[test]
    fn garbage_in_a_patch_is_clamped() {
        let mut patch = factory_preset(0);
        patch.base = f64::NAN;
        patch.duration = 1000.0;
        patch.stages[0].points.clear();
        patch.stages[0].drive = f64::INFINITY;
        let kick = render(&patch, 44100.0);
        assert_eq!(kick.samples.len(), 52920); // 1.2 s, the longest a kick is
        assert!(kick.samples.iter().all(|x| x.is_finite()));
    }
}
