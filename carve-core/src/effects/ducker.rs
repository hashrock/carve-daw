//! The Ducker: src/kernels/ducker/Ducker.cpp and DuckerDsp.h, ported line
//! for line.
//!
//! Volume ducking keyed from a kick's notes, the "pump" of EDM: it is handed
//! the times the kick's notes start (the host's events, as pairs of the time
//! in seconds and how long a beat is there) and shapes its input by the song
//! position alone, reading a fixed shape at the age of the last note. So it
//! is the same on every pass, starts on the note, and does not care what the
//! kick sounds like. Not playing, or with no notes, it heads for unity.

use super::{Context, KernelEffect, round_to_int};

pub const NUM_PARAMS: usize = 6;
const DEPTH: usize = 0;
const ATTACK: usize = 1;
const HOLD: usize = 2;
const RELEASE: usize = 3;
const SYNC: usize = 4;
const CURVE: usize = 5;

/// Meters: the gain the block ended on (1 = untouched), and how long before
/// the block's end the last note was (negative when there was none or the
/// transport was stopped): the window's dot and its playhead on the curve.
pub const METER_GAIN: usize = 0;
pub const METER_SINCE_TRIGGER: usize = 1;

/// The synced release lengths, in beats. Index 0 is off: the release is the
/// millisecond value.
const RELEASE_DIVISIONS: [f64; 8] = [0.0, 0.125, 0.25, 0.5, 0.75, 1.0, 1.5, 2.0];

#[derive(Clone, Copy)]
pub struct Settings {
    pub depth: f64,
    pub attack_ms: f64,
    pub hold_ms: f64,
    pub release_ms: f64,
    pub sync: i32,
    pub curve: f64,
}

/// std::clamp
fn clamp<T: PartialOrd>(v: T, lo: T, hi: T) -> T {
    if v < lo {
        lo
    } else if hi < v {
        hi
    } else {
        v
    }
}

/// std::max: (a < b) ? b : a.
fn max(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}

fn clamp_sync(sync: i32) -> i32 {
    clamp(sync, 0, RELEASE_DIVISIONS.len() as i32 - 1)
}

pub fn settings_for(p: &[f32]) -> Settings {
    Settings {
        depth: clamp(f64::from(p[DEPTH]) * 0.01, 0.0, 1.0),
        attack_ms: f64::from(p[ATTACK]),
        hold_ms: f64::from(p[HOLD]),
        release_ms: f64::from(p[RELEASE]),
        sync: clamp_sync(round_to_int(f64::from(p[SYNC]))),
        curve: f64::from(p[CURVE]),
    }
}

fn release_seconds(s: &Settings, seconds_per_beat: f64) -> f64 {
    let sync = clamp_sync(s.sync);

    if sync > 0 {
        return RELEASE_DIVISIONS[sync as usize] * seconds_per_beat;
    }

    max(0.0, s.release_ms) * 0.001
}

/// How far along the release the gain has come back, for x from 0 (still at
/// the bottom) to 1 (back at unity).
fn recovery(x: f64, curve: f64) -> f64 {
    let x = clamp(x, 0.0, 1.0);
    let exponent = 4.0f64.powf(clamp(curve, -1.0, 1.0));
    x.powf(exponent)
}

/// How much one note is pulling the level down, `age` seconds after it: 0
/// not at all, 1 the full depth.
fn duck_amount(s: &Settings, mut age: f64, seconds_per_beat: f64) -> f64 {
    if age < 0.0 {
        return 0.0;
    }

    let attack = max(0.0, s.attack_ms) * 0.001;

    if age < attack {
        return age / attack;
    }

    age -= attack;
    let hold = max(0.0, s.hold_ms) * 0.001;

    if age < hold {
        return 1.0;
    }

    age -= hold;
    let release = release_seconds(s, seconds_per_beat);

    if release <= 0.0 || age >= release {
        return 0.0;
    }

    1.0 - recovery(age / release, s.curve)
}

/// The gain for one note on its own, `age` seconds after it.
pub fn gain_after_trigger(s: &Settings, age: f64, seconds_per_beat: f64) -> f64 {
    1.0 - clamp(s.depth, 0.0, 1.0) * duck_amount(s, age, seconds_per_beat)
}

/// A note: when it starts (seconds) and how long a beat is there. As the
/// C++ kernels::ducker::Trigger lays it out, which the host hands over.
#[repr(C)]
#[derive(Clone, Copy)]
struct Trigger {
    time: f64,
    seconds_per_beat: f64,
}

/// The index of the last trigger at or before t, or -1. Triggers are sorted.
/// As std::upper_bound with `t < time`, NaN included.
#[allow(clippy::neg_cmp_op_on_partial_ord)]
fn last_trigger_at_or_before(triggers: &[Trigger], t: f64) -> isize {
    triggers.partition_point(|trigger| !(t < trigger.time)) as isize - 1
}

