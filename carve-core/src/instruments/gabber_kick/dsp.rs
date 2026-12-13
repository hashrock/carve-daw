//! The synthesis behind Gabber Kick: one kick, rendered offline from a patch
//! to a buffer. A port of carve-daw's src/plugins/GabberKickDsp.cpp.
//!
//!   sine + click + noise -> (dynamic EQ -> free-curve shaper) x N
//!                        -> DC blocker -> FIR decimation -> normalise -> gain
//!
//! Offline because the sound is a chain of hard non-linearities run at four
//! times the output rate and normalised against the peak of the finished kick:
//! peak-normalising needs the whole kick in hand. So this allocates freely;
//! the instrument calls it from construction / `prepare`, never `render`.
//!
//! Written in the C++'s order of operations so the two give the same samples
//! (`carve-render --check-rust-ports`, against GabberKickDsp.cpp built with
//! -ffp-contract=off). The app renders its kicks with this (ffi_gabber).
//! `cmin`/`cmax` are `std::min`/`std::max`, not `f64::min`/`max`, which pick
//! differently for NaN and signed zeros.

// The C++ spells out 3.14159265358979323846, which rounds to this same double.
pub const PI: f64 = std::f64::consts::PI;
const OVERSAMPLING: usize = 4;
const LUT_HALF_SIZE: i32 = 2048;
const LUT_SIZE: i32 = LUT_HALF_SIZE * 2 + 1;

/// `std::min (a, b)`: `b < a ? b : a`.
fn cmin(a: f64, b: f64) -> f64 {
    if b < a { b } else { a }
}
/// `std::max (a, b)`: `a < b ? b : a`.
fn cmax(a: f64, b: f64) -> f64 {
    if a < b { b } else { a }
}

/// Non-finite input lands on the bottom of the range: a NaN must not get past
/// any clamp, or one bad sample would poison the whole render.
fn clamp(v: f64, lo: f64, hi: f64) -> f64 {
    cmax(lo, cmin(hi, if v.is_finite() { v } else { lo }))
}

fn db(v: f64) -> f64 {
    10.0f64.powf(v / 20.0)
}

fn sign(x: f64) -> f64 {
    if x > 0.0 { 1.0 } else if x < 0.0 { -1.0 } else { 0.0 }
}

