//! Automation curves, read the way tracktion reads them while it plays.
//!
//! tracktion does not follow a curve point by point: when a curve changes it
//! samples it every 10 ms into a list of points (`AutomationIterator::
//! interpolate`), keeping only those that moved by more than 1/256 of the
//! parameter's range, and playback interpolates linearly between those
//! (`setPositionInterpolated`). A parameter takes its value once per block,
//! at the block's start. This module is those steps, in the same precision,
//! so an automated parameter has the values here that it has there.
//!
//! Two roundings of the same steps (`Rounding`). A track's volume and pan
//! round every product on its own, as they always have here. A built-in
//! effect's parameters (`native`) round as carve-daw's C++ AutomationStream
//! did when it read them, compiled by clang for arm64, which fuses some
//! multiply-adds into one rounding: the fused ones are `mul_add` here, the
//! very instruction there, so an effect's automation plays the values it did
//! when the C++ read it (on every platform: `mul_add` is exact everywhere).

use serde::{Deserialize, Serialize};

/// One point of a curve, as a carve-daw song stores it.
#[derive(Debug, Clone, Copy, PartialEq, Deserialize, Serialize)]
pub struct AutoPoint {
    /// Song beats.
    pub beat: f64,
    pub value: f32,
    /// tracktion's curve from this point to the next: 0 a line, up to +-1
    /// a bend that ends in a step.
    #[serde(default)]
    pub curve: f32,
}

/// A point in time, as tracktion keeps it.
#[derive(Debug, Clone, Copy)]
struct Point {
    time: f64,
    value: f32,
    curve: f32,
}

/// How the curve's arithmetic rounds (see the module's header).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Rounding {
    /// Every product rounded on its own.
    Separate,
    /// The multiply-adds clang fuses in carve-daw's AutomationStream on
    /// arm64 (CorePlugin.cpp) fused here too.
    Fused,
}

impl Rounding {
    // `a * b + c`, fused or not.
    #[inline]
    fn mul_add32(self, a: f32, b: f32, c: f32) -> f32 {
        match self {
            Rounding::Separate => a * b + c,
            Rounding::Fused => a.mul_add(b, c),
        }
    }

    #[inline]
    fn mul_add64(self, a: f64, b: f64, c: f64) -> f64 {
        match self {
            Rounding::Separate => a * b + c,
            Rounding::Fused => a.mul_add(b, c),
        }
    }
}

/// A curve in seconds: tracktion's AutomationCurve.
struct Curve {
    points: Vec<Point>,
    rounding: Rounding,
}

impl Curve {
    fn value(&self, i: usize) -> f32 {
        self.points[i].value
    }

    fn time(&self, i: usize) -> f64 {
        self.points[i].time
    }

    // getValueAt.
    fn value_at(&self, time: f64) -> f32 {
        let index = self.points.iter().position(|p| p.time >= time).unwrap_or(self.points.len());
        if index == 0 {
            return self.value(0);
        }
        if index >= self.points.len() {
            return self.value(self.points.len() - 1);
        }
        let (p1, p2) = (self.points[index - 1], self.points[index]);
        if p1.curve == 0.0 {
            let alpha = ((time - p1.time) / (p2.time - p1.time)) as f32;
            return p1.value + alpha * (p2.value - p1.value);
        }
        let (bx, by) = self.bezier_point(index - 1);
        if (-0.5..=0.5).contains(&p1.curve) {
            return bezier_y_from_x(self.rounding, time, p1.time, p1.value, bx, by, p2.time, p2.value);
        }
        let (x1, y1, x2, y2) = self.bezier_ends(index - 1);
        if time >= p1.time && time <= x1 {
            return p1.value;
        }
        if time >= x2 && time <= p2.time {
            return p2.value;
        }
        bezier_y_from_x(self.rounding, time, x1, y1, bx, by, x2, y2)
    }

    // getBezierPoint.
    fn bezier_point(&self, index: usize) -> (f64, f32) {
        let (x1, y1) = (self.time(index), self.value(index));
        let (x2, y2) = (self.time(index + 1), self.value(index + 1));
        let c = (self.points[index].curve * 2.0).clamp(-1.0, 1.0);
        let run = x2 - x1;
        let xc = x1 + run / 2.0;
        let x = xc - run / 2.0 * f64::from(-c);
        // `yc - rise / 2 * -c` is `yc + rise / 2 * c` to the bit (a negation
        // is exact), which is how clang fuses it.
        let r = self.rounding;
        if y2 > y1 {
            let rise = y2 - y1;
            let yc = y1 + rise / 2.0;
            (x, r.mul_add32(rise / 2.0, -c, yc))
        } else {
            let rise = y1 - y2;
            let yc = y2 + rise / 2.0;
            (x, r.mul_add32(rise / 2.0, c, yc))
        }
    }

