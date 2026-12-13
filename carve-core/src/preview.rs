//! What one of the host's effects hears, rendered ahead of time for its
//! editor: the look-ahead preview (docs/README.md, stage 4 item 14).
//!
//! The host hands over the song as it plays it, the effect's id (an effect
//! spec's `"effect"`) and optionally a track to overlay. `plan` rewrites the
//! song so that only the signal arriving at that effect comes out -- its
//! chain cut just before it, its fader and pan neutral, every track nothing
//! needs left out -- and `render` plays it through the same `Player` as an
//! export, keeping that signal and the overlay's, in mono. The host then
//! runs the effect itself over the result with its current settings, so
//! turning a knob needs no new render: what reaches the effect does not
//! depend on the effect's own knobs.

use serde_json::{Value, json};

use crate::effect;
use crate::player::{self, Arrangement};
use crate::render::{BLOCK_SIZE, Played};
use crate::song::Song;

/// Where in the rewritten song the effect's input comes out.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Tap {
    /// The stem of this track (an index into the rewritten song's tracks).
    Track(usize),
    /// The mix, less the overlay's stem when there is one (a group's input:
    /// the overlay plays straight to the master beside it).
    MixLessOverlay,
    /// The mix (the master's input).
    Mix,
}

/// A song rewritten to play what one effect hears.
#[derive(Debug, Clone)]
pub struct Plan {
    pub song: Song,
    pub tap: Tap,
    /// The overlay track's index in the rewritten song, if it plays there
    /// (not muted).
    pub overlay: Option<usize>,
}

/// What `render` keeps: mono, at the song's rate, from the song's start.
#[derive(Debug, Clone, Default)]
pub struct Preview {
    pub sample_rate: f64,
    pub input: Vec<f32>,
    pub overlay: Vec<f32>,
}

fn effect_id(spec: &Value) -> Option<&str> {
    spec.get("effect").and_then(|e| e.as_str())
}

fn track_id(t: &Value) -> &str {
    t.get("id").and_then(|i| i.as_str()).or_else(|| t.get("name").and_then(|n| n.as_str())).unwrap_or("")
}

fn array<'a>(v: &'a Value, key: &str) -> &'a [Value] {
    v.get(key).and_then(|a| a.as_array()).map_or(&[], |a| a.as_slice())
}

/// Every track `start` needs to sound as it does: those its effects'
/// sidechains hear, however indirectly. By index, `start` included.
fn with_sidechain_sources(tracks: &[Value], start: Vec<usize>) -> Vec<usize> {
    let mut kept = start;
    let mut at = 0;
    while at < kept.len() {
        let effects = array(&tracks[kept[at]], "effects").to_vec();
        for source in effects.iter().filter_map(effect::sidechain_source) {
            if let Some(i) = tracks.iter().position(|t| track_id(t) == source)
                && !kept.contains(&i)
            {
                kept.push(i);
            }
        }
        at += 1;
    }
    kept
}

