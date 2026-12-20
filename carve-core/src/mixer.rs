//! Track volume and pan, summed into the master. No buses, sends or effects
//! yet: the smallest mixer that lets tracks sit against each other.
//!
//! The gains follow carve-daw's mixer, which is tracktion's VolumeAndPanPlugin
//! with carve-daw's patch (patches/tracktion-pan-law-3db-unity-centre.patch):
//! the same steps in single precision, so a track sits at the same level here
//! as it does there.

use serde::{Deserialize, Serialize};

use crate::automation::Automation;

/// How pan splits a track between the sides. carve-daw stores one per song.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum PanLaw {
    /// Constant power, unity in the centre: each side `sqrt2 * sin`, so a
    /// centred track is where it was and turning it changes the image, not
    /// the loudness (+3 dB on the near side at the extreme). What new
    /// carve-daw songs use.
    #[default]
    EqualPower,
    /// Each side `1 -/+ pan`: the near side +6 dB at the extreme, and the
    /// total power up 3 dB. What carve-daw songs from before the choice use.
    Linear,
}

// tracktion's fader scale (tracktion_AudioUtilities.cpp, volScaleFactor).
const VOL_SCALE: f32 = 20.0;

/// A track's dB to its gain the way tracktion gets there: through the fader
/// position the plugin stores, in floats. Not quite 10^(dB/20). An aux
/// send's level goes the same way.
pub fn fader_gain(db: f32) -> f32 {
    position_gain(fader_position(db))
}

// decibelsToVolumeFaderPosition, held to the parameter's range (0 to 1) as
// tracktion's volume and send-level parameters hold it: a fader tops out at
// +6 dB, whatever dB the song asks for. (The mixer's faders never ask for
// more; a song written some other way can.)
fn fader_position(db: f32) -> f32 {
    if db > -100.0 { ((db - 6.0) * (1.0 / VOL_SCALE)).exp().min(1.0) } else { 0.0 }
}

// volumeFaderPositionToGain: what volume automation's values (fader
// positions, 0 to 1) are turned into.
fn position_gain(pos: f32) -> f32 {
    if pos > 0.0 { 10.0f32.powf(((VOL_SCALE * pos.ln()) + 6.0) * (1.0 / 20.0)) } else { 0.0 }
}

/// tracktion's getGainsFromVolumeFaderPositionAndPan, for the two laws carve-daw uses.
fn pan_gains(gain: f32, pan: f32, law: PanLaw) -> (f32, f32) {
    match law {
        PanLaw::Linear => {
            let pv = pan * gain;
            (gain - pv, gain + pv)
        }
        PanLaw::EqualPower => {
            let half_pi = std::f32::consts::PI * 0.5;
            let p = (pan + 1.0) * 0.5;
            let l = ((1.0 - p) * half_pi).sin();
            let r = (p * half_pi).sin();
            // The patch scales the -3 dB sine law up by sqrt2; tracktion's
            // pow (x, 1.0) before it is x exactly, so it is left out here.
            (l * gain * std::f32::consts::SQRT_2, r * gain * std::f32::consts::SQRT_2)
        }
    }
}

pub struct ChannelStrip {
    gain_l: f32,
    gain_r: f32,
    automated: Option<Box<Automated>>,
}

/// A strip whose volume or pan is automated: tracktion's VolumeAndPanPlugin
/// with its parameters following their curves, which it reads at the start
/// of every 128 samples (PluginNode's fine-grain automation) and glides to
/// over 50 ms (its smoothed gains).
struct Automated {
    volume: Option<Automation>,
    pan: Option<Automation>,
    position: f32,
    static_pan: f32,
    law: PanLaw,
    sub_block: usize,
    left: Smoothed,
    right: Smoothed,
    started: bool,
    /// A strip with no curves that glides only when a new version of it
    /// takes over (`ChannelStrip::gliding`): the gains it glides to.
    fixed: Option<(f32, f32)>,
}

// The first track sample of a block on the song's clock, and the block's
// length: where a strip's automation reads its curves.
#[derive(Debug, Clone, Copy)]
pub struct BlockTime {
    pub start: i64,
    pub len: usize,
    pub rate: f64,
}