    // getBezierEnds.
    fn bezier_ends(&self, index: usize) -> (f64, f32, f64, f32) {
        let (x1, y1) = (self.time(index), self.value(index));
        let (x2, y2) = (self.time(index + 1), self.value(index + 1));
        let c = self.points[index].curve;
        let minic = (c.abs() - 0.5) * 2.0;
        let run = f64::from(minic) * (x2 - x1);
        let rise = minic * if y2 > y1 { y2 - y1 } else { y1 - y2 };
        if c > 0.0 {
            (x1 + run, y1, x2, if y1 < y2 { y2 - rise } else { y2 + rise })
        } else {
            (x1, if y1 < y2 { y1 + rise } else { y1 - rise }, x2 - run, y2)
        }
    }
}

// AutomationCurve::getBezierYFromX. Fused as clang fuses it: each sum takes
// its first product into the add, and `b * b - 4 * a * c` is
// `b * b + (a * -4) * c`.
#[allow(clippy::too_many_arguments)]
fn bezier_y_from_x(r: Rounding, x: f64, x1: f64, y1: f32, xb: f64, yb: f32, x2: f64, y2: f32) -> f32 {
    if x1 == x2 || y1 == y2 {
        return y1;
    }
    let a = r.mul_add64(-2.0, xb, x1) + x2;
    let b = r.mul_add64(-2.0, x1, 2.0 * xb);
    let c = x1 - x;
    let t = if a == 0.0 {
        -c / b
    } else {
        let root = r.mul_add64(b, b, (a * -4.0) * c).sqrt();
        let t = (-b + root) / (2.0 * a);
        if !(0.0..=1.0).contains(&t) { (-b - root) / (2.0 * a) } else { t }
    };
    let u = 1.0 - t;
    r.mul_add64(t * t, f64::from(y2), r.mul_add64(u * u, f64::from(y1), 2.0 * t * u * f64::from(yb))) as f32
}

// libc++'s std::lerp for floats, which tracktion's playback uses.
fn lerp(r: Rounding, a: f32, b: f32, t: f32) -> f32 {
    if (a <= 0.0 && b >= 0.0) || (a >= 0.0 && b <= 0.0) {
        return r.mul_add32(t, b, (1.0 - t) * a);
    }
    if t == 1.0 {
        return b;
    }
    let x = r.mul_add32(t, b - a, a);
    if (t > 1.0) == (b > a) { b.max(x) } else { x.min(b) }
}

/// A parameter's automation as it plays: tracktion's AutomationIterator.
#[derive(Clone)]
pub struct Automation {
    points: Vec<(f64, f32)>,
    index: Option<usize>,
    value: f32,
    last_time: Option<f64>,
    rounding: Rounding,
}

impl Automation {
    /// The curve `points` (song beats, in order) of a parameter whose values
    /// span `range`, with `seconds` the song's time of a beat. None when it
    /// has no points: tracktion leaves such a parameter alone.
    pub fn new(points: &[AutoPoint], range: f32, seconds: impl Fn(f64) -> f64) -> Option<Automation> {
        Self::with_rounding(points, range, seconds, Rounding::Separate)
    }

    /// `new`, rounding as `rounding` says.
    pub fn with_rounding(points: &[AutoPoint], range: f32, seconds: impl Fn(f64) -> f64, rounding: Rounding) -> Option<Automation> {
        if points.is_empty() {
            return None;
        }
        let curve = Curve { points: points.iter().map(|p| Point { time: seconds(p.beat), value: p.value, curve: p.curve }).collect(), rounding };
        Some(Automation { points: interpolate(&curve, range), index: None, value: 0.0, last_time: None, rounding })
    }

    /// The steps it was sampled into: (seconds, value).
    #[cfg(test)]
    pub(crate) fn steps(&self) -> &[(f64, f32)] {
        &self.points
    }

    /// Whether the steps it was sampled into are too few to follow (one):
    /// tracktion then leaves the parameter at the curve's first value
    /// (AutomationIterator::isEmpty, updateToFollowCurve).
    pub fn is_constant(&self) -> bool {
        self.points.len() <= 1
    }

    /// The value at `time` seconds: AutomationCurveSource::setPosition, which
    /// moves only when the time does, and setPositionInterpolated.
    pub fn value_at(&mut self, time: f64) -> f32 {
        if self.last_time.replace(time) == Some(time) {
            return self.value;
        }
        let new_index = self.update_index(time);
        if self.index != Some(new_index) {
            self.index = Some(new_index);
            self.value = self.points[new_index].1;
        }
        if time >= self.points[0].0 && new_index < self.points.len() - 1 {
            let (t1, v1) = self.points[new_index];
            let (t2, v2) = self.points[new_index + 1];
            self.value = lerp(self.rounding, v1, v2, ((time - t1) / (t2 - t1)) as f32);
        }
        self.value
    }