/// The song (as JSON) rewritten so that `tap` is what effect `effect` hears.
/// `overlay`: a track id to keep and hand back beside it.
pub fn plan(song: &Value, effect: &str, overlay: Option<&str>) -> Result<Plan, String> {
    let mut v = song.clone();
    let tracks = array(&v, "tracks").to_vec();
    let overlay_at = overlay.and_then(|o| tracks.iter().position(|t| track_id(t) == o));
    let chain_position = |effects: &[Value]| effects.iter().position(|e| effect_id(e) == Some(effect));

    let in_track = tracks.iter().enumerate().find_map(|(i, t)| chain_position(array(t, "effects")).map(|k| (i, k)));
    let groups = array(&v, "groups").to_vec();
    let in_group = groups.iter().enumerate().find_map(|(g, b)| chain_position(array(b, "effects")).map(|k| (g, k)));
    let in_master = chain_position(array(&v, "masterEffects"));
    if array(&v, "returns").iter().any(|b| chain_position(array(b, "effects")).is_some()) {
        return Err("an effect on a return has no preview yet".into());
    }

    let neutral = |t: &mut Value| {
        t["volumeDb"] = json!(0.0);
        t["pan"] = json!(0.0);
        t["mute"] = json!(false);
        if let Some(o) = t.as_object_mut() {
            o.remove("volumeAutomation");
            o.remove("panAutomation");
        }
    };
    // Kept for what it adds or feeds, nothing else: no bus to play into.
    let alone = |t: &mut Value| {
        if let Some(o) = t.as_object_mut() {
            o.remove("group");
            o.remove("sends");
        }
    };

    let tap;
    if let Some((target, k)) = in_track {
        // Cut first, so a sidechain only the cut-off effects hear is not kept.
        let mut tracks = tracks.clone();
        if let Some(e) = tracks[target].get_mut("effects").and_then(|e| e.as_array_mut()) {
            e.truncate(k);
        }
        let mut start = vec![target];
        start.extend(overlay_at.filter(|&o| o != target));
        let mut keep = with_sidechain_sources(&tracks, start);
        keep.sort_unstable();
        let mut out = Vec::new();
        for &i in &keep {
            let mut t = tracks[i].clone();
            alone(&mut t);
            if i == target {
                neutral(&mut t);
            } else if Some(i) == overlay_at {
                t["mute"] = json!(false);
            } else {
                // Only a sidechain's source: run, not heard.
                t["mute"] = json!(true);
            }
            out.push(t);
        }
        tap = Tap::Track(keep.iter().position(|&i| i == target).unwrap_or_default());
        v["tracks"] = Value::Array(out);
        v["groups"] = json!([]);
        v["returns"] = json!([]);
        v["masterEffects"] = json!([]);
        v["masterVolumeDb"] = json!(0.0);
        // At the centre the linear law leaves a fader at 0 dB unity.
        v["panLaw"] = json!("linear");
    } else if let Some((g, k)) = in_group {
        let group_id = groups[g].get("id").and_then(|i| i.as_str()).unwrap_or("").to_string();
        let members: Vec<usize> =
            (0..tracks.len()).filter(|&i| tracks[i].get("group").and_then(|x| x.as_str()) == Some(group_id.as_str())).collect();
        let mut start = members.clone();
        start.extend(overlay_at.filter(|o| !members.contains(o)));
        let group_effects = array(&groups[g], "effects")[..k].to_vec();
        for source in group_effects.iter().filter_map(effect::sidechain_source) {
            start.extend(tracks.iter().position(|t| track_id(t) == source));
        }
        start.dedup();
        let mut keep = with_sidechain_sources(&tracks, start);
        keep.sort_unstable();
        keep.dedup();
        let mut out = Vec::new();
        for &i in &keep {
            let mut t = tracks[i].clone();
            if let Some(o) = t.as_object_mut() {
                o.remove("sends");
            }
            if !members.contains(&i) {
                alone(&mut t);
                t["mute"] = json!(Some(i) != overlay_at);
            }
            out.push(t);
        }
        let mut group = groups[g].clone();
        if let Some(e) = group.get_mut("effects").and_then(|e| e.as_array_mut()) {
            e.truncate(k);
        }
        neutral(&mut group);
        tap = if overlay_at.is_some_and(|o| !members.contains(&o)) { Tap::MixLessOverlay } else { Tap::Mix };
        v["tracks"] = Value::Array(out);
        v["groups"] = json!([group]);
        v["returns"] = json!([]);
        v["masterEffects"] = json!([]);
        v["masterVolumeDb"] = json!(0.0);
    } else if let Some(k) = in_master {
        if let Some(e) = v.get_mut("masterEffects").and_then(|e| e.as_array_mut()) {
            e.truncate(k);
        }
        v["masterVolumeDb"] = json!(0.0);
        tap = Tap::Mix;
    } else {
        return Err(format!("no effect '{effect}' plays in the song"));
    }

    let song = Song::from_json(&v.to_string())?;
    // As the arrangement orders them: the tracks that play, then the muted
    // ones a sidechain hears. A muted overlay has no stem to show.
    let overlay = overlay.and_then(|o| song.tracks.iter().position(|t| t.id() == o && !t.mute));
    Ok(Plan { song, tap, overlay })
}

/// A plan prepared for `render`: its instruments made (the host's create
/// and prepare run here, on the caller's thread).
pub struct Prepared {
    plan: Plan,
    arrangement: Arrangement,
}

pub fn prepare(plan: Plan) -> Result<Prepared, String> {
    let arrangement = Arrangement::prepare(&plan.song, plan.song.sample_rate, BLOCK_SIZE)?;
    Ok(Prepared { plan, arrangement })
}

