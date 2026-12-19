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

use std::sync::atomic::{AtomicBool, Ordering};

use serde_json::{Value, json};

use crate::effect;
use crate::instruments::hosted::CarveInstrumentHost;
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
    /// The mix less every track's own stem: what comes back from the one
    /// return left (a return's input, its tracks sending into it).
    Return,
}

/// A song rewritten to play what one effect hears.
#[derive(Debug, Clone)]
pub struct Plan {
    pub song: Song,
    pub tap: Tap,
    /// The overlay track's index in the rewritten song, if it plays there
    /// (not muted).
    pub overlay: Option<usize>,
    /// What its detector hears, when the effect is on a sidechain.
    pub sidechain: Option<SidechainTap>,
}

/// A sidechain's source as the detector hears it.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct SidechainTap {
    /// Its index in the rewritten song; None for a track the song does not
    /// have, which is heard as silence (as the player does).
    pub track: Option<usize>,
    /// How much of its left and right reach the detector. Carve wires both
    /// in at full level, so a centred kick is heard 6 dB over its mono mix.
    pub gains: [f32; 2],
}

/// The detector's share of the source's two channels, from the wires into
/// the effect's third channel on (0 and 1 are its audio). Without wires in
/// the spec, as the host lays them for a compressor: both, summed.
fn detector_gains(spec: &Value) -> [f32; 2] {
    let Some(wires) = spec.get("wires").and_then(|w| w.as_array()) else { return [1.0, 1.0] };
    let mut gains = [0.0, 0.0];
    for wire in wires {
        let end = |i: usize| wire.get(i).and_then(Value::as_u64);
        if let (Some(from @ 2..=3), Some(2)) = (end(0), end(1)) {
            gains[from as usize - 2] += 1.0;
        }
    }
    gains
}

/// What `render` keeps: mono, at the song's rate, from sample `start` of
/// the song on.
#[derive(Debug, Clone, Default)]
pub struct Preview {
    pub sample_rate: f64,
    pub start: u64,
    pub input: Vec<f32>,
    pub overlay: Vec<f32>,
    /// What the detector of an effect on a sidechain hears; empty without one.
    pub sidechain: Vec<f32>,
}

/// What `render` gives back when told to stop part way.
pub const CANCELLED: &str = "cancelled";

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

