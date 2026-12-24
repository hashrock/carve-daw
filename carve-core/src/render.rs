//! Offline render: song in, stereo samples out. The same `Player` the audio
//! device drives, fed fixed 512-sample blocks instead of the device's, so an
//! export is what playback sounds like.
//!
//! Deterministic by construction: fixed block size, single thread, no clock.
//! The same song gives the same samples on every run, so a render is usable
//! as a regression check (as `carve-render` is in carve-daw).

use crate::instruments::hosted::CarveInstrumentHost;
use crate::kept::KeptSignal;
use crate::player::{self, Arrangement, Controller, Player};
use crate::song::Song;

/// Same as carve-render's, so block boundaries land in the same places.
pub const BLOCK_SIZE: usize = 512;

pub struct Rendered {
    pub sample_rate: f64,
    pub left: Vec<f32>,
    pub right: Vec<f32>,
}

pub fn render(song: &Song) -> Result<Rendered, String> {
    render_hosted(song, None)
}

/// `render`, with `host` making the song's hosted instruments and effects.
pub fn render_hosted(song: &Song, host: Option<&CarveInstrumentHost>) -> Result<Rendered, String> {
    let arrangement = Arrangement::prepare_hosted(song, song.sample_rate, BLOCK_SIZE, host)?;
    let latency = arrangement.latency();
    let total = usize::try_from(arrangement.export_length()).map_err(|_| "song too long".to_string())? + latency;

    let (mut controller, mut player) = player::new(BLOCK_SIZE);
    controller.replace(arrangement)?;
    controller.play()?;

    let mut left = vec![0.0f32; total];
    let mut right = vec![0.0f32; total];
    for (l, r) in left.chunks_mut(BLOCK_SIZE).zip(right.chunks_mut(BLOCK_SIZE)) {
        // The audio path proper: everything an audio callback would do.
        assert_no_alloc::assert_no_alloc(|| player.process(l, r));
    }
    // Rendered `latency` longer and that much dropped from the start, so the
    // file starts with the song, as tracktion's renders do.
    left.drain(..latency);
    right.drain(..latency);

    Ok(Rendered { sample_rate: song.sample_rate, left, right })
}

/// One track's contribution to a render: after its volume and pan, before
/// the master volume.
pub struct Stem {
    /// The track's index in `song.tracks` (muted tracks have no stem).
    pub track: usize,
    pub left: Vec<f32>,
    pub right: Vec<f32>,
}

/// `render`, keeping every track's stem as well. The mix is the same bits
/// as `render`'s.
pub fn render_stems(song: &Song) -> Result<(Rendered, Vec<Stem>), String> {
    render_stems_hosted(song, None)
}

/// `render_stems`, with `host` making the song's hosted instruments and effects.
pub fn render_stems_hosted(song: &Song, host: Option<&CarveInstrumentHost>) -> Result<(Rendered, Vec<Stem>), String> {
    let arrangement = Arrangement::prepare_hosted(song, song.sample_rate, BLOCK_SIZE, host)?;
    render_prepared_stems(song, arrangement).map(|(mix, stems, _)| (mix, stems))
}

/// What played a render, handed back so its instruments are dropped where
/// the caller chooses: a host's instruments are made and destroyed on its
/// UI thread, while the render itself may run on another.
pub type Played = (Controller, Player);

/// `render_stems` with the arrangement already prepared (by
/// `Arrangement::prepare` at `song.sample_rate` and `BLOCK_SIZE`), so a host
/// can prepare on one thread and render on another.
pub fn render_prepared_stems(song: &Song, arrangement: Arrangement) -> Result<(Rendered, Vec<Stem>, Played), String> {
    render_prepared_stems_with(song, arrangement, Keep::default()).map(|(mix, stems, played, _)| (mix, stems, played))
}

/// What `render_prepared_stems_with` keeps of each track as it renders.
#[derive(Debug, Clone, Copy, Default)]
pub struct Keep {
    /// Its dry signal (`Arrangement::capture_dry`).
    pub dry: bool,
    /// Its signal after its fader (`Arrangement::capture_wet`).
    pub wet: bool,
}

