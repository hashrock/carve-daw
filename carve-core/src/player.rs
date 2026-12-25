//! Playback: a song turned into an `Arrangement` of prepared instruments and
//! timed events, played by a `Player` on the audio thread and steered by a
//! `Controller` on any other thread.
//!
//! The split is the whole point. Everything that allocates -- parsing the song,
//! building wavetables, rendering a Gabber kick, sorting events -- happens in
//! `Arrangement::prepare`, on the caller's thread. The finished arrangement is
//! then *moved* to the audio thread through a lock-free queue, and the one it
//! replaces is moved back the same way to be dropped where freeing is allowed.
//! The audio thread never allocates, frees, locks or waits; debug builds check
//! the first two (see `assert_no_alloc` in lib.rs).
//!
//! This is what tracktion's playback graph plus EditSync do for carve-daw,
//! reduced to: play, stop, seek, loop, and swap the song while it plays.
//!
//! The offline render (`render.rs`) drives the same `Player` with fixed
//! 512-sample blocks, so what is exported is what is heard.

use crate::kept::KeptSignal;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};

use crate::effect::{self, Effect};
use crate::event::{Event, RawMidi, TimedEvent};
use crate::instrument::{Instrument, Update};
use crate::instruments;
use crate::instruments::hosted::CarveInstrumentHost;
use crate::audio_clip::{AudioFile, ClipPlayer};
use crate::automation::{AutoPoint, Automation};
use crate::mixer::{BlockTime, ChannelStrip, add_into, fader_gain};
use crate::native::{self, Settings};
use crate::song::{Bus, Clip, Song, Track};

//==============================================================================
/// Beats to samples and back, through the song's tempo changes.
#[derive(Clone, PartialEq)]
pub struct TempoMap {
    /// (first beat, its time in seconds, seconds a beat), by beat.
    segments: Vec<(f64, f64, f64)>,
    rate: f64,
}

impl TempoMap {
    pub fn new(song: &Song, rate: f64) -> TempoMap {
        TempoMap { segments: song.tempo_segments(), rate }
    }

    /// Rounded, not truncated, so a note on beat 1 at 120 bpm / 44.1k lands
    /// on 22050 whatever the floating point does. Without tempo changes this
    /// is `beat * seconds_per_beat * rate`, operation for operation, so
    /// renders from before tempo maps existed are unchanged.
    pub fn beat_to_sample(&self, beat: f64) -> u64 {
        let i = self.segments.partition_point(|s| s.0 <= beat).saturating_sub(1);
        let (b, secs, spb) = self.segments[i];
        ((secs + (beat - b) * spb) * self.rate).round().max(0.0) as u64
    }

    /// A beat's time in seconds.
    pub fn beat_to_seconds(&self, beat: f64) -> f64 {
        let i = self.segments.partition_point(|s| s.0 <= beat).saturating_sub(1);
        let (b, secs, spb) = self.segments[i];
        secs + (beat - b) * spb
    }

    pub fn sample_to_beat(&self, sample: u64) -> f64 {
        let t = sample as f64 / self.rate;
        let i = self.segments.partition_point(|s| s.1 <= t).saturating_sub(1);
        let (b, secs, spb) = self.segments[i];
        b + (t - secs) / spb
    }
}

/// A song made ready to play at one sample rate: instruments created (or
/// taken over from the arrangement playing now) and notes turned into
/// sample-accurate events.
pub struct Arrangement {
    sample_rate: f64,
    tempo: TempoMap,
    tracks: Vec<TrackState>,
    /// The sample the last note ends on.
    end: u64,
    /// Samples after `end` an export keeps, for releases and tails.
    tail: u64,
    master: f32,
    /// The master's effects, before `master`. Empty until the take-over when
    /// `master_effects_taken` (they were the same as the playing version's).
    master_effects: Vec<Box<dyn Effect>>,
    master_effects_taken: bool,
    master_sides: Vec<Option<Side>>,
    master_shifts: Vec<i64>,
    master_adopt: Vec<Option<Box<Settings>>>,
    /// Samples the output lags the song by: the slowest way to the master
    /// plus the master's effects.
    latency: usize,
    master_latency: usize,
    /// The groups that have tracks, in the song's order, then the returns.
    busses: Vec<BusState>,
    /// The effects of the muted tracks no sidechain hears: only their
    /// latency counts (see `prepare_against`), and they are never run.
    _muted: Vec<Vec<Box<dyn Effect>>>,
    /// What the master adds up, in the order it adds them (`summing_order`).
    master_inputs: Vec<MixInput>,
    /// The order tracks render in: a sidechain's source before the track
    /// that listens to it.
    order: Vec<usize>,
    /// Per track, its signal this block after its fader and before its
    /// mute and delay: what sends and sidechains take. `max_block` samples.
    post: Vec<(Vec<f32>, Vec<f32>)>,
    /// `max_block` samples for the mix to work in.
    temp: (Vec<f32>, Vec<f32>),
    /// What each track, bus and the master peaked at, for meters.
    peaks: Arc<Peaks>,
    /// Prepared against nothing: it takes over nothing from a song playing,
    /// whose sound is cut off mid-way (`Session::start_over`).
    starts_over: bool,
}

/// The loudest sample (its magnitude) on each side of every track, bus and
/// the master since the last look: what a mixer's meters show. Tracks first
/// in the arrangement's order, after their faders and before their delays
/// (a muted one kept for a sidechain shows nothing); then the busses, after
/// theirs (a muted one nothing); then
/// the master, as it leaves. Written by the audio thread, taken by any other.
#[derive(Default)]
pub struct Peaks {
    levels: Vec<[AtomicU32; 2]>,
}

impl Peaks {
    fn new(count: usize) -> Peaks {
        Peaks { levels: (0..count).map(|_| [AtomicU32::new(0), AtomicU32::new(0)]).collect() }
    }

    /// Raises entry `i` to the block's peaks. Never allocates.
    fn note(&self, i: usize, left: &[f32], right: &[f32]) {
        let Some(level) = self.levels.get(i) else { return };
        for (side, x) in level.iter().zip([left, right]) {
            let peak = x.iter().fold(0.0f32, |m, v| m.max(v.abs()));
            // A magnitude's bits order as the magnitudes do.
            if peak > 0.0 {
                side.fetch_max(peak.to_bits(), Ordering::Relaxed);
            }
        }
    }

    /// Entry `i`'s peaks (left, right) since the last take, and starts again.
    pub fn take(&self, i: usize) -> Option<(f32, f32)> {
        let level = self.levels.get(i)?;
        let take = |a: &AtomicU32| f32::from_bits(a.swap(0, Ordering::Relaxed));
        Some((take(&level[0]), take(&level[1])))
    }
}

/// An effect's sidechain input: the track it hears, after that track's
/// fader, delayed to line up with the sound the effect works on when that
/// comes later (tracktion's summing node lines the two up). Sooner is not
/// lined up: tracktion would delay the track instead.
struct Side {
    /// None: a track the song does not have (a stem leaves it out), which
    /// it hears as silence, as tracktion's graph does a track it does not
    /// render.
    source: Option<usize>,
    delay: Delay,
    /// Where the delayed signal goes: `max_block` samples when there is a
    /// delay (silence when there is no source), empty otherwise.
    buf: (Vec<f32>, Vec<f32>),
}

#[derive(Clone, Copy)]
enum MixInput {
    Track(usize),
    Bus(usize),
}

/// A send from a track into a return.
struct SendState {
    gain: f32,
    /// Lines the track up with the return's slowest sender.
    delay: Delay,
}

/// A group or a return.
struct BusState {
    effects: Vec<Box<dyn Effect>>,
    effects_from: Option<usize>,
    /// The playing version of this bus, whose fader this one carries on from.
    strip_from: Option<usize>,
    sides: Vec<Option<Side>>,
    strip: ChannelStrip,
    /// Lines the bus up with the slowest way to the master.
    delay: Delay,
    audible: bool,
    /// What reaches it this block. `max_block` samples.
    input: (Vec<f32>, Vec<f32>),
    /// For a group, the tracks in it; for a return, the (track, send)
    /// pairs feeding it. In the order they are added (`summing_order`).
    members: Vec<usize>,
    sends: Vec<(usize, usize)>,
    /// Its input's latency plus its effects': its fader's curves are read
    /// that much earlier.
    latency: usize,
    /// See `TrackState::shifts` and `TrackState::adopt`.
    shifts: Vec<i64>,
    adopt: Vec<Option<Box<Settings>>>,
}

/// How a track gets its instrument when the arrangement goes live.
enum Source {
    /// Its own, created and prepared with the arrangement.
    Own,
    /// The one at this index in the arrangement playing now, kept as it is
    /// (voices, phases, tails and all) or given new settings.
    TakeOver { from: usize, update: Option<Update> },
}

/// What a track's instrument and audio clips made over a whole render,
/// before its effects: left, right.
pub type DryTrack = (Vec<f32>, Vec<f32>);

/// A track's dry signal, kept or played back. Playing it back instead of
/// the instrument re-renders only what comes after: effects, faders, the
/// mix. Turning an effect's knob needs no more, and the instruments are
/// most of a render's time.
enum Dry {
    Off,
    /// Written as it renders, `render_prepared_stems_with` takes it after.
    Capture(DryTrack),
    /// Every track's, and which is this one's.
    Replay(Arc<Vec<KeptSignal>>, usize),
    /// Every track's signal after its fader from an earlier render of the
    /// same arrangement (kept by `capture_wet`), and which is this one's:
    /// copied out as it is, for a track nothing about has changed. Its
    /// effects and fader do not run.
    Frozen(Arc<Vec<KeptSignal>>, usize),
}

struct TrackState {
    /// None only between being taken over and handed to the next arrangement,
    /// or for a track whose take-over found nothing (it stays silent).
    instrument: Option<Box<dyn Instrument>>,
    source: Source,
    /// Between the instrument and the strip. Empty until the take-over when
    /// `effects_from` names the playing version's track with the same chain.
    effects: Vec<Box<dyn Effect>>,
    effects_from: Option<usize>,
    /// The playing version of this track, whose fader this one carries on
    /// from (`ChannelStrip::carry_on_from`), whatever else changed.
    strip_from: Option<usize>,
    /// For each of its audio clips, the playing version's same clip.
    audio_from: Vec<Option<usize>>,
    /// Per effect, the track its sidechain input hears, if any.
    sides: Vec<Option<Side>>,
    /// False for a muted track kept only because a sidechain hears it.
    audible: bool,
    /// The bus it plays through (an index into `busses`); the master if none.
    group: Option<usize>,
    /// Delays the track to line up with the slowest way into where it goes.
    delay: Delay,
    sends: Vec<SendState>,
    /// Its audio clips, in the song's order.
    audio: Vec<ClipPlayer>,
    /// Samples its effects delay it by: its strip's curves are read that
    /// much earlier in the song, as tracktion reads a plugin's.
    latency: usize,
    /// Per effect, how late its input is (`Effect::set_shift`): set when the
    /// chain is made, and again when a chain carried on from the playing
    /// version takes over (what comes before it may have changed).
    shifts: Vec<i64>,
    /// Per effect of a chain carried on from the playing version, its new
    /// settings if they changed (`Effect::adopt`); empty for a chain of
    /// its own.
    adopt: Vec<Option<Box<Settings>>>,
    strip: ChannelStrip,
    /// Its clips' events, shared with the layout so that the next version
    /// of a track whose clips did not change takes them as they are. Never
    /// changed after scheduling.
    sched: Arc<Scheduled>,
    /// Index of the next event to play.
    next: usize,
    /// Notes struck and not yet released, per key. A count, not a flag: the
    /// same key can be struck again before its earlier note ends.
    active: [u8; 128],
    /// Note-ons sent to the instrument and not yet answered with a release of
    /// their own, per key. More than `active` when a note was struck over
    /// another whose release the song leaves out, or whose note an edit has
    /// taken away since: `send_releases` answers them all, for the instruments
    /// that end one voice per release.
    struck: [u8; 128],
    /// Releases owed before anything else plays (after a stop, seek or loop
    /// jump that fell on a block boundary).
    flush_pending: bool,
    /// This block's events. Capacity for every event, a release for each
    /// note-on among them, one per key, `INHERITED_CAPACITY` more for what an
    /// earlier version struck, and a halt (`Arrangement::halt`), reserved up
    /// front so filling it never allocates.
    block_events: Vec<TimedEvent>,
    dry: Dry,
    /// Written with its signal after its fader as it renders, when kept:
    /// what a later render may play it back from (`Dry::Frozen`).
    wet: Option<DryTrack>,
}

/// What a track was, for deciding what the next version of the song can keep.
#[derive(Clone)]
struct TrackKey {
    id: String,
    spec: serde_json::Value,
    effects: Vec<serde_json::Value>,
    /// What each of those effects delays the track by.
    latencies: Vec<usize>,
    /// What its instrument delays it by (`Instrument::latency`).
    instrument_latency: usize,
    /// Its audio clips as played: file, then start, end and offset in seconds.
    audio: Vec<ClipKey>,
    /// Its clips and what they were scheduled into (under `Layout::tempo`):
    /// a next version whose clips are the same, to the bit, under the same
    /// tempo takes the schedule as it is.
    clips: Arc<Vec<Clip>>,
    sched: Arc<Scheduled>,
    /// Its fader's and pan's points and what they were sampled into (under
    /// `Layout::tempo`), unplayed: reused the same way.
    curves: Arc<StripCurves>,
}

/// A track's fader and pan curves, as given and as sampled.
struct StripCurves {
    volume_points: Vec<AutoPoint>,
    pan_points: Vec<AutoPoint>,
    volume: Option<Automation>,
    pan: Option<Automation>,
}

impl StripCurves {
    fn new(t: &Track, tempo: &TempoMap) -> StripCurves {
        StripCurves {
            volume_points: t.volume_automation.clone(),
            pan_points: t.pan_automation.clone(),
            volume: Automation::new(&t.volume_automation, 1.0, |b| tempo.beat_to_seconds(b)),
            pan: Automation::new(&t.pan_automation, 2.0, |b| tempo.beat_to_seconds(b)),
        }
    }

    fn made_from(&self, t: &Track) -> bool {
        same_points(&self.volume_points, &t.volume_automation) && same_points(&self.pan_points, &t.pan_automation)
    }
}

fn same_points(a: &[AutoPoint], b: &[AutoPoint]) -> bool {
    a.len() == b.len()
        && a.iter().zip(b).all(|(x, y)| x.beat.to_bits() == y.beat.to_bits() && x.value.to_bits() == y.value.to_bits() && x.curve.to_bits() == y.curve.to_bits())
}

