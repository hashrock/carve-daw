//! Photoshop's blend modes, on colours 0..=1. As the W3C's Compositing and
//! Blending has the ones it names; the rest by Photoshop's own formulas, as
//! they are generally written down.

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Mode {
    PassThrough,
    Normal,
    Darken,
    Multiply,
    ColourBurn,
    LinearBurn,
    DarkerColour,
    Lighten,
    Screen,
    ColourDodge,
    LinearDodge,
    LighterColour,
    Overlay,
    SoftLight,
    HardLight,
    VividLight,
    LinearLight,
    PinLight,
    HardMix,
    Difference,
    Exclusion,
    Subtract,
    Divide,
    Hue,
    Saturation,
    Colour,
    Luminosity,
}

type Rgb = [f32; 3];

impl Mode {
    /// One it does not know is painted as it is.
    pub fn from_key(key: [u8; 4]) -> Mode {
        match &key {
            b"pass" => Mode::PassThrough,
            b"dark" => Mode::Darken,
            b"mul " => Mode::Multiply,
            b"idiv" => Mode::ColourBurn,
            b"lbrn" => Mode::LinearBurn,
            b"dkCl" => Mode::DarkerColour,
            b"lite" => Mode::Lighten,
            b"scrn" => Mode::Screen,
            b"div " => Mode::ColourDodge,
            b"lddg" => Mode::LinearDodge,
            b"lgCl" => Mode::LighterColour,
            b"over" => Mode::Overlay,
            b"sLit" => Mode::SoftLight,
            b"hLit" => Mode::HardLight,
            b"vLit" => Mode::VividLight,
            b"lLit" => Mode::LinearLight,
            b"pLit" => Mode::PinLight,
            b"hMix" => Mode::HardMix,
            b"diff" => Mode::Difference,
            b"smud" => Mode::Exclusion,
            b"fsub" => Mode::Subtract,
            b"fdiv" => Mode::Divide,
            b"hue " => Mode::Hue,
            b"sat " => Mode::Saturation,
            b"colr" => Mode::Colour,
            b"lum " => Mode::Luminosity,
            _ => Mode::Normal,
        }
    }

    /// The colour `source` makes over `under`, were both opaque.
    pub fn blend(self, under: Rgb, source: Rgb) -> Rgb {
        let each = |f: fn(f32, f32) -> f32| std::array::from_fn(|i| f(under[i], source[i]));
        match self {
            Mode::PassThrough | Mode::Normal => source,
            Mode::Darken => each(f32::min),
            Mode::Multiply => each(|b, s| b * s),
            Mode::ColourBurn => each(burn),
            Mode::LinearBurn => each(|b, s| (b + s - 1.0).max(0.0)),
            Mode::DarkerColour => if luminosity(source) < luminosity(under) { source } else { under },
            Mode::Lighten => each(f32::max),
            Mode::Screen => each(|b, s| b + s - b * s),
            Mode::ColourDodge => each(dodge),
            Mode::LinearDodge => each(|b, s| (b + s).min(1.0)),
            Mode::LighterColour => if luminosity(source) > luminosity(under) { source } else { under },
            Mode::Overlay => each(|b, s| hard_light(s, b)),
            Mode::SoftLight => each(soft_light),
            Mode::HardLight => each(hard_light),
            Mode::VividLight => each(vivid_light),
            Mode::LinearLight => each(|b, s| (b + 2.0 * s - 1.0).clamp(0.0, 1.0)),
            Mode::PinLight => each(|b, s| if s <= 0.5 { b.min(2.0 * s) } else { b.max(2.0 * s - 1.0) }),
            Mode::HardMix => each(|b, s| if b + s >= 1.0 { 1.0 } else { 0.0 }),
            Mode::Difference => each(|b, s| (b - s).abs()),
            Mode::Exclusion => each(|b, s| b + s - 2.0 * b * s),
            Mode::Subtract => each(|b, s| (b - s).max(0.0)),
            Mode::Divide => each(|b, s| if s > 0.0 { (b / s).min(1.0) } else if b > 0.0 { 1.0 } else { 0.0 }),
            Mode::Hue => with_luminosity(with_saturation(source, saturation(under)), luminosity(under)),
            Mode::Saturation => with_luminosity(with_saturation(under, saturation(source)), luminosity(under)),
            Mode::Colour => with_luminosity(source, luminosity(under)),
            Mode::Luminosity => with_luminosity(under, luminosity(source)),
        }
    }
}

fn burn(b: f32, s: f32) -> f32 {
    if b >= 1.0 {
        1.0
    } else if s <= 0.0 {
        0.0
    } else {
        1.0 - ((1.0 - b) / s).min(1.0)
    }
}

fn dodge(b: f32, s: f32) -> f32 {
    if b <= 0.0 {
        0.0
    } else if s >= 1.0 {
        1.0
    } else {
        (b / (1.0 - s)).min(1.0)
    }
}

fn hard_light(b: f32, s: f32) -> f32 {
    if s <= 0.5 { b * 2.0 * s } else { b + (2.0 * s - 1.0) - b * (2.0 * s - 1.0) }
}

fn soft_light(b: f32, s: f32) -> f32 {
    if s <= 0.5 {
        b - (1.0 - 2.0 * s) * b * (1.0 - b)
    } else {
        let d = if b <= 0.25 { ((16.0 * b - 12.0) * b + 4.0) * b } else { b.sqrt() };
        b + (2.0 * s - 1.0) * (d - b)
    }
}

fn vivid_light(b: f32, s: f32) -> f32 {
    if s <= 0.5 { burn(b, 2.0 * s) } else { dodge(b, 2.0 * s - 1.0) }
}

fn luminosity(c: Rgb) -> f32 {
    0.3 * c[0] + 0.59 * c[1] + 0.11 * c[2]
}

fn saturation(c: Rgb) -> f32 {
    c[0].max(c[1]).max(c[2]) - c[0].min(c[1]).min(c[2])
}

fn with_luminosity(c: Rgb, wanted: f32) -> Rgb {
    let d = wanted - luminosity(c);
    let c = c.map(|v| v + d);
    let (l, low, high) = (luminosity(c), c[0].min(c[1]).min(c[2]), c[0].max(c[1]).max(c[2]));
    // Back into range towards the grey of the same brightness.
    c.map(|mut v| {
        if low < 0.0 {
            v = l + (v - l) * l / (l - low);
        }
        if high > 1.0 {
            v = l + (v - l) * (1.0 - l) / (high - l);
        }
        v.clamp(0.0, 1.0)
    })
}

fn with_saturation(c: Rgb, wanted: f32) -> Rgb {
    let low = c[0].min(c[1]).min(c[2]);
    let range = saturation(c);
    if range <= 0.0 { [0.0; 3] } else { c.map(|v| (v - low) * wanted / range) }
}
