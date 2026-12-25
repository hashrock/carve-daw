//! A picture's colour profile, as far as turning its colours into sRGB: an
//! ICC profile that is three primaries and a curve for each, as Display P3
//! and the other RGB spaces a painting program saves in are.

/// From the picture's colours to sRGB's.
#[derive(Clone, Debug)]
pub struct Profile {
    /// Each channel, 0..=1 in STEPS equal steps, as light.
    curves: [Vec<f32>; 3],
    /// Row by row.
    to_srgb: [[f32; 3]; 3],
}

const STEPS: usize = 1024;

/// XYZ under the profiles' own white (D50) to linear sRGB.
const FROM_XYZ: [[f64; 3]; 3] = [
    [3.134_136, -1.617_386, -0.490_662],
    [-0.978_795, 1.916_254, 0.033_443],
    [0.071_955, -0.228_977, 1.405_386],
];

impl Profile {
    /// None for a profile of another kind, and for one that is sRGB as near
    /// as eight bits show: there is nothing to do for either.
    pub fn read(icc: &[u8]) -> Option<Profile> {
        if icc.get(16..20)? != b"RGB " || icc.get(20..24)? != b"XYZ " {
            return None;
        }

        let primaries = [xyz(tag(icc, b"rXYZ")?)?, xyz(tag(icc, b"gXYZ")?)?, xyz(tag(icc, b"bXYZ")?)?];
        let to_srgb = FROM_XYZ.map(|row| primaries.map(|p| (row[0] * p[0] + row[1] * p[1] + row[2] * p[2]) as f32));
        let curves = [curve(tag(icc, b"rTRC")?)?, curve(tag(icc, b"gTRC")?)?, curve(tag(icc, b"bTRC")?)?];
        let profile = Profile { curves, to_srgb };

        let colours = (0..125).map(|i| [i / 25, i / 5 % 5, i % 5].map(|v| v as f32 / 4.0));
        let same = colours.clone().all(|c| profile.apply(c).iter().zip(c).all(|(a, b)| (a - b).abs() < 1.5 / 255.0));
        let sound = colours.clone().all(|c| profile.apply(c).iter().all(|v| v.is_finite()));
        (sound && !same).then_some(profile)
    }

    pub fn apply(&self, c: [f32; 3]) -> [f32; 3] {
        let light: [f32; 3] = std::array::from_fn(|i| {
            let at = c[i].clamp(0.0, 1.0) * (STEPS - 1) as f32;
            let (low, part) = (at as usize, at.fract());
            let high = (low + 1).min(STEPS - 1);
            self.curves[i][low] * (1.0 - part) + self.curves[i][high] * part
        });
        self.to_srgb.map(|row| {
            let v = (row[0] * light[0] + row[1] * light[1] + row[2] * light[2]).clamp(0.0, 1.0);
            if v <= 0.003_130_8 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 }
        })
    }
}

fn be32(b: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_be_bytes(b.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

fn be16(b: &[u8], at: usize) -> Option<u16> {
    Some(u16::from_be_bytes(b.get(at..at.checked_add(2)?)?.try_into().ok()?))
}

/// ICC's s15Fixed16Number.
fn fixed(b: &[u8], at: usize) -> Option<f64> {
    Some(f64::from(be32(b, at)? as i32) / 65536.0)
}

fn tag<'a>(icc: &'a [u8], name: &[u8; 4]) -> Option<&'a [u8]> {
    let count = be32(icc, 128)?.min(256) as usize;
    let entry = (0..count).map(|i| 132 + i * 12).find(|&at| icc.get(at..at + 4) == Some(name))?;
    let (start, length) = (be32(icc, entry + 4)? as usize, be32(icc, entry + 8)? as usize);
    icc.get(start..start.checked_add(length)?)
}

fn xyz(t: &[u8]) -> Option<[f64; 3]> {
    if t.get(..4)? != b"XYZ " {
        return None;
    }
    Some([fixed(t, 8)?, fixed(t, 12)?, fixed(t, 16)?])
}

fn curve(t: &[u8]) -> Option<Vec<f32>> {
    let steps = |f: &dyn Fn(f64) -> f64| (0..STEPS).map(|i| f(i as f64 / (STEPS - 1) as f64).clamp(0.0, 1.0) as f32).collect();

    match t.get(..4)? {
        b"curv" => match be32(t, 8)? as usize {
            0 => Some(steps(&|x| x)),
            1 => {
                let gamma = f64::from(be16(t, 12)?) / 256.0;
                Some(steps(&|x| x.powf(gamma)))
            }
            n => {
                let points = t.get(12..12usize.checked_add(n.checked_mul(2)?)?)?;
                let point = |i: usize| f64::from(u16::from_be_bytes([points[i * 2], points[i * 2 + 1]])) / 65535.0;
                Some(steps(&|x| {
                    let at = x * (n - 1) as f64;
                    let low = (at as usize).min(n - 1);
                    let high = (low + 1).min(n - 1);
                    point(low) + (point(high) - point(low)) * at.fract()
                }))
            }
        },
        b"para" => {
            let kind = be16(t, 8)?;
            let p = |i: usize| fixed(t, 12 + i * 4);
            let g = p(0)?;
            // Y = (aX + b)^g + e from d on, cX + f below it.
            let (a, b, c, d, e, f) = match kind {
                0 => (1.0, 0.0, 0.0, 0.0, 0.0, 0.0),
                1 => (p(1)?, p(2)?, 0.0, -p(2)? / p(1)?, 0.0, 0.0),
                2 => (p(1)?, p(2)?, 0.0, -p(2)? / p(1)?, p(3)?, p(3)?),
                3 => (p(1)?, p(2)?, p(3)?, p(4)?, 0.0, 0.0),
                4 => (p(1)?, p(2)?, p(3)?, p(4)?, p(5)?, p(6)?),
                _ => return None,
            };
            Some(steps(&|x| if x >= d { (a * x + b).max(0.0).powf(g) + e } else { c * x + f }))
        }
        _ => None,
    }
}
