//! A UTAU singer's note: a stretch of a voicebank's recording taken apart with
//! the WORLD vocoder (world.rs) and sung at a note's pitch and length. The app
//! (src/voice/VoiceSynth.cpp) and the web page (web/src/utau.rs) read the
//! recording and hand its samples over; the notes made here are put together
//! by instruments/utau.rs. Not for the audio thread.

use super::pitch::{Line, hz_for_midi, midi_for_hz, snapped};
use crate::world::{self, Analysis, Reading};

const FRAME_MS: f64 = 5.0;
/// A sung note's range, a little wider than any voice: WORLD's defaults
/// (71..800 Hz) clip a high soprano's head voice.
const READING: Reading = Reading { f0_floor: 70.0, f0_ceil: 1100.0, frame_period_ms: FRAME_MS };

const NORMALIZE_TARGET_DB: f64 = -16.0;
const NORMALIZE_MAX_BOOST_DB: f64 = 18.0;
const NORMALIZE_MAX_CUT_DB: f64 = 12.0;

/// A stretch of a recording, taken apart.
pub struct Recording {
    analysis: Analysis,
    fs: f64,
    samples: usize,
}

impl Recording {
    pub fn new(x: &[f64], fs: f64) -> Result<Self, String> {
        if !(8000.0..=192_000.0).contains(&fs) {
            return Err(format!("cannot sing from a recording at {fs} Hz"));
        }
        if (x.len() as f64) < fs * 3.0 * FRAME_MS / 1000.0 {
            return Err("the recording's region is too short".into());
        }
        Ok(Recording { analysis: world::analyse(x, fs, READING)?, fs, samples: x.len() })
    }

    /// How many bytes it takes, for a cache to count.
    pub fn bytes(&self) -> usize {
        let a = &self.analysis;
        size_of::<Self>() + a.f0.len() * 8 + (a.spectrum.len() + a.aperiodicity.len()) * 4
    }

    pub fn frames(&self) -> usize {
        self.analysis.f0.len()
    }

    pub fn sample_rate(&self) -> f64 {
        self.fs
    }

    fn median_hz(&self) -> f64 {
        median(&self.analysis.f0)
    }
}

/// A recording's pitch, the middle of its voiced frames' (0 for none).
pub fn median_pitch(x: &[f64], fs: f64) -> f64 {
    world::pitch(x, fs, READING).map_or(0.0, |f0| median(&f0))
}

fn median(f0: &[f64]) -> f64 {
    let mut voiced: Vec<f64> = f0.iter().copied().filter(|hz| *hz > 0.0).collect();
    voiced.sort_by(f64::total_cmp);
    voiced.get(voiced.len() / 2).copied().unwrap_or(0.0)
}

/// One frame's row, read between frames.
fn row_at(rows: &[f32], bins: usize, last: usize, frame: f64, out: &mut Vec<f64>) {
    let i0 = (frame.floor() as usize).min(last);
    let i1 = (i0 + 1).min(last);
    let a = (frame - i0 as f64).clamp(0.0, 1.0);
    out.clear();
    out.extend((0..bins).map(|b| f64::from(rows[i0 * bins + b]) * (1.0 - a) + f64::from(rows[i1 * bins + b]) * a));
}

/// Gender: the row read at `ratio` times each bin's frequency.
fn warp(row: &mut [f64], source: &mut Vec<f64>, ratio: f64, above_the_top: f64) {
    source.clear();
    source.extend_from_slice(row);
    for (b, v) in row.iter_mut().enumerate() {
        let at = b as f64 * ratio;
        let i = at as usize;
        *v = if i + 1 >= source.len() {
            source[source.len() - 1] * above_the_top
        } else {
            source[i] + (source[i + 1] - source[i]) * (at - i as f64)
        };
    }
}

fn to_samples(ms: f64, fs: f64) -> usize {
    (ms * 0.001 * fs).round().max(0.0) as usize
}

