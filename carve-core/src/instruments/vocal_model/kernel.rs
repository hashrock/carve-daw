//! The Modelled Voice's kernel (carve-daw's VocalModelKernel describes it
//! to the app): the voice and its room driven by the knobs, a part's notes sung
//! from plans the host made ahead, and live keys planned here, on the spot
//! (score.rs), singing the live lyric a mora per key.
//!
//! Played natively (native.rs), nothing is handed over per block: the host
//! binds its singer's tables once (`KernelEffect::bind_plans`, a
//! `PlanTable`). A trigger in the clip -- a SysEx naming a plan's id --
//! copies that plan's events into the voice's queue then and there, so no
//! plan is read after the block that triggers it, and the host frees a plan
//! only seconds after it took it out of the table. The live lyric is a
//! table the host replaces whole (an atomic pointer), freeing the old one
//! seconds later; where in it the next key is, is this kernel's own. No
//! lock, allocation or free on the audio thread.

use std::sync::atomic::{AtomicPtr, Ordering};

use super::score::{self, EventList, Mora, PlanState, SungNote};
use super::synth::{BEND, Event, KIND_RAMP};
use super::{KnobVoice, param};
use crate::effects::{Context, KernelEffect, MidiMessage, jlimit, round_to_int};

pub const NUM_PARAMS: usize = param::COUNT;

/// What a trigger names (VocalModelKernel::PlanHead): `count` events from
/// `events`, relative to the note, and how far ahead of the note the
/// trigger is. Written before the plan is put in the table; never changed
/// after.
#[repr(C)]
pub struct PlanHead {
    pub events: *const Event,
    pub count: i32,
    pub lead_sec: f64,
}

/// The live lyric (VocalModelKernel::LiveLyric): `count` moras, and a
/// number the host makes new each time it replaces the lyric, so a key
/// after a new one starts from its first mora.
#[repr(C)]
pub struct LiveLyric {
    pub serial: u32,
    pub count: i32,
    pub moras: [Mora; LiveLyric::CAPACITY],
}

impl LiveLyric {
    pub const CAPACITY: usize = 64;
}

/// Where the native kernel finds the host's plans and live lyric
/// (include/carve_engine.h's CarvePlanTable): `count` atomic pointers by
/// id, each `head_offset` bytes before its `PlanHead` (null for none), and
/// an atomic pointer to the live lyric (null for none). The host's until
/// unbind.
#[repr(C)]
pub struct PlanTable {
    pub slots: *const AtomicPtr<u8>,
    pub count: usize,
    pub head_offset: usize,
    pub live: *const AtomicPtr<LiveLyric>,
}

/// The trigger's SysEx header (VocalModelKernel's triggerHeader): the
/// non-commercial id, "CV".
pub const TRIGGER_HEADER: [u8; 3] = [0x7d, 0x43, 0x56];

/// VocalModelKernel::parseTrigger: the plan's id and the seconds of it to
/// skip (a seek into the note).
pub fn parse_trigger(m: &MidiMessage) -> Option<(i32, f64)> {
    let d = m.sysex_data()?;
    if d.len() != 9 || d[..3] != TRIGGER_HEADER {
        return None;
    }
    let id = (i32::from(d[3]) << 14) | (i32::from(d[4]) << 7) | i32::from(d[5]);
    let skip = ((i32::from(d[6]) << 14) | (i32::from(d[7]) << 7) | i32::from(d[8])) as f64 / 10000.0;
    Some((id, skip))
}

/// The key sung live.
#[derive(Clone, Copy, Default)]
struct Live {
    active: bool,
    held: bool,
    midi: i32,
    mora: Mora,
    t: f64,
    off: f64,
}

pub struct VocalModelPort {
    sample_rate: f64,
    params: Option<[f32; NUM_PARAMS]>,
    voice: Option<Box<KnobVoice>>,
    live: Live,
    live_state: PlanState,
    scratch: Box<EventList>,
    // Where the next key is in the live lyric, and which lyric that was.
    live_index: i32,
    live_serial: u32,
    table: *const PlanTable,
    meters: [f32; 2],
}

// SAFETY: the table's pointers are the host's, valid until unbind, and only
// read; the kernel moves to the audio thread whole and is touched on one
// thread at a time.
unsafe impl Send for VocalModelPort {}

