//! The WORLD vocoder as the UTAU singer uses it: a recording taken apart into
//! its pitch, its spectral envelope and its aperiodicity, and a note put
//! together again from the three. The maths is world-rs, a Rust port of
//! WORLD; what is here is the shape the app wants it in: flat rows, the
//! envelope and the aperiodicity as floats.

use world_rs::cheaptrick::{CheapTrickOption, cheaptrick, get_fft_size_for_cheaptrick, initialize_cheaptrick_option};
use world_rs::d4c::{d4c, initialize_d4c_option};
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

pub fn analyse(x: &[f64], fs: f64, reading: Reading) -> Result<Analysis, String> {
    let HarvestResult { f0, temporal_positions } = harvested(x, fs, reading)?;

    let mut option = CheapTrickOption { f0_floor: reading.f0_floor, ..initialize_cheaptrick_option(fs) };
    option.fft_size = get_fft_size_for_cheaptrick(fs, &option);

    let spectrum = cheaptrick(x, fs, &temporal_positions, &f0, &option).map_err(|e| format!("envelope: {e}"))?;
    let spectrum = flat(spectrum);
    let aperiodicity = d4c(x, fs, &temporal_positions, &f0, option.fft_size, &initialize_d4c_option())
        .map_err(|e| format!("aperiodicity: {e}"))?;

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
