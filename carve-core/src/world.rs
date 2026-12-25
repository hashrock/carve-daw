//! The WORLD vocoder as the UTAU singer uses it: a recording taken apart into
//! its pitch, its spectral envelope and its aperiodicity, and a note put
//! together again from the three. The maths is world-rs, a Rust port of
//! WORLD; what is here is the shape the app wants it in: flat rows, the
//! envelope and the aperiodicity as floats.

use world_rs::cheaptrick::{CheapTrickOption, cheaptrick, get_fft_size_for_cheaptrick, initialize_cheaptrick_option};
use world_rs::d4c::{D4COption, d4c, initialize_d4c_option};
use world_rs::harvest::{HarvestOption, HarvestResult, harvest};
use world_rs::synthesis::synthesis;

/// How a recording is read: the range its pitch is looked for in, and how far
/// apart the frames are.
#[derive(Clone, Copy, Debug)]
pub struct Reading {
    pub f0_floor: f64,
    pub f0_ceil: f64,
    pub frame_period_ms: f64,
}

/// A recording taken apart, frame by frame. The envelope and the aperiodicity
/// are `bins` to a frame, one block each; the pitch is 0 where unvoiced.
pub struct Analysis {
    pub fft_size: usize,
    pub f0: Vec<f64>,
    pub spectrum: Vec<f32>,
    pub aperiodicity: Vec<f32>,
}

impl Analysis {
    pub fn bins(&self) -> usize {
        self.fft_size / 2 + 1
    }
}

fn harvested(x: &[f64], fs: f64, reading: Reading) -> Result<HarvestResult, String> {
    let option = HarvestOption {
        f0_floor: reading.f0_floor,
        f0_ceil: reading.f0_ceil,
        frame_period: reading.frame_period_ms,
    };
    harvest(x, fs, &option).map_err(|e| format!("pitch: {e}"))
}

/// The pitch alone, frame by frame.
pub fn pitch(x: &[f64], fs: f64, reading: Reading) -> Result<Vec<f64>, String> {
    Ok(harvested(x, fs, reading)?.f0)
}

fn flat(rows: Vec<Vec<f64>>) -> Vec<f32> {
    let bins = rows.first().map_or(0, Vec::len);
    let mut out = Vec::with_capacity(rows.len() * bins);
    out.extend(rows.into_iter().flatten().map(|v| v as f32));
    out
}

/// WORLD calls a frame all noise, whatever its pitch, when less than 85% of
/// its power under 7.9 kHz is under 4 kHz. That is a fricative, whose pitch
/// was a guess; it is also a bright "i", which was then whispered (all of
/// Adachi Rei's). OpenUtau leaves the test out and trusts the pitch. Here such
/// a frame is a voice's if the sound under about 1 kHz comes again a period
/// later: a vowel's does (0.9 and up), a fricative's or a whisper's does not
/// (nearly all under 0.8).
fn voiced_after_all(x: &[f64], fs: f64, positions: &[f64], f0: &[f64], aperiodicity: &[Vec<f64>]) -> Vec<bool> {
    const ALIKE: f64 = 0.85;
    /// Noise is like itself for a frame or two by chance.
    const SHORTEST_RUN: usize = 4;

    // A voiced frame's starts at -60 dB, at 0 Hz.
    let doubted: Vec<bool> =
        f0.iter().zip(aperiodicity).map(|(hz, row)| *hz > 0.0 && row.first().is_some_and(|v| *v > 0.5)).collect();
    let mut voiced = vec![false; f0.len()];
    if !doubted.contains(&true) {
        return voiced;
    }

    let low = lowpassed(x, fs, 1000.0);
    for i in 0..f0.len() {
        voiced[i] = doubted[i] && likeness_a_period_on(&low, positions[i] * fs, fs / f0[i]) > ALIKE;
    }

    // Runs, counting the frames never in doubt: a vowel's edge is a voice's.
    let sung: Vec<bool> = (0..f0.len()).map(|i| voiced[i] || (f0[i] > 0.0 && !doubted[i])).collect();
    let mut from = 0;
    for run in sung.chunk_by(|a, b| a == b) {
        if run.len() < SHORTEST_RUN {
            voiced[from..from + run.len()].fill(false);
        }
        from += run.len();
    }
    voiced
}