/// C's `fmod`; Rust's `%` on floats is exactly that.
fn fmod(a: f64, b: f64) -> f64 {
    a % b
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Point {
    pub x: f64,
    pub y: f64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Shape {
    Linear,
    SoftClip,
    HardClip,
    Asymmetric,
    Wavefold,
    Rectifier,
}

impl Shape {
    pub const ALL: [Shape; 6] = [Shape::Linear, Shape::SoftClip, Shape::HardClip, Shape::Asymmetric, Shape::Wavefold, Shape::Rectifier];

    pub fn name(self) -> &'static str {
        match self {
            Shape::Linear => "Linear",
            Shape::SoftClip => "Soft Clip",
            Shape::HardClip => "Hard Clip",
            Shape::Asymmetric => "Asymmetric",
            Shape::Wavefold => "Wavefold",
            Shape::Rectifier => "Rectifier",
        }
    }

    pub fn from_name(name: &str) -> Option<Shape> {
        Shape::ALL.into_iter().find(|s| s.name() == name)
    }

    /// The curve a shape starts as: nine points the user can then drag
    /// anywhere. Which shape a stage was given still matters afterwards -- a
    /// Wavefold stage reflects input beyond the curve's edges.
    pub fn points(self) -> Vec<Point> {
        (0..9)
            .map(|i| {
                let x = f64::from(i - 4) / 4.0;
                let y = match self {
                    Shape::Linear => x,
                    Shape::SoftClip => (x * 2.5).tanh(),
                    Shape::HardClip => clamp(x * 4.0, -1.0, 1.0),
                    Shape::Asymmetric => {
                        if x < 0.0 { (x * 1.2).tanh() * 0.65 } else { (x * 4.0).tanh() }
                    }
                    Shape::Wavefold => (x * PI * 2.5).sin() * 0.9,
                    Shape::Rectifier => x.abs() * 1.8 - 0.8,
                };
                Point { x, y }
            })
            .collect()
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct Stage {
    pub enabled: bool,
    pub start_freq: f64, // the EQ's sweep over the kick's length
    pub end_freq: f64,
    pub start_gain: f64, // dB
    pub end_gain: f64,
    pub q: f64,
    pub drive: f64,  // dB, into the shaper
    pub mix: f64,    // 0..1, dry/wet around the shaper
    pub output: f64, // dB
    pub shape: Shape,
    pub points: Vec<Point>,
}

impl Stage {
    /// `makeStage`: the defaults, with the curve of `shape`.
    pub fn new(shape: Shape) -> Stage {
        Stage {
            enabled: true,
            start_freq: 650.0,
            end_freq: 1400.0,
            start_gain: 12.0,
            end_gain: -6.0,
            q: 1.0,
            drive: 12.0,
            mix: 0.85,
            output: -3.0,
            shape,
            points: shape.points(),
        }
    }
}

impl Default for Stage {
    fn default() -> Self {
        Stage::new(Shape::SoftClip)
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct Patch {
    pub base: f64,  // Hz: where the pitch settles
    pub sweep: f64, // Hz: how far above it the hit starts
    pub pitch_decay: f64,
    pub attack: f64,
    pub duration: f64,
    pub click: f64,
    pub noise: f64,
    pub stages: Vec<Stage>,
    pub gain: f64, // dB
    pub normalize: bool,
}

impl Default for Patch {
    fn default() -> Self {
        Patch {
            base: 55.0,
            sweep: 180.0,
            pitch_decay: 0.012,
            attack: 0.0015,
            duration: 0.65,
            click: 0.22,
            noise: 0.12,
            stages: Vec::new(),
            gain: 0.0,
            normalize: true,
        }
    }
}

pub const FACTORY_PRESET_NAMES: [&str; 8] = [
    "Oldschool Gabber", "Industrial", "Modern Hardcore", "Raw / Folded",
    "Hardstyle Long Tail", "Techno Punch (clean)", "Frenchcore Tight", "Lo-Fi Crunch",
];

/// The factory presets; new ones go on the end, since a new generator is
/// preset 0.
pub fn factory_preset(index: usize) -> Patch {
    let mut p = Patch { stages: vec![Stage::default(), Stage::new(Shape::HardClip)], ..Patch::default() };

    let low = &mut p.stages[1];
    low.start_freq = 180.0;
    low.end_freq = 320.0;
    low.start_gain = 7.0;
    low.end_gain = 3.0;
    low.drive = 7.0;
    low.mix = 0.75;

    match index {
        1 => {
            p.noise = 0.4;
            p.duration = 0.85;
            p.stages = vec![Stage::new(Shape::Asymmetric), Stage::new(Shape::Wavefold)];
            p.stages[1].mix = 0.55;
        }
        2 => {
            p.click = 0.75;
            p.duration = 0.4;
            p.sweep = 300.0;
            p.stages.push(Stage { drive: 5.0, mix: 0.65, ..Stage::default() });
        }
        3 => {
            p.click = 0.5;
            let second = Stage { drive: 5.0, mix: 0.55, ..Stage::new(Shape::Asymmetric) };
            p.stages = vec![Stage::new(Shape::Wavefold), second];
            p.stages[0].mix = 0.65;
        }
        4 => {
            // A long, tonal tail: the pitch settles low and rings, a soft stage
            // for the body and a gentle asymmetric one for the hardstyle buzz.
            p.base = 50.0;
            p.sweep = 220.0;
            p.pitch_decay = 0.02;
            p.duration = 0.9;
            p.click = 0.35;
            p.noise = 0.05;
            let body = Stage { drive: 14.0, mix: 0.9, ..Stage::default() };
            let buzz = Stage {
                start_freq: 150.0,
                end_freq: 250.0,
                start_gain: 6.0,
                end_gain: 3.0,
                drive: 6.0,
                mix: 0.6,
                ..Stage::new(Shape::Asymmetric)
            };
            p.stages = vec![body, buzz];
        }
        5 => {
            // Hardly distorted at all: a short, round kick for four-to-the-floor.
            p.base = 52.0;
            p.sweep = 150.0;
            p.pitch_decay = 0.01;
            p.duration = 0.45;
            p.click = 0.3;
            p.noise = 0.05;
            p.stages = vec![Stage { drive: 6.0, mix: 0.6, start_gain: 6.0, end_gain: 0.0, ..Stage::default() }];
        }
        6 => {
            p.base = 58.0;
            p.sweep = 300.0;
            p.duration = 0.3;
            p.click = 0.6;
            p.stages[1].drive = 15.0;
        }
        7 => {
            // Dirty and short of top: a rectifier half-mixed in, a lot of noise.
            p.base = 55.0;
            p.noise = 0.35;
            p.click = 0.1;
            p.duration = 0.55;
            let crunch = Stage { mix: 0.4, start_freq: 300.0, end_freq: 500.0, ..Stage::new(Shape::Rectifier) };
            let soft = Stage { drive: 8.0, mix: 0.7, ..Stage::default() };
            p.stages = vec![crunch, soft];
        }
        _ => {}
    }

    p
}

/// What a stage's numbers become after a trip through carve-daw's plugin
/// tree. The C++ plugin keeps its stages as one JSON string property
/// (`stagesToJson` / `stagesFromJson`), and juce::JSON writes doubles with at
/// most 15 decimal places -- so every curve point it renders from has been
/// rounded there, whether it came from the preset menu or a saved song. This
/// is that rounding: `serialiseDouble (d, 15)`, then juce::JSON's reading of
/// that text (`juce_read_number`).
pub fn juce_json_round_trip(d: f64) -> f64 {
    if !d.is_finite() {
        return d; // JSON "null": the C++ falls back to the default; never reached by finite patches
    }
    let a = d.abs();
    let text = if a >= 1.0e6 || a <= 1.0e-5 {
        format!("{d:.15e}")
    } else if f64::from(d as i32) == d {
        return d;
    } else {
        format!("{d:.15}")
    };
    juce_read_number(&text)
}

/// juce::JSON's reading of a number (`parseNumber`): one without a point or
/// an exponent is an int64, anything else a double, correctly rounded.
/// (`readDoubleValue` keeps only 18 significant digits, but for what the
/// tree writes -- 15 decimals, below 1e6 -- the digits it drops are always
/// far less than half the double's step, so it reads what a full parse
/// reads.)
pub fn juce_read_number(text: &str) -> f64 {
    if text.contains(['.', 'e', 'E']) {
        text.parse().unwrap_or(0.0)
    } else {
        text.parse::<i64>().map_or(0.0, |i| i as f64)
    }
}

/// JSON text read into a Value as juce::JSON reads its numbers
/// (`juce_read_number`). serde_json's own reading is off by a step now and
/// then for a number of 17 or more digits, which the stages' text has (its
/// float_roundtrip feature would fix that, but also change how every song
/// the app hands carve-core is read). For the stages' JSON, so a patch
/// carve-core reads from the plugin tree's text renders what the C++ renders.
pub fn juce_json_parse(text: &str) -> Result<serde_json::Value, String> {
    let raw: &serde_json::value::RawValue = serde_json::from_str(text).map_err(|e| e.to_string())?;
    value_of(raw)
}

fn value_of(raw: &serde_json::value::RawValue) -> Result<serde_json::Value, String> {
    use serde_json::value::RawValue;
    let text = raw.get();
    match text.as_bytes().first() {
        Some(b'[') => {
            let items: Vec<&RawValue> = serde_json::from_str(text).map_err(|e| e.to_string())?;
            items.into_iter().map(value_of).collect::<Result<_, _>>().map(serde_json::Value::Array)
        }
        Some(b'{') => {
            let members: Vec<(String, &RawValue)> =
                serde_json::from_str::<std::collections::BTreeMap<String, &RawValue>>(text).map_err(|e| e.to_string())?.into_iter().collect();
            let mut map = serde_json::Map::new();
            for (key, value) in members {
                map.insert(key, value_of(value)?);
            }
            Ok(serde_json::Value::Object(map))
        }
        // An int stays one (a preset's number), as juce::JSON keeps it.
        Some(b'-' | b'0'..=b'9') => Ok(match text.parse::<i64>() {
            Ok(i) => serde_json::Value::from(i),
            Err(_) => serde_json::Value::from(juce_read_number(text)),
        }),
        _ => serde_json::from_str(text).map_err(|e| e.to_string()),
    }
}

impl Stage {
    pub fn round_trip(&self) -> Stage {
        let r = juce_json_round_trip;
        Stage {
            start_freq: r(self.start_freq),
            end_freq: r(self.end_freq),
            start_gain: r(self.start_gain),
            end_gain: r(self.end_gain),
            q: r(self.q),
            drive: r(self.drive),
            mix: r(self.mix),
            output: r(self.output),
            points: self.points.iter().map(|p| Point { x: r(p.x), y: r(p.y) }).collect(),
            ..self.clone()
        }
    }
}

// ---------------------------------------------------------------------------

/// Where a driven sample lands on the curve's -1..1 span. A hard clamp here
/// would pin everything loud to the curve's end points.
fn apply_domain(x: f64, fold: bool) -> f64 {
    if fold {
        let u = fmod(fmod(x + 1.0, 4.0) + 4.0, 4.0);
        return if u <= 2.0 { u - 1.0 } else { 3.0 - u };
    }
    // Unity around zero, then approaching the edge without reaching it.
    if x.abs() <= 0.75 { x } else { sign(x) * (0.75 + 0.25 * ((x.abs() - 0.75) * 4.0).tanh()) }
}

fn peaking_coefficients(freq: f64, gain: f64, q: f64, rate: f64) -> [f64; 5] {
    let w = 2.0 * PI * clamp(freq, 20.0, cmin(18000.0, rate * 0.45)) / rate;
    let a = db(clamp(gain, -24.0, 24.0) / 2.0);
    let (sin, c) = crate::libm::sin_cos_f64(w);
    let alpha = sin / (2.0 * clamp(q, 0.2, 10.0));
    let a0 = 1.0 + alpha / a;
    [(1.0 + alpha * a) / a0, -2.0 * c / a0, (1.0 - alpha * a) / a0, -2.0 * c / a0, (1.0 - alpha / a) / a0]
}

/// A 257-tap Blackman-windowed sinc with its cutoff at 0.45 of the output
/// rate, whatever that rate is.
fn decimation_filter() -> Vec<f64> {
    const LENGTH: i32 = 257;
    const CUTOFF: f64 = 0.1125;
    let mid = (LENGTH - 1) / 2;
    let mut h = vec![0.0; LENGTH as usize];
    let mut sum = 0.0;
    for i in 0..LENGTH {
        let x = f64::from(i - mid);
        // `2.0 * pi * i / (length - 1)`: the int operands widen to double.
        let phase = 2.0 * PI * f64::from(i) / f64::from(LENGTH - 1);
        let sinc = if x == 0.0 { 2.0 * CUTOFF } else { (2.0 * PI * CUTOFF * x).sin() / (PI * x) };
        h[i as usize] = sinc * (0.42 - 0.5 * phase.cos() + 0.08 * (2.0 * phase).cos());
        sum += h[i as usize];
    }
    for tap in &mut h {
        *tap /= sum;
    }
    h
}

fn decimate(input: &[f64]) -> Vec<f32> {
    let filter = decimation_filter();
    let mid = (filter.len() as i64 - 1) / 2;
    let n = input.len() as i64;
    let mut out = vec![0.0f32; input.len().div_ceil(OVERSAMPLING)];
    for (i, o) in out.iter_mut().enumerate() {
        let mut sum = 0.0;
        for (j, tap) in filter.iter().enumerate() {
            let k = i as i64 * OVERSAMPLING as i64 + j as i64 - mid;
            if k >= 0 && k < n {
                sum += input[k as usize] * tap;
            }
        }
        *o = sum as f32;
    }
    out
}

fn synthesise_source(p: &Patch, data: &mut [f64], sr: f64, duration: f64) {
    let base = clamp(p.base, 25.0, 120.0);
    let sweep = clamp(p.sweep, 0.0, 700.0);
    let pitch_decay = clamp(p.pitch_decay, 0.002, 0.1);
    let attack = cmax(1.0 / sr, clamp(p.attack, 0.0, 0.01));
    let click_level = clamp(p.click, 0.0, 1.0);
    let noise_level = clamp(p.noise, 0.0, 1.0);

    let mut phase = 0.0;
    let mut previous_noise = 0.0;
    let mut seed: u32 = 0x12345678;

    for (i, d) in data.iter_mut().enumerate() {
        let t = i as f64 / sr;

        // Integrated, so the sweep has no phase jumps in it.
        phase += 2.0 * PI * (base + sweep * (-t / pitch_decay).exp()) / sr;

        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        let noise = f64::from(seed) / 2147483648.0 - 1.0;
        let high = noise - previous_noise;
        previous_noise = noise;

        let end = cmin(1.0, (duration - t) / 0.015);
        let env = (cmin(1.0, t / attack) * PI / 2.0).sin() * (-5.0 * t / duration).exp() * end * end;
        let click = (2.0 * PI * 2400.0 * t).sin() * (-t / 0.0018).exp() * cmin(1.0, t / 0.0002);

        *d = phase.sin() * env
            + click_level * click
            + noise_level * high * 2.0 * (-t / 0.022).exp() * cmin(1.0, t / 0.0004) * end;
    }
}

fn apply_stage(stage: &Stage, data: &mut [f64], sr: f64) {
    let drive = db(clamp(stage.drive, -12.0, 36.0));
    let mix = clamp(stage.mix, 0.0, 1.0);
    let gain = db(clamp(stage.output, -24.0, 12.0));
    let fold = stage.shape == Shape::Wavefold;

    let log_start = clamp(stage.start_freq, 20.0, 18000.0).ln();
    let log_end = clamp(stage.end_freq, 20.0, 18000.0).ln();
    let gain_start = clamp(stage.start_gain, -24.0, 24.0);
    let gain_end = clamp(stage.end_gain, -24.0, 24.0);

    let linear;
    let points = if stage.points.len() >= 2 {
        &stage.points
    } else {
        linear = Shape::Linear.points();
        &linear
    };

    let lut: Vec<f64> = (0..LUT_SIZE).map(|i| evaluate_curve(points, f64::from(i) / f64::from(LUT_HALF_SIZE) - 1.0)).collect();

    let (mut x1, mut x2, mut y1, mut y2) = (0.0, 0.0, 0.0, 0.0);
    // `std::max<size_t> (1, size - 1)`: size_t arithmetic, so an empty buffer
    // wraps to SIZE_MAX there. Never empty here (duration >= 0.2 s).
    let last = data.len().wrapping_sub(1).max(1);

    for (i, d) in data.iter_mut().enumerate() {
        let u = i as f64 / last as f64;
        let s = u * u * (3.0 - 2.0 * u);
        let c = peaking_coefficients((log_start * (1.0 - s) + log_end * s).exp(), gain_start * (1.0 - s) + gain_end * s, stage.q, sr);
        let x = *d;
        let mut y = c[0] * x + c[1] * x1 + c[2] * x2 - c[3] * y1 - c[4] * y2;

        // A filter swept this hard can be pushed unstable, and a non-finite
        // state would stay non-finite for the rest of the kick.
        if !y.is_finite() {
            y = 0.0;
        }

        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;

        let mut position = (apply_domain(y * drive, fold) + 1.0) * f64::from(LUT_HALF_SIZE);
        if !position.is_finite() {
            position = f64::from(LUT_HALF_SIZE);
        }

        // `(int) std::floor`: in range here, so `as` (which saturates where
        // C++ would be undefined) makes no difference.
        let k = (position.floor() as i32).clamp(0, LUT_SIZE - 2);
        let (lk, lk1) = (lut[k as usize], lut[k as usize + 1]);
        let wet = lk + (lk1 - lk) * (position - f64::from(k));

        *d = clamp((y * (1.0 - mix) + wet * mix) * gain, -32.0, 32.0);
    }
}

fn remove_dc_and_fade_edges(data: &mut [f64], sr: f64) {
    let r = (-2.0 * PI * 15.0 / sr).exp();
    let n = data.len() as f64;
    let (mut last_x, mut last_y) = (0.0, 0.0);
    for (i, d) in data.iter_mut().enumerate() {
        let x = *d;
        let y = x - last_x + r * last_y;
        last_x = x;
        last_y = y;
        *d = y * cmin(1.0, i as f64 / (sr * 0.0005)) * cmin(1.0, (n - 1.0 - i as f64) / (sr * 0.008));
    }
}

/// Cubic Hermite with flat tangents at local extrema, so a non-monotone curve
/// goes through its points without overshooting them.
pub fn evaluate_curve(points: &[Point], x: f64) -> f64 {
    if points.len() < 2 {
        return clamp(x, -1.0, 1.0);
    }

    let mut i = 0;
    while i < points.len() - 2 && x > points[i + 1].x {
        i += 1;
    }

    let a = points[i];
    let b = points[i + 1];
    let width = cmax(1.0e-6, b.x - a.x);
    let t = clamp((x - a.x) / width, 0.0, 1.0);

    let slope = |j: usize| (points[j + 1].y - points[j].y) / cmax(1.0e-6, points[j + 1].x - points[j].x);
    let tangent = |j: usize| {
        if j == 0 {
            return slope(0);
        }
        if j == points.len() - 1 {
            return slope(j - 1);
        }
        let (l, r) = (slope(j - 1), slope(j));
        if l * r <= 0.0 { 0.0 } else { 2.0 * l * r / (l + r) }
    };

    let t2 = t * t;
    let t3 = t2 * t;

    clamp(
        (2.0 * t3 - 3.0 * t2 + 1.0) * a.y
            + (t3 - 2.0 * t2 + t) * width * tangent(i)
            + (-2.0 * t3 + 3.0 * t2) * b.y
            + (t3 - t2) * width * tangent(i + 1),
        -1.0,
        1.0,
    )
}

pub struct Render {
    pub samples: Vec<f32>,
    pub peak: f64,     // after gain, before protection
    pub limited: bool, // the gain asked for more than -0.1 dBFS, and was turned down
}

/// How many samples `render` gives for `p` at `output_rate`, without
/// rendering: the oversampled length, decimated.
pub fn frames(p: &Patch, output_rate: f64) -> usize {
    oversampled_frames(p, output_rate).div_ceil(OVERSAMPLING)
}

fn oversampled_frames(p: &Patch, output_rate: f64) -> usize {
    let sr = output_rate * OVERSAMPLING as f64;
    (clamp(p.duration, 0.2, 1.2) * sr).ceil() as usize
}

pub fn render(p: &Patch, output_rate: f64) -> Render {
    let sr = output_rate * OVERSAMPLING as f64;
    let duration = clamp(p.duration, 0.2, 1.2);

    let mut data = vec![0.0f64; oversampled_frames(p, output_rate)];

    synthesise_source(p, &mut data, sr, duration);

    for stage in p.stages.iter().filter(|s| s.enabled) {
        apply_stage(stage, &mut data, sr);
    }

    remove_dc_and_fade_edges(&mut data, sr);

    let mut samples = decimate(&data);

    // `std::abs` of a float is a float; only then widened.
    let peak = samples.iter().fold(0.0, |peak, s| cmax(peak, f64::from(s.abs())));

    let gain = (if p.normalize && peak > 1.0e-10 { db(-1.0) / peak } else { 1.0 }) * db(clamp(p.gain, -24.0, 12.0));
    let requested_peak = peak * gain;
    let ceiling = db(-0.1);
    let safety = if requested_peak > ceiling { ceiling / requested_peak } else { 1.0 };

    for s in &mut samples {
        *s = clamp(f64::from(*s) * gain * safety, -1.0, 1.0) as f32;
    }

    Render { samples, peak: requested_peak, limited: safety < 1.0 }
}