/// The same clips, to the bit: what scheduling them reads.
fn same_clips(a: &[Clip], b: &[Clip]) -> bool {
    let bits = |x: Option<f64>| x.map(f64::to_bits);
    a.len() == b.len()
        && a.iter().zip(b).all(|(x, y)| {
            x.start.to_bits() == y.start.to_bits()
                && x.length.to_bits() == y.length.to_bits()
                && bits(x.r#loop) == bits(y.r#loop)
                && x.notes.len() == y.notes.len()
                && x.notes.iter().zip(&y.notes).all(|(m, n)| {
                    m.beat.to_bits() == n.beat.to_bits() && m.length.to_bits() == n.length.to_bits() && m.note == n.note && m.velocity == n.velocity
                })
                && x.midi.same_as(&y.midi)
        })
}

/// The same tempo map, to the bit.
fn same_tempo(a: &TempoMap, b: &TempoMap) -> bool {
    a.rate.to_bits() == b.rate.to_bits()
        && a.segments.len() == b.segments.len()
        && a.segments.iter().zip(&b.segments).all(|(x, y)| x.0.to_bits() == y.0.to_bits() && x.1.to_bits() == y.1.to_bits() && x.2.to_bits() == y.2.to_bits())
}

type ClipKey = (String, f64, f64, f64);

#[derive(Clone)]
struct BusKey {
    /// "group:" or "return:", then its id.
    id: String,
    effects: Vec<serde_json::Value>,
    latencies: Vec<usize>,
}

/// The tracks of the arrangement last sent to a player, in its order. Kept by
/// whoever prepares arrangements (see `Session`), never by the audio thread.
#[derive(Clone, Default)]
pub struct Layout {
    tracks: Vec<TrackKey>,
    busses: Vec<BusKey>,
    master_effects: Vec<serde_json::Value>,
    master_latencies: Vec<usize>,
    latency: usize,
    /// The audio files its clips play, by path: what the next version reuses
    /// rather than reads again.
    /// (and when the file was last written, so one written again since is
    /// read again: a clip re-exported under the same name).
    files: Vec<(String, Option<std::time::SystemTime>, Arc<AudioFile>)>,
    /// The arrangement's meters.
    peaks: Arc<Peaks>,
    /// The tempo its tracks' schedules and curves were made under.
    tempo: Option<TempoMap>,
}

impl Layout {
    /// The output's lag behind the song, in samples (see `Arrangement::latency`).
    pub fn latency(&self) -> usize {
        self.latency
    }
}

/// A fixed delay, for latency compensation. Allocated when made, never after.
#[derive(Default)]
struct Delay {
    left: Vec<f32>,
    right: Vec<f32>,
    at: usize,
}

impl Delay {
    fn new(samples: usize) -> Delay {
        Delay { left: vec![0.0; samples], right: vec![0.0; samples], at: 0 }
    }

    fn len(&self) -> usize {
        self.left.len()
    }

    fn process(&mut self, left: &mut [f32], right: &mut [f32]) {
        let n = self.left.len();
        if n == 0 {
            return;
        }
        for (l, r) in left.iter_mut().zip(right.iter_mut()) {
            std::mem::swap(l, &mut self.left[self.at]);
            std::mem::swap(r, &mut self.right[self.at]);
            self.at = if self.at + 1 == n { 0 } else { self.at + 1 };
        }
    }
}

/// What preparing against the playing arrangement did, per track.
#[derive(Debug, Default, Clone, Copy, PartialEq)]
pub struct Reuse {
    /// Instrument kept untouched: only the notes changed (or nothing did).
    pub kept: usize,
    /// Instrument kept and given new settings.
    pub updated: usize,
    /// Instrument created: a new track, another type, or a type that takes no
    /// updates. Whatever the old one was playing stops.
    pub created: usize,
}

/// A note's (on, off, key, note-on); see `TrackState::spans`.
type Span = (u64, u64, u8, Event);

/// One channel's pitch bend, one of its controllers or its program: every
/// message that sets it, by sample. Made off the audio thread, so a start
/// finds each one's value with a search rather than a pass over the song.
struct ControlLane {
    /// (channel, then 0 the bend, 1 + number a controller, 129 the program):
    /// the order JUCE's createControllerUpdatesForTime sends them in.
    order: (u8, u8),
    events: Vec<(u64, RawMidi)>,
}

/// A track's clips as a sorted list of events. Note-offs sort before note-ons
/// at the same sample, so a note repeated back to back is released and struck
/// again rather than struck and then cut.
/// A track's notes and MIDI turned into sample-accurate events.
struct Scheduled {
    events: Vec<(u64, Event)>,
    /// Every note as (on, off, key, note-on), by `on`, and the longest: what
    /// a take-over checks the notes it inherits against, and what a start or
    /// a seek strikes again.
    spans: Vec<Span>,
    longest: u64,
    /// MIDI sent as bytes that sets a channel up (pitch bend, controllers,
    /// program): one lane per channel and kind, in the order a start sends
    /// them again (`resend_controllers`).
    controls: Vec<ControlLane>,
    /// The last event's sample.
    last: u64,
    /// What the `Event::Raw`s point into: must live as long as the events.
    /// Never touched again (a Vec's buffer stays put when the Vec moves).
    _raw: Vec<u8>,
}

fn schedule(track: &Track, tempo: &TempoMap) -> Scheduled {
    let mut events = Vec::new();
    let mut spans = Vec::new();
    let mut last = 0;
    for clip in &track.clips {
        for n in Song::clip_notes(clip) {
            let on = tempo.beat_to_sample(n.beat);
            let off = tempo.beat_to_sample(n.beat + n.length).max(on + 1);
            events.push((on, Event::NoteOn { note: n.note, velocity: Event::velocity_from_midi(n.velocity) }));
            events.push((off, Event::NoteOff { note: n.note }));
            spans.push((on, off, n.note, Event::NoteOn { note: n.note, velocity: Event::velocity_from_midi(n.velocity) }));
            last = last.max(off);
        }
    }
    // Every message's bytes in one buffer, sized before any view is taken
    // so none of them moves.
    let midi: Vec<(u64, &[u8])> = track
        .clips
        .iter()
        .flat_map(|c| Song::clip_midi(c).into_iter().map(|(beat, data)| (tempo.beat_to_sample(beat), data)))
        .collect();
    let mut raw = Vec::with_capacity(midi.iter().map(|m| m.1.len()).sum());
    let mut placed = Vec::with_capacity(midi.len());
    for (at, data) in &midi {
        placed.push((*at, raw.len(), data.len()));
        raw.extend_from_slice(data);
    }
    // Note-ons and releases sent as bytes are notes all the same: spans for
    // a take-over to check and a start to strike again. Paired as JUCE's
    // MidiMessageSequence::updateMatchedPairs pairs them for tracktion: a
    // note ends at the next release of its key, or at the next note-on of
    // it (two struck together: the first ends at once). Clip after clip, so
    // in time order only once sorted (stably: a clip's own order at one
    // sample stays).
    placed.sort_by_key(|p| p.0);
    // Each with the order it was struck in (pushed as they end), to sort by.
    let mut ended: Vec<(usize, Span)> = Vec::new();
    let mut open: [[Option<(u64, RawMidi, usize)>; 128]; 16] = [[None; 128]; 16];
    let mut controls: Vec<ControlLane> = Vec::new();
    for (at, start, len) in placed {
        let midi = RawMidi::new(&raw[start..start + len]);
        let status = midi.bytes().first().copied().unwrap_or(0);
        let channel = (status & 0x0f) as usize;
        if let Some((struck, key)) = midi.note() {
            // By key and channel, as JUCE pairs them.
            if let Some((on, first, order)) = open[channel][key as usize].take() {
                ended.push((order, (on, at.max(on + 1), key, Event::Raw(first))));
            }
            if struck {
                open[channel][key as usize] = Some((at, midi, events.len()));
            }
        }
        let kind = match status & 0xf0 {
            0xe0 => Some(0),
            0xb0 => Some(1 + (midi.bytes().get(1).copied().unwrap_or(0) & 127)),
            0xc0 => Some(129),
            _ => None,
        };
        if let Some(kind) = kind {
            let order = (channel as u8, kind);
            match controls.iter_mut().find(|l| l.order == order) {
                Some(lane) => lane.events.push((at, midi)),
                None => controls.push(ControlLane { order, events: vec![(at, midi)] }),
            }
        }
        events.push((at, Event::Raw(midi)));
        last = last.max(at);
    }
    // At one sample: releases, then controllers (which set up the notes they
    // share it with), then notes, then SysEx -- the order tracktion's MIDI
    // sequences have, which carve-daw's instruments were written against.
    let rank = |e: &Event| match e {
        Event::NoteOff { .. } | Event::AllNotesOff | Event::Halt => 0,
        Event::Raw(r) => r.rank(),
        Event::PitchBend(_) | Event::Controller { .. } => 1,
        Event::NoteOn { .. } => 2,
    };
    events.sort_by(|a, b| a.0.cmp(&b.0).then(rank(&a.1).cmp(&rank(&b.1))));
    // By note-on, notes struck together in the order they were: the order a
    // start strikes them again in, as tracktion does.
    ended.sort_by_key(|(order, _)| *order);
    spans.extend(ended.into_iter().map(|(_, span)| span));
    spans.sort_by_key(|s| s.0);
    controls.sort_by_key(|l| l.order);
    let longest = spans.iter().map(|s| s.1 - s.0).max().unwrap_or(0);
    Scheduled { events, spans, longest, controls, last, _raw: raw }
}

impl Arrangement {
    /// Allocates freely: call it anywhere but the audio thread. `sample_rate`
    /// is the device's for playback, the song's for an export.
    /// No instrument host: a song with hosted instruments or effects fails.
    pub fn prepare(song: &Song, sample_rate: f64, max_block: usize) -> Result<Arrangement, String> {
        Self::prepare_hosted(song, sample_rate, max_block, None)
    }

    /// `prepare`, with `host` making the song's hosted instruments and
    /// effects: the instrument host of the engine this arrangement is for.
    pub fn prepare_hosted(song: &Song, sample_rate: f64, max_block: usize, host: Option<&CarveInstrumentHost>) -> Result<Arrangement, String> {
        Ok(Self::prepare_against(song, sample_rate, max_block, None, host)?.0)
    }

    /// As `prepare`, but a track whose id was in `playing` (the arrangement
    /// the player has now) takes over that track's instrument: as it is when
    /// the spec is unchanged, with new settings when only they changed. What
    /// it is playing carries on, so an edit made during playback is heard
    /// without a cut. Returns the layout to pass next time.
    pub fn prepare_against(
        song: &Song,
        sample_rate: f64,
        max_block: usize,
        playing: Option<&Layout>,
        host: Option<&CarveInstrumentHost>,
    ) -> Result<(Arrangement, Layout, Reuse), String> {
        let tempo = TempoMap::new(song, sample_rate);
        let same_tempo_as_playing = playing.and_then(|l| l.tempo.as_ref()).is_some_and(|t| same_tempo(t, &tempo));
        let mut tracks = Vec::new();
        let mut layout = Layout { tempo: Some(tempo.clone()), ..Layout::default() };
        let mut reuse = Reuse::default();
        let mut end = 0u64;
        // Each file read once, however many clips play it, and not again
        // while the playing version has it.
        let mut files: Vec<(String, Option<std::time::SystemTime>, Arc<AudioFile>)> = Vec::new();
        let mut old_files: Vec<(String, Option<std::time::SystemTime>, Arc<AudioFile>)> =
            playing.map_or_else(Vec::new, |l| l.files.clone());
        let mut latencies = Vec::new();
        let mut instrument_latencies = Vec::new();
        // A group no track names makes no bus, as in tracktion (a track with
        // nothing to play has no node).
        let groups: Vec<&Bus> = song.groups.iter().filter(|g| song.tracks.iter().any(|t| t.group.as_deref() == Some(g.id.as_str()))).collect();
        let bus_specs: Vec<(String, &Bus)> = groups
            .iter()
            .map(|g| (format!("group:{}", g.id), *g))
            .chain(song.returns.iter().map(|r| (format!("return:{}", r.id), r)))
            .collect();
        // The tracks that play, then muted ones some effect (anywhere, even
        // on a muted track) names as its sidechain: tracktion still runs
        // those (AudioTrack::processAudioNodesWhileMuted), taps them before
        // their mute, and lets their sends through. So a stem's index stays
        // the unmuted track's.
        let heard: Vec<&str> = song
            .tracks
            .iter()
            .flat_map(|t| t.effects.iter())
            .chain(song.master_effects.iter())
            .chain(bus_specs.iter().flat_map(|(_, b)| b.effects.iter()))
            .filter_map(effect::sidechain_source)
            .collect();
        let kept: Vec<&Track> = song
            .tracks
            .iter()
            .filter(|t| !t.mute)
            .chain(song.tracks.iter().filter(|t| t.mute && heard.contains(&t.id())))
            .collect();
        // Playback (a version to take over from): faders glide from where
        // the playing version's got to. An export's never move.
        let glide = |strip: ChannelStrip| if playing.is_some() { strip.gliding(sample_rate) } else { strip };
        let mut chains = Vec::new();
        for t in kept.iter().copied() {
            let from = playing.and_then(|l| l.tracks.iter().position(|k| k.id == t.id()));
            let (instrument, source) = match from.map(|i| (i, &playing.unwrap().tracks[i].spec)) {
                Some((i, old)) if *old == t.instrument => {
                    reuse.kept += 1;
                    (None, Source::TakeOver { from: i, update: None })
                }
                Some((i, old)) => match instruments::prepare_update(old, &t.instrument, sample_rate, host) {
                    Some(update) => {
                        let update = update.map_err(|e| format!("track '{}': {e}", t.name))?;
                        reuse.updated += 1;
                        (None, Source::TakeOver { from: i, update: Some(update) })
                    }
                    None => {
                        reuse.created += 1;
                        (Some(create(t, sample_rate, max_block, host)?), Source::Own)
                    }
                },
                None => {
                    reuse.created += 1;
                    (Some(create(t, sample_rate, max_block, host)?), Source::Own)
                }
            };
            // A chain the playing version has on this track carries on as it
            // is (tails and all); any change to it builds the chain anew.
            let effects_from = from.filter(|&i| same_chain(&playing.unwrap().tracks[i].effects, &t.effects));
            let (effects, effect_latencies, adopt) = match effects_from {
                Some(i) => {
                    let old = &playing.unwrap().tracks[i];
                    (Vec::new(), old.latencies.clone(), adoptions(&old.effects, &t.effects).map_err(|e| format!("track '{}': {e}", t.name))?)
                }
                None => {
                    let (chain, lats) = build_chain(&t.effects, sample_rate, max_block, host).map_err(|e| format!("track '{}': {e}", t.name))?;
                    (chain, lats, Vec::new())
                }
            };
            let instrument_latency = match &source {
                Source::Own => instrument.as_ref().map_or(0, |i| i.latency()),
                Source::TakeOver { from, .. } => playing.unwrap().tracks[*from].instrument_latency,
            };
            instrument_latencies.push(instrument_latency);
            latencies.push(effect_latencies.iter().sum::<usize>());
            chains.push(effect_latencies.clone());
            // The playing version's schedule and curves for this track, when
            // made from the same clips and points under the same tempo:
            // scheduling and sampling them again would give the same.
            let old = from.map(|i| &playing.unwrap().tracks[i]).filter(|_| same_tempo_as_playing);
            let (clips, sched) = match old.filter(|k| same_clips(&k.clips, &t.clips)) {
                Some(k) => (Arc::clone(&k.clips), Arc::clone(&k.sched)),
                None => (Arc::new(t.clips.clone()), Arc::new(schedule(t, &tempo))),
            };
            let curves = match old.filter(|k| k.curves.made_from(t)) {
                Some(k) => Arc::clone(&k.curves),
                None => Arc::new(StripCurves::new(t, &tempo)),
            };
            let last = sched.last;
            let audio = t
                .audio_clips
                .iter()
                .map(|c| {
                    let file = match files.iter().find(|(p, _, _)| *p == c.file) {
                        Some((_, _, f)) => Arc::clone(f),
                        None => {
                            let path = std::path::Path::new(&c.file);
                            let written = std::fs::metadata(path).and_then(|m| m.modified()).ok();
                            let f = match old_files.iter().position(|(p, w, _)| *p == c.file && *w == written) {
                                Some(i) => old_files.swap_remove(i).2,
                                None => Arc::new(AudioFile::read_wav(path).map_err(|e| format!("track '{}': {e}", t.name))?),
                            };
                            files.push((c.file.clone(), written, Arc::clone(&f)));
                            f
                        }
                    };
                    let start = tempo.beat_to_seconds(c.start);
                    Ok(ClipPlayer::new(file, start, start + c.length, c.offset, sample_rate, max_block))
                })
                .collect::<Result<Vec<_>, String>>()?;
            if !t.mute {
                end = end.max(last);
                for c in &audio {
                    end = end.max(c.end_sample().max(0) as u64);
                }
            }
            // A clip the playing version has too, unchanged, carries on
            // where it is (its resampler's history and all).
            let clip_keys: Vec<ClipKey> = t
                .audio_clips
                .iter()
                .map(|c| {
                    let start = tempo.beat_to_seconds(c.start);
                    (c.file.clone(), start, start + c.length, c.offset)
                })
                .collect();
            let mut unclaimed: Vec<Option<&ClipKey>> = from.map_or_else(Vec::new, |i| playing.unwrap().tracks[i].audio.iter().map(Some).collect());
            let audio_from = clip_keys
                .iter()
                .map(|k| {
                    let j = unclaimed.iter().position(|o| *o == Some(k))?;
                    unclaimed[j] = None;
                    Some(j)
                })
                .collect();
            let capacity = 2 * sched.events.len() + 128 + INHERITED_CAPACITY + 1 + LIVE_CAPACITY;
            let group = t.group.as_deref().and_then(|g| groups.iter().position(|b| b.id == g));
            // A send to a return that is not there goes nowhere, as in
            // carve-daw. A muted track's sends are silent, unless it is run
            // for a sidechain.
            let sends = if t.mute && !heard.contains(&t.id()) { Vec::new() } else { t.sends.iter().filter(|s| song.returns.iter().any(|r| r.id == s.to)).cloned().collect() };
            tracks.push((
                TrackState {
                    instrument,
                    source,
                    effects,
                    effects_from,
                    strip_from: from,
                    audio_from,
                    sides: Vec::new(),
                    audible: !t.mute,
                    group,
                    delay: Delay::default(),
                    sends: Vec::new(),
                    audio,
                    latency: latencies[latencies.len() - 1],
                    shifts: Vec::new(),
                    adopt,
                    strip: glide(ChannelStrip::automated(t.volume_db, t.pan, song.pan_law, curves.volume.clone(), curves.pan.clone(), sample_rate)),
                    sched: Arc::clone(&sched),
                    next: 0,
                    active: [0; 128],
                    struck: [0; 128],
                    flush_pending: false,
                    block_events: Vec::with_capacity(capacity),
                    dry: Dry::Off,
                    wet: None,
                },
                sends,
            ));
            layout.tracks.push(TrackKey {
                id: t.id().to_string(),
                spec: t.instrument.clone(),
                effects: t.effects.clone(),
                latencies: effect_latencies,
                instrument_latency,
                audio: clip_keys,
                clips,
                sched,
                curves,
            });
        }

        // A muted track no sidechain hears plays nothing, but tracktion's
        // graph keeps its nodes and lines the rest up with its effects'
        // latency all the same. Its chain is made (and never run) so it
        // counts here as there, and the host has its instances to ask.
        // (An instrument's latency is not counted: Carve's have none.)
        let mut muted_chains = Vec::new();
        let mut muted: Vec<(Option<usize>, Vec<usize>, usize)> = Vec::new();
        for t in song.tracks.iter().filter(|t| t.mute && !heard.contains(&t.id())) {
            let (chain, lats) = build_chain(&t.effects, sample_rate, max_block, host).map_err(|e| format!("track '{}': {e}", t.name))?;
            muted_chains.push(chain);
            let group = t.group.as_deref().and_then(|g| groups.iter().position(|b| b.id == g));
            let to = t.sends.iter().filter_map(|s| song.returns.iter().position(|r| r.id == s.to)).collect();
            muted.push((group, to, lats.iter().sum()));
        }
        let muted = &muted;

        let mut busses = Vec::new();
        let mut bus_chains = Vec::new();
        for (key, b) in &bus_specs {
            let effects_from = playing.and_then(|l| l.busses.iter().position(|k| k.id == *key && same_chain(&k.effects, &b.effects)));
            let (effects, effect_latencies, adopt) = match effects_from {
                Some(i) => {
                    let old = &playing.unwrap().busses[i];
                    (Vec::new(), old.latencies.clone(), adoptions(&old.effects, &b.effects).map_err(|e| format!("{key}: {e}"))?)
                }
                None => {
                    let (chain, lats) = build_chain(&b.effects, sample_rate, max_block, host).map_err(|e| format!("{key}: {e}"))?;
                    (chain, lats, Vec::new())
                }
            };
            layout.busses.push(BusKey { id: key.clone(), effects: b.effects.clone(), latencies: effect_latencies.clone() });
            bus_chains.push(effect_latencies);
            busses.push(BusState {
                effects,
                effects_from,
                strip_from: playing.and_then(|l| l.busses.iter().position(|k| k.id == *key)),
                sides: Vec::new(),
                strip: glide(ChannelStrip::automated(b.volume_db, b.pan, b.pan_law.unwrap_or(song.pan_law), None, None, sample_rate)),
                delay: Delay::default(),
                audible: !b.mute,
                input: (vec![0.0; max_block], vec![0.0; max_block]),
                members: Vec::new(),
                sends: Vec::new(),
                latency: 0,
                shifts: Vec::new(),
                adopt,
            });
        }

        let master_effects_taken = playing.is_some_and(|l| same_chain(&l.master_effects, &song.master_effects));
        let (mut master_effects, master_latencies, master_adopt) = if master_effects_taken {
            let old = playing.unwrap();
            (Vec::new(), old.master_latencies.clone(), adoptions(&old.master_effects, &song.master_effects).map_err(|e| format!("master: {e}"))?)
        } else {
            let (chain, lats) = build_chain(&song.master_effects, sample_rate, max_block, host).map_err(|e| format!("master: {e}"))?;
            (chain, lats, Vec::new())
        };
        let master_latency = master_latencies.iter().sum();

        // The order tracktion's graph meets the sends in before it is
        // transformed (the tracks going to the master, then each group's
        // members): a return's node adds them in the reverse of it.
        let group_of: Vec<Option<usize>> = tracks.iter().map(|t| t.0.group).collect();
        let group_of = &group_of;
        let graph_order: Vec<usize> = (0..tracks.len())
            .filter(|&i| group_of[i].is_none())
            .chain((0..groups.len()).flat_map(|g| (0..group_of.len()).filter(move |&i| group_of[i] == Some(g))))
            .collect();
        for &i in graph_order.iter().rev() {
            for (s, send) in tracks[i].1.iter().enumerate() {
                let r = song.returns.iter().position(|r| r.id == send.to).unwrap();
                busses[groups.len() + r].sends.push((i, s));
            }
        }

        // Every way into a summing point waits for the slowest, as
        // tracktion's graph lines them up: the members of a group, the
        // senders of a return, and everything reaching the master.
        // `lats`: each track's latency on its way out.
        let into_bus = |b: usize, busses: &[BusState], lats: &[usize]| -> usize {
            let unheard = muted
                .iter()
                .filter(|m| if b < groups.len() { m.0 == Some(b) } else { m.1.contains(&(b - groups.len())) })
                .map(|m| m.2);
            if b < groups.len() {
                (0..group_of.len()).filter(|&i| group_of[i] == Some(b)).map(|i| lats[i]).chain(unheard).max().unwrap_or(0)
            } else {
                busses[b].sends.iter().map(|&(i, _)| lats[i]).chain(unheard).max().unwrap_or(0)
            }
        };
        let bus_inputs: Vec<usize> = (0..busses.len()).map(|b| into_bus(b, &busses, &latencies)).collect();
        for (b, bus) in busses.iter_mut().enumerate() {
            bus.latency = bus_inputs[b] + bus_chains[b].iter().sum::<usize>();
        }
        let slowest = (0..group_of.len())
            .filter(|&i| group_of[i].is_none())
            .map(|i| latencies[i])
            .chain(muted.iter().filter(|m| m.0.is_none()).map(|m| m.2))
            .chain(busses.iter().map(|b| b.latency))
            .max()
            .unwrap_or(0);
        for bus in busses.iter_mut() {
            bus.delay = Delay::new(slowest - bus.latency);
        }

        // Where a track is heard from, by id, and how late it is there.
        let source_of = |spec: &serde_json::Value| effect::sidechain_source(spec).map(|id| kept.iter().position(|k| k.id() == id));
        let sides_for = |specs: &[serde_json::Value], lats: &[usize], input: usize| -> Vec<Option<Side>> {
            let mut direct = input;
            specs
                .iter()
                .zip(lats)
                .map(|(spec, lat)| {
                    let side = source_of(spec).map(|source| {
                        let wait = source.map_or(0, |source| direct.saturating_sub(latencies[source]));
                        let buf = if wait > 0 || source.is_none() { (vec![0.0; max_block], vec![0.0; max_block]) } else { (Vec::new(), Vec::new()) };
                        Side { source, delay: Delay::new(wait), buf }
                    });
                    direct += lat;
                    side
                })
                .collect()
        };
        for (b, (_, spec)) in bus_specs.iter().enumerate() {
            busses[b].sides = sides_for(&spec.effects, &bus_chains[b], bus_inputs[b]);
        }
        let master_sides = sides_for(&song.master_effects, &master_latencies, slowest);

        // How late each effect's input is (`Effect::set_shift`): what comes
        // before it on the way from the instruments, and itself. Worked out
        // as above, but with the instruments' latency too: the mix does not
        // wait for an instrument (Carve's have none), yet the effects after
        // one read their automation that much later, as tracktion's graph
        // had them read it.
        let heard_latencies: Vec<usize> = latencies.iter().zip(&instrument_latencies).map(|(l, i)| l + i).collect();
        let heard_inputs: Vec<usize> = (0..busses.len()).map(|b| into_bus(b, &busses, &heard_latencies)).collect();
        let heard_slowest = (0..group_of.len())
            .filter(|&i| group_of[i].is_none())
            .map(|i| heard_latencies[i])
            .chain(muted.iter().filter(|m| m.0.is_none()).map(|m| m.2))
            .chain((0..busses.len()).map(|b| heard_inputs[b] + bus_chains[b].iter().sum::<usize>()))
            .max()
            .unwrap_or(0);
        for (b, bus) in busses.iter_mut().enumerate() {
            bus.shifts = running_latency(heard_inputs[b], &bus_chains[b]);
            set_shifts(&mut bus.effects, &bus.shifts);
        }
        let master_shifts = running_latency(heard_slowest, &master_latencies);
        set_shifts(&mut master_effects, &master_shifts);

        let mut states = Vec::with_capacity(tracks.len());
        for (i, (mut t, sends)) in tracks.into_iter().enumerate() {
            let into = match t.group {
                Some(g) => bus_inputs[g],
                None => slowest,
            };
            t.delay = Delay::new(into - latencies[i]);
            t.sides = sides_for(&kept[i].effects, &chains[i], 0);
            t.shifts = running_latency(instrument_latencies[i], &chains[i]);
            set_shifts(&mut t.effects, &t.shifts);
            t.sends = sends
                .iter()
                .map(|s| {
                    let r = groups.len() + song.returns.iter().position(|r| r.id == s.to).unwrap();
                    SendState { gain: fader_gain(s.gain_db as f32), delay: Delay::new(bus_inputs[r] - latencies[i]) }
                })
                .collect();
            states.push(t);
        }
        let tracks = states;
        for (b, bus) in busses.iter_mut().enumerate().take(groups.len()) {
            let members = (0..tracks.len()).filter(|&i| tracks[i].group == Some(b)).collect();
            bus.members = summing_order(members, |&i| tracks[i].delay.len());
        }
        for bus in busses.iter_mut().skip(groups.len()) {
            bus.sends = summing_order(std::mem::take(&mut bus.sends), |&(i, s)| tracks[i].sends[s].delay.len());
        }
        let master_inputs = (0..tracks.len())
            .filter(|&i| tracks[i].group.is_none())
            .map(MixInput::Track)
            .chain((0..busses.len()).map(MixInput::Bus))
            .collect();
        let master_inputs = summing_order(master_inputs, |input| match *input {
            MixInput::Track(i) => tracks[i].delay.len(),
            MixInput::Bus(b) => busses[b].delay.len(),
        });
        // The order tracktion's graph runs the tracks in: through the
        // master's inputs as its summing node ends up holding them, into
        // each bus's (a return reaches its senders through their sends),
        // then whatever a bus's or the master's sidechains hear.
        let side_sources = |sides: &[Option<Side>]| sides.iter().flatten().filter_map(|s| s.source).collect::<Vec<_>>();
        let mut graph: Vec<usize> = Vec::new();
        for input in &master_inputs {
            match *input {
                MixInput::Track(i) => graph.push(i),
                MixInput::Bus(b) => {
                    graph.extend(busses[b].members.iter().copied());
                    graph.extend(busses[b].sends.iter().map(|&(i, _)| i));
                    graph.extend(side_sources(&busses[b].sides));
                }
            }
        }
        graph.extend(side_sources(&master_sides));
        graph.extend(0..tracks.len());
        let order = render_order(&tracks, &graph).ok_or("tracks whose sidechains hear each other in a loop")?;
        let post = (0..tracks.len()).map(|_| (vec![0.0; max_block], vec![0.0; max_block])).collect();
        layout.master_effects = song.master_effects.clone();
        layout.master_latencies = master_latencies;
        layout.latency = slowest + master_latency;
        layout.files = files;
        layout.peaks = Arc::new(Peaks::new(tracks.len() + busses.len() + 1));
        let arrangement = Arrangement {
            starts_over: playing.is_none(),
            sample_rate,
            tempo,
            tracks,
            end,
            tail: (song.tail * sample_rate).round() as u64,
            // tracktion's master volume is a fader too: the same taper, its
            // pan law linear, so at the centre both sides get the gain.
            master: fader_gain(song.master_volume_db as f32),
            master_effects,
            master_effects_taken,
            master_sides,
            master_shifts,
            master_adopt,
            latency: layout.latency,
            master_latency,
            busses,
            master_inputs,
            order,
            post,
            temp: (vec![0.0; max_block], vec![0.0; max_block]),
            peaks: layout.peaks.clone(),
            _muted: muted_chains,
        };
        Ok((arrangement, layout, reuse))
    }

    pub fn sample_rate(&self) -> f64 {
        self.sample_rate
    }

    pub fn tempo(&self) -> &TempoMap {
        &self.tempo
    }

    /// Where the last note ends, in samples.
    pub fn end(&self) -> u64 {
        self.end
    }

    /// What an export renders: the notes and the tail after them.
    /// Samples the output lags the song by: an export drops this many from
    /// its start.
    pub fn latency(&self) -> usize {
        self.latency
    }

    /// The master effects' part of `latency`.
    pub fn master_latency(&self) -> usize {
        self.master_latency
    }

    pub fn export_length(&self) -> u64 {
        self.end + self.tail
    }

    /// Keeps every track's dry signal over the first `len` samples played.
    pub fn capture_dry(&mut self, len: usize) {
        for t in &mut self.tracks {
            t.dry = Dry::Capture((vec![0.0; len], vec![0.0; len]));
        }
    }

    /// Keeps every track's signal after its fader, `len` samples, as it
    /// renders: what `replay_changed` copies the unchanged tracks from.
    pub fn capture_wet(&mut self, len: usize) {
        for t in &mut self.tracks {
            t.wet = Some((vec![0.0; len], vec![0.0; len]));
        }
    }

    /// Plays `dry` (kept from this song's arrangement, by `capture_dry`) in
    /// place of the instruments and audio clips.
    pub fn replay_dry(&mut self, dry: &Arc<Vec<KeptSignal>>) -> Result<(), String> {
        self.replay_changed(dry, None, &[]).map(|_| ())
    }

    /// `replay_dry`, re-rendering only the tracks marked in `changed` (by
    /// index, the stems' order) and those whose sidechains hear one of them,
    /// however indirectly. The rest are copied from `wet`, kept by
    /// `capture_wet` from an earlier render of the same song: when only
    /// their own settings differ from that render's, the same bits come out
    /// as from re-rendering everything. Without `wet`, every track is
    /// re-rendered. The tracks re-rendered, by index.
    pub fn replay_changed(&mut self, dry: &Arc<Vec<KeptSignal>>, wet: Option<&Arc<Vec<KeptSignal>>>, changed: &[bool]) -> Result<Vec<usize>, String> {
        let n = self.tracks.len();
        if dry.len() != n {
            return Err(format!("dry signals for {} tracks, the song has {}", dry.len(), n));
        }
        if let Some(w) = wet
            && w.len() != n
        {
            return Err(format!("kept signals for {} tracks, the song has {}", w.len(), n));
        }
        // Kept over a different length (a changed latency moves the end):
        // a copy would be cut short, so everything re-renders.
        let len = usize::try_from(self.export_length()).unwrap_or(usize::MAX).saturating_add(self.latency());
        let wet = wet.filter(|w| w.iter().all(|k| k.len() == len));
        let mut redo: Vec<bool> = (0..n).map(|i| wet.is_none() || changed.get(i).copied().unwrap_or(false)).collect();
        // A sidechain hears its source after the source's fader: a changed
        // source changes what the effect does.
        loop {
            let mut grew = false;
            for i in 0..n {
                if !redo[i] && self.tracks[i].sides.iter().flatten().any(|s| s.source.is_some_and(|source| source < n && redo[source])) {
                    redo[i] = true;
                    grew = true;
                }
            }
            if !grew {
                break;
            }
        }
        for (i, t) in self.tracks.iter_mut().enumerate() {
            t.dry = match wet {
                Some(w) if !redo[i] => Dry::Frozen(Arc::clone(w), i),
                _ => Dry::Replay(Arc::clone(dry), i),
            };
        }
        Ok((0..n).filter(|&i| redo[i]).collect())
    }

    /// Moves every track's cursor to the first event at or after `sample`.
    /// Notes already under way at `sample` are not started, as in most DAWs.
    fn locate(&mut self, sample: u64) {
        for t in &mut self.tracks {
            t.next = t.sched.events.partition_point(|(at, _)| *at < sample);
        }
    }

    /// Releases everything sounding: a stop, a seek, or the jump at a loop's
    /// end. At `offset` in this block, or at the start of the next one when
    /// the jump fell exactly on the block's end.
    fn release_all(&mut self, offset: usize, block_len: usize) {
        for t in &mut self.tracks {
            if offset >= block_len {
                t.flush_pending = true;
                continue;
            }
            push_releases(t, offset);
        }
    }

    /// After a stop's or a seek's releases (`Event::Halt`): what the song set
    /// sounding without a key ends too, as tracktion's all-notes-off on a
    /// jump ended it (PluginNode), keys played live aside. Not at a loop's
    /// wrap, where tracktion sent none either.
    fn halt(&mut self) {
        for t in &mut self.tracks {
            push_event(t, TimedEvent { offset: 0, event: Event::Halt });
        }
    }

    /// Audio thread, when this arrangement replaces `old` at `position`: takes
    /// over the instruments it was prepared to, with the notes they are
    /// holding. A held note the new version still has (same key, sounding at
    /// `position`) carries on and is released by the new version's note-off;
    /// one it no longer has is released now. Returns the takeovers that found
    /// no instrument (should be 0). Never allocates or frees.
    fn take_over(&mut self, old: &mut Arrangement, position: u64) -> u64 {
        // Effect chains first: moving a Vec neither allocates nor frees.
        for t in &mut self.tracks {
            if let Some(o) = t.effects_from.and_then(|i| old.tracks.get_mut(i)) {
                t.effects = std::mem::take(&mut o.effects);
                carry_on(&mut t.effects, &t.shifts, &mut t.adopt);
                carry_sides(&mut t.sides, &mut o.sides);
                // What the delay holds is sound on its way out: keep it when
                // it is still the length wanted (the old one is freed with
                // the old arrangement either way).
                if o.delay.len() == t.delay.len() {
                    std::mem::swap(&mut t.delay, &mut o.delay);
                }
            }
        }
        for b in &mut self.busses {
            if let Some(o) = b.effects_from.and_then(|i| old.busses.get_mut(i)) {
                b.effects = std::mem::take(&mut o.effects);
                carry_on(&mut b.effects, &b.shifts, &mut b.adopt);
                carry_sides(&mut b.sides, &mut o.sides);
                if o.delay.len() == b.delay.len() {
                    std::mem::swap(&mut b.delay, &mut o.delay);
                }
            }
        }
        if self.master_effects_taken {
            self.master_effects = std::mem::take(&mut old.master_effects);
            carry_on(&mut self.master_effects, &self.master_shifts, &mut self.master_adopt);
            carry_sides(&mut self.master_sides, &mut old.master_sides);
        }
        for t in &mut self.tracks {
            if let Some(o) = t.strip_from.and_then(|i| old.tracks.get_mut(i)) {
                t.strip.carry_on_from(&o.strip);
                for (clip, from) in t.audio.iter_mut().zip(&t.audio_from) {
                    if let Some(o) = from.and_then(|j| o.audio.get_mut(j)) {
                        std::mem::swap(clip, o);
                    }
                }
            }
        }
        for b in &mut self.busses {
            if let Some(o) = b.strip_from.and_then(|i| old.busses.get(i)) {
                b.strip.carry_on_from(&o.strip);
            }
        }
        let mut missing = 0;
        for t in &mut self.tracks {
            let Source::TakeOver { from, update } = &mut t.source else { continue };
            let Some(o) = old.tracks.get_mut(*from) else {
                missing += 1;
                continue;
            };
            let Some(mut instrument) = o.instrument.take() else {
                missing += 1;
                continue;
            };
            if let Some(u) = update.as_mut() {
                // The old settings end up in `update`, freed with this
                // arrangement off the audio thread.
                instrument.apply_update(u);
            }
            t.instrument = Some(instrument);

            // Which of the inherited notes are still in the song here.
            let mut alive = [0u8; 128];
            let before = t.sched.spans.partition_point(|s| s.0 < position);
            let earliest = position.saturating_sub(t.sched.longest);
            for &(on, off, key, _) in t.sched.spans[..before].iter().rev() {
                if on < earliest {
                    break;
                }
                if off >= position {
                    alive[key as usize] = alive[key as usize].saturating_add(1);
                }
            }
            for key in 0..128 {
                let held = o.active[key];
                if held == 0 {
                    continue;
                }
                // A loop jump on the old version's last block owed releases
                // for everything: those notes end whatever the new version has.
                t.struck[key] = o.struck[key];
                if o.flush_pending || alive[key] == 0 {
                    send_releases(t, key as u8, 0, Event::NoteOff { note: key as u8 });
                } else {
                    // Of notes struck over each other, those no longer here
                    // (a copy dragged off its original) end with the ones
                    // that are: a release now would end them all in an
                    // instrument that keeps one voice a key.
                    t.active[key] = held.min(alive[key]);
                }
            }
            o.active = [0; 128];
            o.struck = [0; 128];
            o.flush_pending = false;
        }
        missing
    }
}

// A chain carried on into a new version: how late each effect's input is
// now, and the settings that changed. Neither allocates nor frees (the old
// settings stay in `adopt`, freed with the new arrangement's leftovers).
fn carry_on(effects: &mut [Box<dyn Effect>], shifts: &[i64], adopt: &mut [Option<Box<Settings>>]) {
    set_shifts(effects, shifts);
    for (e, a) in effects.iter_mut().zip(adopt.iter_mut()) {
        e.adopt(a);
    }
}

fn set_shifts(effects: &mut [Box<dyn Effect>], shifts: &[i64]) {
    for (e, &s) in effects.iter_mut().zip(shifts) {
        e.set_shift(s);
    }
}

// Each effect's shift in a chain whose input is `input` samples late: the
// latency before it and its own.
fn running_latency(input: usize, chain: &[usize]) -> Vec<i64> {
    let mut late = input;
    chain
        .iter()
        .map(|l| {
            late += l;
            late as i64
        })
        .collect()
}

// Whether a chain of the playing version is the same effects as `new`,
// settings aside (`native::identity`).
fn same_chain(old: &[serde_json::Value], new: &[serde_json::Value]) -> bool {
    old.len() == new.len() && old.iter().zip(new).all(|(a, b)| native::same_identity(a, b))
}

// Per effect of a chain carried on, its new settings if they changed.
fn adoptions(old: &[serde_json::Value], new: &[serde_json::Value]) -> Result<Vec<Option<Box<Settings>>>, String> {
    old.iter().zip(new).map(|(a, b)| native::new_settings(a, b)).collect()
}

// A chain carried on into a new version: what each sidechain's delay holds
// is sound the effect is still to hear, so it goes with the chain when the
// delay is still the length wanted. Swapping neither allocates nor frees.
fn carry_sides(new: &mut [Option<Side>], old: &mut [Option<Side>]) {
    for (n, o) in new.iter_mut().zip(old.iter_mut()) {
        if let (Some(n), Some(o)) = (n, o)
            && n.delay.len() == o.delay.len()
        {
            std::mem::swap(&mut n.delay, &mut o.delay);
        }
    }
}

// The order tracktion's summing node adds its inputs in: those it does not
// delay as they came, then those it does (it moves an input behind a
// latency node to the end of its list).
fn summing_order<T>(inputs: Vec<T>, delay: impl Fn(&T) -> usize) -> Vec<T> {
    let (now, later): (Vec<T>, Vec<T>) = inputs.into_iter().partition(|i| delay(i) == 0);
    now.into_iter().chain(later).collect()
}

// A chain of effects and what each delays the sound by.
type Chain = (Vec<Box<dyn Effect>>, Vec<usize>);

fn build_chain(specs: &[serde_json::Value], rate: f64, max_block: usize, host: Option<&CarveInstrumentHost>) -> Result<Chain, String> {
    let chain = effect::create_chain(specs, rate, max_block, host)?;
    let latencies = chain.iter().map(|e| e.latency()).collect();
    Ok((chain, latencies))
}

fn create(t: &Track, rate: f64, max_block: usize, host: Option<&CarveInstrumentHost>) -> Result<Box<dyn Instrument>, String> {
    let mut instrument = instruments::create_with_host(&t.instrument, host).map_err(|e| format!("track '{}': {e}", t.name))?;
    instrument.prepare(rate, max_block);
    Ok(instrument)
}

fn push_releases(t: &mut TrackState, offset: usize) {
    for note in 0..t.active.len() {
        if t.active[note] > 0 {
            send_releases(t, note as u8, offset, Event::NoteOff { note: note as u8 });
        }
    }
}

/// Counts a note-on of the song's about to be sent.
fn count_strike(t: &mut TrackState, key: u8) {
    let key = key as usize;
    t.active[key] = t.active[key].saturating_add(1);
    t.struck[key] = t.struck[key].saturating_add(1);
}

/// Lets go of a key for good: `release` once for every note-on the instrument
/// was sent on it. The song's MIDI has one release for notes struck over each
/// other (as tracktion plays them), which ends them all in most instruments,
/// but only the oldest in one that ends a voice per release, as Slate does.
/// A release too many ends nothing.
fn send_releases(t: &mut TrackState, key: u8, offset: usize, release: Event) {
    t.active[key as usize] = 0;
    for _ in 0..std::mem::take(&mut t.struck[key as usize]).max(1) {
        push_event(t, TimedEvent { offset, event: release });
    }
}

/// Strikes again, at `offset`, the notes sounding at `position` that started
/// before it: tracktion's MIDI clips do when playback starts or jumps (not at
/// a loop's wrap, unless that falls on a block's start), so a held chord or a
/// long bass note is heard from the middle. `margin`: a note ending this soon
/// after is let go. The controllers, pitch bend and program set by then go
/// first (`resend_controllers`).
fn strike_held(t: &mut TrackState, position: u64, margin: f64, offset: usize) {
    resend_controllers(t, position, offset);
    let before = t.sched.spans.partition_point(|s| s.0 < position);
    let earliest = position.saturating_sub(t.sched.longest);
    let first = t.sched.spans[..before].partition_point(|s| s.0 < earliest);
    for i in first..before {
        let (_, off, key, event) = t.sched.spans[i];
        if (off as f64) > position as f64 + margin {
            count_strike(t, key);
            push_event(t, TimedEvent { offset, event });
        }
    }
}

/// Sends again, at `offset`, what MIDI sent as bytes set up to `position`
/// (inclusive), per channel: the pitch bend, each controller's last value
/// by number, then the program -- the order JUCE's
/// MidiMessageSequence::createControllerUpdatesForTime gives tracktion. Its
/// care for (N)RPN and bank select is left out: they are sent as any other
/// controller's last value.
fn resend_controllers(t: &mut TrackState, position: u64, offset: usize) {
    for l in 0..t.sched.controls.len() {
        let lane = &t.sched.controls[l];
        let before = lane.events.partition_point(|(at, _)| *at <= position);
        if before > 0 {
            let r = lane.events[before - 1].1;
            push_event(t, TimedEvent { offset, event: Event::Raw(r) });
        }
    }
}

/// Adds to the block's events without ever growing the list. Only a loop
/// many times shorter than a block could fill it; the events past that are
/// dropped rather than allocated for.
fn push_event(t: &mut TrackState, e: TimedEvent) {
    if t.block_events.len() < t.block_events.capacity() {
        t.block_events.push(e);
    }
}

//==============================================================================
enum Command {
    Play,
    /// Plays once this many samples have gone by.
    PlayAfter(usize),
    Stop,
    Seek(u64),
    SetLoop(Option<(u64, u64)>),
    Replace(Box<Arrangement>),
    /// A key played live into the track at this index: struck at `velocity`
    /// (0..1), or released when that is `None`.
    Live { track: usize, note: u8, velocity: Option<f32> },
}

/// Room in each track's block for keys played live, on top of what its
/// own notes need: more than any hands play in one block.
const LIVE_CAPACITY: usize = 128;
/// Releases a track can owe, past one a key, for notes struck over each other
/// by the versions of the song before it.
const INHERITED_CAPACITY: usize = 256;

/// What the audio thread publishes for the UI. Relaxed: each value is read on
/// its own, for display.
#[derive(Default)]
pub struct Status {
    position: AtomicU64,
    /// Where the sound leaving now is in the song: `position` less the
    /// output's latency (see `Player::audible`).
    audible: AtomicU64,
    playing: AtomicBool,
    /// Arrangements the garbage queue had no room for, and so were leaked
    /// rather than freed on the audio thread. Should stay 0.
    leaked: AtomicU64,
    /// Tracks that were to take over an instrument and found none: prepared
    /// against a layout that was not the one playing. Should stay 0.
    missing: AtomicU64,
}

impl Status {
    /// Where the song has been rendered to (the next block starts here).
    pub fn position(&self) -> u64 {
        self.position.load(Ordering::Relaxed)
    }
    /// Where the sound leaving the player now is in the song, what a
    /// playhead shows: `position` less the output's latency while it plays
    /// (through a loop's wrap), held where playback started or jumped to
    /// until the sound from there arrives, as tracktion's does
    /// (PlayHeadPositionNode). `position` while stopped.
    pub fn audible(&self) -> u64 {
        self.audible.load(Ordering::Relaxed)
    }
    pub fn is_playing(&self) -> bool {
        self.playing.load(Ordering::Relaxed)
    }
    pub fn leaked(&self) -> u64 {
        self.leaked.load(Ordering::Relaxed)
    }
    pub fn missing_instruments(&self) -> u64 {
        self.missing.load(Ordering::Relaxed)
    }
}

const COMMAND_CAPACITY: usize = 64;

/// The audio thread's half. Owns the arrangement while it plays.
pub struct Player {
    arrangement: Option<Box<Arrangement>>,
    commands: rtrb::Consumer<Command>,
    garbage: rtrb::Producer<Box<Arrangement>>,
    status: Arc<Status>,
    playing: bool,
    /// Samples until a count-in is over and the song starts; 0 for none.
    counting: usize,
    position: u64,
    looping: Option<(u64, u64)>,
    max_block: usize,
    /// Samples output since the player was made.
    elapsed: u64,
    /// (`elapsed`, `position`) where playback started, jumped or wrapped,
    /// oldest first: where the sound leaving now came from. Cleared by a
    /// start or a jump, so the playhead holds there; a wrap keeps what came
    /// before it. A new tempo starts them again, from where it is heard. Fixed size, the oldest dropped.
    marks: [(u64, u64); MARKS],
    mark_count: usize,
    /// The last sample put out, and what is still to be added to the output
    /// of a sound cut off mid-way (`Arrangement::starts_over`): it falls away
    /// from where the sound was instead of clicking.
    last_out: [f32; 2],
    falling: [f32; 2],
    /// The next block playing starts where the last did not leave off: the
    /// notes held there are struck again (`strike_held`).
    jumped: bool,
}

/// More than enough marks for a latency's worth of loop wraps.
const MARKS: usize = 64;

/// How fast a sound cut off falls away (`Player::falling`): its time constant.
const FALL_SECONDS: f64 = 0.003;

/// Any other thread's half: sends commands, frees what the player hands back.
pub struct Controller {
    commands: rtrb::Producer<Command>,
    garbage: rtrb::Consumer<Box<Arrangement>>,
    status: Arc<Status>,
    /// Commands the queue had no room for, oldest first, sent on as it drains
    /// (`flush`, from every command and `collect_garbage`). The audio thread
    /// stops taking commands while it is off the device (an export, a
    /// bounce) and the UI goes on sending them; dropping one would lose a
    /// stop or a key's release, leaving the song playing or a key stuck.
    backlog: std::collections::VecDeque<Command>,
}

/// `max_block`: the most samples one `process` call may be asked for. Larger
/// device buffers are split by the caller (see `audio.rs`).
pub fn new(max_block: usize) -> (Controller, Player) {
    with_capacity(max_block, COMMAND_CAPACITY)
}

/// `new` with room for `capacity` commands: a small queue fills quickly,
/// which the trace replay of spec/transport.qnt needs.
pub(crate) fn with_capacity(max_block: usize, capacity: usize) -> (Controller, Player) {
    let (cp, cc) = rtrb::RingBuffer::new(capacity);
    // Room for every replaced arrangement the command queue could carry, so a
    // full garbage queue means the UI stopped collecting, not a burst.
    let (gp, gc) = rtrb::RingBuffer::new(capacity + 1);
    let status = Arc::new(Status::default());
    let player = Player {
        arrangement: None,
        commands: cc,
        garbage: gp,
        status: status.clone(),
        playing: false,
        counting: 0,
        position: 0,
        looping: None,
        max_block,
        elapsed: 0,
        marks: [(0, 0); MARKS],
        mark_count: 0,
        last_out: [0.0; 2],
        falling: [0.0; 2],
        jumped: false,
    };
    (Controller { commands: cp, garbage: gc, status, backlog: std::collections::VecDeque::new() }, player)
}

impl Controller {
    /// Never refuses: what the queue has no room for waits in the backlog,
    /// in order, behind anything already waiting there.
    fn send(&mut self, c: Command) -> Result<(), String> {
        self.collect_garbage();
        if self.backlog.is_empty() {
            match self.commands.push(c) {
                Ok(()) => return Ok(()),
                Err(rtrb::PushError::Full(c)) => self.wait(c),
            }
        } else {
            self.wait(c);
        }
        Ok(())
    }

    /// Puts `c` at the back of the backlog. Only the latest of a run of
    /// seeks or loop changes matters: the backlog stays as long as the
    /// commands that still change anything. Every song waits, in order:
    /// each was prepared against the one before it (`Session::load`), whose
    /// track indices its take-over follows, and the keys played live after
    /// it were sent with its indices. Dropping one for a later song would
    /// have that later one take over from the wrong tracks.
    fn wait(&mut self, c: Command) {
        if let (Command::Seek(_), Some(Command::Seek(_))) | (Command::SetLoop(_), Some(Command::SetLoop(_))) = (&c, self.backlog.back()) {
            self.backlog.pop_back();
        }
        self.backlog.push_back(c);
    }

    /// Sends on what waits in the backlog, as far as the queue has room.
    fn flush(&mut self) {
        while let Some(c) = self.backlog.pop_front() {
            if let Err(rtrb::PushError::Full(c)) = self.commands.push(c) {
                self.backlog.push_front(c);
                break;
            }
        }
    }

    /// Commands waiting for room in the queue.
    pub fn waiting(&self) -> usize {
        self.backlog.len()
    }

    pub fn play(&mut self) -> Result<(), String> {
        self.send(Command::Play)
    }
    /// Plays once `samples` have gone by: a count-in. At least a block's
    /// worth, so it never ends in the block it is asked for in.
    pub fn play_after(&mut self, samples: usize) -> Result<(), String> {
        self.send(Command::PlayAfter(samples.max(SCRATCH)))
    }
    pub fn stop(&mut self) -> Result<(), String> {
        self.send(Command::Stop)
    }
    pub fn seek(&mut self, sample: u64) -> Result<(), String> {
        self.send(Command::Seek(sample))
    }
    /// `None` plays straight through. A loop must be at least one sample long.
    pub fn set_loop(&mut self, region: Option<(u64, u64)>) -> Result<(), String> {
        if let Some((a, b)) = region {
            if b <= a {
                return Err("loop end must be after its start".into());
            }
        }
        self.send(Command::SetLoop(region))
    }
    /// Plays a key into the track at `track` (in the arrangement's order) at
    /// the start of the player's next block, whether or not the song plays:
    /// struck at `velocity` (0..1), or released when that is `None`. Keys
    /// played this way are the player's to hold, not the song's: a stop, a
    /// seek or a loop's jump does not release them, the next `Live` release
    /// does.
    pub fn live(&mut self, track: usize, note: u8, velocity: Option<f32>) -> Result<(), String> {
        self.send(Command::Live { track, note: note.min(127), velocity })
    }

    /// Swaps the song while it plays; the position is kept. The arrangement
    /// must have been prepared at the player's sample rate.
    pub fn replace(&mut self, arrangement: Arrangement) -> Result<(), String> {
        self.send(Command::Replace(Box::new(arrangement)))
    }

    /// Frees the arrangements the player has let go of, and sends on what
    /// waits in the backlog. Called by every command; call it from a UI
    /// timer too (`carve_engine_position` does).
    pub fn collect_garbage(&mut self) {
        while let Ok(old) = self.garbage.pop() {
            drop(old);
        }
        self.flush();
    }

    pub fn status(&self) -> &Arc<Status> {
        &self.status
    }
}

impl Player {
    pub fn max_block(&self) -> usize {
        self.max_block
    }

    fn retire(&mut self, old: Box<Arrangement>) {
        if let Err(rtrb::PushError::Full(old)) = self.garbage.push(old) {
            // Never free here. A leak is a bug report, not a dropout.
            std::mem::forget(old);
            self.status.leaked.fetch_add(1, Ordering::Relaxed);
        }
    }

    fn start(&mut self) {
        self.counting = 0;
        if !self.playing {
            self.mark_count = 0;
            self.mark();
            self.jumped = true;
        }
        self.playing = true;
    }

    fn apply_commands(&mut self, block_len: usize) {
        while let Ok(c) = self.commands.pop() {
            match c {
                Command::Play => self.start(),
                Command::PlayAfter(samples) => {
                    if !self.playing {
                        self.counting = samples;
                    }
                }
                Command::Stop => {
                    self.counting = 0;
                    // Stopped where it is heard: playing again goes on from
                    // there, as tracktion's transport does.
                    if self.playing {
                        self.position = self.audible();
                    }
                    self.playing = false;
                    if let Some(a) = self.arrangement.as_mut() {
                        a.release_all(0, block_len);
                        a.halt();
                        // The events past the heard position were sent: from
                        // there again, or playing on would strike a note
                        // whose release has gone by (and miss what it skips).
                        a.locate(self.position);
                    }
                }
                Command::Seek(s) => {
                    self.position = s;
                    self.mark_count = 0;
                    self.mark();
                    self.jumped = true;
                    if let Some(a) = self.arrangement.as_mut() {
                        a.release_all(0, block_len);
                        a.halt();
                        a.locate(s);
                    }
                }
                Command::SetLoop(l) => self.looping = l,
                Command::Live { track, note, velocity } => {
                    if let Some(t) = self.arrangement.as_mut().and_then(|a| a.tracks.get_mut(track)) {
                        let event = match velocity {
                            Some(velocity) => Event::NoteOn { note, velocity },
                            None => Event::NoteOff { note },
                        };
                        push_event(t, TimedEvent { offset: 0, event });
                    }
                }
                Command::Replace(mut new) => {
                    let heard = self.audible();
                    let mut old = self.arrangement.take();
                    if let Some(old) = old.as_deref_mut() {
                        // Where the song is, musically, stays put when its
                        // tempo changes; an unchanged map moves nothing.
                        if old.tempo != new.tempo {
                            let at = |s: u64| new.tempo.beat_to_sample(old.tempo.sample_to_beat(s));
                            self.position = at(self.position);
                            self.looping = self.looping.map(|(a, b)| (at(a), at(b).max(at(a) + 1)));
                            // What was put out since a mark was at the old
                            // tempo: counted on from it at the new one, the
                            // playhead would be off by the difference. Marked
                            // afresh, where it is heard and where it plays.
                            if self.mark_count > 0 {
                                let since = self.elapsed.saturating_sub(old.latency as u64).max(self.marks[0].0);
                                self.mark_count = 0;
                                if since < self.elapsed {
                                    self.marks[0] = (since, at(heard));
                                    self.mark_count = 1;
                                }
                                self.mark();
                            }
                        }
                    }
                    for t in &mut new.tracks {
                        t.block_events.clear();
                    }
                    let missing = match old.as_deref_mut() {
                        Some(old) => new.take_over(old, self.position),
                        None => new.tracks.iter().filter(|t| t.instrument.is_none()).count() as u64,
                    };
                    self.status.missing.fetch_add(missing, Ordering::Relaxed);
                    // What this block already sent the instruments taken
                    // over (keys played live, releases) goes with them: a
                    // release left behind would leave its key held.
                    if let Some(old) = old.as_deref() {
                        for t in &mut new.tracks {
                            if let Source::TakeOver { from, .. } = t.source
                                && let Some(o) = old.tracks.get(from)
                            {
                                for e in &o.block_events {
                                    push_event(t, *e);
                                }
                            }
                        }
                    }
                    new.locate(self.position);
                    if new.starts_over && old.is_some() {
                        self.falling = self.last_out;
                        // New instruments know nothing of the bend, the
                        // controllers and the program the song set on its
                        // way here. (After a jump they are sent anyway.)
                        if self.playing && !self.jumped {
                            for t in &mut new.tracks {
                                resend_controllers(t, self.position, 0);
                            }
                        }
                    }
                    self.arrangement = Some(new);
                    // Instruments not taken over stop mid-sound with it: a
                    // track that changed type, or a type that takes no updates.
                    if let Some(old) = old {
                        self.retire(old);
                    }
                }
            }
        }
    }

    /// Renders one block, writing (not adding) both outputs. At most
    /// `max_block` samples. Never allocates.
    pub fn process(&mut self, left: &mut [f32], right: &mut [f32]) {
        // A count-in that ends inside the block: the song starts there, to
        // the sample.
        let (mut l, mut r) = (left, right);
        if 0 < self.counting && self.counting < l.len() {
            let (before_l, after_l) = l.split_at_mut(self.counting);
            let (before_r, after_r) = r.split_at_mut(self.counting);
            self.process_part(before_l, before_r);
            (l, r) = (after_l, after_r);
        }
        self.process_part(l, r);
    }

    fn process_part(&mut self, left: &mut [f32], right: &mut [f32]) {
        self.process_with_stems(left, right, &mut [], &mut []);
        // One asked for in this block is never shorter than it
        // (`Controller::play_after`).
        if self.counting > 0 {
            self.counting = self.counting.saturating_sub(left.len());
            if self.counting == 0 {
                self.start();
            }
        }
    }

    /// Samples of a count-in still to go, as of the last block's end.
    pub fn counting(&self) -> usize {
        self.counting
    }

    /// `process`, also writing each track's contribution to the mix (after
    /// its volume and pan, before the master) into the stems: track `i` of
    /// the arrangement at `i * n .. (i + 1) * n`, for a block of `n`. The
    /// mix is the same bits either way: a stem is `0 + x * gain`, which is
    /// `x * gain`, added to the mix in the same order. Tracks past the
    /// stems' length are only mixed. Never allocates.
    pub fn process_with_stems(&mut self, left: &mut [f32], right: &mut [f32], stems_l: &mut [f32], stems_r: &mut [f32]) {
        self.render(left, right, stems_l, stems_r);
        if self.falling != [0.0; 2] {
            let keep = self.arrangement.as_ref().map_or(0.0, |a| (-1.0 / (FALL_SECONDS * a.sample_rate)).exp() as f32);
            for (out, level) in [&mut *left, &mut *right].into_iter().zip(&mut self.falling) {
                for x in out.iter_mut() {
                    *level *= keep;
                    *x += *level;
                }
                if level.abs() < 1.0e-5 {
                    *level = 0.0;
                }
            }
        }
        if let (Some(l), Some(r)) = (left.last(), right.last()) {
            self.last_out = [*l, *r];
        }
    }

    fn render(&mut self, left: &mut [f32], right: &mut [f32], stems_l: &mut [f32], stems_r: &mut [f32]) {
        let n = left.len();
        debug_assert!(n <= self.max_block && right.len() == n);
        for t in self.arrangement.iter_mut().flat_map(|a| a.tracks.iter_mut()) {
            t.block_events.clear();
        }
        self.apply_commands(n);

        left.fill(0.0);
        right.fill(0.0);

        let Some(a) = self.arrangement.as_deref_mut() else {
            self.elapsed += n as u64;
            self.publish();
            return;
        };

        for t in &mut a.tracks {
            if std::mem::take(&mut t.flush_pending) {
                push_releases(t, 0);
            }
        }

        if self.playing {
            // The block in spans: a loop's end splits it, as often as the
            // loop fits (a loop shorter than a block wraps more than once).
            // Each is rendered whole, up to the master, before the jump, so
            // the notes, the audio clips and every curve read the same place
            // in the song.
            let mut offset = 0;
            while offset < n {
                let mut span = n - offset;
                let wrap = match self.looping {
                    Some((start, end)) if self.position < end => {
                        let to_end = (end - self.position) as usize;
                        if to_end <= span {
                            span = to_end;
                            Some(start)
                        } else {
                            None
                        }
                    }
                    _ => None,
                };
                let span_end = self.position + span as u64;
                // tracktion sends the notes it strikes again 0.1 ms into
                // the block, after the controllers it sends with them.
                let margin = 0.0001 * a.sample_rate;
                let strike = std::mem::take(&mut self.jumped).then(|| (offset + margin.round() as usize).min(offset + span - 1));
                for t in &mut a.tracks {
                    let mut strike = strike;
                    loop {
                        let due = t.next < t.sched.events.len() && t.sched.events[t.next].0 < span_end;
                        let at_offset = due.then(|| offset + (t.sched.events[t.next].0 - self.position) as usize);
                        if let Some(o) = strike
                            && at_offset.is_none_or(|e| e >= o)
                        {
                            strike_held(t, self.position, margin, o);
                            strike = None;
                        }
                        if !due {
                            break;
                        }
                        let (_, event) = t.sched.events[t.next];
                        t.next += 1;
                        let offset = at_offset.unwrap_or(offset);
                        let note = match event {
                            Event::NoteOn { note, .. } => Some((true, note)),
                            Event::NoteOff { note } => Some((false, note)),
                            Event::Raw(r) => r.note(),
                            _ => None,
                        };
                        match note {
                            Some((true, key)) => count_strike(t, key),
                            Some((false, key)) => {
                                // A release for a note a jump already released.
                                if t.active[key as usize] == 0 {
                                    continue;
                                }
                                // Bytes are MIDI: one release ends every
                                // note on its key, as it does for a plugin.
                                if matches!(event, Event::Raw(_)) || t.active[key as usize] == 1 {
                                    send_releases(t, key, offset, event);
                                    continue;
                                }
                                t.active[key as usize] -= 1;
                                t.struck[key as usize] = t.struck[key as usize].saturating_sub(1);
                            }
                            None => {}
                        }
                        push_event(t, TimedEvent { offset, event });
                    }
                }
                a.render_span(left, right, stems_l, stems_r, Stretch { at: offset, len: span, start: self.position as i64 }, true);
                offset += span;
                self.position = span_end;
                if let Some(start) = wrap {
                    a.release_all(offset, n);
                    a.locate(start);
                    self.position = start;
                    if self.mark_count == MARKS {
                        self.marks.copy_within(1.., 0);
                        self.mark_count -= 1;
                    }
                    self.marks[self.mark_count] = (self.elapsed + offset as u64, start);
                    self.mark_count += 1;
                }
            }
        } else {
            a.render_span(left, right, stems_l, stems_r, Stretch { at: 0, len: n, start: self.position as i64 }, false);
        }

        for i in (0..a.tracks.len()).filter(|&i| a.tracks[i].audible) {
            a.peaks.note(i, &a.post[i].0[..n], &a.post[i].1[..n]);
        }
        for (b, bus) in a.busses.iter().enumerate().filter(|(_, b)| b.audible) {
            a.peaks.note(a.tracks.len() + b, &bus.input.0[..n], &bus.input.1[..n]);
        }
        a.peaks.note(a.tracks.len() + a.busses.len(), left, right);
        self.elapsed += n as u64;
        self.publish();
    }

    /// The dry signals `Arrangement::capture_dry` kept, in the arrangement's
    /// track order (the stems' first). Off the audio thread.
    pub fn take_dry(&mut self) -> Vec<KeptSignal> {
        let Some(a) = self.arrangement.as_deref_mut() else { return Vec::new() };
        a.tracks
            .iter_mut()
            .map(|t| match std::mem::replace(&mut t.dry, Dry::Off) {
                Dry::Capture((l, r)) => KeptSignal::new(&l, &r),
                other => {
                    t.dry = other;
                    KeptSignal::default()
                }
            })
            .collect()
    }

    /// The signals after the faders `Arrangement::capture_wet` kept, in the
    /// arrangement's track order. Off the audio thread.
    pub fn take_wet(&mut self) -> Vec<KeptSignal> {
        let Some(a) = self.arrangement.as_deref_mut() else { return Vec::new() };
        a.tracks.iter_mut().map(|t| t.wet.take().map_or_else(KeptSignal::default, |(l, r)| KeptSignal::new(&l, &r))).collect()
    }

    /// Marks the position now (at the block's start) as where sound comes from.
    fn mark(&mut self) {
        if self.mark_count == MARKS {
            self.marks.copy_within(1.., 0);
            self.mark_count -= 1;
        }
        self.marks[self.mark_count] = (self.elapsed, self.position);
        self.mark_count += 1;
    }

    /// Where the song is heard as of the last block's end; none while stopped.
    pub fn heard(&self) -> Option<u64> {
        self.playing.then(|| self.audible())
    }

    /// See `Status::audible`. As of the block's end.
    fn audible(&self) -> u64 {
        let latency = self.arrangement.as_deref().map_or(0, |a| a.latency) as u64;
        if !self.playing || self.mark_count == 0 {
            return self.position;
        }
        let Some(heard) = self.elapsed.checked_sub(latency) else { return self.marks[0].1 };
        match self.marks[..self.mark_count].iter().rev().find(|m| m.0 <= heard) {
            Some(&(at, from)) => from + (heard - at),
            // Before the oldest mark: what was playing before it started.
            None => self.marks[0].1,
        }
    }

    fn publish(&self) {
        self.status.position.store(self.position, Ordering::Relaxed);
        self.status.audible.store(self.audible(), Ordering::Relaxed);
        self.status.playing.store(self.playing, Ordering::Relaxed);
    }
}

/// The largest block an instrument renders in one call. The same as the
/// offline render's block, so exports split work where they always have.
pub const SCRATCH: usize = 512;

/// A part of a block that is one stretch of the song: `len` samples from
/// `at` in the block, the first of them sample `start` of the song.
#[derive(Clone, Copy)]
struct Stretch {
    at: usize,
    len: usize,
    start: i64,
}

// One track's span, up to its fader, into `out` (the whole block's). Its
// audio clips sound only while the song plays: stopped, the playhead stands
// still, and a clip under it would repeat the same block.
fn render_track(t: &mut TrackState, sl: &mut [f32; SCRATCH], sr: &mut [f32; SCRATCH], out: (&mut [f32], &mut [f32]), post: &[(Vec<f32>, Vec<f32>)], span: Stretch, rate: f64, playing: bool) {
    let Stretch { at: span_at, len: n, start } = span;
    let (out_l, out_r) = (&mut out.0[span_at..span_at + n], &mut out.1[span_at..span_at + n]);
    out_l.fill(0.0);
    out_r.fill(0.0);
    let mut from = 0;
    // The ones before were played with the span they are in.
    let mut ev = t.block_events.partition_point(|e| e.offset < span_at);
    while from < n {
        let len = SCRATCH.min(n - from);
        let first = ev;
        while ev < t.block_events.len() && t.block_events[ev].offset < span_at + from + len {
            ev += 1;
        }
        // Renders start at sample 0, so this is where the block is in a
        // kept signal.
        let at = (start + from as i64).max(0) as usize;
        if let Dry::Frozen(all, i) = &t.dry {
            all[*i].read(at, &mut out_l[from..from + len], &mut out_r[from..from + len]);
            if let Some((cl, cr)) = &mut t.wet {
                copy_into(&out_l[from..from + len], cl, at);
                copy_into(&out_r[from..from + len], cr, at);
            }
            from += len;
            continue;
        }
        let Some(instrument) = t.instrument.as_mut() else { return };
        if let Dry::Replay(all, i) = &t.dry {
            all[*i].read(at, &mut sl[..len], &mut sr[..len]);
        } else {
            instrument.locate(start + from as i64);
            // The instrument counts from the start of what it renders, the
            // list from the block's.
            let events = &mut t.block_events[first..ev];
            events.iter_mut().for_each(|e| e.offset -= span_at + from);
            instrument.render(events, &mut sl[..len], &mut sr[..len]);
            events.iter_mut().for_each(|e| e.offset += span_at + from);
            if playing {
                for clip in &mut t.audio {
                    clip.add_into(start + from as i64, &mut sl[..len], &mut sr[..len]);
                }
            }
            if let Dry::Capture((cl, cr)) = &mut t.dry {
                copy_into(&sl[..len], cl, at);
                copy_into(&sr[..len], cr, at);
            }
        }
        run_effects(&mut t.effects, &mut t.sides, post, &mut sl[..len], &mut sr[..len], span_at + from, start + from as i64);
        // The fader, before the delay that lines the track up with the
        // others, as tracktion's chain has it: automation moves it in time.
        // Read as late as the effects make the track.
        let strip_time = BlockTime { start: start - t.latency as i64, len: n, rate };
        t.strip.apply(&mut sl[..len], &mut sr[..len], strip_time, from);
        if let Some((cl, cr)) = &mut t.wet {
            copy_into(&sl[..len], cl, at);
            copy_into(&sr[..len], cr, at);
        }
        out_l[from..from + len].copy_from_slice(&sl[..len]);
        out_r[from..from + len].copy_from_slice(&sr[..len]);
        from += len;
    }
}

// `x` into `dst` at `at`, as much as fits.
fn copy_into(x: &[f32], dst: &mut [f32], at: usize) {
    let n = dst.len().saturating_sub(at).min(x.len());
    dst[at..at + n].copy_from_slice(&x[..n]);
}

// A chain over `l`/`r`, which are samples `from..` of the block: each
// effect with a sidechain hears its source's `post` over the same samples.
// A source with nothing there (the track itself, while it renders) is not
// heard; one the song does not have is heard as silence. `at`: where the samples are in the song (`Effect::locate`).
fn run_effects(effects: &mut [Box<dyn Effect>], sides: &mut [Option<Side>], post: &[(Vec<f32>, Vec<f32>)], l: &mut [f32], r: &mut [f32], from: usize, at: i64) {
    let len = l.len();
    for (e, side) in effects.iter_mut().zip(sides.iter_mut()) {
        e.locate(at);
        match side {
            Some(s @ Side { source: None, .. }) => e.process_sidechain(l, r, &s.buf.0[..len], &s.buf.1[..len]),
            Some(s) if s.source.is_some_and(|source| !post[source].0.is_empty()) => {
                let source = s.source.unwrap_or_default();
                let (src_l, src_r) = (&post[source].0[from..from + len], &post[source].1[from..from + len]);
                if s.buf.0.is_empty() {
                    e.process_sidechain(l, r, src_l, src_r);
                } else {
                    let (bl, br) = (&mut s.buf.0[..len], &mut s.buf.1[..len]);
                    bl.copy_from_slice(src_l);
                    br.copy_from_slice(src_r);
                    s.delay.process(bl, br);
                    e.process_sidechain(l, r, bl, br);
                }
            }
            _ => e.process(l, r),
        }
    }
}

impl Arrangement {
    /// Renders one span of the block into its part of `left`/`right` (and of
    /// the stems): the instruments and the mix, what tracktion's graph nodes
    /// do per block. Never allocates.
    fn render_span(&mut self, left: &mut [f32], right: &mut [f32], stems_l: &mut [f32], stems_r: &mut [f32], span: Stretch, playing: bool) {
        let mut scratch_l = [0.0f32; SCRATCH];
        let mut scratch_r = [0.0f32; SCRATCH];
        for &i in &self.order {
            // Out of the list while this track writes it (taking an empty
            // Vec's place neither allocates nor frees).
            let mut post = std::mem::take(&mut self.post[i]);
            render_track(&mut self.tracks[i], &mut scratch_l, &mut scratch_r, (&mut post.0, &mut post.1), &self.post, span, self.sample_rate, playing);
            self.post[i] = post;
        }
        self.mix(left, right, stems_l, stems_r, span);
    }

    /// The rendered tracks into the busses and the master, each summing
    /// point adding its inputs in tracktion's order. A track's stem (when
    /// there is room for it) is what it adds, after its delay.
    fn mix(&mut self, left: &mut [f32], right: &mut [f32], stems_l: &mut [f32], stems_r: &mut [f32], span: Stretch) {
        let block = left.len();
        let Stretch { at, len: n, start } = span;
        let here = at..at + n;
        let (left, right) = (&mut left[here.clone()], &mut right[here.clone()]);
        let Arrangement { tracks, busses, master_inputs, post, temp, master_effects, master_sides, master, sample_rate, .. } = self;
        let (tl, tr) = (&mut temp.0[..n], &mut temp.1[..n]);
        // A track's way out: its signal after its delay, into `tl`/`tr`.
        // False when it is not heard.
        let mut track_out = |i: usize, t: &mut TrackState, tl: &mut [f32], tr: &mut [f32]| {
            tl.copy_from_slice(&post[i].0[here.clone()]);
            tr.copy_from_slice(&post[i].1[here.clone()]);
            t.delay.process(tl, tr);
            if stems_l.len().min(stems_r.len()) >= (i + 1) * block {
                let (sl, sr) = (&mut stems_l[i * block + at..][..n], &mut stems_r[i * block + at..][..n]);
                if t.audible {
                    sl.copy_from_slice(tl);
                    sr.copy_from_slice(tr);
                } else {
                    sl.fill(0.0);
                    sr.fill(0.0);
                }
            }
            t.audible
        };
        for b in busses.iter_mut() {
            let BusState { members, sends, input, .. } = b;
            let (il, ir) = (&mut input.0[here.clone()], &mut input.1[here.clone()]);
            il.fill(0.0);
            ir.fill(0.0);
            for &i in members.iter() {
                if track_out(i, &mut tracks[i], tl, tr) {
                    add_into(tl, tr, il, ir);
                }
            }
            for &(i, s) in sends.iter() {
                // tracktion's GainNode: nothing at 0, a copy at 1.
                let send = &mut tracks[i].sends[s];
                if send.gain == 0.0 {
                    continue;
                }
                tl.copy_from_slice(&post[i].0[here.clone()]);
                tr.copy_from_slice(&post[i].1[here.clone()]);
                if send.gain != 1.0 {
                    for x in tl.iter_mut().chain(tr.iter_mut()) {
                        *x *= send.gain;
                    }
                }
                send.delay.process(tl, tr);
                add_into(tl, tr, il, ir);
            }
            let time = BlockTime { start: start - b.latency as i64, len: n, rate: *sample_rate };
            let mut from = 0;
            while from < n {
                let len = SCRATCH.min(n - from);
                run_effects(&mut b.effects, &mut b.sides, post, &mut il[from..from + len], &mut ir[from..from + len], at + from, start + from as i64);
                b.strip.apply(&mut il[from..from + len], &mut ir[from..from + len], time, from);
                from += len;
            }
            b.delay.process(il, ir);
        }
        for input in master_inputs.iter() {
            match *input {
                MixInput::Track(i) => {
                    if track_out(i, &mut tracks[i], tl, tr) {
                        add_into(tl, tr, left, right);
                    }
                }
                MixInput::Bus(b) => {
                    let b = &busses[b];
                    if b.audible {
                        add_into(&b.input.0[here.clone()], &b.input.1[here.clone()], left, right);
                    }
                }
            }
        }
        run_effects(master_effects, master_sides, post, left, right, at, start);
        if *master != 1.0 {
            for s in left.iter_mut().chain(right.iter_mut()) {
                *s *= *master;
            }
        }
    }
}

//==============================================================================
/// Every track once, each after the tracks its sidechains hear; None when
/// they hear each other in a loop. Otherwise in the order of `graph` (which
/// may name a track more than once: it is placed where it first comes), a
/// source going just before the first track that hears it: tracktion's
/// graph runs its nodes so (each input before the node that takes it), and
/// the order is audible -- 4OSC's voices draw their start phases from one
/// generator.
fn render_order(tracks: &[TrackState], graph: &[usize]) -> Option<Vec<usize>> {
    // 0 not yet placed, 1 being placed (its sources first), 2 placed.
    fn place(i: usize, tracks: &[TrackState], state: &mut [u8], order: &mut Vec<usize>) -> bool {
        match state[i] {
            2 => return true,
            1 => return false,
            _ => {}
        }
        state[i] = 1;
        for s in tracks[i].sides.iter().flatten().filter_map(|s| s.source) {
            if s != i && !place(s, tracks, state, order) {
                return false;
            }
        }
        state[i] = 2;
        order.push(i);
        true
    }
    let mut order = Vec::with_capacity(tracks.len());
    let mut state = vec![0u8; tracks.len()];
    for &i in graph {
        if !place(i, tracks, &mut state, &mut order) {
            return None;
        }
    }
    Some(order)
}

//==============================================================================
/// The UI side of playback for a song that is edited while it plays: each
/// `load` is prepared against the version playing, so unchanged tracks keep
/// their instruments and what they are sounding. carve-daw's EditSync does
/// this job for tracktion.
pub struct Session {
    controller: Controller,
    layout: Option<Layout>,
    sample_rate: f64,
    max_block: usize,
    /// What makes the songs' hosted instruments and effects: the engine's
    /// own host's table, if it was given one.
    host: Option<CarveInstrumentHost>,
}

impl Session {
    pub fn new(controller: Controller, sample_rate: f64, max_block: usize) -> Session {
        Session { controller, layout: None, sample_rate, max_block, host: None }
    }

    /// `new`, for an engine whose songs' hosted instruments `host` makes.
    pub fn with_host(controller: Controller, sample_rate: f64, max_block: usize, host: Option<CarveInstrumentHost>) -> Session {
        Session { host, ..Session::new(controller, sample_rate, max_block) }
    }

    /// Prepares `song` (off the audio thread: this may take a while) and
    /// sends it to the player. Nothing changes if it fails.
    pub fn load(&mut self, song: &Song) -> Result<Reuse, String> {
        self.load_seen(song, |_| ())
    }

    /// `load`, showing the arrangement to `see` before it is sent (the trace
    /// replay learns which instruments it made).
    fn load_seen(&mut self, song: &Song, see: impl FnOnce(&Arrangement)) -> Result<Reuse, String> {
        let (arrangement, layout, reuse) = Arrangement::prepare_against(song, self.sample_rate, self.max_block, self.layout.as_ref(), self.host.as_ref())?;
        see(&arrangement);
        self.controller.replace(arrangement)?;
        self.layout = Some(layout);
        Ok(reuse)
    }

    /// `load`, returning how long preparing and handing over took, in ms.
    pub fn load_timed(&mut self, song: &Song) -> Result<(f64, f64), String> {
        let started = std::time::Instant::now();
        let (arrangement, layout, _) = Arrangement::prepare_against(song, self.sample_rate, self.max_block, self.layout.as_ref(), self.host.as_ref())?;
        let prepared = started.elapsed().as_secs_f64() * 1000.0;
        self.controller.replace(arrangement)?;
        self.layout = Some(layout);
        Ok((prepared, started.elapsed().as_secs_f64() * 1000.0 - prepared))
    }

    pub fn controller(&mut self) -> &mut Controller {
        &mut self.controller
    }

    /// The next load takes over nothing: every instrument and effect is made
    /// anew, and the ones playing now (with whatever they still sound, a key
    /// whose release never came included) go with the old song. For another
    /// document: its tracks may have the same ids (the same file opened
    /// again, or a copy of it) without being the same tracks. And for the
    /// same song loaded again while it plays: whatever was stuck sounding is
    /// gone, and playing goes on (the app's Reset Sound).
    pub fn start_over(&mut self) {
        self.layout = None;
    }

    /// `Controller::live` into the loaded song's track with this id. False
    /// when it has none (nothing loaded, or a track left out).
    pub fn live(&mut self, track_id: &str, note: u8, velocity: Option<f32>) -> Result<bool, String> {
        let Some(track) = self.layout.as_ref().and_then(|l| l.tracks.iter().position(|t| t.id == track_id)) else { return Ok(false) };
        self.controller.live(track, note, velocity)?;
        Ok(true)
    }

    pub fn sample_rate(&self) -> f64 {
        self.sample_rate
    }

    /// The peaks (left, right) of the loaded song's track with this id, of
    /// a bus ("group:" or "return:", then its id), or of "master", since
    /// the last look (`Peaks`). None when it has none.
    pub fn take_peaks(&self, id: &str) -> Option<(f32, f32)> {
        let l = self.layout.as_ref()?;
        let i = if id == "master" {
            l.tracks.len() + l.busses.len()
        } else if let Some(t) = l.tracks.iter().position(|t| t.id == id) {
            t
        } else {
            l.tracks.len() + l.busses.iter().position(|b| b.id == id)?
        };
        l.peaks.take(i)
    }

    /// The loaded song's output latency, in samples (0 before a load).
    pub fn latency(&self) -> usize {
        self.layout.as_ref().map_or(0, |l| l.latency())
    }
}

#[cfg(test)]
mod trace_tests;

#[cfg(test)]
mod halt_tests {
    //! A stop and a seek tell every instrument after their releases that the
    //! song's own sounds end (`Event::Halt`); a loop's wrap does not.

    use super::*;

    fn tone() -> Box<Arrangement> {
        let song = Song::from_json(
            r#"{ "bpm": 120, "tail": 0, "tracks": [ { "instrument": { "type": "testTone" },
                 "clips": [ { "start": 0, "length": 8, "notes": [ { "beat": 0, "length": 8, "note": 69 } ] } ] } ] }"#,
        )
        .unwrap();
        Box::new(Arrangement::prepare(&song, 44100.0, 512).unwrap())
    }

    // The events the track was sent in one block.
    fn block(p: &mut Player) -> Vec<Event> {
        let (mut l, mut r) = ([0.0f32; 512], [0.0f32; 512]);
        p.process(&mut l, &mut r);
        p.arrangement.as_ref().unwrap().tracks[0].block_events.iter().map(|e| e.event).collect()
    }

    #[test]
    fn a_stop_and_a_seek_halt_after_their_releases_and_a_loop_does_not() {
        let (mut c, mut p) = new(512);
        c.replace(*tone()).unwrap();
        c.play().unwrap();
        assert!(matches!(block(&mut p)[..], [Event::NoteOn { note: 69, .. }]));
        c.stop().unwrap();
        assert_eq!(block(&mut p), [Event::NoteOff { note: 69 }, Event::Halt]);
        assert_eq!(block(&mut p), []);

        c.play().unwrap();
        block(&mut p);
        c.seek(44100).unwrap();
        assert!(matches!(block(&mut p)[..], [Event::NoteOff { note: 69 }, Event::Halt, Event::NoteOn { note: 69, .. }]));

        // A loop of a block and a half: its wraps release, nothing more.
        c.set_loop(Some((0, 768))).unwrap();
        c.seek(0).unwrap();
        block(&mut p);
        for _ in 0..4 {
            assert!(!block(&mut p).contains(&Event::Halt));
        }
    }
}