/// `plan` for a song handed over as structs (ffi_song.rs).
pub fn plan_song(song: &Song, effect: &str, overlay: Option<&str>) -> Result<Plan, String> {
    plan(&serde_json::to_value(song).map_err(|e| e.to_string())?, effect, overlay)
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
    let returns = array(&v, "returns").to_vec();
    let in_return = returns.iter().enumerate().find_map(|(r, b)| chain_position(array(b, "effects")).map(|k| (r, k)));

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
    // The sidechain's source, by id, and its share. Only a track's effects
    // have one to choose.
    let mut heard: Option<(String, [f32; 2])> = None;
    if let Some((target, k)) = in_track {
        let spec = &array(&tracks[target], "effects")[k];
        heard = effect::sidechain_source(spec).filter(|s| *s != track_id(&tracks[target])).map(|s| (s.to_string(), detector_gains(spec)));
        let heard_at = heard.as_ref().and_then(|(s, _)| tracks.iter().position(|t| track_id(t) == s));
        // Cut first, so a sidechain only the cut-off effects hear is not kept.
        let mut tracks = tracks.clone();
        if let Some(e) = tracks[target].get_mut("effects").and_then(|e| e.as_array_mut()) {
            e.truncate(k);
        }
        let mut start = vec![target];
        start.extend(overlay_at.filter(|&o| o != target));
        start.extend(heard_at.filter(|&h| Some(h) != overlay_at));
        let mut keep = with_sidechain_sources(&tracks, start);
        keep.sort_unstable();
        let mut out = Vec::new();
        for &i in &keep {
            let mut t = tracks[i].clone();
            alone(&mut t);
            if i == target {
                neutral(&mut t);
            } else if Some(i) == overlay_at || Some(i) == heard_at {
                // For its stem. A sidechain hears a muted source too.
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
    } else if let Some((r, k)) = in_return {
        // The tracks that send into it, straight to the master and sending
        // only there: the mix less their own stems is what comes back.
        let return_id = returns[r].get("id").and_then(|i| i.as_str()).unwrap_or("").to_string();
        let sends_here = |t: &Value| array(t, "sends").iter().any(|s| s.get("to").and_then(|x| x.as_str()) == Some(return_id.as_str()));
        let senders: Vec<usize> = (0..tracks.len()).filter(|&i| !tracks[i].get("mute").and_then(|m| m.as_bool()).unwrap_or(false) && sends_here(&tracks[i])).collect();
        let mut start = senders.clone();
        start.extend(overlay_at.filter(|o| !senders.contains(o)));
        let return_effects = array(&returns[r], "effects")[..k].to_vec();
        for source in return_effects.iter().filter_map(effect::sidechain_source) {
            start.extend(tracks.iter().position(|t| track_id(t) == source));
        }
        let mut keep = with_sidechain_sources(&tracks, start);
        keep.sort_unstable();
        keep.dedup();
        let mut out = Vec::new();
        for &i in &keep {
            let mut t = tracks[i].clone();
            if let Some(o) = t.as_object_mut() {
                o.remove("group");
            }
            if senders.contains(&i) {
                let only_here: Vec<Value> = array(&t, "sends")
                    .iter()
                    .filter(|s| s.get("to").and_then(|x| x.as_str()) == Some(return_id.as_str()))
                    .cloned()
                    .collect();
                t["sends"] = Value::Array(only_here);
            } else {
                alone(&mut t);
                t["mute"] = json!(Some(i) != overlay_at);
            }
            out.push(t);
        }
        let mut bus = returns[r].clone();
        if let Some(e) = bus.get_mut("effects").and_then(|e| e.as_array_mut()) {
            e.truncate(k);
        }
        neutral(&mut bus);
        tap = Tap::Return;
        v["tracks"] = Value::Array(out);
        v["groups"] = json!([]);
        v["returns"] = json!([bus]);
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

    // From the rewritten value as it stands, not written out and read
    // again: a number serde_json writes shortest and reads back without
    // float_roundtrip may come back an ulp off.
    let song: Song = serde_json::from_value(v).map_err(|e| e.to_string())?;
    song.validate()?;
    // As the arrangement orders them: the tracks that play, then the muted
    // ones a sidechain hears. A muted overlay has no stem to show.
    let overlay = overlay.and_then(|o| song.tracks.iter().position(|t| t.id() == o && !t.mute));
    let sidechain = heard.map(|(source, gains)| SidechainTap { track: song.tracks.iter().position(|t| t.id() == source), gains });
    Ok(Plan { song, tap, overlay, sidechain })
}

/// A plan prepared for `render`: its instruments made (the host's create
/// and prepare run here, on the caller's thread).
pub struct Prepared {
    plan: Plan,
    arrangement: Arrangement,
}

pub fn prepare(plan: Plan) -> Result<Prepared, String> {
    prepare_hosted(plan, None)
}

/// `prepare`, with `host` (the preview's own instrument host) making the
/// song's hosted instruments and effects.
pub fn prepare_hosted(plan: Plan, host: Option<&CarveInstrumentHost>) -> Result<Prepared, String> {
    let arrangement = Arrangement::prepare_hosted(&plan.song, plan.song.sample_rate, BLOCK_SIZE, host)?;
    Ok(Prepared { plan, arrangement })
}

/// Renders the whole song once. Any one thread; the instruments come back
/// to be dropped where the caller chooses (`Played`).
pub fn render(prepared: Prepared) -> Result<(Preview, Played), String> {
    render_window(prepared, None, &AtomicBool::new(false))
}

/// Renders song samples `[from, to)` (clamped to the song), or the whole
/// song for `None`: a window around the playhead costs a fraction of the
/// song. The instruments start at `from`, so the caller asks for a few
/// seconds before what it shows, for them and the effects to settle.
/// `cancel`, read between blocks, ends it early with `CANCELLED`.
pub fn render_window(prepared: Prepared, window: Option<(u64, u64)>, cancel: &AtomicBool) -> Result<(Preview, Played), String> {
    render_window_until(prepared, window, || cancel.load(Ordering::Relaxed))
}

/// `render_window`, stopping when `cancelled` says so (asked between blocks).
pub fn render_window_until(prepared: Prepared, window: Option<(u64, u64)>, cancelled: impl Fn() -> bool) -> Result<(Preview, Played), String> {
    let Prepared { plan, arrangement } = prepared;
    let latency = arrangement.latency();
    let track_latency = latency - arrangement.master_latency();
    let song_length = arrangement.export_length();
    let (from, to) = window.map_or((0, song_length), |(a, b)| (a.min(song_length), b.min(song_length)));
    let to = to.max(from);
    let total = usize::try_from(to - from).map_err(|_| "song too long".to_string())? + latency;

    // Stems by arrangement index: the tracks that play come first, in order,
    // so a playing track's arrangement index is its index among them.
    let playing: Vec<usize> = (0..plan.song.tracks.len()).filter(|&i| !plan.song.tracks[i].mute).collect();
    let stem_of = |i: usize| playing.iter().position(|&p| p == i);
    let tap_stem = match plan.tap {
        Tap::Track(i) => Some(stem_of(i).ok_or("the effect's track does not play")?),
        _ => None,
    };
    let overlay_stem = plan.overlay.and_then(stem_of);
    let side_stem = plan.sidechain.and_then(|s| s.track).and_then(stem_of);
    // A return's input is the mix less every playing track's stem.
    let stems = if plan.tap == Tap::Return { playing.len() } else { tap_stem.max(overlay_stem).max(side_stem).map_or(0, |s| s + 1) };

    let (mut controller, mut player) = player::new(BLOCK_SIZE);
    controller.replace(arrangement)?;
    if from > 0 {
        controller.seek(from)?;
    }
    controller.play()?;
    let mut tracks_sum = if plan.tap == Tap::Return { vec![0.0f32; total] } else { Vec::new() };

    let mut mix = vec![0.0f32; total];
    let mut tapped = if tap_stem.is_some() { vec![0.0f32; total] } else { Vec::new() };
    let mut overlay = if overlay_stem.is_some() { vec![0.0f32; total] } else { Vec::new() };
    let mut sidechain = if plan.sidechain.is_some() { vec![0.0f32; total] } else { Vec::new() };
    let (mut l, mut r) = (vec![0.0f32; BLOCK_SIZE], vec![0.0f32; BLOCK_SIZE]);
    let (mut sl, mut sr) = (vec![0.0f32; BLOCK_SIZE * stems], vec![0.0f32; BLOCK_SIZE * stems]);
    let mono = |dst: &mut [f32], a: &[f32], b: &[f32]| {
        for ((d, x), y) in dst.iter_mut().zip(a).zip(b) {
            *d = 0.5 * (x + y);
        }
    };
    let mut at = 0;
    while at < total {
        if cancelled() {
            return Err(CANCELLED.into());
        }
        let n = BLOCK_SIZE.min(total - at);
        let (bl, br) = (&mut l[..n], &mut r[..n]);
        let (stl, str_) = (&mut sl[..n * stems], &mut sr[..n * stems]);
        // The audio path proper, checked as `render`'s is (debug builds).
        assert_no_alloc::assert_no_alloc(|| player.process_with_stems(bl, br, stl, str_));
        mono(&mut mix[at..at + n], bl, br);
        if let Some(s) = tap_stem {
            mono(&mut tapped[at..at + n], &stl[s * n..(s + 1) * n], &str_[s * n..(s + 1) * n]);
        }
        if let Some(s) = overlay_stem {
            mono(&mut overlay[at..at + n], &stl[s * n..(s + 1) * n], &str_[s * n..(s + 1) * n]);
        }
        if let (Some(s), Some(side)) = (side_stem, plan.sidechain) {
            let (a, b) = (&stl[s * n..(s + 1) * n], &str_[s * n..(s + 1) * n]);
            for ((d, x), y) in sidechain[at..at + n].iter_mut().zip(a).zip(b) {
                *d = side.gains[0] * x + side.gains[1] * y;
            }
        }
        if !tracks_sum.is_empty() {
            let sum = &mut tracks_sum[at..at + n];
            for s in 0..stems {
                for (i, d) in sum.iter_mut().enumerate() {
                    *d += 0.5 * (stl[s * n + i] + str_[s * n + i]);
                }
            }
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
    trim(&mut sidechain);
    // The stems' sum lags as the mix does: it went into it.
    if !tracks_sum.is_empty() {
        tracks_sum.drain(..latency.min(tracks_sum.len()));
        tracks_sum.resize(length, 0.0);
    }
    let input = match plan.tap {
        Tap::Track(_) => tapped,
        Tap::Mix => mix,
        Tap::MixLessOverlay => {
            for (m, o) in mix.iter_mut().zip(&overlay) {
                *m -= o;
            }
            mix
        }
        Tap::Return => {
            for (m, t) in mix.iter_mut().zip(&tracks_sum) {
                *m -= t;
            }
            mix
        }
    };
    Ok((Preview { sample_rate: plan.song.sample_rate, start: from, input, overlay, sidechain }, (controller, player)))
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

    // Whatever track is shown beside it, or none: the detector hears the
    // sidechain's source, muted or not, its two channels along the wires.
    #[test]
    fn a_sidechained_effects_detector_hears_its_source() {
        let mut v = demo();
        v["tracks"][3]["mute"] = json!(true);
        // Nothing before it, which would need a host to render.
        v["tracks"][1]["effects"] = json!([{ "type": "hosted", "effect": "bass-comp", "sidechain": "808" }, { "type": "hosted", "effect": "bass-eq" }]);
        for overlay in [None, Some("808"), Some("Pad")] {
            let p = plan(&v, "bass-comp", overlay).unwrap();
            let side = p.sidechain.unwrap();
            assert_eq!(p.song.tracks[side.track.unwrap()].id(), "808");
            assert_eq!(side.gains, [1.0, 1.0]);
        }
        assert_eq!(plan(&v, "bass-eq", None).unwrap().sidechain, None);

        let (alone, _a) = render(prepare(plan(&v, "bass-comp", None).unwrap()).unwrap()).unwrap();
        let (beside, _b) = render(prepare(plan(&v, "bass-comp", Some("808")).unwrap()).unwrap()).unwrap();
        assert!(alone.overlay.is_empty() && alone.sidechain.len() == alone.input.len());
        assert!(rms(&alone.sidechain) > 1e-3, "the kick is heard");
        // Both channels at full level: twice the mono mix shown beside it.
        let diff: Vec<f32> = alone.sidechain.iter().zip(&beside.overlay).map(|(s, o)| s - 2.0 * o).collect();
        assert!(rms(&diff) < 1e-4, "off by {}", rms(&diff));

        // Only the left wired in; and a source that is not in the song is silence.
        v["tracks"][1]["effects"][0]["wires"] = json!([[0, 0], [1, 1], [2, 2]]);
        assert_eq!(plan(&v, "bass-comp", None).unwrap().sidechain.unwrap().gains, [1.0, 0.0]);
        v["tracks"][1]["effects"][0]["sidechain"] = json!("gone");
        let (gone, _c) = render(prepare(plan(&v, "bass-comp", None).unwrap()).unwrap()).unwrap();
        assert!(gone.sidechain.len() == gone.input.len() && gone.sidechain.iter().all(|s| *s == 0.0));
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

    // A window from the middle of the song: once its instruments have run a
    // couple of seconds, it is what the whole song's render has there.
    #[test]
    fn a_window_is_the_songs_render_there() {
        let rate = 32000.0;
        let (whole, _a) = render(prepare(plan(&demo(), "bass-eq", Some("808")).unwrap()).unwrap()).unwrap();
        let from = (6.0 * rate) as u64;
        let to = from + (7.0 * rate) as u64;
        let (window, _b) =
            render_window(prepare(plan(&demo(), "bass-eq", Some("808")).unwrap()).unwrap(), Some((from, to)), &AtomicBool::new(false)).unwrap();
        assert_eq!(window.start, from);
        assert_eq!(window.input.len() as u64, to - from);
        let settled = (2.0 * rate) as usize;
        assert!(rms(&whole.input[from as usize + settled..to as usize]) > 1e-3, "the bass plays there");
        for (got, all) in [(&window.input, &whole.input), (&window.overlay, &whole.overlay)] {
            let want = &all[from as usize + settled..to as usize];
            // By level, 100 ms at a time: a synth's oscillators run on from
            // where they were, so the samples themselves need not match.
            let envelope = |x: &[f32]| x.chunks(3200).map(rms).collect::<Vec<f64>>();
            let (a, b) = (envelope(&got[settled..]), envelope(want));
            let off = a.iter().zip(&b).map(|(x, y)| (x - y) * (x - y)).sum::<f64>().sqrt();
            let size = b.iter().map(|y| y * y).sum::<f64>().sqrt();
            assert!(off < 0.1 * size.max(1e-9), "window's level off by {off} (of {size})");
        }
    }

    #[test]
    fn a_cancelled_render_stops() {
        let cancel = AtomicBool::new(true);
        let r = render_window(prepare(plan(&demo(), "bass-eq", None).unwrap()).unwrap(), None, &cancel);
        assert_eq!(r.err().as_deref(), Some(CANCELLED));
    }

    fn with_return() -> Value {
        let mut v = demo();
        v["tracks"][1]["effects"] = json!([]);
        v["tracks"][0]["sends"] = json!([{ "to": "verb", "gainDb": -6.0 }]);
        v["tracks"][2]["sends"] = json!([{ "to": "verb", "gainDb": -3.0 }]);
        v["returns"] = json!([{ "id": "verb", "name": "Verb", "volumeDb": -8.0, "effects": [{ "type": "hosted", "effect": "verb-eq" }] }]);
        v
    }

    #[test]
    fn a_returns_effect_hears_the_tracks_sending_into_it() {
        let p = plan(&with_return(), "verb-eq", Some("808")).unwrap();
        assert_eq!(names(&p), ["Pad", "Pluck", "808"]);
        assert_eq!(p.tap, Tap::Return);
        assert!(p.song.returns.len() == 1 && p.song.returns[0].effects.is_empty() && p.song.returns[0].volume_db == 0.0);

        let (preview, _played) = render(prepare(p).unwrap()).unwrap();
        // The whole song with the return's fader at unity, less what each
        // track adds itself: what comes back from the return.
        let mut full = with_return();
        full["returns"][0]["effects"] = json!([]);
        full["returns"][0]["volumeDb"] = json!(0.0);
        full["masterVolumeDb"] = json!(0.0);
        let (mix, stems) = render::render_stems(&Song::from_json(&full.to_string()).unwrap()).unwrap();
        let mut back: Vec<f32> = mix.left.iter().zip(&mix.right).map(|(l, r)| 0.5 * (l + r)).collect();
        for s in &stems {
            for (b, (l, r)) in back.iter_mut().zip(s.left.iter().zip(&s.right)) {
                *b -= 0.5 * (l + r);
            }
        }
        assert!(rms(&back) > 1e-3, "the return plays");
        let n = preview.input.len().min(back.len());
        let diff: Vec<f32> = preview.input[..n].iter().zip(&back[..n]).map(|(a, b)| a - b).collect();
        assert!(rms(&diff) < 1e-4 * rms(&back).max(1.0), "return input off by {} (rms {})", rms(&diff), rms(&back));
    }
}
