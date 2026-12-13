//! The Electric Bass's amp: carve-daw's kernels::fx::BassAmp
//! (src/kernels/fx/InstrumentFx.*), ported line for line. Drive into a
//! three-band tone stack, then a level. The drive is an asymmetric tanh run at
//! twice the rate, through the same polyphase IIR halfbands, with a blend back
//! to the clean signal.

use crate::effects::{decibels_to_gain, jmax, jmin};
use crate::libm::sin_cos_f64;
use crate::mixer::Smoothed;

#[derive(Clone, Copy, Debug)]
pub struct Settings {
    pub drive: f32,
    pub blend: f32,
    pub bass_db: f32,
    pub mid_db: f32,
    pub mid_hz: f32,
    pub treble_db: f32,
    pub level_db: f32,
}

impl Default for Settings {
    fn default() -> Self {
        Settings { drive: 0.0, blend: 1.0, bass_db: 0.0, mid_db: 0.0, mid_hz: 700.0, treble_db: 0.0, level_db: 0.0 }
    }
}

const BASS_HZ: f64 = 90.0;
const TREBLE_HZ: f64 = 2800.0;
const MID_Q: f64 = 0.8;
const SHELF_Q: f64 = 0.707;
const TWO_PI: f64 = std::f64::consts::PI * 2.0;

/// The allpass coefficients JUCE's FilterDesign gives for 2x at maximum
/// quality (transition 0.05 and -90dB up, 0.06 and -75dB down), as bits, as
/// BassAmp in InstrumentFx.h has them.
const UP: [f32; 7] = [
    f32::from_bits(0x3d3b_4d70),
    f32::from_bits(0x3eaa_3d96),
    f32::from_bits(0x3f29_c79c),
    f32::from_bits(0x3f6f_112d),
    f32::from_bits(0x3e2c_1f24),
    f32::from_bits(0x3f01_25fa),
    f32::from_bits(0x3f4d_c495),
];
const DOWN: [f32; 6] = [
    f32::from_bits(0x3d5e_1332),
    f32::from_bits(0x3ec4_2406),
    f32::from_bits(0x3f3f_ac2d),
    f32::from_bits(0x3e49_8568),
    f32::from_bits(0x3f12_b911),
    f32::from_bits(0x3f6a_0f27),
];

#[inline]
fn allpasses(coefficients: &[f32], state: &mut [f32], from: usize, to: usize, mut input: f32) -> f32 {
    for n in from..to {
        let alpha = coefficients[n];
        let output = alpha * input + state[n];
        state[n] = input - alpha * output;
        input = output;
    }
    input
}

/// The drive's gain into the shaper: none at 0, +36 dB at 1.
#[inline]
fn drive_gain(drive: f32) -> f32 {
    decibels_to_gain(36.0 * drive)
}

/// The shaper, normalised so a signal at the reference level comes out at
/// that level whatever the drive, giving back up to 9 dB as it rises.
#[inline]
fn shape(x: f32, drive: f32) -> f32 {
    let g = drive_gain(drive);
    const BIAS: f32 = 0.2;
    const REFERENCE: f32 = 0.3;
    let offset = BIAS.tanh();
    let norm = REFERENCE / ((g * REFERENCE + BIAS).tanh() - offset);
    let compensation = decibels_to_gain(-9.0 * drive);
    ((g * x + BIAS).tanh() - offset) * norm * compensation
}

type Coefficients = [f64; 5];

fn shelf(fs: f64, hz: f64, db: f64, low: bool) -> Coefficients {
    let a = 10.0f64.powf(db / 40.0);
    let w0 = TWO_PI * hz / fs;
    let (sin_w0, cw) = sin_cos_f64(w0);
    let alpha = sin_w0 / (2.0 * SHELF_Q);
    let sq = 2.0 * a.sqrt() * alpha;
    let s = if low { -1.0 } else { 1.0 };

    let b0 = a * ((a + 1.0) + s * (a - 1.0) * cw + sq);
    let b1 = -2.0 * s * a * ((a - 1.0) + s * (a + 1.0) * cw);
    let b2 = a * ((a + 1.0) + s * (a - 1.0) * cw - sq);
    let a0 = (a + 1.0) - s * (a - 1.0) * cw + sq;
    let a1 = 2.0 * s * ((a - 1.0) - s * (a + 1.0) * cw);
    let a2 = (a + 1.0) - s * (a - 1.0) * cw - sq;
    [b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0]
}

fn peak(fs: f64, hz: f64, db: f64) -> Coefficients {
    let a = 10.0f64.powf(db / 40.0);
    let w0 = TWO_PI * hz / fs;
    let (sin_w0, cw) = sin_cos_f64(w0);
    let alpha = sin_w0 / (2.0 * MID_Q);
    let a0 = 1.0 + alpha / a;
    [(1.0 + alpha * a) / a0, -2.0 * cw / a0, (1.0 - alpha * a) / a0, -2.0 * cw / a0, (1.0 - alpha / a) / a0]
}

#[derive(Clone, Copy)]
struct Biquad {
    c: Coefficients,
    z1: f64,
    z2: f64,
}