#[cfg(test)]
mod count_in_tests {
    //! A count-in is a stopped player until its last sample, and a playing
    //! one from the next.

    use super::*;

    const BLOCK: usize = 256;

    fn counted(samples: usize) -> (Session, Player) {
        let song = Song::from_json(r#"{ "bpm": 120, "tail": 0, "tracks": [ { "instrument": { "type": "testTone" } } ] }"#).unwrap();
        let (controller, player) = new(BLOCK);
        let mut session = Session::new(controller, 44100.0, BLOCK);
        session.load(&song).unwrap();
        session.controller().seek(1000).unwrap();
        session.controller().play_after(samples).unwrap();
        (session, player)
    }

    fn block(player: &mut Player) {
        player.process(&mut [0.0; BLOCK], &mut [0.0; BLOCK]);
    }

    #[test]
    fn the_song_starts_to_the_sample() {
        for samples in [600, 768, 769, 1023, 1024, 5000] {
            let (_session, mut player) = counted(samples);
            for blocks in 1..30 {
                block(&mut player);
                let gone = blocks * BLOCK;
                assert_eq!(player.position, 1000 + gone.saturating_sub(samples) as u64, "{samples}, {gone} gone");
                assert_eq!(player.counting(), samples.saturating_sub(gone));
                assert_eq!(player.heard().is_some(), gone >= samples);
            }
        }
    }

    #[test]
    fn a_stop_takes_it_back_and_a_play_ends_it() {
        let (mut session, mut player) = counted(5000);
        block(&mut player);
        session.controller().stop().unwrap();
        for _ in 0..40 {
            block(&mut player);
        }
        assert_eq!((player.position, player.counting(), player.heard()), (1000, 0, None));

        session.controller().play_after(5000).unwrap();
        block(&mut player);
        session.controller().play().unwrap();
        for _ in 0..40 {
            block(&mut player);
        }
        assert_eq!(player.position, 1000 + 40 * BLOCK as u64);
    }
}

#[cfg(test)]
mod release_tests {
    //! Every note-on the song sends gets a release of its own, however few the
    //! song's MIDI has: carve-daw leaves out the release of a note another on
    //! its key overlaps, and an instrument that ends one voice per release
    //! (Slate) would hold the other for good.

