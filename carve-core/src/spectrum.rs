//! How a mix's energy spreads over the spectrum, track by track: the table
//! Tonal Balance and Low End Balance are drawn from.
//!
//! Every stem (and the master) is cut into a fixed set of bands, as power,
//! for the whole song and for every bar. From the same table:
//! - the master's curve (Tonal Balance): dB per octave, so pink noise is flat;
//! - which tracks make up a band (`share`): the low end's owners, or the
//!   track behind a harsh 2-4 kHz;
//! - how wide a band is (`side_db`): a wide low end collapses in mono and
//!   on a club system;
//! - the low bands' levels over time, finely (`low_db`): a kick's hits
//!   against a bass's sustain, a sidechain's dips, where the sub piles up.
//!
//! Shares add the tracks' powers, ignoring how they cancel or add up in the
//! sum: a measure of who is there, not of the master.

use serde::Serialize;

use crate::instruments::wavetable::fft::RealFft;
use crate::player::TempoMap;
use crate::render::{Rendered, Stem};
use crate::song::{Song, Track};

/// The bands' edges in Hz. The first three are `analysis::BANDS` (sub, low,
/// low-mid), so the low-end views and the overlaps agree; above them,
/// octaves.
pub const EDGES: [f64; 11] = [20.0, 60.0, 120.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0, 20000.0];

/// 8192 samples: 5.4 Hz a bin at 44.1 kHz, so 20-60 Hz has 7 bins.
const ORDER: u32 = 13;
const SIZE: usize = 1 << ORDER;
/// Half a Hann window: the windows add up to a constant, so every sample
/// counts the same in a mean.
const HOP: usize = SIZE / 2;

/// The low bands' curves: a point every 25 ms, each the RMS of the 50 ms
/// around it (a 20 Hz cycle is 50 ms; shorter windows would ripple).
pub const CURVE_HOP_SECS: f64 = 0.025;

#[derive(Debug, Serialize)]
pub struct Spectrum {
    pub edges_hz: Vec<f64>,
    /// Bars of `analysis::BEATS_PER_BAR` beats; `bars_db` has one row each.
    pub bars: usize,
    /// Where each bar starts, in seconds, and where the song ends: for a
    /// time axis's grid, and from a time back to a beat.
    pub bar_secs: Vec<f64>,
    /// The time between two points of `Line::low_db`.
    pub curve_hop_secs: f64,
    pub master: Line,
    pub tracks: Vec<Line>,
}

#[derive(Debug, Serialize)]
pub struct Line {
    /// As `TrackLevels::id`; "master" for the master.
    pub id: String,
    pub name: String,
    /// The song's mean power in each band, in dB per octave.
    pub db: Vec<f64>,
    /// The side's power against the mid's in each band, in dB: -200 for
    /// mono, 0 for a side as loud as the mid (one side only, or wide).
    pub side_db: Vec<f64>,
    /// Tracks only: the track's part of all tracks' power in each band, 0..1.
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub share: Vec<f64>,
    /// `db` bar by bar, to 0.01 dB.
    pub bars_db: Vec<Vec<f64>>,
    /// In each of `analysis::BANDS` (sub, low, low-mid), the level (mono, dB)
    /// every `curve_hop_secs`, to 0.1 dB.
    pub low_db: Vec<Vec<f32>>,
}

pub fn measure(song: &Song, mix: &Rendered, stems: &[Stem]) -> Spectrum {
    measure_with_windows(song, mix, stems, 0, &[]).0
}

/// What `measure_with_windows` measured of one stem: all it needs to build
/// the stem's line again without the signal, when the stem has not changed.
#[derive(Clone)]
pub(crate) struct LineMeasure {
    powers: Powers,
    curve: Vec<Vec<f32>>,
    /// The window levels ([band][block]).
    pub(crate) windows: Vec<Vec<f64>>,
}