/// One pole, twice each way, so nothing moves in time.
fn lowpassed(x: &[f64], fs: f64, hz: f64) -> Vec<f64> {
    let k = 1.0 - (-std::f64::consts::TAU * hz / fs).exp();
    let mut y = x.to_vec();
    let pole = |v: &mut f64, z: &mut f64| {
        *z += k * (*v - *z);
        *v = *z;
    };
    for _ in 0..2 {
        let mut z = 0.0;
        y.iter_mut().for_each(|v| pole(v, &mut z));
        let mut z = 0.0;
        y.iter_mut().rev().for_each(|v| pole(v, &mut z));
    }
    y
}

/// How like itself the sound about `centre` is a period later, 1 for the same
/// but for its level. The pitch may be a few percent off.
fn likeness_a_period_on(x: &[f64], centre: f64, period: f64) -> f64 {
    let length = (period * 1.5) as usize;
    ((period * 0.97) as usize..=(period * 1.03) as usize + 1)
        .map(|lag| {
            let from = (centre as usize).saturating_sub((length + lag) / 2);
            let here = x.get(from..).unwrap_or_default();
            let later = x.get(from + lag..).unwrap_or_default();
            let (mut both, mut a2, mut b2) = (0.0, 0.0, 0.0);
            for (a, b) in here.iter().zip(later).take(length) {
                both += a * b;
                a2 += a * a;
                b2 += b * b;
            }
            if a2 > 0.0 && b2 > 0.0 { both / (a2 * b2).sqrt() } else { 0.0 }
        })
        .fold(0.0, f64::max)
}

pub fn analyse(x: &[f64], fs: f64, reading: Reading) -> Result<Analysis, String> {
    let HarvestResult { f0, temporal_positions } = harvested(x, fs, reading)?;

    let mut option = CheapTrickOption { f0_floor: reading.f0_floor, ..initialize_cheaptrick_option(fs) };
    option.fft_size = get_fft_size_for_cheaptrick(fs, &option);

    let spectrum = cheaptrick(x, fs, &temporal_positions, &f0, &option).map_err(|e| format!("envelope: {e}"))?;
    let spectrum = flat(spectrum);

    let measured = |f0: &[f64], d4c_option: &D4COption| {
        d4c(x, fs, &temporal_positions, f0, option.fft_size, d4c_option).map_err(|e| format!("aperiodicity: {e}"))
    };
    let usual = initialize_d4c_option();
    let mut aperiodicity = measured(&f0, &usual)?;

    // The frames taken for a fricative that are a voice's after all: measured
    // again by themselves, so every other frame is what it was.
    let voiced = voiced_after_all(x, fs, &temporal_positions, &f0, &aperiodicity);
    if voiced.contains(&true) {
        let only: Vec<f64> = f0.iter().zip(&voiced).map(|(hz, voiced)| if *voiced { *hz } else { 0.0 }).collect();
        let again = measured(&only, &D4COption { threshold: 0.0, ..usual })?;
        for ((row, again), _) in aperiodicity.iter_mut().zip(again).zip(&voiced).filter(|(_, voiced)| **voiced) {
            *row = again;
        }
    }

    Ok(Analysis { fft_size: option.fft_size as usize, f0, spectrum, aperiodicity: flat(aperiodicity) })
}