    use super::*;
    use crate::song::{Clip, MidiList};

    const KEY: u8 = 60;

    // Notes on one key as (on, off) in beats, sent as carve-daw sends them
    // (CoreSong.cpp, playbackSequenceOf): one overlapped has no release.
    fn song(notes: &[(f64, f64)]) -> Song {
        let mut song = Song::from_json(r#"{ "bpm": 120, "tail": 0, "tracks": [ { "instrument": { "type": "testTone" } } ] }"#).unwrap();
        let mut notes = notes.to_vec();
        notes.sort_by(|a, b| a.0.total_cmp(&b.0));
        let mut midi = MidiList::default();
        for (i, &(on, off)) in notes.iter().enumerate() {
            midi.push(on, &[0x90, KEY, 100]);
            if !notes[i + 1..].iter().any(|n| n.0 < off) {
                midi.push(off, &[0x80, KEY, 0]);
            }
        }
        song.tracks[0].clips = vec![Clip { start: 0.0, length: 64.0, r#loop: None, notes: Vec::new(), midi }];
        song
    }

    // What an instrument that ends one voice per release still holds.
    struct Ear {
        session: Session,
        player: Player,
        held: i32,
    }

    impl Ear {
        fn new(notes: &[(f64, f64)]) -> Ear {
            let (controller, player) = new(512);
            let mut ear = Ear { session: Session::new(controller, 44100.0, 512), player, held: 0 };
            ear.load(notes);
            ear.session.controller().play().unwrap();
            ear
        }

        fn load(&mut self, notes: &[(f64, f64)]) {
            self.session.load(&song(notes)).unwrap();
        }

        fn block(&mut self) {
            let (mut l, mut r) = ([0.0f32; 512], [0.0f32; 512]);
            self.player.process(&mut l, &mut r);
            for e in &self.player.arrangement.as_ref().unwrap().tracks[0].block_events {
                match e.event {
                    Event::NoteOn { .. } => self.held += 1,
                    Event::NoteOff { .. } => self.held = (self.held - 1).max(0),
                    Event::Raw(r) => match r.note() {
                        Some((true, _)) => self.held += 1,
                        Some((false, _)) => self.held = (self.held - 1).max(0),
                        None => {}
                    },
                    _ => {}
                }
            }
        }

        fn play_to(&mut self, beat: f64) {
            while (self.player.position as f64) < beat * 22050.0 {
                self.block();
            }
        }
    }

    #[test]
    fn notes_struck_over_each_other_all_end() {
        for notes in [&[(1.0, 2.0), (1.0, 2.0)][..], &[(0.0, 2.0), (1.0, 3.0)], &[(0.0, 4.0), (1.0, 2.0), (1.0, 3.0)]] {
            let mut ear = Ear::new(notes);
            ear.play_to(1.5);
            assert_eq!(ear.held, notes.len() as i32, "{notes:?}");
            ear.play_to(5.0);
            assert_eq!(ear.held, 0, "{notes:?} played through");

            for what in ["stop", "seek", "loop"] {
                let mut ear = Ear::new(notes);
                ear.play_to(1.5);
                match what {
                    "stop" => ear.session.controller().stop().unwrap(),
                    "seek" => ear.session.controller().seek(22050 * 10).unwrap(),
                    _ => ear.session.controller().set_loop(Some((22050 * 10, 22050 * 11))).unwrap(),
                }
                ear.block();
                if what == "loop" {
                    ear.play_to(5.0);
                }
                assert_eq!(ear.held, 0, "{notes:?} after a {what}");
            }
        }
    }

    #[test]
    fn a_copy_dragged_off_a_note_under_the_playhead_ends() {
        let mut ear = Ear::new(&[(1.0, 2.0)]);
        ear.play_to(0.5);
        ear.load(&[(1.0, 2.0), (1.0, 2.0)]);
        ear.play_to(1.5);
        assert_eq!(ear.held, 2);
        // The note left behind carries on, and its end is the end of both.
        ear.load(&[(1.0, 2.0), (4.0, 5.0)]);
        ear.play_to(1.9);
        assert_eq!(ear.held, 2);
        ear.play_to(3.0);
        assert_eq!(ear.held, 0);
    }

    // Whatever is added, moved, stretched and taken away as it plays, looped
    // or not: past every note, and after a stop, nothing is held.
    #[test]
    fn random_edits_as_it_plays_leave_nothing_held() {
        let mut seed = 0x9e37_79b9_7f4a_7c15u64;
        let mut below = |n: u64| {
            seed ^= seed >> 12;
            seed ^= seed << 25;
            seed ^= seed >> 27;
            seed.wrapping_mul(0x2545_f491_4f6c_dd1d) % n
        };
        for round in 0..300 {
            let mut notes = vec![(1.0, 2.0)];
            let mut ear = Ear::new(&notes);
            if round % 3 == 0 {
                ear.session.controller().set_loop(Some((11025, 22050 * 3))).unwrap();
            }
            for _ in 0..12 {
                for _ in 0..below(20) {
                    ear.block();
                }
                let i = below(notes.len().max(1) as u64) as usize;
                match below(5) {
                    0 if !notes.is_empty() => notes.push(notes[i]),
                    1 if !notes.is_empty() => {
                        let by = below(9) as f64 * 0.25 - notes[i].0.min(1.0);
                        notes[i] = (notes[i].0 + by, notes[i].1 + by);
                    }
                    2 if !notes.is_empty() => notes[i].1 = notes[i].0 + 0.25 * (1 + below(8)) as f64,
                    3 if !notes.is_empty() => {
                        notes.remove(i);
                    }
                    _ => {
                        let on = below(12) as f64 * 0.25;
                        notes.push((on, on + 1.0));
                    }
                }
                ear.load(&notes);
            }
            if round % 2 == 0 {
                ear.session.controller().set_loop(None).unwrap();
                ear.play_to(40.0);
            } else {
                ear.session.controller().stop().unwrap();
                ear.block();
            }
            assert_eq!(ear.held, 0, "round {round}, last {notes:?}");
        }
    }
}

#[cfg(test)]
mod reuse_tests {
    //! A track of the next version takes the playing version's schedule and
    //! fader curves only when it would schedule and sample the very same:
    //! after random edits, what every track of each new layout plays is what
    //! scheduling and sampling it afresh gives.

    use super::*;
    use crate::automation::AutoPoint;
    use crate::song::{Clip, MidiList, Note, TempoChange};

    struct Rng(u64);

    impl Rng {
        fn next(&mut self) -> u64 {
            // xorshift64*
            self.0 ^= self.0 >> 12;
            self.0 ^= self.0 << 25;
            self.0 ^= self.0 >> 27;
            self.0.wrapping_mul(0x2545_f491_4f6c_dd1d)
        }
        fn below(&mut self, n: u64) -> u64 {
            self.next() % n
        }
        fn coin(&mut self) -> bool {
            self.below(2) == 0
        }
    }

    fn clip(r: &mut Rng) -> Clip {
        let mut midi = MidiList::default();
        for _ in 0..r.below(6) {
            let beat = r.below(32) as f64 * 0.25;
            let key = 36 + r.below(48) as u8;
            match r.below(4) {
                0 => midi.push(beat, &[0xb0, 1 + r.below(8) as u8, r.below(128) as u8]),
                1 => midi.push(beat, &[0xe0, r.below(128) as u8, r.below(128) as u8]),
                2 => midi.push(beat, &[0x90, key, 1 + r.below(127) as u8]),
                _ => midi.push(beat, &[0x80, key, 0]),
            }
        }
        Clip {
            start: r.below(32) as f64 * 0.5,
            length: 1.0 + r.below(8) as f64,
            r#loop: r.coin().then(|| 0.5 + r.below(4) as f64 * 0.5),
            notes: (0..r.below(6))
                .map(|_| Note { beat: r.below(32) as f64 * 0.25, length: 0.25 * (1 + r.below(8)) as f64, note: 36 + r.below(48) as u8, velocity: 1 + r.below(127) as u8 })
                .collect(),
            midi,
        }
    }

    fn points(r: &mut Rng) -> Vec<AutoPoint> {
        let mut beat = 0.0;
        (0..r.below(4))
            .map(|_| {
                beat += r.below(8) as f64;
                AutoPoint { beat, value: r.below(100) as f32 / 100.0, curve: if r.coin() { 0.0 } else { 0.3 } }
            })
            .collect()
    }

    fn track(r: &mut Rng, id: usize) -> Track {
        Track {
            id: Some(format!("t{id}")),
            name: String::new(),
            instrument: serde_json::json!({ "type": "testTone" }),
            volume_db: 0.0,
            pan: 0.0,
            mute: false,
            clips: (0..r.below(4)).map(|_| clip(r)).collect(),
            effects: Vec::new(),
            volume_automation: points(r),
            pan_automation: points(r),
            audio_clips: Vec::new(),
            group: None,
            sends: Vec::new(),
        }
    }

    // A change that may or may not leave a track's schedule as it was:
    // most touch one track; a few the tempo, which every track reads.
    fn edit(r: &mut Rng, song: &mut Song, rate: &mut f64, next_id: &mut usize) {
        let n = song.tracks.len();
        let t = r.below(n.max(1) as u64) as usize;
        let tiny = |x: f64| f64::from_bits(x.to_bits() + 1);
        match r.below(12) {
            0 if n > 0 => {
                if let Some(c) = song.tracks[t].clips.first_mut()
                    && let Some(note) = c.notes.first_mut()
                {
                    note.beat = tiny(note.beat);
                }
            }
            1 if n > 0 => {
                if let Some(note) = song.tracks[t].clips.last_mut().and_then(|c| c.notes.last_mut()) {
                    note.velocity = 1 + (note.velocity % 126);
                }
            }
            2 if n > 0 => song.tracks[t].clips.push(clip(r)),
            3 if n > 0 => {
                song.tracks[t].clips.pop();
            }
            4 if n > 0 => {
                if let Some(c) = song.tracks[t].clips.first_mut() {
                    let mut midi = MidiList::default();
                    for (beat, data) in c.midi.iter() {
                        let mut data = data.to_vec();
                        if let Some(last) = data.last_mut() {
                            *last = (*last + 1) & 127;
                        }
                        midi.push(beat, &data);
                    }
                    c.midi = midi;
                }
            }
            5 if n > 0 => {
                if let Some(p) = song.tracks[t].volume_automation.first_mut() {
                    p.value = f32::from_bits(p.value.to_bits() ^ 1);
                } else {
                    song.tracks[t].volume_automation = points(r);
                }
            }
            6 if n > 0 => song.tracks[t].pan_automation = points(r),
            7 => song.bpm = 60.0 + r.below(120) as f64,
            8 => {
                song.tempo_changes = if r.coin() { vec![TempoChange { beat: 4.0 + r.below(8) as f64, bpm: 90.0 + r.below(60) as f64 }] } else { Vec::new() };
            }
            9 => *rate = if *rate > 46000.0 { 44100.0 } else { 48000.0 },
            10 => {
                *next_id += 1;
                let new = track(r, *next_id);
                song.tracks.insert(r.below(n as u64 + 1) as usize, new);
            }
            11 if n > 1 => {
                song.tracks.remove(t);
            }
            // The muted ones are not in the layout; nothing else to change.
            _ if n > 0 => song.tracks[t].mute = !song.tracks[t].mute,
            _ => {}
        }
    }

    fn event(e: &Event) -> String {
        match e {
            Event::Raw(raw) => format!("raw {:?}", raw.bytes()),
            other => format!("{other:?}"),
        }
    }

    fn view(s: &Scheduled) -> String {
        let events: Vec<_> = s.events.iter().map(|(at, e)| (*at, event(e))).collect();
        let spans: Vec<_> = s.spans.iter().map(|(on, off, key, e)| (*on, *off, *key, event(e))).collect();
        let controls: Vec<_> = s.controls.iter().map(|l| (l.order, l.events.iter().map(|(at, m)| (*at, m.bytes().to_vec())).collect::<Vec<_>>())).collect();
        format!("{events:?}\n{spans:?}\n{controls:?}\n{} {}", s.longest, s.last)
    }

    fn sampled(a: &Option<Automation>) -> Option<Vec<(u64, u32)>> {
        a.as_ref().map(|a| a.steps().iter().map(|(t, v)| (t.to_bits(), v.to_bits())).collect())
    }

    #[test]
    fn a_track_takes_the_playing_schedule_only_when_it_is_the_same() {
        let mut reused = 0;
        for seed in 1..=400u64 {
            let mut r = Rng(seed.wrapping_mul(0x9e37_79b9_7f4a_7c15) | 1);
            let mut next_id = 0;
            let mut song = Song {
                bpm: 120.0,
                sample_rate: 44100.0,
                tail: 0.0,
                master_volume_db: 0.0,
                pan_law: crate::mixer::PanLaw::EqualPower,
                tempo_changes: Vec::new(),
                tracks: (0..1 + r.below(4) as usize)
                    .map(|i| {
                        next_id = i;
                        track(&mut r, i)
                    })
                    .collect(),
                master_effects: Vec::new(),
                groups: Vec::new(),
                returns: Vec::new(),
            };
            let mut rate = 44100.0;
            let (_, mut layout, _) = Arrangement::prepare_against(&song, rate, 512, None, None).unwrap();
            for _ in 0..24 {
                edit(&mut r, &mut song, &mut rate, &mut next_id);
                let (_, next, _) = Arrangement::prepare_against(&song, rate, 512, Some(&layout), None).unwrap();
                let tempo = TempoMap::new(&song, rate);
                for k in &next.tracks {
                    let t = song.tracks.iter().find(|t| t.id() == k.id).unwrap();
                    if layout.tracks.iter().any(|old| Arc::ptr_eq(&old.sched, &k.sched)) {
                        reused += 1;
                    }
                    assert_eq!(view(&k.sched), view(&schedule(t, &tempo)), "seed {seed}: track {}'s schedule", k.id);
                    let fresh = StripCurves::new(t, &tempo);
                    assert_eq!(sampled(&k.curves.volume), sampled(&fresh.volume), "seed {seed}: track {}'s fader", k.id);
                    assert_eq!(sampled(&k.curves.pan), sampled(&fresh.pan), "seed {seed}: track {}'s pan", k.id);
                }
                layout = next;
            }
        }
        // And the reuse happened, or this checked nothing.
        assert!(reused > 1000, "only {reused} schedules reused");
    }
}