/// `measure`, and with it each stem's low bands at `window` samples a block
/// ([stem][band][block], analysis's overlap levels) from the same filtering;
/// none for a window of 0.
/// Stem `i` is not measured but taken from `reuse[i]` when that is there.
/// Each stem's measurements, for a later call's `reuse`.
pub(crate) fn measure_with_windows(song: &Song, mix: &Rendered, stems: &[Stem], window: usize, reuse: &[Option<&LineMeasure>]) -> (Spectrum, Vec<LineMeasure>) {
    let rate = mix.sample_rate;
    let tempo = TempoMap::new(song, rate);
    let frames = mix.left.len() / HOP + 1;
    // The bar each frame (centred on frame * HOP) falls in.
    let bar_of: Vec<usize> = (0..frames)
        .map(|f| (tempo.sample_to_beat((f * HOP) as u64) / crate::analysis::BEATS_PER_BAR).floor().max(0.0) as usize)
        .collect();
    let bars = bar_of.last().map_or(0, |b| b + 1);

    // Independent per line: one thread each, for the lines not reused.
    let lines: Vec<LineMeasure> = std::thread::scope(|scope| {
        let jobs: Vec<_> = std::iter::once((&mix.left, &mix.right, 0, None))
            .chain(stems.iter().enumerate().map(|(i, s)| (&s.left, &s.right, window, reuse.get(i).copied().flatten())))
            .map(|(l, r, window, kept)| match kept {
                Some(kept) => Err(kept.clone()),
                None => {
                    let bar_of = &bar_of;
                    Ok(scope.spawn(move || {
                        let (curve, windows) = low_curves(l, r, rate, window);
                        LineMeasure { powers: band_powers(l, r, rate, bar_of, bars), curve, windows }
                    }))
                }
            })
            .collect();
        // A thread's handle, or (Err) the measurements reused.
        jobs.into_iter()
            .map(|j| match j {
                Ok(thread) => thread.join().expect("spectrum thread"),
                Err(kept) => kept,
            })
            .collect()
    });
    let powers: Vec<&Powers> = lines.iter().map(|l| &l.powers).collect();
    let curves: Vec<&Vec<Vec<f32>>> = lines.iter().map(|l| &l.curve).collect();

    let octaves: Vec<f64> = EDGES.windows(2).map(|e| (e[1] / e[0]).log2()).collect();
    let per_octave = |p: f64, band: usize| power_db(p / octaves[band]);
    let bands = EDGES.len() - 1;
    let total: Vec<f64> = (0..bands).map(|b| powers[1..].iter().map(|p| p.mid[b] + p.side[b]).sum()).collect();

    let line = |p: &Powers, curve: &Vec<Vec<f32>>, id: String, name: String, share: bool| Line {
        id,
        name,
        db: (0..bands).map(|b| per_octave(p.mid[b] + p.side[b], b)).collect(),
        side_db: (0..bands).map(|b| if p.mid[b] > 1e-20 { power_db(p.side[b] / p.mid[b]) } else { -200.0 }).collect(),
        share: if share { (0..bands).map(|b| if total[b] > 1e-20 { (p.mid[b] + p.side[b]) / total[b] } else { 0.0 }).collect() } else { Vec::new() },
        bars_db: p.bars.iter().map(|row| row.iter().enumerate().map(|(b, x)| (per_octave(*x, b) * 100.0).round() / 100.0).collect()).collect(),
        low_db: curve.clone(),
    };
    let bar_secs = (0..bars)
        .map(|b| tempo.beat_to_sample(b as f64 * crate::analysis::BEATS_PER_BAR) as f64 / rate)
        .chain(std::iter::once(mix.left.len() as f64 / rate))
        .collect();

    let spectrum = Spectrum {
        edges_hz: EDGES.to_vec(),
        bars,
        bar_secs,
        curve_hop_secs: CURVE_HOP_SECS,
        master: line(powers[0], curves[0], "master".into(), "Master".into(), false),
        tracks: stems
            .iter()
            .zip(powers[1..].iter().zip(&curves[1..]))
            .map(|(s, (p, c))| {
                let t: &Track = &song.tracks[s.track];
                line(p, c, t.id.clone().unwrap_or_else(|| t.name.clone()), t.name.clone(), true)
            })
            .collect(),
    };
    (spectrum, lines.into_iter().skip(1).collect())
}

/// One stereo signal's mean power per band: mid and side for the song, mid
/// + side per bar.
#[derive(Clone)]
struct Powers {
    mid: Vec<f64>,
    side: Vec<f64>,
    bars: Vec<Vec<f64>>,
}