/// The level of the loudest `window` samples of `y`.
fn loudest(y: &[f64], window: usize) -> f64 {
    let (mut sum, mut loudest) = (0.0f64, 0.0f64);
    for i in 0..y.len() {
        sum += y[i] * y[i];
        if i >= window {
            sum -= y[i - window] * y[i - window];
        }
        if i + 1 >= window {
            loudest = loudest.max(sum / window as f64);
        }
    }
    loudest.max(0.0).sqrt()
}

/// What a note asks of the recording it is sung from (VoiceSynth.h's
/// NoteRender). The recording starts where the note enters it: a preutterance
/// shorter than the entry's own enters it later by the difference, so the note
/// still begins at the same point of it.
#[derive(Clone, Debug)]
pub struct Request<'a> {
    /// How much longer the consonant -- the recording up to `consonant_ms` --
    /// is sung than it was recorded: 2 twice as long, 0.5 half.
    pub stretch: f64,
    pub consonant_ms: f64,
    /// The whole output, preutterance included.
    pub length_ms: f64,
    /// How far into the output the note's own sound starts...
    pub preutter_ms: f64,
    /// ...and where that is from the note's start: 0 for the note's sound,
    /// later for a part sung inside the note -- a CVVC bank's VC, which takes
    /// the vowel into the next note's consonant.
    pub anchor_ms: f64,
    /// Over the previous note's tail, and under the next note's head.
    pub fade_in_ms: f64,
    pub fade_out_ms: f64,
    pub gain: f64,
    pub line: Line,
    /// The pitch drawn by hand away from that, in cents, every PITCH_STEP_MS
    /// from the start of the output. Past its end, none.
    pub pitch_cents: &'a [f32],
    pub snap: f64,
    // The voice's colouring: 0, 50, 0 and 0 change nothing.
    pub gender: f64,
    pub breath: f64,
    pub brightness: f64,
    pub modulation: f64,
    /// How far the recording is brought to one level, 0..100: the level of its
    /// loudest 50 ms moved that far (in dB) to NORMALIZE_TARGET_DB. Banks
    /// record some sounds far quieter than others, and UTAU's resamplers even
    /// them out a note at a time (their P flag, 86 by default); so does this.
    pub normalize: f64,
}

pub const PITCH_STEP_MS: f64 = 5.0;

fn drawn_cents_at(cents: &[f32], out_ms: f64) -> f64 {
    let position = out_ms / PITCH_STEP_MS;
    let i = position as usize;
    match (cents.get(i), cents.get(i + 1)) {
        (Some(a), Some(b)) => {
            let t = position - i as f64;
            f64::from(*a) * (1.0 - t) + f64::from(*b) * t
        }
        (last, _) => last.copied().map_or(0.0, f64::from),
    }
}

/// How many samples a note is, at the recording's rate.
pub fn note_samples(length_ms: f64, fs: f64) -> usize {
    to_samples(length_ms, fs).max(1)
}