/// The gain at a point in the song: the two most recent notes both
/// consulted, the deeper winning.
fn gain_at(s: &Settings, triggers: &[Trigger], t: f64, index: isize) -> f64 {
    let mut amount = 0.0f64;
    let mut i = index;

    while i >= 0 && i >= index - 1 {
        let trigger = triggers[i as usize];
        amount = max(amount, duck_amount(s, t - trigger.time, trigger.seconds_per_beat));
        i -= 1;
    }

    1.0 - clamp(s.depth, 0.0, 1.0) * amount
}

pub struct Ducker {
    sample_rate: f64,
    current: f64,
    meters: [f32; 2],
}

impl Default for Ducker {
    fn default() -> Self {
        Ducker { sample_rate: 44100.0, current: 1.0, meters: [1.0, -1.0] }
    }
}

impl KernelEffect for Ducker {
    fn prepare(&mut self, sample_rate: f64, _max_block: usize) {
        self.sample_rate = if sample_rate > 0.0 { sample_rate } else { 44100.0 };
        self.current = 1.0;
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn meters(&self) -> &[f32] {
        &self.meters
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], params: &[f32], ctx: &Context) {
        let s = settings_for(params);
        let num_channels = channels.len().min(2);
        let num_samples = channels.first().map_or(0, |c| c.len());

        let triggers = pairs(ctx.events);

        let coefficient = 1.0 - (-1.0 / (0.0005 * self.sample_rate)).exp();
        let active = ctx.playing && !triggers.is_empty() && s.depth > 0.0;
        let mut index = if active { last_trigger_at_or_before(triggers, ctx.time) } else { -1 };

        for i in 0..num_samples {
            let mut target = 1.0f64;

            if active {
                let t = ctx.time + i as f64 / self.sample_rate;

                while ((index + 1) as usize) < triggers.len() && triggers[(index + 1) as usize].time <= t {
                    index += 1;
                }

                target = gain_at(&s, triggers, t, index);
            }

            self.current += (target - self.current) * coefficient;

            for channel in channels[..num_channels].iter_mut() {
                channel[i] *= self.current as f32;
            }
        }

        self.meters[METER_GAIN] = self.current as f32;
        self.meters[METER_SINCE_TRIGGER] = seconds_since_trigger(triggers, ctx, num_samples, self.sample_rate) as f32;
    }
}

/// How long before the block's end the last note was, or -1 when there was
/// none or the transport was stopped (kernels::ducker::Ducker::secondsSinceTrigger).
fn seconds_since_trigger(triggers: &[Trigger], ctx: &Context, num_samples: usize, sample_rate: f64) -> f64 {
    if !ctx.playing {
        return -1.0;
    }
    let block_end = ctx.time + num_samples as f64 / sample_rate;
    match last_trigger_at_or_before(triggers, block_end) {
        index if index >= 0 => block_end - triggers[index as usize].time,
        _ => -1.0,
    }
}

/// `events` as (time, seconds per beat) pairs; an odd last value is dropped.
fn pairs(events: &[f64]) -> &[Trigger] {
    let n = events.len() / 2;
    // SAFETY: Trigger is repr(C), two f64s with f64's alignment; n fit.
    unsafe { std::slice::from_raw_parts(events.as_ptr().cast::<Trigger>(), n) }
}

/// The shape one note gives: the gain (0..1) at each age in `xs` (seconds
/// after the note), at 120 bpm where the release is synced.
pub fn shape(params: &[f32], _sample_rate: f64, xs: &[f32], ys: &mut [f32]) {
    let s = settings_for(params);
    for (x, y) in xs.iter().zip(ys.iter_mut()) {
        *y = gain_after_trigger(&s, f64::from(*x), 0.5) as f32;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_kick_pulls_the_level_down_and_lets_it_back() {
        let params = [80.0f32, 3.0, 0.0, 200.0, 0.0, 0.0];
        let mut d = Ducker::default();
        d.prepare(48000.0, 4800);
        let events = [0.1f64, 0.5];
        let mut l = vec![1.0f32; 4800 * 4];
        for block in l.chunks_mut(4800).enumerate() {
            let (n, samples) = block;
            let ctx = Context {
                playing: true,
                time: n as f64 * 0.1,
                bpm: 120.0,
                inputs: &[],
                events: &events,
                ..Context::IDLE
            };
            d.process_with(&mut [samples], &params, &ctx);
        }
        let at = |seconds: f64| l[(seconds * 48000.0) as usize];
        assert!(at(0.05) > 0.99, "before the note");
        assert!(at(0.11) < 0.25, "at the bottom: {}", at(0.11));
        assert!(at(0.35) > 0.99, "back after the release");
        assert!((d.meters()[METER_SINCE_TRIGGER] - 0.3).abs() < 1.0e-6, "the last block ended 0.3 s after the note");
    }
}
