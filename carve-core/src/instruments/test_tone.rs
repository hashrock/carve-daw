//! A polyphonic sine with a linear release: the smallest instrument, for
//! testing the scheduler and the mixer without a real generator's sound.

use serde::Deserialize;

use crate::event::{Event, TimedEvent};
use crate::instrument::{Instrument, Update, render_split};

#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields, default)]
pub struct Settings {
    pub level: f32,
    pub release: f32,
}

impl Default for Settings {
    fn default() -> Self {
        Settings { level: 0.25, release: 0.05 }
    }
}

#[derive(Clone, Copy, Default)]
struct Voice {
    note: u8,
    on: bool,
    phase: f64,
    inc: f64,
    amp: f32,
    fade: f32, // per-sample decrement once released; 0 while held
}

pub struct TestTone {
    settings: Settings,
    rate: f64,
    voices: [Voice; 16],
}

pub fn from_json(spec: &serde_json::Value) -> Result<Box<dyn Instrument>, String> {
    let settings = super::settings_from_json(spec)?;
    Ok(Box::new(TestTone { settings, rate: 44100.0, voices: [Voice::default(); 16] }))
}

pub fn prepare_update(spec: &serde_json::Value, _sample_rate: f64) -> Result<Update, String> {
    Ok(Box::new(super::settings_from_json::<Settings>(spec)?))
}

impl TestTone {
    fn handle(&mut self, e: &Event) {
        match *e {
            Event::NoteOn { note, velocity } => {
                let freq = 440.0 * 2f64.powf((f64::from(note) - 69.0) / 12.0);
                let slot = self.voices.iter().position(|v| v.amp <= 0.0).unwrap_or(0);
                self.voices[slot] = Voice { note, on: true, phase: 0.0, inc: freq / self.rate, amp: velocity * self.settings.level, fade: 0.0 };
            }
            Event::NoteOff { note } => {
                let step = 1.0 / (self.settings.release.max(0.001) * self.rate as f32);
                for v in self.voices.iter_mut().filter(|v| v.on && v.note == note) {
                    v.on = false;
                    v.fade = v.amp * step;
                }
            }
            Event::AllNotesOff => self.voices.iter_mut().for_each(|v| v.amp = 0.0),
            _ => {}
        }
    }

    fn render_span(&mut self, l: &mut [f32], r: &mut [f32]) {
        l.fill(0.0);
        for v in self.voices.iter_mut().filter(|v| v.amp > 0.0) {
            for s in l.iter_mut() {
                *s += (v.phase * std::f64::consts::TAU).sin() as f32 * v.amp;
                v.phase = (v.phase + v.inc).fract();
                v.amp = (v.amp - v.fade).max(0.0);
            }
        }
        r.copy_from_slice(l);
    }
}

impl Instrument for TestTone {
    fn prepare(&mut self, sample_rate: f64, _: usize) {
        self.rate = sample_rate;
    }

    fn render(&mut self, events: &[TimedEvent], left: &mut [f32], right: &mut [f32]) {
        render_split(self, events, left, right, |s, e| s.handle(e), |s, l, r| s.render_span(l, r));
    }

    fn apply_update(&mut self, update: &mut Update) -> bool {
        let Some(new) = update.downcast_mut::<Settings>() else { return false };
        std::mem::swap(&mut self.settings, new);
        true
    }
}
