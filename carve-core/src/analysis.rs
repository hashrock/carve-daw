//! What a mix needs looking at, from a render's stems: where each track (and
//! the master) clips, and where tracks fight over the same low band.
//!
//! The master's meters only hear the sum, so they can say that it clips but
//! not who made it, and they cannot hear two tracks masking each other at
//! all. With every track's own signal (render::render_stems) both are a
//! matter of measuring. Offline and deterministic: a render is ~36x
//! realtime, so the whole song can be re-measured after each edit.

use serde::Serialize;

use crate::player::TempoMap;
use crate::render::{Rendered, Stem};
use crate::song::{Song, Track};

/// Beats in a bar, for the positions in the report. Songs have no time
/// signature yet.
pub const BEATS_PER_BAR: f64 = 4.0;

/// The low bands two tracks are compared in: where kick, bass, 808s and the
/// bottom of pads pile up, and where masking costs a mix its weight.
pub const BANDS: [Band; 3] = [
    Band { name: "sub", low: 20.0, high: 60.0 },
    Band { name: "low", low: 60.0, high: 120.0 },
    Band { name: "low-mid", low: 120.0, high: 250.0 },
];

#[derive(Debug, Clone, Copy, Serialize)]
pub struct Band {
    pub name: &'static str,
    pub low: f64,
    pub high: f64,
}

/// How the low-band overlap is judged. Two tracks overlap in a band over a
/// window when both are loud there (above `floor_db`) and neither buries the
/// other (within `within_db`): then neither is clearly the one the band is
/// for, and together they are mud.
#[derive(Debug, Clone, Copy)]
pub struct Settings {
    pub window_secs: f64,
    pub floor_db: f64,
    pub within_db: f64,
    /// Overlaps shorter than this are not reported.
    pub min_secs: f64,
    /// Gaps up to this long inside an overlap are bridged: a bass note's
    /// decay dipping under the floor before the next note.
    pub gap_secs: f64,
}

impl Default for Settings {
    fn default() -> Self {
        Settings { window_secs: 0.05, floor_db: -48.0, within_db: 6.0, min_secs: 0.15, gap_secs: 0.1 }
    }
}

#[derive(Debug, Serialize)]
pub struct Report {
    pub sample_rate: f64,
    pub master: Levels,
    pub tracks: Vec<TrackLevels>,
    pub overlaps: Vec<Overlap>,
    /// Power by band, track and bar: Tonal Balance and Low End Balance.
    pub spectrum: crate::spectrum::Spectrum,
    /// How long the render and the measuring took, when the caller timed them.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub timing: Option<Timing>,
}

#[derive(Debug, Serialize)]
pub struct Timing {
    pub render_ms: f64,
    pub analyse_ms: f64,
}

#[derive(Debug, Clone, Serialize)]
pub struct Levels {
    pub peak_db: f64,
    pub clips: Vec<Clipping>,
}

#[derive(Debug, Serialize)]
pub struct TrackLevels {
    /// The track's id (its name when it has none): what a host knows it by.
    pub id: String,
    pub name: String,
    #[serde(flatten)]
    pub levels: Levels,
}

/// A run of samples at or over full scale, where they would clip once the
/// mix leaves the float world (a file, a converter, a fixed-point plugin).
#[derive(Debug, Clone, Serialize)]
pub struct Clipping {
    pub start_beat: f64,
    pub end_beat: f64,
    pub peak_db: f64,
    pub samples: usize,
    /// For a track: the notes that started at most a beat before the run,
    /// the likely cause. Empty for the master.
    pub notes: Vec<u8>,
}

#[derive(Debug, Serialize)]
pub struct Overlap {
    pub band: &'static str,
    pub tracks: [String; 2],
    /// The two tracks' ids, as `TrackLevels::id`.
    pub ids: [String; 2],
    pub start_beat: f64,
    pub end_beat: f64,
    /// The two tracks' mean level in the band over the overlap.
    pub levels_db: [f64; 2],
}

pub fn analyse(song: &Song, mix: &Rendered, stems: &[Stem], settings: &Settings) -> Report {
    analyse_reusing(song, mix, stems, settings, &[]).0
}

/// What `analyse_reusing` measured of one stem: enough to report on it
/// again without measuring, while its signal stays the same.
#[derive(Clone)]
pub struct StemMeasure {
    levels: Levels,
    line: crate::spectrum::LineMeasure,
    /// The stem's length and settings it was measured with: a stem that
    /// differs in these is measured again.
    len: usize,
    rate: f64,
    window: usize,
}