impl ChannelStrip {
    pub fn new(volume_db: f64, pan: f64, law: PanLaw) -> Self {
        let (gain_l, gain_r) = pan_gains(fader_gain(volume_db as f32), pan.clamp(-1.0, 1.0) as f32, law);
        ChannelStrip { gain_l, gain_r, automated: None }
    }

    /// A strip whose volume (fader positions) or pan (-1 to 1) follows a
    /// curve; the other stays at `volume_db` or `pan`. Without either, the
    /// fixed strip.
    pub fn automated(volume_db: f64, pan: f64, law: PanLaw, volume: Option<Automation>, pan_curve: Option<Automation>, rate: f64) -> Self {
        let mut strip = Self::new(volume_db, pan, law);
        if volume.is_some() || pan_curve.is_some() {
            // tracktion's sub-block: 128 samples, scaled for rates far from 44.1k.
            let sub_block = 128usize.max(128 * (rate / 44100.0).round() as usize);
            let steps = (0.05 * rate).floor() as i32;
            strip.automated = Some(Box::new(Automated {
                volume,
                pan: pan_curve,
                position: fader_position(volume_db as f32),
                static_pan: pan.clamp(-1.0, 1.0) as f32,
                law,
                sub_block,
                left: Smoothed::new(steps),
                right: Smoothed::new(steps),
                started: false,
                fixed: None,
            }));
        }
        strip
    }

    /// For playback: a strip that glides to its gains when it takes over
    /// from the playing version of itself (`carry_on_from`), curves or not,
    /// as tracktion's fader smooths every move over 50 ms. Once there it
    /// applies the very gains the fixed strip would.
    pub fn gliding(mut self, rate: f64) -> Self {
        if self.automated.is_none() {
            let steps = (0.05 * rate).floor() as i32;
            self.automated = Some(Box::new(Automated {
                volume: None,
                pan: None,
                position: 0.0,
                static_pan: 0.0,
                law: PanLaw::default(),
                sub_block: 128usize.max(128 * (rate / 44100.0).round() as usize),
                left: Smoothed::new(steps),
                right: Smoothed::new(steps),
                started: false,
                fixed: Some((self.gain_l, self.gain_r)),
            }));
        }
        self
    }

    /// Audio thread, when this strip replaces `old` on the same track while
    /// it plays: starts from the gains `old` had got to (mid-glide, if it
    /// was gliding), so the swap is heard as a fader moving, not a jump.
    /// Never allocates.
    pub fn carry_on_from(&mut self, old: &ChannelStrip) {
        let Some(a) = self.automated.as_deref_mut() else { return };
        match old.automated.as_deref() {
            Some(o) if o.started => {
                a.left = o.left;
                a.right = o.right;
                a.started = true;
            }
            Some(_) => {}
            None => {
                a.left.set_current_and_target(old.gain_l);
                a.right.set_current_and_target(old.gain_r);
                a.started = true;
            }
        }
    }

    pub fn gains(&self) -> (f32, f32) {
        (self.gain_l, self.gain_r)
    }

    /// Applies the fader to `l`/`r` in place: samples `from..` of the block
    /// `time` describes.
    pub fn apply(&mut self, l: &mut [f32], r: &mut [f32], time: BlockTime, from: usize) {
        let Some(a) = self.automated.as_deref_mut() else {
            for s in l.iter_mut() {
                *s *= self.gain_l;
            }
            for s in r.iter_mut() {
                *s *= self.gain_r;
            }
            return;
        };
        // Sub-blocks start every `sub_block` samples from the block's start,
        // each reading the curves at its own start, which tracktion takes as
        // that fraction of the block's time range.
        let block_start = time.start as f64 / time.rate;
        let block_length = (time.start + time.len as i64) as f64 / time.rate - block_start;
        let mut done = 0;
        while done < l.len() {
            let at = from + done;
            let len = (a.sub_block - at % a.sub_block).min(l.len() - done);
            let t = block_start + block_length * (at as f64 / time.len as f64);
            let (gl, gr) = match a.fixed {
                Some(gains) => gains,
                None => {
                    let position = a.volume.as_mut().map_or(a.position, |v| v.value_at(t));
                    let pan = a.pan.as_mut().map_or(a.static_pan, |p| p.value_at(t));
                    pan_gains(position_gain(position), pan, a.law)
                }
            };
            if !a.started {
                // Starts where it is set, rather than gliding up from nothing.
                a.left.set_current_and_target(gl);
                a.right.set_current_and_target(gr);
                a.started = true;
            }
            a.left.set_target(gl);
            a.right.set_target(gr);
            a.left.apply(&mut l[done..done + len]);
            a.right.apply(&mut r[done..done + len]);
            done += len;
        }
    }
}

