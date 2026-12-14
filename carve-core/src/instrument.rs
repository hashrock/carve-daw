//! The one interface a generator implements. Deliberately smaller than
//! `te::Plugin`: no parameter objects, no state tree, no editor. Settings are
//! plain data the instrument is constructed from (see `song::InstrumentSpec`).

use std::any::Any;

use crate::event::TimedEvent;

/// New settings for an instrument that is already playing, made off the audio
/// thread by its type's `prepare_update` (see `instruments::TYPES`).
pub type Update = Box<dyn Any + Send>;

pub trait Instrument: Send {
    /// Called before the first block and whenever the rate changes. May
    /// allocate; `render` may not.
    fn prepare(&mut self, sample_rate: f64, max_block: usize);

    /// Writes (does not add) `left.len()` samples. `events` are sorted by
    /// offset, every offset < `left.len()`. `left` and `right` have the same
    /// length. Must not allocate, lock or block: debug builds check.
    fn render(&mut self, events: &[TimedEvent], left: &mut [f32], right: &mut [f32]);

    /// Audio thread: take the settings in `update` without disturbing what is
    /// sounding, and leave the old ones in its place so they are freed off the
    /// audio thread. Must not allocate or free. False if `update` is not this
    /// instrument's kind; the caller then keeps the old settings.
    fn apply_update(&mut self, _update: &mut Update) -> bool {
        false
    }

    /// Audio thread, before every `render`: where in the song (in samples,
    /// at the rate it was prepared at) its first sample is. Plays straight
    /// on from the last call, except after a seek or a loop's jump. For an
    /// instrument that reads something by song time (a host's plugin, its
    /// automation); carve-core's own need nothing but their events.
    fn locate(&mut self, _sample: i64) {}

    /// Samples it delays its output by, once prepared: a host's plugin may.
    /// The mix does not line tracks up for it (Carve's own have none), but
    /// the effects after it read their automation that much later
    /// (`Effect::set_shift`), as tracktion's graph had them.
    fn latency(&self) -> usize {
        0
    }
}

/// Splits a block at each event's offset: render up to it, then handle it.
/// The order the C++ kernels use (`WavetableEngine::render` with a
/// MidiBuffer), so an instrument written against this matches them.
pub fn render_split<I: ?Sized>(
    inst: &mut I,
    events: &[TimedEvent],
    left: &mut [f32],
    right: &mut [f32],
    mut handle: impl FnMut(&mut I, &crate::event::Event),
    mut render: impl FnMut(&mut I, &mut [f32], &mut [f32]),
) {
    let n = left.len();
    let mut pos = 0;
    for e in events {
        let at = e.offset.min(n);
        if at > pos {
            render(inst, &mut left[pos..at], &mut right[pos..at]);
            pos = at;
        }
        handle(inst, &e.event);
    }
    if n > pos {
        render(inst, &mut left[pos..n], &mut right[pos..n]);
    }
}

/// Silence: what a track gets when its instrument type is unknown, so a song
/// from a later version still renders the rest.
pub struct Silence;

impl Instrument for Silence {
    fn prepare(&mut self, _: f64, _: usize) {}
    fn render(&mut self, _: &[TimedEvent], left: &mut [f32], right: &mut [f32]) {
        left.fill(0.0);
        right.fill(0.0);
    }
}