/// `analyse`, taking stem `i`'s measurements from `reuse[i]` when that is
/// there, instead of measuring the stem: for a stem the caller knows to be
/// the same signal as the one those were measured from (a track copied, not
/// re-rendered: `Arrangement::replay_changed`). The master is always
/// measured, and what compares the stems (shares, overlaps) worked out
/// again. Each stem's measurements, for a later call's `reuse`.
pub fn analyse_reusing(song: &Song, mix: &Rendered, stems: &[Stem], settings: &Settings, reuse: &[Option<&StemMeasure>]) -> (Report, Vec<StemMeasure>) {
    let tempo = TempoMap::new(song, mix.sample_rate);
    let rate = mix.sample_rate;
    let hop = ((settings.window_secs * rate).round() as usize).max(1);
    let reuse: Vec<Option<&StemMeasure>> = stems
        .iter()
        .enumerate()
        .map(|(i, s)| reuse.get(i).copied().flatten().filter(|m| m.len == s.left.len() && m.rate == rate && m.window == hop))
        .collect();

    // The master and the stems measured afresh, a thread each.
    let (master, fresh): (Levels, Vec<Option<Levels>>) = std::thread::scope(|scope| {
        let tempo = &tempo;
        let jobs: Vec<_> = stems
            .iter()
            .zip(&reuse)
            .map(|(s, kept)| kept.is_none().then(|| scope.spawn(move || levels(&s.left, &s.right, tempo, rate, Some(&song.tracks[s.track])))))
            .collect();
        let master = levels(&mix.left, &mix.right, tempo, rate, None);
        (master, jobs.into_iter().map(|j| j.map(|j| j.join().expect("levels thread"))).collect())
    });
    let stem_levels: Vec<Levels> = fresh.into_iter().zip(&reuse).map(|(f, kept)| f.unwrap_or_else(|| kept.expect("reused").levels.clone())).collect();

    // Each stem's level in each band, window by window: measured with the
    // spectrum's low curves, in the same pass over the same filters, a
    // thread a line.
    let lines: Vec<Option<&crate::spectrum::LineMeasure>> = reuse.iter().map(|m| m.map(|m| &m.line)).collect();
    let (spectrum, measured) = crate::spectrum::measure_with_windows(song, mix, stems, hop, &lines);
    let band_levels: Vec<&Vec<Vec<f64>>> = measured.iter().map(|m| &m.windows).collect();
    let tracks = stems
        .iter()
        .zip(&stem_levels)
        .map(|(s, l)| {
            let track = &song.tracks[s.track];
            TrackLevels { id: track_id(track), name: track.name.clone(), levels: l.clone() }
        })
        .collect();

    let gap = (settings.gap_secs * rate / hop as f64).round() as usize + 1;
    let mut overlaps = Vec::new();
    for (bi, band) in BANDS.iter().enumerate() {
        for i in 0..stems.len() {
            for j in i + 1..stems.len() {
                let (a, b) = (&band_levels[i][bi], &band_levels[j][bi]);
                let hit = |w: usize| {
                    a[w] > settings.floor_db && b[w] > settings.floor_db && (a[w] - b[w]).abs() <= settings.within_db
                };
                let mut w = 0;
                while w < a.len() {
                    if !hit(w) {
                        w += 1;
                        continue;
                    }
                    // A run of hits, bridging short gaps.
                    let start = w;
                    let mut end = w + 1;
                    loop {
                        while end < a.len() && hit(end) {
                            end += 1;
                        }
                        match (end..(end + gap).min(a.len())).find(|&k| hit(k)) {
                            Some(k) => end = k,
                            None => break,
                        }
                    }
                    w = end;
                    if ((end - start) * hop) as f64 / rate < settings.min_secs {
                        continue;
                    }
                    let mean = |v: &[f64]| power_db(v[start..end].iter().map(|d| 10f64.powf(d / 10.0)).sum::<f64>() / (end - start) as f64);
                    overlaps.push(Overlap {
                        band: band.name,
                        tracks: [song.tracks[stems[i].track].name.clone(), song.tracks[stems[j].track].name.clone()],
                        ids: [track_id(&song.tracks[stems[i].track]), track_id(&song.tracks[stems[j].track])],
                        start_beat: tempo.sample_to_beat((start * hop) as u64),
                        end_beat: tempo.sample_to_beat(((end * hop) as u64).min(mix.left.len() as u64)),
                        levels_db: [mean(a), mean(b)],
                    });
                }
            }
        }
    }
    overlaps.sort_by(|x, y| x.start_beat.total_cmp(&y.start_beat));

    let kept = stems
        .iter()
        .zip(stem_levels.into_iter().zip(measured))
        .map(|(s, (levels, line))| StemMeasure { levels, line, len: s.left.len(), rate, window: hop })
        .collect();
    (Report { sample_rate: rate, master, tracks, overlaps, spectrum, timing: None }, kept)
}

fn track_id(track: &Track) -> String {
    track.id.clone().unwrap_or_else(|| track.name.clone())
}

fn power_db(p: f64) -> f64 {
    if p > 1e-20 { 10.0 * p.log10() } else { -200.0 }
}