/// A sound of `length` samples from `f0.len()` frames; `spectrum` (power) and
/// `aperiodicity` hold `fft_size / 2 + 1` bins to a frame.
pub fn synthesise(
    f0: &[f64],
    spectrum: &[f64],
    aperiodicity: &[f64],
    fft_size: usize,
    frame_period_ms: f64,
    fs: f64,
    length: usize,
) -> Result<Vec<f64>, String> {
    let bins = fft_size / 2 + 1;
    if f0.is_empty() || Some(spectrum.len()) != f0.len().checked_mul(bins) || aperiodicity.len() != spectrum.len() {
        return Err("synthesis: the frames do not match the pitch".into());
    }

    let rows = |flat: &[f64]| flat.chunks_exact(bins).map(<[f64]>::to_vec).collect::<Vec<_>>();
    synthesis(f0, f0.len(), &rows(spectrum), &rows(aperiodicity), fft_size, frame_period_ms, fs, length)
        .map_err(|e| format!("synthesis: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;

    const FS: f64 = 44100.0;
    const READING: Reading = Reading { f0_floor: 70.0, f0_ceil: 1100.0, frame_period_ms: 5.0 };

    /// A harmonic tone with a silence either side: voiced, with two edges.
    fn sung(hz: f64) -> Vec<f64> {
        (0..(0.5 * FS) as usize)
            .map(|n| {
                let t = n as f64 / FS;
                if !(0.1..0.4).contains(&t) {
                    return 0.0;
                }
                (1..=8).map(|h| (std::f64::consts::TAU * hz * f64::from(h) * t).sin() / f64::from(h)).sum::<f64>() * 0.2
            })
            .collect()
    }

    fn widened(row: &[f32]) -> Vec<f64> {
        row.iter().map(|v| f64::from(*v)).collect()
    }

    fn sing(analysis: &Analysis, hz: f64) -> Result<Vec<f64>, String> {
        let f0: Vec<f64> = analysis.f0.iter().map(|v| if *v > 0.0 { hz } else { 0.0 }).collect();
        let length = ((f0.len() - 1) as f64 * 0.005 * FS) as usize + 1;
        synthesise(&f0, &widened(&analysis.spectrum), &widened(&analysis.aperiodicity), analysis.fft_size, 5.0, FS, length)
    }

    fn level(y: &[f64]) -> f64 {
        (y.iter().map(|v| v * v).sum::<f64>() / y.len() as f64).sqrt()
    }

    /// An "i": strong at its pitch, and stronger above 4 kHz than below.
    fn bright(hz: f64) -> Vec<f64> {
        let level = |f: f64| (-(f / 500.0).powi(2)).exp() + 0.4 * (-((f - 5500.0) / 1200.0).powi(2)).exp();
        (0..(0.4 * FS) as usize)
            .map(|n| {
                (1..=36)
                    .map(|h| hz * f64::from(h))
                    .map(|f| level(f) * (std::f64::consts::TAU * f * n as f64 / FS).sin())
                    .sum::<f64>()
                    * 0.1
            })
            .collect()
    }

    fn noise(samples: usize) -> Vec<f64> {
        let mut state = 1u32;
        (0..samples)
            .map(|_| {
                state = state.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                (f64::from(state >> 16) / 32768.0 - 1.0) * 0.2
            })
            .collect()
    }

    /// The share of the voiced frames that are all noise at 1 kHz.
    fn share_of_noise(analysis: &Analysis) -> f64 {
        let at = analysis.fft_size / 44;
        let voiced = analysis.f0.iter().zip(analysis.aperiodicity.chunks(analysis.bins())).filter(|(hz, _)| **hz > 0.0);
        let (all, noise) = voiced.fold((0u32, 0u32), |(all, noise), (_, row)| (all + 1, noise + u32::from(row[at] > 0.99)));
        f64::from(noise) / f64::from(all.max(1))
    }

    /// WORLD calls a frame all noise when most of its sound is above 4 kHz,
    /// which is a fricative, and is also a bright "i": Adachi Rei's was
    /// whispered at any pitch.
    #[test]
    fn a_bright_vowel_is_voiced() {
        let analysis = analyse(&bright(260.0), FS, READING).unwrap();
        assert!(share_of_noise(&analysis) < 0.05, "{}", share_of_noise(&analysis));
    }

    /// A hiss stays one, whatever pitch it was given, and a frame that was
    /// never in doubt is left alone.
    #[test]
    fn a_fricative_is_still_noise() {
        let x = noise((0.4 * FS) as usize);
        // Nothing under 4 kHz but a little.
        let low = lowpassed(&x, FS, 4000.0);
        let hiss: Vec<f64> = x.iter().zip(&low).map(|(x, low)| x - 0.95 * low).collect();
        let positions: Vec<f64> = (0..80).map(|i| f64::from(i) * 0.005).collect();
        for hz in [120.0, 260.0, 500.0] {
            let voiced = voiced_after_all(&hiss, FS, &positions, &[hz; 80], &vec![vec![1.0]; 80]);
            assert!(!voiced.contains(&true), "{hz} Hz");
        }
        let sure = vec![vec![0.001]; 80];
        assert!(!voiced_after_all(&bright(260.0), FS, &positions, &[260.0; 80], &sure).contains(&true));
    }

    #[test]
    fn finds_the_pitch_and_sings_another() {
        let analysis = analyse(&sung(220.0), FS, READING).unwrap();
        assert_eq!(analysis.spectrum.len(), analysis.f0.len() * analysis.bins());
        assert_eq!(analysis.aperiodicity.len(), analysis.spectrum.len());
        let middle = analysis.f0[analysis.f0.len() / 2];
        assert!((middle - 220.0).abs() < 1.0, "{middle}");

        let y = sing(&analysis, 330.0).unwrap();
        let again = pitch(&y, FS, READING).unwrap();
        let middle = again[again.len() / 2];
        assert!((middle - 330.0).abs() < 2.0, "{middle}");
    }

    /// Down to C0: world-rs refuses a note whose periods outgrow the FFT (the
    /// C++ WORLD writes past its buffer there), and no note of a song may.
    #[test]
    fn a_very_low_note_is_still_sung() {
        let analysis = analyse(&sung(220.0), FS, READING).unwrap();
        let usual = level(&sing(&analysis, 110.0).unwrap());
        for note in 12..45 {
            let hz = 440.0 * 2f64.powf((f64::from(note) - 69.0) / 12.0);
            let y = sing(&analysis, hz).unwrap_or_else(|e| panic!("{hz} Hz: {e}"));
            assert!(y.iter().all(|v| v.is_finite()));
            let db = 20.0 * (level(&y) / usual).log10();
            assert!(db.abs() < 9.0, "{hz} Hz is {db} dB from 110 Hz");
        }
    }

    /// The C++ WORLD's answer (commit c794856), where a glide from 150 to
    /// 300 Hz stops for 280 samples. It holds the fix in our fork of world-rs:
    /// without it this frame is 242.606 Hz.
    #[test]
    fn the_pitch_is_the_cpp_worlds_across_a_gap() {
        let mut phase = 0.0;
        let x: Vec<f64> = (0..9600)
            .map(|n| {
                phase += (150.0 + 150.0 * f64::from(n) / 9600.0) / 16000.0;
                if (4800..5080).contains(&n) {
                    return 0.0;
                }
                (1..=6).map(|h| (std::f64::consts::TAU * phase * f64::from(h)).sin() / f64::from(h)).sum::<f64>() * 0.2
            })
            .collect();
        let hz = pitch(&x, 16000.0, READING).unwrap()[64];
        assert!((hz - 242.313_493_106).abs() < 1e-6, "{hz}");
    }

    #[test]
    fn what_cannot_be_read_is_an_error() {
        assert!(analyse(&[], FS, READING).is_err());
        assert!(analyse(&[f64::NAN; 4410], FS, READING).is_err());
        assert!(analyse(&[0.0; 4410], 0.0, READING).is_err());
        assert!(synthesise(&[220.0], &[1.0; 3], &[0.5; 3], 2048, 5.0, FS, 10).is_err());
        assert!(synthesise(&[], &[], &[], 2048, 5.0, FS, 10).is_err());
    }
}