impl Default for VocalModelPort {
    fn default() -> VocalModelPort {
        VocalModelPort {
            sample_rate: 44100.0,
            params: None,
            voice: None,
            live: Live { midi: 60, ..Live::default() },
            live_state: PlanState::default(),
            scratch: Box::default(),
            live_index: 0,
            live_serial: 0,
            table: std::ptr::null(),
            meters: [0.0; 2],
        }
    }
}

impl VocalModelPort {
    fn table(&self) -> Option<&PlanTable> {
        // SAFETY: the host's table, valid until unbind (bind_plans).
        unsafe { self.table.as_ref() }
    }

    // The plan the table has for `id`, if any.
    fn plan(&self, id: i32) -> Option<&PlanHead> {
        let table = self.table()?;
        let id = usize::try_from(id).ok().filter(|&i| i < table.count)?;
        // SAFETY: `count` atomic pointers.
        let p = unsafe { &*table.slots.add(id) }.load(Ordering::SeqCst);
        if p.is_null() {
            return None;
        }
        // SAFETY: published whole before it was put in the table, and freed
        // only seconds after it is taken out.
        Some(unsafe { &*p.wrapping_add(table.head_offset).cast::<PlanHead>() })
    }

    // The live lyric's next mora (あ when there is none).
    fn next_live_mora(&mut self) -> Mora {
        let Some(table) = self.table() else { return Mora::default() };
        if table.live.is_null() {
            return Mora::default();
        }
        // SAFETY: an atomic pointer the host keeps with the table; the lyric
        // it points at is freed only seconds after it is replaced.
        let Some(lyric) = (unsafe { (*table.live).load(Ordering::Acquire).as_ref() }) else { return Mora::default() };
        if lyric.serial != self.live_serial {
            self.live_serial = lyric.serial;
            self.live_index = 0;
        }
        let count = lyric.count.clamp(0, LiveLyric::CAPACITY as i32);
        if count == 0 {
            return Mora::default();
        }
        let mora = lyric.moras[(self.live_index % count) as usize];
        self.live_index = (self.live_index + 1) % count;
        mora
    }

    fn live_note_on(&mut self, note: i32, speed_now: f64) {
        let mora = self.next_live_mora();
        let Some(voice) = self.voice.as_deref_mut() else { return };
        let s = &mut voice.voice.synth;
        let now = s.time();
        let live = self.live;
        let joined = live.active && (live.held || now - live.off < 0.05);
        let lead = score::lead_time(&mora);
        let t0 = now
            + 0.015
            + if joined { max(0.05, min(lead, max(0.06, (now - live.t) * 0.55))) } else { lead + 0.05 };

        let previous = SungNote { t: live.t, dur: max(0.05, t0 - live.t), midi: live.midi, mora: live.mora, ..SungNote::default() };

        if !joined {
            s.clear();
            self.live_state = PlanState::default();
        } else if !live.held {
            s.clear();
        }

        let n = SungNote { t: t0, dur: 1.0, midi: note, mora, open: 1, speed: speed_now, ..SungNote::default() };

        self.scratch.size = 0;
        let center = s.center();
        score::plan_note(&n, joined.then_some(&previous), None, &mut self.live_state, center, &mut self.scratch);
        // Nothing is drawn over a key; what a part left bent, it is not.
        s.schedule(&[Event { t: now, kind: KIND_RAMP, target: BEND as u8, value: 0.0, duration: 0.0 }], 0.0);
        s.schedule(self.scratch.as_slice(), 0.0);

        self.live = Live { active: true, held: true, midi: note, mora, t: t0, off: 0.0 };
    }

    fn live_note_off(&mut self, note: i32) {
        if !self.live.active || self.live.midi != note || !self.live.held {
            return;
        }
        let Some(voice) = self.voice.as_deref_mut() else { return };
        let s = &mut voice.voice.synth;
        let now = s.time();
        self.live.held = false;
        self.live.off = now;

        self.scratch.size = 0;
        score::plan_release(max(now + 0.12, self.live.t + 0.15), 0.6, 9.0, &mut self.live_state, &mut self.scratch);
        s.schedule(self.scratch.as_slice(), 0.0);
    }

    fn stop_all(&mut self) {
        if let Some(voice) = self.voice.as_deref_mut() {
            voice.voice.synth.silence();
        }
        self.live = Live { midi: 60, ..Live::default() };
        self.live_state = PlanState::default();
        self.live_index = 0;
    }