/// One sung note, the way UTAU's resampler makes it: the recording re-pitched
/// and re-timed with the WORLD vocoder, which moves the pitch and length
/// without moving the formants -- the voice keeps sounding like the singer an
/// octave away from where it was recorded.
pub fn sing(recording: &Recording, r: &Request) -> Result<Vec<f32>, String> {
    let (analysis, fs) = (&recording.analysis, recording.fs);
    let stretch = r.stretch.clamp(0.25, 4.0);
    let (consonant_ms, length_ms) = (r.consonant_ms, r.length_ms);
    let consonant_out_ms = consonant_ms * stretch;
    let source_ms = 1000.0 * recording.samples as f64 / fs;
    let vowel_source_ms = (source_ms - consonant_ms).max(FRAME_MS);

    // Output time to source time: the fixed part plays as recorded, and the
    // rest is stretched to fill the note when the note is longer than the
    // recording -- never squeezed, so a short note sings the start of the
    // vowel at its natural speed rather than a sped-up whole one.
    let source_time = |out_ms: f64| {
        if out_ms <= consonant_out_ms {
            return out_ms / stretch;
        }
        let vowel_out_ms = (length_ms - consonant_out_ms).max(FRAME_MS);
        let into = out_ms - consonant_out_ms;
        if vowel_out_ms <= vowel_source_ms {
            consonant_ms + into
        } else {
            consonant_ms + into * vowel_source_ms / vowel_out_ms
        }
    };

    let note_start_ms = r.preutter_ms - r.anchor_ms;

    let bins = analysis.bins();
    let last = analysis.f0.len().checked_sub(1).ok_or("nothing in the recording")?;
    let out_frames = ((length_ms / FRAME_MS).ceil() as usize + 1).max(2);

    // The voice's colouring, each a no-op at its default.
    //
    // Gender warps the frequency axis of the envelope: reading it from a
    // higher frequency than the one being written moves every formant down,
    // which is what a longer vocal tract does. +-100 is about a fifth.
    let formant_ratio = 2f64.powf(r.gender / 100.0 * 0.6);
    // Breath scales the aperiodicity -- the share of each band that is noise
    // rather than voice -- from a quarter to four times as recorded.
    let breath_factor = 2f64.powf((r.breath - 50.0) / 25.0);
    // Brightness tilts the envelope about 1 kHz, up to 6 dB an octave.
    let tilt_db = r.brightness / 100.0 * 6.0;
    // Modulation keeps that share of the recording's own pitch movement
    // around its median, on top of the note's pitch.
    let modulation = (r.modulation / 100.0).clamp(0.0, 1.0);
    let median_hz = if modulation > 0.0 { recording.median_hz() } else { 0.0 };
    let warps = (formant_ratio - 1.0).abs() > 1.0e-9;
    let breathes = (breath_factor - 1.0).abs() > 1.0e-9;

    let mut tilt = Vec::new();
    if tilt_db.abs() > 1.0e-9 {
        tilt.extend((0..bins).map(|b| {
            let hz = (b.max(1) as f64 * fs / analysis.fft_size as f64).max(100.0);
            // A power spectrum's.
            10f64.powf(tilt_db * (hz / 1000.0).log2() / 10.0)
        }));
    }

    let mut f0 = Vec::with_capacity(out_frames);
    let mut spectrum = Vec::with_capacity(out_frames * bins);
    let mut aperiodicity = Vec::with_capacity(out_frames * bins);
    let (mut sp, mut ap, mut scratch) = (Vec::new(), Vec::new(), Vec::new());

    for k in 0..out_frames {
        let out_ms = k as f64 * FRAME_MS;
        let frame = (source_time(out_ms) / FRAME_MS).clamp(0.0, last as f64);
        row_at(&analysis.spectrum, bins, last, frame, &mut sp);
        row_at(&analysis.aperiodicity, bins, last, frame, &mut ap);

        if warps {
            warp(&mut sp, &mut scratch, formant_ratio, 1.0e-3);
            warp(&mut ap, &mut scratch, formant_ratio, 1.0);
        }
        for (v, t) in sp.iter_mut().zip(&tilt) {
            *v *= t;
        }
        if breathes {
            for v in &mut ap {
                *v = (*v * breath_factor).clamp(0.001, 0.999999);
            }
        }

        // Voicing follows the recording: a consonant stays unvoiced, and only
        // what was sung with pitch is given the note's.
        let source_hz = analysis.f0[(frame.round() as usize).min(last)];
        let mut hz = if source_hz > 0.0 {
            hz_for_midi(r.line.at(out_ms - note_start_ms) + drawn_cents_at(r.pitch_cents, out_ms) / 100.0)
        } else {
            0.0
        };
        if hz > 0.0 && median_hz > 0.0 {
            hz *= (source_hz / median_hz).powf(modulation);
        }
        if hz > 0.0 && r.snap > 0.0 {
            hz = hz_for_midi(snapped(midi_for_hz(hz), r.snap));
        }

        f0.push(hz);
        spectrum.extend_from_slice(&sp);
        aperiodicity.extend_from_slice(&ap);
    }

    let out_samples = ((out_frames - 1) as f64 * FRAME_MS * 0.001 * fs).floor() as usize + 1;
    let y = world::synthesise(&f0, &spectrum, &aperiodicity, analysis.fft_size, FRAME_MS, fs, out_samples)?;

    // Its level evened out: a recording made a little quiet or loud is moved
    // most of the way to the rest. A step that is nearly all consonant
    // ("ng k") has little to bring up, and is brought up no further than a
    // limit, so it is not made a vowel's equal.
    //
    // How loud it is: the level of its loudest 50 ms, which is how loud it
    // sounds -- a peak is a click or a plosive as often as a vowel.
    //
    // The note's own sound, from its preutterance point on, is leveled by
    // itself; what comes before -- in a VCV recording ("o う") the vowel
    // before, often far louder than its own -- by the whole, as it was.
    // Leveled all by the whole, a quiet own vowel stayed quiet and the next
    // recording, its own vowel leveled, came in 15 dB up: a crescendo across
    // the join. Leveled all by its own, the vowel before was boosted as much,
    // a burst. The two gains meet over the 40 ms before the point, where the
    // recording turns to its own vowel. Too little after the point to measure
    // (a step that ends there): the whole of it throughout.
    let wanted = note_samples(length_ms, fs);
    let length = out_samples.min(wanted);
    let gain = r.gain;
    let (mut head_gain, mut own_gain) = (gain, gain);
    let (mut ramp_from, mut ramp_to) = (0, 0);
    let mut most = Vec::new();

    if r.normalize > 0.0 {
        let window = to_samples(50.0, fs).min(length).max(1);
        let gain_for = |level: f64| {
            if level <= 1.0e-6 {
                return 1.0;
            }
            let db = (NORMALIZE_TARGET_DB - (20.0 * level.log10()).max(-100.0)) * r.normalize / 100.0;
            10f64.powf(db.clamp(-NORMALIZE_MAX_CUT_DB, NORMALIZE_MAX_BOOST_DB) * 0.05)
        };
        let own_from = to_samples(r.preutter_ms, fs).min(length);
        head_gain *= gain_for(loudest(&y[..length], window));
        own_gain = if length - own_from >= window { gain * gain_for(loudest(&y[own_from..length], window)) } else { head_gain };
        ramp_to = own_from;
        ramp_from = own_from.saturating_sub(to_samples(40.0, fs));

        // Brought up to what comes after the point, what is still sounding
        // before it is not brought past the level: in a step into a stop
        // ("eu pcl") that is the vowel, and near silence after it, whose gain
        // made the vowel's last 30 ms a burst. Each sample by the 50 ms
        // around it, so from 25 ms past the point the gain is the own one.
        if own_gain > head_gain {
            let half = window / 2;
            let mut sum: f64 = y[ramp_from.saturating_sub(half)..(ramp_from + half).min(length)].iter().map(|v| v * v).sum();
            for i in ramp_from..(own_from + half).min(length) {
                most.push(head_gain.max(gain * gain_for((sum.max(0.0) / window as f64).sqrt())));
                sum += if i + half < length { y[i + half] * y[i + half] } else { 0.0 };
                sum -= if i >= half { y[i - half] * y[i - half] } else { 0.0 };
            }
        }
    }

    let mut out = vec![0.0f32; wanted];
    for i in 0..length {
        let a = if i >= ramp_to {
            1.0
        } else if i < ramp_from {
            0.0
        } else {
            (i - ramp_from) as f64 / (ramp_to - ramp_from).max(1) as f64
        };
        let mut level = head_gain + (own_gain - head_gain) * a;
        if let Some(&most) = i.checked_sub(ramp_from).and_then(|i| most.get(i)) {
            level = level.min(most);
        }
        out[i] = (y[i] * level) as f32;
    }

    // The crossfades with the notes either side. Equal-gain: the two sides are
    // the same voice and largely in phase, so equal power would bulge in the
    // middle.
    let fade_in = to_samples(r.fade_in_ms, fs).min(wanted);
    let fade_out = to_samples(r.fade_out_ms, fs).min(wanted);
    for (i, v) in out.iter_mut().take(fade_in).enumerate() {
        *v *= i as f32 / fade_in as f32;
    }
    for (i, v) in out.iter_mut().rev().take(fade_out).enumerate() {
        *v *= i as f32 / fade_out as f32;
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::super::pitch::Shape;
    use super::*;
    use std::f64::consts::TAU;

    const FS: f64 = 44100.0;

    fn recording() -> Recording {
        let sample = |n: usize| {
            let t = n as f64 / FS;
            (1..=8).map(|h| (TAU * 220.0 * f64::from(h) * t).sin() / f64::from(h)).sum::<f64>() * 0.05
        };
        Recording::new(&(0..(0.6 * FS) as usize).map(sample).collect::<Vec<_>>(), FS).unwrap()
    }

    fn request(cents: &[f32]) -> Request<'_> {
        Request {
            stretch: 1.0,
            consonant_ms: 60.0,
            length_ms: 700.0,
            preutter_ms: 40.0,
            anchor_ms: 0.0,
            fade_in_ms: 5.0,
            fade_out_ms: 30.0,
            gain: 1.0,
            line: Line::new(Shape { midi: 64.0, glide_ms: 40.0, length_ms: 660.0, ..Shape::default() }, None),
            pitch_cents: cents,
            snap: 0.0,
            gender: 0.0,
            breath: 50.0,
            brightness: 0.0,
            modulation: 0.0,
            normalize: 100.0,
        }
    }

    fn pitch_of(y: &[f32]) -> f64 {
        median_pitch(&y.iter().map(|v| f64::from(*v)).collect::<Vec<_>>(), FS)
    }

    #[test]
    fn a_note_is_as_long_as_asked_at_its_pitch_and_level() {
        let y = sing(&recording(), &request(&[])).unwrap();
        assert_eq!(y.len(), 30870);
        assert!((pitch_of(&y) - 329.6).abs() < 1.0, "{}", pitch_of(&y));
        let wide: Vec<f64> = y.iter().map(|v| f64::from(*v)).collect();
        let db = 20.0 * loudest(&wide, 2205).log10();
        assert!((db - NORMALIZE_TARGET_DB).abs() < 0.5, "{db}");
    }

    /// A vowel into a stop's closure: the near silence after the point is
    /// brought up, and the vowel before it is not.
    #[test]
    fn a_vowel_is_not_brought_up_with_the_silence_after_it() {
        let sample = |n: usize| {
            let t = n as f64 / FS;
            let vowel = (1..=8).map(|h| (TAU * 220.0 * f64::from(h) * t).sin() / f64::from(h)).sum::<f64>();
            vowel * if t < 0.3 { 0.2 } else { 0.004 }
        };
        let step = Recording::new(&(0..(0.6 * FS) as usize).map(sample).collect::<Vec<_>>(), FS).unwrap();
        let y = sing(&step, &Request { consonant_ms: 600.0, length_ms: 600.0, preutter_ms: 300.0, ..request(&[]) }).unwrap();
        let wide: Vec<f64> = y.iter().map(|v| f64::from(*v)).collect();
        let db = |from: f64, to: f64| 20.0 * loudest(&wide[to_samples(from, FS)..to_samples(to, FS)], to_samples(10.0, FS)).log10();
        assert!((db(100.0, 250.0) - NORMALIZE_TARGET_DB).abs() < 1.0, "{}", db(100.0, 250.0));
        assert!(db(250.0, 330.0) < NORMALIZE_TARGET_DB + 3.5, "{}", db(250.0, 330.0));
        assert!(db(400.0, 550.0) > -40.0, "{}", db(400.0, 550.0));
    }

    /// A pitch drawn a tone up is sung a tone up; past its end, nothing.
    #[test]
    fn a_drawn_pitch_is_sung() {
        let y = sing(&recording(), &request(&[200.0; 200])).unwrap();
        assert!((pitch_of(&y) - 370.0).abs() < 1.5, "{}", pitch_of(&y));
        assert_eq!([0.0, 2.5, 5.0, 7.5, 10.0].map(|ms| drawn_cents_at(&[0.0, 100.0], ms)), [0.0, 50.0, 100.0, 100.0, 0.0]);
    }
}
