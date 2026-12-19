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

#[cfg(test)]
mod tests {
    use super::super::synth::EnvSettings;
    use super::super::table::basic_shapes;
    use super::*;

    const KEYS: [u8; 3] = [60, 64, 67];

    /// A held sine with short segments, and no filter, LFO or chance.
    fn settings(polyphony: i32, legato: bool) -> Settings {
        let mut s = Settings { polyphony, legato, ..Settings::default() };
        s.amp = EnvSettings { attack: 0.005, decay: 0.01, sustain: 1.0, release: 0.02 };
        s
    }

    fn play(e: &mut Engine, s: &Settings, events: &[Event], samples: usize) {
        e.set_settings(s);
        events.iter().for_each(|m| e.handle(m));
        let (mut l, mut r) = (vec![0.0; samples], vec![0.0; samples]);
        e.render(&mut l, &mut r);
    }

    fn engine() -> Engine {
        let mut e = Engine::default();
        e.prepare(48000.0);
        e.set_tables(Some(basic_shapes()), None);
        e
    }

    fn on(note: u8) -> Event {
        Event::NoteOn { note, velocity: 0.8 }
    }

    fn off(note: u8) -> Event {
        Event::NoteOff { note }
    }

    fn pedal(down: bool) -> Event {
        Event::Controller { number: 64, value: if down { 127 } else { 0 } }
    }

    /// Polyphony turned between one and many and back, with the keys let go in
    /// every order on either side of each turn, a key struck after it or not,
    /// the pedal up or down: once every key and the pedal are up, silence.
    #[test]
    fn no_turn_of_polyphony_leaves_a_note_hanging() {
        let orders = [[0, 1, 2], [0, 2, 1], [1, 0, 2], [1, 2, 0], [2, 0, 1], [2, 1, 0]];
        let modes = [(1, false), (1, true), (8, false)];
        let mut hung = Vec::new();

        for from in modes {
            for to in modes {
                for back in modes {
                    for order in orders {
                        // How many keys are up by the first turn, and by the second.
                        for (first, second) in [(0, 0), (0, 1), (0, 2), (0, 3), (1, 1), (1, 2), (1, 3), (2, 2), (2, 3), (3, 3)] {
                            for (down, strike) in [(false, false), (false, true), (true, false), (true, true)] {
                                let offs = order.map(|i| off(KEYS[i]));
                                let struck: &[Event] = if strike { &[on(72), off(72)] } else { &[] };
                                let mut e = engine();
                                let steps: [(_, Vec<Event>); 5] = [
                                    (from, std::iter::once(pedal(down)).chain(KEYS.map(on)).collect()),
                                    (from, offs[..first].to_vec()),
                                    (to, [struck, &offs[first..second]].concat()),
                                    (back, [struck, &offs[second..]].concat()),
                                    (back, vec![pedal(false)]),
                                ];
                                for ((polyphony, legato), events) in &steps {
                                    play(&mut e, &settings(*polyphony, *legato), events, 256);
                                }
                                play(&mut e, &settings(back.0, back.1), &[], 12000);
                                if e.voice_count() > 0 {
                                    hung.push((from, to, back, order, first, second, down, strike));
                                }
                            }
                        }
                    }
                }
            }
        }
        let mut by_mode = std::collections::BTreeMap::new();
        for h in &hung {
            *by_mode.entry((h.0, h.1, h.2)).or_insert(0) += 1;
        }
        assert!(hung.is_empty(), "{} hung, {by_mode:?}, the first {:?}", hung.len(), hung[0]);
    }
}