fn levels(left: &[f32], right: &[f32], tempo: &TempoMap, rate: f64, track: Option<&Track>) -> Levels {
    let peak = left.iter().chain(right).fold(0.0f32, |m, x| m.max(x.abs()));
    // Runs closer than 50 ms are one clipping: one hit's peaks.
    let join = (0.05 * rate) as usize;
    let mut clips: Vec<(usize, usize, f32, usize)> = Vec::new();
    for (i, (l, r)) in left.iter().zip(right).enumerate() {
        let x = l.abs().max(r.abs());
        if x < 1.0 {
            continue;
        }
        match clips.last_mut() {
            Some(c) if i - c.1 <= join => {
                c.1 = i;
                c.2 = c.2.max(x);
                c.3 += 1;
            }
            _ => clips.push((i, i, x, 1)),
        }
    }

    let notes = track.map(note_starts).unwrap_or_default();
    let clips = clips
        .into_iter()
        .map(|(s, e, p, n)| {
            let start_beat = tempo.sample_to_beat(s as u64);
            let mut on: Vec<u8> =
                notes.iter().filter(|(b, _)| *b <= start_beat + 1e-9 && *b > start_beat - 1.0).map(|(_, n)| *n).collect();
            on.sort_unstable();
            on.dedup();
            Clipping {
                start_beat,
                end_beat: tempo.sample_to_beat(e as u64 + 1),
                peak_db: 20.0 * f64::from(p).log10(),
                samples: n,
                notes: on,
            }
        })
        .collect();

    Levels { peak_db: if peak > 0.0 { 20.0 * f64::from(peak).log10() } else { -200.0 }, clips }
}

/// Every note's start in song beats, with its pitch.
fn note_starts(track: &Track) -> Vec<(f64, u8)> {
    // Notes, and note-ons a host passed as MIDI bytes.
    let mut starts: Vec<(f64, u8)> = track
        .clips
        .iter()
        .flat_map(|c| Song::clip_notes(c).into_iter().map(|n| (n.beat, n.note)).chain(Song::clip_midi_note_ons(c)))
        .collect();
    starts.sort_by(|a, b| a.0.total_cmp(&b.0));
    starts
}

/// The stem's mono level in a band, in dB per window of `hop` samples: the
/// band cut out by two band-pass biquads in series (24 dB an octave on
/// both sides), RMS per window.
/// A band's level (mid, dB) in blocks of each of `hops` samples, from one
/// pass of the filters: each hop's blocks summed as if measured alone.
pub(crate) fn band_rms_db_hops(left: &[f32], right: &[f32], rate: f64, band: &Band, hops: &[usize]) -> Vec<Vec<f64>> {
    let mut filters = [Biquad::band_pass(rate, band), Biquad::band_pass(rate, band)];
    let mut out: Vec<Vec<f64>> = hops.iter().map(|h| Vec::with_capacity(left.len() / h + 1)).collect();
    let mut sums = vec![0.0f64; hops.len()];
    let mut counts = vec![0usize; hops.len()];
    for (l, r) in left.iter().zip(right) {
        let mut x = 0.5 * (f64::from(*l) + f64::from(*r));
        for f in &mut filters {
            x = f.process(x);
        }
        let p = x * x;
        for k in 0..hops.len() {
            sums[k] += p;
            counts[k] += 1;
            if counts[k] == hops[k] {
                out[k].push(power_db(sums[k] / hops[k] as f64));
                sums[k] = 0.0;
                counts[k] = 0;
            }
        }
    }
    for k in 0..hops.len() {
        if counts[k] > 0 {
            out[k].push(power_db(sums[k] / counts[k] as f64));
        }
    }
    out
}

/// RBJ band-pass, 0 dB at the centre.
struct Biquad {
    b0: f64,
    b2: f64,
    a1: f64,
    a2: f64,
    z1: f64,
    z2: f64,
}

impl Biquad {
    fn band_pass(rate: f64, band: &Band) -> Biquad {
        let centre = (band.low * band.high).sqrt();
        let q = centre / (band.high - band.low);
        let w = std::f64::consts::TAU * centre / rate;
        let (sin, cos) = crate::libm::sin_cos_f64(w);
        let alpha = sin / (2.0 * q);
        let a0 = 1.0 + alpha;
        Biquad { b0: alpha / a0, b2: -alpha / a0, a1: -2.0 * cos / a0, a2: (1.0 - alpha) / a0, z1: 0.0, z2: 0.0 }
    }

    fn process(&mut self, x: f64) -> f64 {
        let y = self.b0 * x + self.z1;
        self.z1 = -self.a1 * y + self.z2;
        self.z2 = self.b2 * x - self.a2 * y;
        y
    }
}

/// "bar.beat", counting from 1.
pub fn position(beat: f64) -> String {
    let bar = (beat / BEATS_PER_BAR).floor();
    format!("{}.{:.2}", bar as i64 + 1, beat - bar * BEATS_PER_BAR + 1.0)
}