fn band_powers(left: &[f32], right: &[f32], rate: f64, bar_of: &[usize], bars: usize) -> Powers {
    let bands = EDGES.len() - 1;
    let fft = RealFft::new(ORDER);
    let window: Vec<f32> = (0..SIZE).map(|n| (0.5 - 0.5 * (std::f64::consts::TAU * n as f64 / SIZE as f64).cos()) as f32).collect();
    // Parseval, one-sided: a band's bins' |X|^2, doubled, over SIZE * sum w^2
    // is the windowed signal's mean power in the band.
    let scale = 2.0 / (SIZE as f64 * window.iter().map(|w| f64::from(w * w)).sum::<f64>());
    let band_of: Vec<Option<usize>> = (0..=SIZE / 2)
        .map(|k| {
            let hz = k as f64 * rate / SIZE as f64;
            (0..bands).find(|&b| hz >= EDGES[b] && hz < EDGES[b + 1])
        })
        .collect();

    let mut out = Powers { mid: vec![0.0; bands], side: vec![0.0; bands], bars: vec![vec![0.0; bands]; bars] };
    let mut frames_in_bar = vec![0usize; bars];
    let (mut l, mut r) = (vec![0.0f32; 2 * SIZE], vec![0.0f32; 2 * SIZE]);
    let mut frame_mid = vec![0.0; bands];
    let mut frame_side = vec![0.0; bands];
    for (f, &bar) in bar_of.iter().enumerate() {
        // Frame f is centred on sample f * HOP; zeros outside the song.
        let start = (f * HOP) as isize - (SIZE / 2) as isize;
        for n in 0..SIZE {
            let i = start + n as isize;
            let (x, y) = if i >= 0 && (i as usize) < left.len() { (left[i as usize], right[i as usize]) } else { (0.0, 0.0) };
            l[n] = x * window[n];
            r[n] = y * window[n];
        }
        l[SIZE..].fill(0.0);
        r[SIZE..].fill(0.0);
        fft.forward_real(&mut l);
        fft.forward_real(&mut r);

        frame_mid.fill(0.0);
        frame_side.fill(0.0);
        for (k, band) in band_of.iter().enumerate() {
            let Some(b) = *band else { continue };
            let (lr, li, rr, ri) = (f64::from(l[2 * k]), f64::from(l[2 * k + 1]), f64::from(r[2 * k]), f64::from(r[2 * k + 1]));
            let (mr, mi, sr, si) = (0.5 * (lr + rr), 0.5 * (li + ri), 0.5 * (lr - rr), 0.5 * (li - ri));
            frame_mid[b] += mr * mr + mi * mi;
            frame_side[b] += sr * sr + si * si;
        }
        for b in 0..bands {
            let (m, s) = (frame_mid[b] * scale, frame_side[b] * scale);
            out.mid[b] += m;
            out.side[b] += s;
            out.bars[bar][b] += m + s;
        }
        frames_in_bar[bar] += 1;
    }
    let frames = bar_of.len().max(1) as f64;
    for b in 0..bands {
        out.mid[b] /= frames;
        out.side[b] /= frames;
    }
    for (row, n) in out.bars.iter_mut().zip(frames_in_bar) {
        for x in row.iter_mut() {
            *x /= n.max(1) as f64;
        }
    }
    out
}

/// A line's low curves ([band][point]) and its window levels ([band][block]).
type LowLevels = (Vec<Vec<f32>>, Vec<Vec<f64>>);

/// The low bands' levels every CURVE_HOP_SECS, over twice that; and, for a
/// `window` other than 0, their levels every `window` samples as well.
fn low_curves(left: &[f32], right: &[f32], rate: f64, window: usize) -> LowLevels {
    let hop = ((CURVE_HOP_SECS * rate).round() as usize).max(1);
    let hops: &[usize] = if window > 0 { &[hop, window] } else { &[hop] };
    let mut curves = Vec::new();
    let mut windows = Vec::new();
    for band in crate::analysis::BANDS.iter() {
        let mut both = crate::analysis::band_rms_db_hops(left, right, rate, band, hops);
        if window > 0 {
            windows.push(both.pop().expect("the window's levels"));
        }
        let blocks = both.pop().expect("the curve's levels");
        let power = |db: f64| 10f64.powf(db / 10.0);
        curves.push(
            (0..blocks.len())
                .map(|i| {
                    let p = if i == 0 { power(blocks[0]) } else { 0.5 * (power(blocks[i - 1]) + power(blocks[i])) };
                    ((power_db(p) * 10.0).round() / 10.0) as f32
                })
                .collect(),
        );
    }
    (curves, windows)
}

fn power_db(p: f64) -> f64 {
    if p > 1e-20 { 10.0 * p.log10() } else { -200.0 }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sine(hz: f64, amp: f32, secs: f64) -> Vec<f32> {
        (0..(secs * 44100.0) as usize).map(|n| amp * (std::f64::consts::TAU * hz * n as f64 / 44100.0).sin() as f32).collect()
    }

    fn powers(l: &[f32], r: &[f32]) -> Powers {
        let frames = l.len() / HOP + 1;
        band_powers(l, r, 44100.0, &vec![0; frames], 1)
    }

    #[test]
    fn a_sine_lands_in_its_band_at_its_power() {
        // 0.5 amplitude: power 0.125, -9.03 dB, all of it in 500-1000 Hz.
        let x = sine(700.0, 0.5, 4.0);
        let p = powers(&x, &x);
        let band = 4;
        // The zero-padded ends take a little off the song's mean.
        let frames = (x.len() / HOP + 1) as f64;
        let expected = 0.125 * x.len() as f64 / (frames * HOP as f64);
        assert!((power_db(p.mid[band]) - power_db(expected)).abs() < 0.05, "{} dB", power_db(p.mid[band]));
        // The sine starts and stops on a step, a click in every band.
        for (b, m) in p.mid.iter().enumerate() {
            if b != band {
                assert!(power_db(*m) < power_db(p.mid[band]) - 40.0, "band {b}: {} dB", power_db(*m));
            }
        }
        assert_eq!(power_db(p.side[band]), -200.0, "the same in both channels has no side");
    }

    #[test]
    fn one_channel_only_has_a_side_as_loud_as_its_mid() {
        let x = sine(80.0, 0.5, 2.0);
        let silent = vec![0.0; x.len()];
        let p = powers(&x, &silent);
        assert!((power_db(p.side[1] / p.mid[1])).abs() < 1e-6);
    }
}