    // A stop or a seek (`effects::HALT`): the plans' queued events go and
    // the voice falls silent, as stop_all; a key held live sings on, from
    // where the voice is, to its note-off.
    fn halt(&mut self) {
        if self.live.active && self.live.held {
            if let Some(voice) = self.voice.as_deref_mut() {
                voice.voice.synth.clear();
            }
        } else {
            self.stop_all();
        }
    }

    fn trigger(&mut self, id: i32, skip: f64) {
        let Some(plan) = self.plan(id) else { return };
        let (events, count, lead) = (plan.events, plan.count, plan.lead_sec);
        let Some(voice) = self.voice.as_deref_mut() else { return };
        let events = if events.is_null() || count <= 0 {
            &[][..]
        } else {
            // SAFETY: the plan's events, as long as the plan (see `plan`).
            unsafe { std::slice::from_raw_parts(events, count as usize) }
        };
        let s = &mut voice.voice.synth;
        let offset = s.time() + lead - skip;
        s.schedule(events, offset);
    }
}

// std::min and std::max (the first on a tie).
fn min(a: f64, b: f64) -> f64 {
    if b < a { b } else { a }
}

fn max(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}

impl KernelEffect for VocalModelPort {
    /// With the parameters last given (prepare_with); before any, it stays
    /// silent.
    fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        match self.params {
            Some(params) => self.prepare_with(sample_rate, max_block, &params),
            None => {
                self.sample_rate = sample_rate;
                self.voice = None;
            }
        }
    }

    /// A new voice with these knobs: the noise and random sources at their seeds, no key
    /// sounding, the live lyric from its first mora.
    fn prepare_with(&mut self, sample_rate: f64, _max_block: usize, params: &[f32]) {
        let mut p = [0.0f32; NUM_PARAMS];
        let n = params.len().min(NUM_PARAMS);
        p[..n].copy_from_slice(&params[..n]);
        self.params = Some(p);
        self.sample_rate = sample_rate;
        self.voice = Some(Box::new(KnobVoice::new(sample_rate, &p)));
        self.live = Live { midi: 60, ..Live::default() };
        self.live_state = PlanState::default();
        self.live_index = 0;
        self.live_serial = 0;
        self.meters = [0.0; 2];
    }

    fn process(&mut self, channels: &mut [&mut [f32]], params: &[f32]) {
        self.process_with(channels, params, &Context::IDLE);
    }

    fn process_with(&mut self, channels: &mut [&mut [f32]], params: &[f32], ctx: &Context) {
        if channels.is_empty() {
            return;
        }
        for c in channels.iter_mut() {
            c.fill(0.0);
        }
        let Some(voice) = self.voice.as_deref_mut() else { return };
        voice.apply(params);

        if ctx.all_notes_off {
            self.stop_all();
        }

        let num_samples = channels[0].len();
        let (left, rest) = channels.split_at_mut(1);
        let left = &mut *left[0];
        let mut right = rest.first_mut().map(|r| &mut **r);
        let wet = params[param::REVERB] * 0.35;
        let mut pos = 0usize;

        for m in ctx.midi {
            let at = jlimit(0, num_samples as i32, round_to_int(m.time * self.sample_rate)) as usize;
            if at > pos {
                if let Some(voice) = self.voice.as_deref_mut() {
                    voice.voice.render(&mut left[pos..at], right.as_deref_mut().map(|r| &mut r[pos..at]), wet);
                }
                pos = at;
            }

            let [status, d1, d2] = [m.data[0] & 0xf0, m.data[1], m.data[2]];
            if let Some((id, skip)) = parse_trigger(m) {
                self.trigger(id, skip);
            } else if m.is_halt() {
                self.halt();
            } else if status == 0x90 && d2 != 0 {
                self.live_note_on(i32::from(d1), f64::from(params[param::SPEED]));
            } else if status == 0x80 || status == 0x90 {
                self.live_note_off(i32::from(d1));
            } else if status == 0xb0 && (d1 == 123 || d1 == 120) {
                self.stop_all();
            }
        }

        if let Some(voice) = self.voice.as_deref_mut() {
            if pos < num_samples {
                voice.voice.render(&mut left[pos..], right.map(|r| &mut r[pos..]), wet);
            }
            let voiced = voice.voice.synth.is_voiced();
            self.meters = [if voiced { 1.0 } else { 0.0 }, if voiced { voice.voice.synth.measured_hz() as f32 } else { 0.0 }];
        }
    }

    /// Whether it is voiced (1 or 0) and the pitch it sings (0 when not),
    /// for the editor (VocalModelKernel::publishMeters).
    fn meters(&self) -> &[f32] {
        if self.voice.is_some() { &self.meters } else { &[] }
    }

    fn bind_plans(&mut self, table: *const PlanTable) {
        self.table = table;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn trigger(time: f64, id: i32, skip: f64) -> MidiMessage {
        let skip = ((skip * 10000.0).round() as i32).clamp(0, (1 << 21) - 1);
        let bytes = [
            0xf0,
            TRIGGER_HEADER[0],
            TRIGGER_HEADER[1],
            TRIGGER_HEADER[2],
            ((id >> 14) & 0x7f) as u8,
            ((id >> 7) & 0x7f) as u8,
            (id & 0x7f) as u8,
            ((skip >> 14) & 0x7f) as u8,
            ((skip >> 7) & 0x7f) as u8,
            (skip & 0x7f) as u8,
            0xf7,
        ];
        MidiMessage::from_bytes(time, &bytes)
    }

    // Knobs that sing: the voice's defaults, the room and the volume up.
    fn knobs() -> [f32; NUM_PARAMS] {
        let mut p = [0.0f32; NUM_PARAMS];
        let o = super::super::Options::default();
        p[param::TRACT_LENGTH] = (o.tract_length * 100.0) as f32;
        p[param::FOLD] = o.fold as f32;
        p[param::RESONANCE] = o.resonance as f32;
        p[param::BREATH] = o.breath as f32;
        p[param::THROAT] = o.throat as f32;
        p[param::PHARYNX] = o.pharynx as f32;
        p[param::CLARITY] = o.clarity as f32;
        p[param::VIBRATO] = o.vibrato as f32;
        p[param::VIBRATO_RATE] = o.vibrato_rate as f32;
        p[param::DRIFT] = o.drift as f32;
        p[param::BRIGHTNESS] = o.brightness as f32;
        p[param::VOLUME] = 0.8;
        p[param::REVERB] = 0.16;
        p[param::STRENGTH] = 1.0;
        p[param::SPEED] = 1.0;
        p
    }

    fn play(k: &mut VocalModelPort, midi: &[MidiMessage], n: usize) -> Vec<f32> {
        let p = knobs();
        let mut l = vec![0.0f32; n];
        let mut r = vec![0.0f32; n];
        let ctx = Context { midi, ..Context::IDLE };
        k.process_with(&mut [&mut l, &mut r], &p, &ctx);
        l.extend(r);
        l
    }

    fn host_lyric(serial: u32, moras: &[Mora]) -> Box<LiveLyric> {
        let mut lyric = Box::new(LiveLyric { serial, count: moras.len() as i32, moras: [Mora::default(); LiveLyric::CAPACITY] });
        lyric.moras[..moras.len()].copy_from_slice(moras);
        lyric
    }

    // A plan as a host keeps it: something before its head, then the head.
    #[repr(C)]
    struct HostPlan {
        before: [u64; 3],
        head: PlanHead,
    }

    #[test]
    fn a_trigger_sings_the_plan_the_table_names_and_a_key_the_live_lyric() {
        let events = [
            Event { t: -0.05, kind: super::super::synth::KIND_RAMP, target: super::super::synth::PITCH as u8, value: 57.0, duration: 0.0 },
            Event { t: -0.05, kind: super::super::synth::KIND_VOWEL, target: 0, value: 57.0, duration: 0.05 },
            Event { t: -0.05, kind: super::super::synth::KIND_RAMP, target: super::super::synth::ABD as u8, value: 0.05e-4, duration: 0.05 },
            Event { t: -0.05, kind: super::super::synth::KIND_RAMP, target: super::super::synth::PS as u8, value: 1000.0, duration: 0.05 },
        ];
        let plan = Box::new(HostPlan { before: [0; 3], head: PlanHead { events: events.as_ptr(), count: events.len() as i32, lead_sec: 0.05 } });
        let slots: Vec<AtomicPtr<u8>> = (0..8).map(|_| AtomicPtr::new(std::ptr::null_mut())).collect();
        slots[5].store((&*plan as *const HostPlan).cast_mut().cast(), Ordering::SeqCst);
        let ka = Mora { c: 1, ..Mora::default() };
        let lyric = host_lyric(1, &[ka, Mora { v: b'i', ..Mora::default() }]);
        let live = AtomicPtr::new((&*lyric as *const LiveLyric).cast_mut());
        let table = PlanTable { slots: slots.as_ptr(), count: slots.len(), head_offset: std::mem::offset_of!(HostPlan, head), live: &live };

        // An id the table lacks sings nothing; the one it has sings.
        let mut k = VocalModelPort::default();
        k.bind_plans(&table);
        k.prepare_with(44100.0, 512, &knobs());
        let quiet = play(&mut k, &[trigger(0.0, 3, 0.0)], 4410);
        assert!(quiet.iter().all(|&s| s.abs() < 1e-3));
        let sung = play(&mut k, &[trigger(0.0, 5, 0.0)], 22050);
        assert!(sung.iter().fold(0.0f32, |p, s| p.max(s.abs())) > 0.01);
        assert_eq!(k.meters()[0], 1.0);

        // Live keys walk the lyric: か, い, か; a new lyric starts over.
        let mut k = VocalModelPort::default();
        k.bind_plans(&table);
        k.prepare_with(44100.0, 512, &knobs());
        assert_eq!(k.next_live_mora(), ka);
        assert_eq!(k.next_live_mora().v, b'i');
        assert_eq!(k.next_live_mora(), ka);
        let other = host_lyric(2, &[Mora { v: b'o', ..Mora::default() }, ka]);
        live.store((&*other as *const LiveLyric).cast_mut(), Ordering::Release);
        assert_eq!(k.next_live_mora().v, b'o');
        // Stopping starts it over too.
        k.stop_all();
        assert_eq!(k.next_live_mora().v, b'o');
    }

    #[test]
    fn a_halt_ends_what_a_trigger_sings_and_a_held_key_sings_on() {
        let events = [
            Event { t: -0.05, kind: super::super::synth::KIND_RAMP, target: super::super::synth::PITCH as u8, value: 57.0, duration: 0.0 },
            Event { t: -0.05, kind: super::super::synth::KIND_VOWEL, target: 0, value: 57.0, duration: 0.05 },
            Event { t: -0.05, kind: super::super::synth::KIND_RAMP, target: super::super::synth::ABD as u8, value: 0.05e-4, duration: 0.05 },
            Event { t: -0.05, kind: super::super::synth::KIND_RAMP, target: super::super::synth::PS as u8, value: 1000.0, duration: 0.05 },
        ];
        let plan = Box::new(HostPlan { before: [0; 3], head: PlanHead { events: events.as_ptr(), count: events.len() as i32, lead_sec: 0.05 } });
        let slots: Vec<AtomicPtr<u8>> = (0..8).map(|_| AtomicPtr::new(std::ptr::null_mut())).collect();
        slots[5].store((&*plan as *const HostPlan).cast_mut().cast(), Ordering::SeqCst);
        let table = PlanTable { slots: slots.as_ptr(), count: slots.len(), head_offset: std::mem::offset_of!(HostPlan, head), live: std::ptr::null() };
        let halt = MidiMessage::from_bytes(0.0, &crate::effects::HALT);
        let peak = |s: &[f32]| s.iter().fold(0.0f32, |p, v| p.max(v.abs()));
        let singer = || {
            let mut k = VocalModelPort::default();
            k.bind_plans(&table);
            k.prepare_with(44100.0, 512, &knobs());
            k
        };

        // Sung from a plan: it sings on without a halt, falls quiet with one
        // (the room's tail aside).
        let (mut on, mut halted) = (singer(), singer());
        play(&mut on, &[trigger(0.0, 5, 0.0)], 22050);
        play(&mut halted, &[trigger(0.0, 5, 0.0)], 22050);
        let left_on = play(&mut on, &[], 22050);
        let stopped = play(&mut halted, &[halt], 22050);
        assert!(peak(&left_on[11025..22050]) > 0.01);
        assert!(peak(&stopped[11025..22050]) < peak(&left_on[11025..22050]) * 0.05, "it sings on");

        // A key held live: as if there were none.
        let (mut on, mut halted) = (singer(), singer());
        let key = [MidiMessage::short(0.0, [0x90, 60, 100])];
        play(&mut on, &key, 22050);
        play(&mut halted, &key, 22050);
        assert_eq!(play(&mut on, &[], 22050), play(&mut halted, &[halt], 22050), "the key is cut");
    }
}