    // AutomationIterator::updateIndex.
    fn update_index(&self, time: f64) -> usize {
        let mut i = self.index.filter(|&i| i < self.points.len()).unwrap_or(0);
        if i > 0 && self.points[i].0 >= time {
            i -= 1;
            while i > 0 && self.points[i].0 >= time {
                i -= 1;
            }
        } else {
            while i < self.points.len() - 1 && self.points[i + 1].0 < time {
                i += 1;
            }
        }
        i
    }
}

// AutomationIterator::interpolate: the curve every 10 ms from 0 to a second
// past its last point, keeping a step where the value moved enough or a new
// segment began.
fn interpolate(curve: &Curve, range: f32) -> Vec<(f64, f32)> {
    let delta = 1.0 / 100.0;
    let min_value_delta = f64::from(range) / 256.0;
    let n = curve.points.len();
    let mut points: Vec<(f64, f32)> = Vec::new();

    let mut curve_index = 0usize;
    let mut last_curve_index: Option<usize> = None;
    let mut t = 0.0f64;
    let mut last_value = 1.0e10f32;
    let last_time = curve.time(n - 1) + 1.0;
    let mut t1 = 0.0f64;
    let mut t2 = curve.time(0);
    let mut v1 = curve.value_at(0.0);
    let mut v2 = v1;
    let mut vp = v2;
    let mut c = 0.0f32;
    let mut bp = (0.0f64, 0.0f32);
    let mut ends = (0.0f64, 0.0f32, 0.0f64, 0.0f32);

    while t < last_time {
        while t >= t2 {
            if curve_index >= n - 1 {
                t1 = t2;
                v1 = v2;
                t2 = last_time;
                break;
            }
            t1 = t2;
            v1 = v2;
            c = curve.points[curve_index].curve;
            if c != 0.0 {
                bp = curve.bezier_point(curve_index);
                if !(-0.5..=0.5).contains(&c) {
                    ends = curve.bezier_ends(curve_index);
                }
            }
            curve_index += 1;
            t2 = curve.time(curve_index);
            v2 = curve.value(curve_index);
        }

        let mut v = v2;
        if t2 != t1 {
            if c == 0.0 {
                v = curve.rounding.mul_add32(v2 - v1, ((t - t1) / (t2 - t1)) as f32, v1);
            } else if (-0.5..=0.5).contains(&c) {
                v = bezier_y_from_x(curve.rounding, t, t1, v1, bp.0, bp.1, t2, v2);
            } else {
                let (x1, y1, x2, y2) = ends;
                v = if t >= t1 && t <= x1 {
                    v1
                } else if t >= x2 && t <= t2 {
                    v2
                } else {
                    bezier_y_from_x(curve.rounding, t, x1, y1, bp.0, bp.1, x2, y2)
                };
            }
        }

        if f64::from((v - last_value).abs()) >= min_value_delta || Some(curve_index) != last_curve_index {
            if let Some(&(last, _)) = points.last()
                && t - last > delta * 10.0
            {
                points.push((t - delta, vp));
            }
            points.push((t, v));
            last_value = v;
            last_curve_index = Some(curve_index);
        }
        vp = v;
        t += delta;
    }
    points
}

#[cfg(test)]
mod tests {
    use super::*;

    fn at(beat: f64, value: f32) -> AutoPoint {
        AutoPoint { beat, value, curve: 0.0 }
    }

    #[test]
    fn holds_the_first_value_before_and_the_last_after() {
        let mut a = Automation::new(&[at(1.0, 0.25), at(2.0, 0.75)], 1.0, |b| b).unwrap();
        assert_eq!(a.value_at(-0.5), 0.25);
        assert_eq!(a.value_at(0.5), 0.25);
        assert_eq!(a.value_at(5.0), 0.75);
    }

    #[test]
    fn follows_a_line_between_points() {
        let mut a = Automation::new(&[at(0.0, 0.0), at(1.0, 1.0)], 1.0, |b| b).unwrap();
        assert!((a.value_at(0.5) - 0.5).abs() < 0.01);
        assert!((a.value_at(0.25) - 0.25).abs() < 0.01);
    }

    #[test]
    fn steps_where_two_points_share_a_time() {
        let mut a = Automation::new(&[at(1.0, 0.8), at(1.0, 0.0), at(2.0, 0.0), at(2.0, 0.8)], 1.0, |b| b).unwrap();
        assert_eq!(a.value_at(0.5), 0.8);
        assert_eq!(a.value_at(1.5), 0.0);
        assert_eq!(a.value_at(3.5), 0.8);
    }

    #[test]
    fn has_nothing_to_play_without_points() {
        assert!(Automation::new(&[], 1.0, |b| b).is_none());
    }
}