impl Default for Biquad {
    fn default() -> Self {
        Biquad { c: [1.0, 0.0, 0.0, 0.0, 0.0], z1: 0.0, z2: 0.0 }
    }
}

impl Biquad {
    fn process(&mut self, x: &mut [f32]) {
        let c = self.c;
        for sample in x.iter_mut() {
            let input = *sample as f64;
            let out = c[0] * input + self.z1;
            self.z1 = c[1] * input - c[3] * out + self.z2;
            self.z2 = c[2] * input - c[4] * out;
            *sample = out as f32;
        }
    }
}

pub struct BassAmp {
    fs: f64,
    block_limit: usize,
    inner: Vec<f32>,
    up_state: [f32; UP.len()],
    down_state: [f32; DOWN.len()],
    down_delay: f32,
    dry: Vec<f32>,
    filters: [Biquad; 3],
    last: Settings,
    level: Smoothed,
    drive: Smoothed,
}

impl Default for BassAmp {
    fn default() -> Self {
        BassAmp {
            fs: 44100.0,
            block_limit: 512,
            inner: Vec::new(),
            up_state: [0.0; UP.len()],
            down_state: [0.0; DOWN.len()],
            down_delay: 0.0,
            dry: Vec::new(),
            filters: [Biquad::default(); 3],
            last: Settings::default(),
            level: Smoothed::new(0),
            drive: Smoothed::new(0),
        }
    }
}

impl BassAmp {
    /// Off the audio thread.
    pub fn prepare(&mut self, sample_rate: f64, max_block: usize) {
        self.fs = sample_rate;
        self.block_limit = jmax(32, max_block);
        self.inner = vec![0.0; self.block_limit * 2];
        self.up_state = [0.0; UP.len()];
        self.down_state = [0.0; DOWN.len()];
        self.down_delay = 0.0;
        self.dry = vec![0.0; self.block_limit];
        self.filters = [Biquad::default(); 3];
        self.last = Settings { mid_hz: -1.0, ..Settings::default() }; // forces the first coefficients
        let steps = (0.03 * sample_rate).floor() as i32;
        self.level = Smoothed::new(steps);
        self.drive = Smoothed::new(steps);
        self.level.set_current_and_target(1.0);
        self.drive.set_current_and_target(0.0);
    }

    fn update_filters(&mut self, s: &Settings) {
        let same = |a: f32, b: f32| (a - b).abs() < 1.0e-6;
        let l = &self.last;
        if same(s.bass_db, l.bass_db) && same(s.mid_db, l.mid_db) && same(s.mid_hz, l.mid_hz) && same(s.treble_db, l.treble_db)
        {
            return;
        }
        self.filters[0].c = shelf(self.fs, BASS_HZ, s.bass_db as f64, true);
        self.filters[1].c = peak(self.fs, s.mid_hz as f64, s.mid_db as f64);
        self.filters[2].c = shelf(self.fs, TREBLE_HZ, s.treble_db as f64, false);
        self.last = *s;
    }

    fn up(&mut self, x: &[f32]) {
        let direct = UP.len() - UP.len() / 2;
        for (i, &sample) in x.iter().enumerate() {
            self.inner[i << 1] = allpasses(&UP, &mut self.up_state, 0, direct, sample);
            self.inner[(i << 1) + 1] = allpasses(&UP, &mut self.up_state, direct, UP.len(), sample);
        }
    }

    fn down(&mut self, x: &mut [f32]) {
        let direct = DOWN.len() - DOWN.len() / 2;
        for (i, sample) in x.iter_mut().enumerate() {
            let direct_out = allpasses(&DOWN, &mut self.down_state, 0, direct, self.inner[i << 1]);
            let delayed_out = allpasses(&DOWN, &mut self.down_state, direct, DOWN.len(), self.inner[(i << 1) + 1]);
            *sample = (self.down_delay + direct_out) * 0.5;
            self.down_delay = delayed_out;
        }
    }

    pub fn process(&mut self, samples: &mut [f32], s: &Settings) {
        if self.inner.is_empty() {
            return;
        }
        self.update_filters(s);
        self.level.set_target(decibels_to_gain(s.level_db));
        self.drive.set_target(s.drive);

        let num_samples = samples.len();
        let mut done = 0usize;
        while done < num_samples {
            let n = jmin(num_samples - done, self.block_limit);
            let x = &mut samples[done..done + n];

            // Drive, at twice the rate, with the clean signal blended back.
            if s.drive > 0.0 || self.drive.is_smoothing() {
                self.dry[..n].copy_from_slice(x);
                self.up(x);

                // The drive moves once per pair of oversampled samples.
                let mut i = 0usize;
                while i < 2 * n {
                    let d = self.drive.next();
                    self.inner[i] = shape(self.inner[i], d);
                    self.inner[i + 1] = shape(self.inner[i + 1], d);
                    i += 2;
                }

                self.down(x);

                for (sample, &dry) in x.iter_mut().zip(&self.dry[..n]) {
                    *sample = dry + s.blend * (*sample - dry);
                }
            }

            // The tone stack, then the level.
            for f in &mut self.filters {
                f.process(x);
            }
            for sample in x.iter_mut() {
                *sample *= self.level.next();
            }

            done += n;
        }
    }
}