/// Adds `l`/`r` into `out_l`/`out_r`.
pub fn add_into(l: &[f32], r: &[f32], out_l: &mut [f32], out_r: &mut [f32]) {
    for (o, s) in out_l.iter_mut().zip(l) {
        *o += s;
    }
    for (o, s) in out_r.iter_mut().zip(r) {
        *o += s;
    }
}

/// JUCE's linear SmoothedValue, as tracktion's fader uses it (and the
/// Electric Bass's amp).
#[derive(Clone, Copy)]
pub(crate) struct Smoothed {
    current: f32,
    target: f32,
    step: f32,
    countdown: i32,
    steps: i32,
}

impl Smoothed {
    pub(crate) fn new(steps: i32) -> Self {
        Smoothed { current: 0.0, target: 0.0, step: 0.0, countdown: 0, steps }
    }

    pub(crate) fn is_smoothing(&self) -> bool {
        self.countdown > 0
    }

    pub(crate) fn set_current_and_target(&mut self, v: f32) {
        self.current = v;
        self.target = v;
        self.countdown = 0;
    }

    pub(crate) fn set_target(&mut self, v: f32) {
        // juce::approximatelyEqual's default tolerances.
        let diff = (v - self.target).abs();
        if diff <= f32::MIN_POSITIVE || diff <= f32::EPSILON * v.abs().max(self.target.abs()) {
            return;
        }
        if self.steps <= 0 {
            self.set_current_and_target(v);
            return;
        }
        self.target = v;
        self.countdown = self.steps;
        self.step = (self.target - self.current) / self.countdown as f32;
    }

    pub(crate) fn next(&mut self) -> f32 {
        if self.countdown <= 0 {
            return self.target;
        }
        self.countdown -= 1;
        if self.countdown > 0 {
            self.current += self.step;
        } else {
            self.current = self.target;
        }
        self.current
    }