/// The signals kept, in the arrangement's track order: stem `i`'s are
/// `dry[i]` and `wet[i]`, lined up with it sample for sample. Empty when not
/// asked for.
#[derive(Default)]
pub struct Kept {
    pub dry: Vec<KeptSignal>,
    pub wet: Vec<KeptSignal>,
}

/// `render_prepared_stems`, keeping what `keep` asks for of every track.
pub fn render_prepared_stems_with(song: &Song, arrangement: Arrangement, keep: Keep) -> Result<(Rendered, Vec<Stem>, Played, Kept), String> {
    let (rendered, played) = render_prepared_stems_until(song, arrangement, keep, || false)?;
    let (mix, stems, kept) = rendered.ok_or("cancelled")?;
    Ok((mix, stems, played, kept))
}

/// `render_prepared_stems_with`, stopping when `cancelled` says so (asked
/// between blocks): then there is no render, but what was playing is still
/// handed back, as its instruments are the host's UI thread's to drop.
#[allow(clippy::type_complexity)]
pub fn render_prepared_stems_until(
    song: &Song,
    mut arrangement: Arrangement,
    keep: Keep,
    cancelled: impl Fn() -> bool,
) -> Result<(Option<(Rendered, Vec<Stem>, Kept)>, Played), String> {
    let latency = arrangement.latency();
    let track_latency = latency - arrangement.master_latency();
    let total = usize::try_from(arrangement.export_length()).map_err(|_| "song too long".to_string())? + latency;

    let (mut controller, mut player) = player::new(BLOCK_SIZE);
    if keep.dry {
        arrangement.capture_dry(total);
    }
    if keep.wet {
        arrangement.capture_wet(total);
    }
    controller.replace(arrangement)?;
    controller.play()?;

    // The arrangement has the tracks that are not muted, in order.
    let tracks: Vec<usize> = (0..song.tracks.len()).filter(|&i| !song.tracks[i].mute).collect();
    let mut stems: Vec<Stem> =
        tracks.iter().map(|&track| Stem { track, left: vec![0.0; total], right: vec![0.0; total] }).collect();
    let mut block_l = vec![0.0f32; BLOCK_SIZE * tracks.len()];
    let mut block_r = vec![0.0f32; BLOCK_SIZE * tracks.len()];

    let mut left = vec![0.0f32; total];
    let mut right = vec![0.0f32; total];
    let mut at = 0;
    for (l, r) in left.chunks_mut(BLOCK_SIZE).zip(right.chunks_mut(BLOCK_SIZE)) {
        if cancelled() {
            return Ok((None, (controller, player)));
        }
        let n = l.len();
        let (bl, br) = (&mut block_l[..n * tracks.len()], &mut block_r[..n * tracks.len()]);
        assert_no_alloc::assert_no_alloc(|| player.process_with_stems(l, r, bl, br));
        for (i, stem) in stems.iter_mut().enumerate() {
            stem.left[at..at + n].copy_from_slice(&bl[i * n..(i + 1) * n]);
            stem.right[at..at + n].copy_from_slice(&br[i * n..(i + 1) * n]);
        }
        at += n;
    }
    // As `render`. A stem is before the master's effects, so it lags by the
    // tracks' share of the latency only.
    left.drain(..latency);
    right.drain(..latency);
    for stem in &mut stems {
        stem.left.drain(..track_latency);
        stem.right.drain(..track_latency);
        stem.left.resize(left.len(), 0.0);
        stem.right.resize(left.len(), 0.0);
    }

    let kept = Kept { dry: if keep.dry { player.take_dry() } else { Vec::new() }, wet: if keep.wet { player.take_wet() } else { Vec::new() } };
    Ok((Some((Rendered { sample_rate: song.sample_rate, left, right }, stems, kept)), (controller, player)))
}