/// Renders the whole song once. Any one thread; the instruments come back
/// to be dropped where the caller chooses (`Played`).
pub fn render(prepared: Prepared) -> Result<(Preview, Played), String> {
    let Prepared { plan, arrangement } = prepared;
    let latency = arrangement.latency();
    let track_latency = latency - arrangement.master_latency();
    let total = usize::try_from(arrangement.export_length()).map_err(|_| "song too long".to_string())? + latency;

    // Stems by arrangement index: the tracks that play come first, in order,
    // so a playing track's arrangement index is its index among them.
    let playing: Vec<usize> = (0..plan.song.tracks.len()).filter(|&i| !plan.song.tracks[i].mute).collect();
    let stem_of = |i: usize| playing.iter().position(|&p| p == i);
    let tap_stem = match plan.tap {
        Tap::Track(i) => Some(stem_of(i).ok_or("the effect's track does not play")?),
        _ => None,
    };
    let overlay_stem = plan.overlay.and_then(stem_of);
    let stems = tap_stem.max(overlay_stem).map_or(0, |s| s + 1);

    let (mut controller, mut player) = player::new(BLOCK_SIZE);
    controller.replace(arrangement)?;
    controller.play()?;

    let mut mix = vec![0.0f32; total];
    let mut tapped = if tap_stem.is_some() { vec![0.0f32; total] } else { Vec::new() };
    let mut overlay = if overlay_stem.is_some() { vec![0.0f32; total] } else { Vec::new() };
    let (mut l, mut r) = (vec![0.0f32; BLOCK_SIZE], vec![0.0f32; BLOCK_SIZE]);
    let (mut sl, mut sr) = (vec![0.0f32; BLOCK_SIZE * stems], vec![0.0f32; BLOCK_SIZE * stems]);
    let mono = |dst: &mut [f32], a: &[f32], b: &[f32]| {
        for ((d, x), y) in dst.iter_mut().zip(a).zip(b) {
            *d = 0.5 * (x + y);
        }
    };
    let mut at = 0;
    while at < total {
        let n = BLOCK_SIZE.min(total - at);
        let (bl, br) = (&mut l[..n], &mut r[..n]);
        let (stl, str_) = (&mut sl[..n * stems], &mut sr[..n * stems]);
        player.process_with_stems(bl, br, stl, str_);
        mono(&mut mix[at..at + n], bl, br);
        if let Some(s) = tap_stem {
            mono(&mut tapped[at..at + n], &stl[s * n..(s + 1) * n], &str_[s * n..(s + 1) * n]);
        }
        if let Some(s) = overlay_stem {
            mono(&mut overlay[at..at + n], &stl[s * n..(s + 1) * n], &str_[s * n..(s + 1) * n]);
        }
        at += n;
    }

    // As render_prepared_stems_with: the mix lags by the whole latency, a
    // stem (before the master's effects) by the tracks' share.
    mix.drain(..latency.min(mix.len()));
    let length = mix.len();
    let trim = |s: &mut Vec<f32>| {
        if !s.is_empty() {
            s.drain(..track_latency.min(s.len()));
            s.resize(length, 0.0);
        }
    };
    trim(&mut tapped);
    trim(&mut overlay);
    let input = match plan.tap {
        Tap::Track(_) => tapped,
        Tap::Mix => mix,
        Tap::MixLessOverlay => {
            for (m, o) in mix.iter_mut().zip(&overlay) {
                *m -= o;
            }
            mix
        }
    };
    Ok((Preview { sample_rate: plan.song.sample_rate, input, overlay }, (controller, player)))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::render;

    fn demo() -> Value {
        let mut v: Value = serde_json::from_str(&std::fs::read_to_string("songs/all-demo.json").unwrap()).unwrap();
        v["sampleRate"] = json!(32000.0);
        // Effects that would need a host, after the one previewed: cut away.
        v["tracks"][1]["effects"] = json!([
            { "type": "hosted", "effect": "bass-eq" },
            { "type": "hosted", "effect": "bass-comp", "sidechain": "808" },
        ]);
        v["tracks"][1]["volumeDb"] = json!(-6.0);
        v["tracks"][1]["pan"] = json!(0.4);
        v
    }

    fn names(p: &Plan) -> Vec<String> {
        p.song.tracks.iter().map(|t| t.name.clone()).collect()
    }

    #[test]
    fn a_tracks_effect_hears_its_track_alone_with_a_neutral_fader() {
        let p = plan(&demo(), "bass-eq", None).unwrap();
        assert_eq!(names(&p), ["Bass"]);
        assert_eq!(p.tap, Tap::Track(0));
        let t = &p.song.tracks[0];
        assert!(t.effects.is_empty() && t.volume_db == 0.0 && t.pan == 0.0 && !t.mute);
        assert!(p.song.master_effects.is_empty() && p.song.master_volume_db == 0.0);
    }

    #[test]
    fn the_sidechains_it_hears_are_kept_but_not_heard() {
        // The comp is after the EQ: previewing it keeps the EQ and the kick it hears.
        let mut v = demo();
        v["tracks"][1]["effects"] = json!([
            { "type": "hosted", "effect": "bass-comp", "sidechain": "808" },
            { "type": "hosted", "effect": "bass-eq" },
        ]);
        let p = plan(&v, "bass-eq", None).unwrap();
        assert_eq!(names(&p), ["Bass", "808"]);
        assert!(p.song.tracks[1].mute);
        assert_eq!(p.overlay, None);
    }

    #[test]
    fn the_overlay_plays_beside_it() {
        let p = plan(&demo(), "bass-eq", Some("808")).unwrap();
        assert_eq!(names(&p), ["Bass", "808"]);
        assert_eq!(p.overlay, Some(1));
        assert!(!p.song.tracks[1].mute);
    }

    #[test]
    fn a_master_effect_hears_the_mix_at_unity() {
        let mut v = demo();
        v["tracks"][1]["effects"] = json!([]);
        v["masterVolumeDb"] = json!(-4.0);
        v["masterEffects"] = json!([{ "type": "hosted", "effect": "limiter" }]);
        let p = plan(&v, "limiter", None).unwrap();
        assert_eq!(p.tap, Tap::Mix);
        assert_eq!(p.song.tracks.len(), 4);
        assert!(p.song.master_effects.is_empty() && p.song.master_volume_db == 0.0);
    }

    #[test]
    fn an_effect_the_song_does_not_have_is_an_error() {
        assert!(plan(&demo(), "nowhere", None).is_err());
    }

    fn rms(x: &[f32]) -> f64 {
        (x.iter().map(|&s| f64::from(s) * f64::from(s)).sum::<f64>() / x.len().max(1) as f64).sqrt()
    }

    // The preview against a full render of the whole song, the bass's
    // stem taken with its fader neutral and no effects: what the EQ hears.
    #[test]
    fn the_input_is_what_a_full_render_feeds_the_effect() {
        let (preview, _played) = render(prepare(plan(&demo(), "bass-eq", Some("808")).unwrap()).unwrap()).unwrap();

        let mut full = demo();
        full["tracks"][1]["effects"] = json!([]);
        full["tracks"][1]["volumeDb"] = json!(0.0);
        full["tracks"][1]["pan"] = json!(0.0);
        full["panLaw"] = json!("linear");
        let (mix, stems) = render::render_stems(&Song::from_json(&full.to_string()).unwrap()).unwrap();
        let mono = |s: &render::Stem| s.left.iter().zip(&s.right).map(|(l, r)| 0.5 * (l + r)).collect::<Vec<f32>>();
        let bass = mono(&stems[1]);
        let kick = mono(&stems[3]);

        assert_eq!(preview.input.len(), mix.left.len());
        assert!(rms(&bass) > 1e-3, "the bass plays");
        let diff: Vec<f32> = preview.input.iter().zip(&bass).map(|(a, b)| a - b).collect();
        assert!(rms(&diff) < 1e-4 * rms(&bass).max(1.0), "input off by {} (rms {})", rms(&diff), rms(&bass));
        let diff: Vec<f32> = preview.overlay.iter().zip(&kick).map(|(a, b)| a - b).collect();
        assert!(rms(&diff) < 1e-4 * rms(&kick).max(1.0), "overlay off by {}", rms(&diff));
    }

    #[test]
    fn a_master_input_is_the_mix() {
        let mut v = demo();
        v["tracks"][1]["effects"] = json!([]);
        v["masterEffects"] = json!([{ "type": "hosted", "effect": "limiter" }]);
        let (preview, _played) = render(prepare(plan(&v, "limiter", None).unwrap()).unwrap()).unwrap();
        v["masterEffects"] = json!([]);
        v["masterVolumeDb"] = json!(0.0);
        let full = render::render(&Song::from_json(&v.to_string()).unwrap()).unwrap();
        let mono: Vec<f32> = full.left.iter().zip(&full.right).map(|(l, r)| 0.5 * (l + r)).collect();
        assert_eq!(preview.input.len(), mono.len());
        assert!(preview.input == mono, "the master's input differs from the mix");
    }
}