    fn apply(&mut self, samples: &mut [f32]) {
        if self.countdown > 0 {
            for s in samples {
                *s *= self.next();
            }
        } else {
            for s in samples {
                *s *= self.target;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn gains(pan: f64, law: PanLaw) -> (f32, f32) {
        ChannelStrip::new(0.0, pan, law).gains()
    }

    #[test]
    fn equal_power_is_unity_in_the_centre_and_constant_power_across() {
        let (l, r) = gains(0.0, PanLaw::EqualPower);
        assert!((l - 1.0).abs() < 1e-6 && (r - 1.0).abs() < 1e-6, "{l} {r}");
        for i in -20..=20 {
            let (l, r) = gains(f64::from(i) / 20.0, PanLaw::EqualPower);
            assert!((l * l + r * r - 2.0).abs() < 1e-5, "power at {i}: {}", l * l + r * r);
        }
        // The extremes: the near side +3 dB, the far side silent.
        let (l, r) = gains(-1.0, PanLaw::EqualPower);
        assert!((l - std::f32::consts::SQRT_2).abs() < 1e-6 && r.abs() < 1e-6, "{l} {r}");
    }

    #[test]
    fn linear_doubles_the_near_side_at_the_extreme() {
        assert_eq!(gains(0.0, PanLaw::Linear), (1.0, 1.0));
        assert_eq!(gains(1.0, PanLaw::Linear), (0.0, 2.0));
        assert_eq!(gains(-0.5, PanLaw::Linear), (1.5, 0.5));
    }

    #[test]
    fn a_fader_tops_out_at_plus_six_db_like_tracktions_parameter() {
        let top = fader_gain(6.0);
        assert!((top - 1.995_262).abs() < 1e-4, "{top}");
        assert_eq!(fader_gain(12.0), top);
        assert_eq!(fader_gain(40.0), top);
    }

    #[test]
    fn volume_goes_through_the_fader_like_tracktion() {
        // 0 dB is unity to within a float; -6 dB is about half.
        let (l, _) = gains(0.0, PanLaw::Linear);
        assert!((l - 1.0).abs() < 1e-6);
        let (l, _) = ChannelStrip::new(-6.0, 0.0, PanLaw::Linear).gains();
        assert!((l - 0.501_187).abs() < 1e-5, "{l}");
        assert_eq!(ChannelStrip::new(-100.0, 0.0, PanLaw::Linear).gains(), (0.0, 0.0));
    }

    fn run(strip: &mut ChannelStrip, rate: f64, seconds: f64) -> Vec<f32> {
        let mut out = Vec::new();
        let mut start = 0i64;
        while (start as f64) < seconds * rate {
            let (mut l, mut r) = (vec![1.0f32; 512], vec![1.0f32; 512]);
            strip.apply(&mut l, &mut r, BlockTime { start, len: 512, rate }, 0);
            out.extend_from_slice(&l);
            start += 512;
        }
        out
    }

    #[test]
    fn automated_volume_reads_fader_positions() {
        use crate::automation::{AutoPoint, Automation};
        let point = |beat, value| AutoPoint { beat, value, curve: 0.0 };
        // Position 1 is +6 dB, whatever the fixed volume says.
        let volume = Automation::new(&[point(0.0, 1.0)], 1.0, |b| b);
        let mut strip = ChannelStrip::automated(-20.0, 0.0, PanLaw::EqualPower, volume, None, 48000.0);
        let out = run(&mut strip, 48000.0, 0.1);
        assert_eq!(out[0], ChannelStrip::new(6.0, 0.0, PanLaw::EqualPower).gains().0);
    }

    #[test]
    fn automated_volume_glides_to_a_step_over_50_ms() {
        use crate::automation::{AutoPoint, Automation};
        let point = |beat, value| AutoPoint { beat, value, curve: 0.0 };
        let volume = Automation::new(&[point(0.5, 1.0), point(0.5, 0.0)], 1.0, |b| b);
        let rate = 48000.0;
        let mut strip = ChannelStrip::automated(0.0, 0.0, PanLaw::EqualPower, volume, None, rate);
        let out = run(&mut strip, rate, 1.0);
        let full = ChannelStrip::new(6.0, 0.0, PanLaw::EqualPower).gains().0;
        // tracktion's table samples the curve every 10 ms, so the step is a
        // 10 ms slope, and the fader glides 50 ms behind that.
        assert_eq!(out[(0.48 * rate) as usize], full);
        assert_eq!(out[(0.57 * rate) as usize], 0.0);
        assert!(out.windows(2).all(|w| w[1] <= w[0]));
        // Read every 128 samples: the glide's target moves only there.
        let first = out.iter().position(|&g| g < full).unwrap();
        assert_eq!(first % 128, 0);
    }

    #[test]
    fn a_gliding_strip_taking_over_carries_on_from_the_old_gains() {
        let rate = 48000.0;
        let fixed = ChannelStrip::new(-6.0, 0.3, PanLaw::EqualPower);

        // The same fader: the same bits as the strip it replaced.
        let mut same = ChannelStrip::new(-6.0, 0.3, PanLaw::EqualPower).gliding(rate);
        same.carry_on_from(&fixed);
        assert!(run(&mut same, rate, 0.1).iter().all(|&g| g == fixed.gains().0));

        // Moved: from the old gain to the new over 50 ms, never a jump.
        let mut moved = ChannelStrip::new(-18.0, 0.3, PanLaw::EqualPower).gliding(rate);
        moved.carry_on_from(&fixed);
        let out = run(&mut moved, rate, 0.1);
        let (from, to) = (fixed.gains().0, ChannelStrip::new(-18.0, 0.3, PanLaw::EqualPower).gains().0);
        assert!(out[0] < from && out[0] > to, "{} not between {from} and {to}", out[0]);
        assert!(out.windows(2).all(|w| w[1] <= w[0] && w[0] - w[1] < (from - to) / 1000.0));
        assert_eq!(out[(0.05 * rate) as usize], to);

        // A gliding strip taking over from another carries its glide on.
        let mut again = ChannelStrip::new(-18.0, 0.3, PanLaw::EqualPower).gliding(rate);
        let mut half = ChannelStrip::new(-18.0, 0.3, PanLaw::EqualPower).gliding(rate);
        half.carry_on_from(&fixed);
        let started = run(&mut half, rate, 0.01);
        again.carry_on_from(&half);
        let rest = run(&mut again, rate, 0.1);
        assert!(rest[0] < *started.last().unwrap() && rest[0] > to);
    }
}
