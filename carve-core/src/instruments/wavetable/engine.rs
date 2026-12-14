//! The synth with the MIDI a host sends it: notes, the sustain pedal, pitch
//! bend, the mod wheel, all-notes-off. Port of carve-daw's
//! src/kernels/wavetable/WavetableEngine.cpp (`Engine`; `TableExchange` is
//! not needed, see synth.rs).

use std::sync::Arc;

use super::synth::{Settings, Synth};
use super::table::Table;
use crate::event::Event;

pub struct Engine {
    synth: Synth,
    volume: f32,
    /// Notes let go of while the sustain pedal is down.
    sustained: [bool; 128],
    sustain_down: bool,
}

impl Default for Engine {
    fn default() -> Self {
        Engine { synth: Synth::new(), volume: 1.0, sustained: [false; 128], sustain_down: false }
    }
}

impl Engine {
    pub fn prepare(&mut self, sample_rate: f64) {
        self.synth.prepare(sample_rate);
    }

    pub fn set_tables(&mut self, a: Option<Arc<Table>>, b: Option<Arc<Table>>) {
        self.synth.set_tables(a, b);
    }

    /// See `Synth::replace_tables`.
    pub fn replace_tables(&mut self, a: Option<Arc<Table>>, b: Option<Arc<Table>>) -> [Option<Arc<Table>>; 2] {
        self.synth.replace_tables(a, b)
    }

    pub fn live_position(&self, osc: usize) -> f32 {
        self.synth.live_position(osc)
    }

    /// Its volume is applied by `render`.
    pub fn set_settings(&mut self, s: &Settings) {
        self.synth.set_settings(s);
        self.volume = s.volume;
    }

    pub fn voice_count(&self) -> usize {
        self.synth.voice_count()
    }

    /// `Engine::handle (const juce::MidiMessage&)`, in the same order of
    /// tests (a mod wheel message is never taken for a pedal, and so on).
    pub fn handle(&mut self, e: &Event) {
        match *e {
            // JUCE: a note-on with velocity 0 is a note-off.
            Event::NoteOn { note, velocity } if velocity > 0.0 => {
                self.sustained[usize::from(note & 127)] = false;
                self.synth.note_on(i32::from(note), velocity);
            }
            Event::NoteOn { note, .. } | Event::NoteOff { note } => {
                if self.sustain_down {
                    self.sustained[usize::from(note & 127)] = true;
                } else {
                    self.synth.note_off(i32::from(note));
                }
            }
            // The host converts the 14-bit wheel as JUCE does:
            // (value - 8192) / 8192.0f.
            Event::PitchBend(b) => self.synth.set_pitch_bend(b),
            Event::Controller { number: 1, value } => self.synth.set_mod_wheel(f32::from(value) / 127.0),
            Event::Controller { number: 64, value } if value >= 64 => self.sustain_down = true,
            Event::Controller { number: 64, .. } => {
                self.sustain_down = false;
                for n in 0..128 {
                    if self.sustained[n] {
                        self.synth.note_off(n as i32);
                    }
                }
                self.sustained = [false; 128];
            }
            // All notes off (123) and all sound off (120).
            Event::Controller { number: 120 | 123, .. } | Event::AllNotesOff => self.all_notes_off(),
            Event::Controller { .. } | Event::Raw(_) | Event::Halt => {}
        }
    }

    pub fn all_notes_off(&mut self) {
        self.synth.all_notes_off();
        self.sustained = [false; 128];
        self.sustain_down = false;
    }

    /// Writes (does not add) the block.
    pub fn render(&mut self, left: &mut [f32], right: &mut [f32]) {
        if left.is_empty() {
            return;
        }
        left.fill(0.0);
        right.fill(0.0);
        self.synth.process(left, right);
        for (l, r) in left.iter_mut().zip(right.iter_mut()) {
            *l *= self.volume;
            *r *= self.volume;
        }
    }

    /// `wt::Engine::render` with no right channel: the two mixed into one,
    /// (l + r) / 2, in blocks of 256 on the stack.
    pub fn render_mono(&mut self, out: &mut [f32]) {
        let (mut l, mut r) = ([0.0f32; 256], [0.0f32; 256]);
        for chunk in out.chunks_mut(256) {
            let n = chunk.len();
            l[..n].fill(0.0);
            r[..n].fill(0.0);
            self.synth.process(&mut l[..n], &mut r[..n]);
            for i in 0..n {
                chunk[i] = 0.5 * (l[i] + r[i]) * self.volume;
            }
        }
    }
}
