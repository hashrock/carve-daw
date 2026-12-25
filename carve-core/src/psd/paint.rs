//! The layers put together, a band of rows at a time: a picture of any size
//! takes the memory of a few bands, however many layers are shown.
//!
//! A group that does not pass through is put together by itself and then
//! blended as one picture; layers clipped to the one below them colour it
//! and never reach past it, as Photoshop has it ("blend clipped layers as
//! group", which is how it saves unless told otherwise).

use super::blend::Mode;
use super::read::{Layer, Mask, Psd, Rect};

/// The stretch of the canvas to paint.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Area {
    pub left: usize,
    pub top: usize,
    pub width: usize,
    pub height: usize,
}

const BAND: usize = 64;
/// Photoshop stops at ten groups in one another.
const DEEPEST: usize = 24;

/// A colour, not multiplied by how opaque it is, and that.
type Pixel = [f32; 4];

/// Part of a band: `pixels` are its rows, `width` of the band's columns from
/// `left` on, from its row `top` on.
struct Patch {
    left: usize,
    top: usize,
    width: usize,
    pixels: Vec<Pixel>,
}

struct Painter<'a> {
    psd: &'a Psd,
    shown: &'a [bool],
    /// What is in each group, from the back.
    inside: Vec<Vec<usize>>,
    band: Area,
}

impl Psd {
    /// `area` of the picture with these layers shown, each pixel a native
    /// 0xAARRGGBB multiplied by its alpha, in sRGB. Outside the canvas there
    /// is nothing. Layers `shown` is too short to name are not.
    pub fn paint(&self, shown: &[bool], area: Area) -> Vec<u32> {
        let mut out = vec![0; area.width * area.height];
        if area.width == 0 {
            return out;
        }

        let mut inside = vec![Vec::new(); self.layers.len()];
        let mut roots = Vec::new();
        for (i, layer) in self.layers.iter().enumerate() {
            match layer.parent {
                Some(group) => inside[group].push(i),
                None => roots.push(i),
            }
        }

        let mut painter = Painter { psd: self, shown, inside, band: area };
        for (i, rows) in out.chunks_mut(area.width * BAND).enumerate() {
            painter.band = Area { top: area.top + i * BAND, height: rows.len() / area.width, ..area };
            let mut canvas = vec![[0.0; 4]; rows.len()];
            painter.list(&roots, &mut canvas, 0);
            self.finish(&canvas, rows);
        }
        out
    }

    fn finish(&self, canvas: &[Pixel], out: &mut [u32]) {
        // Drawings are flat: most pixels are the colour of the one before.
        let (mut last, mut packed) = ([0.0; 4], 0);
        for (pixel, out) in canvas.iter().zip(out) {
            if *pixel != last {
                let [r, g, b, a] = *pixel;
                let rgb = match &self.profile {
                    Some(profile) if a > 0.0 => profile.apply([r, g, b]),
                    _ => [r, g, b],
                };
                let byte = |v: f32| (v.clamp(0.0, 1.0) * 255.0 + 0.5) as u32;
                last = *pixel;
                packed = byte(a) << 24 | byte(rgb[0] * a) << 16 | byte(rgb[1] * a) << 8 | byte(rgb[2] * a);
            }
            *out = packed;
        }
    }
}

impl Painter<'_> {
    fn is_shown(&self, i: usize) -> bool {
        self.shown.get(i).copied().unwrap_or(false)
    }

    fn list(&self, layers: &[usize], canvas: &mut [Pixel], depth: usize) {
        if depth > DEEPEST {
            return;
        }
        let mut at = 0;
        while at < layers.len() {
            let base = layers[at];
            let clipped = layers[at + 1..].iter().take_while(|&&i| self.psd.layers[i].clipped).count();
            let on_it = &layers[at + 1..at + 1 + clipped];
            at += 1 + clipped;

            if !self.is_shown(base) {
                continue;
            }
            let layer = &self.psd.layers[base];

            if on_it.iter().any(|&i| self.is_shown(i)) {
                let Some(mut patch) = self.content(base, depth) else { continue };
                for &i in on_it.iter().filter(|&&i| self.is_shown(i)) {
                    if let Some(over) = self.content(i, depth) {
                        colour(&mut patch, &over, &self.psd.layers[i]);
                    }
                }
                self.over(canvas, &patch, layer);
            } else if layer.is_group && layer.mode == Mode::PassThrough {
                self.pass_through(base, canvas, depth);
            } else if let Some(patch) = self.content(base, depth) {
                self.over(canvas, &patch, layer);
            }
        }
    }

    /// What is in the group painted straight onto what is behind it, as much
    /// of the difference as the group's own opacity and mask let through.
    fn pass_through(&self, group: usize, canvas: &mut [Pixel], depth: usize) {
        let layer = &self.psd.layers[group];

        if layer.opacity >= 1.0 && layer.mask.is_none() {
            self.list(&self.inside[group], canvas, depth + 1);
            return;
        }

        let before = canvas.to_vec();
        self.list(&self.inside[group], canvas, depth + 1);
        let mask = layer.mask.as_ref().map(|m| self.mask(m, 0, 0, self.band.width, self.band.height));
        for (i, (now, was)) in canvas.iter_mut().zip(&before).enumerate() {
            let part = layer.opacity * mask.as_ref().map_or(1.0, |m| f32::from(m[i]) / 255.0);
            let alpha = was[3] + (now[3] - was[3]) * part;
            for c in 0..3 {
                let mixed = was[c] * was[3] * (1.0 - part) + now[c] * now[3] * part;
                now[c] = if alpha > 0.0 { mixed / alpha } else { 0.0 };
            }
            now[3] = alpha;
        }
    }

    /// A layer's or a group's own picture in this band, masked, before its
    /// opacity and its blend mode. None where it has nothing here.
    fn content(&self, i: usize, depth: usize) -> Option<Patch> {
        let layer = &self.psd.layers[i];
        let band = self.band;

        let mut patch = if layer.is_group {
            let mut pixels = vec![[0.0; 4]; band.width * band.height];
            self.list(&self.inside[i], &mut pixels, depth + 1);
            Patch { left: 0, top: 0, width: band.width, pixels }
        } else {
            self.pixels(layer)?
        };

        if let Some(mask) = &layer.mask {
            let height = patch.pixels.len() / patch.width;
            let mask = self.mask(mask, patch.left, patch.top, patch.width, height);
            for (pixel, mask) in patch.pixels.iter_mut().zip(mask) {
                pixel[3] *= f32::from(mask) / 255.0;
            }
        }
        Some(patch)
    }

    fn pixels(&self, layer: &Layer) -> Option<Patch> {
        let (rect, band) = (layer.rect, self.band);
        let (left, right) = overlap(rect.left, rect.right, band.left, band.width)?;
        let (top, bottom) = overlap(rect.top, rect.bottom, band.top, band.height)?;
        let (width, height) = (right - left, bottom - top);
        let part = within(rect, left, top, width, height);

        let mut pixels = vec![[0.0, 0.0, 0.0, 1.0]; width * height];
        let mut bytes = vec![0; width * height];
        for (channel, plane) in layer.planes.iter().enumerate() {
            if let Some(plane) = plane {
                bytes.fill(0);
                plane.unpack(self.psd, rect, part, &mut bytes);
                for (pixel, &byte) in pixels.iter_mut().zip(&bytes) {
                    pixel[channel] = f32::from(byte) / 255.0;
                }
            }
        }
        Some(Patch { left: left - band.left, top: top - band.top, width, pixels })
    }

    /// The mask over a patch of the band.
    fn mask(&self, mask: &Mask, left: usize, top: usize, width: usize, height: usize) -> Vec<u8> {
        let mut out = vec![mask.outside; width * height];
        let (rect, left, top) = (mask.rect, self.band.left + left, self.band.top + top);

        if let (Some(plane), Some((x0, x1)), Some((y0, y1))) =
            (mask.plane, overlap(rect.left, rect.right, left, width), overlap(rect.top, rect.bottom, top, height))
        {
            let wide = x1 - x0;
            let mut inner = vec![0; wide * (y1 - y0)];
            plane.unpack(self.psd, rect, within(rect, x0, y0, wide, y1 - y0), &mut inner);
            for (row, from) in inner.chunks_exact(wide).enumerate() {
                let at = (y0 - top + row) * width + x0 - left;
                out[at..at + wide].copy_from_slice(from);
            }
        }
        if mask.inverted {
            out.iter_mut().for_each(|v| *v = 255 - *v);
        }
        out
    }

    fn over(&self, canvas: &mut [Pixel], patch: &Patch, layer: &Layer) {
        for (row, pixels) in patch.pixels.chunks_exact(patch.width).enumerate() {
            let at = (patch.top + row) * self.band.width + patch.left;
            for (under, source) in canvas[at..at + patch.width].iter_mut().zip(pixels) {
                let alpha = source[3] * layer.opacity;
                if alpha <= 0.0 {
                    continue;
                }
                let (behind, colour) = (under[3], [source[0], source[1], source[2]]);
                if (alpha >= 1.0 && layer.mode == Mode::Normal) || behind <= 0.0 {
                    *under = [colour[0], colour[1], colour[2], alpha];
                    continue;
                }
                let made = layer.mode.blend([under[0], under[1], under[2]], colour);
                let whole = alpha + behind - alpha * behind;
                for c in 0..3 {
                    under[c] = (alpha * (1.0 - behind) * colour[c] + alpha * behind * made[c]
                                + (1.0 - alpha) * behind * under[c]) / whole;
                }
                under[3] = whole;
            }
        }
    }
}

/// `over` clipped to `base`: its colours change, where it is does not.
fn colour(base: &mut Patch, over: &Patch, layer: &Layer) {
    let (base_rows, over_rows) = (base.pixels.len() / base.width, over.pixels.len() / over.width);
    let (left, right) = (base.left.max(over.left), (base.left + base.width).min(over.left + over.width));
    for y in base.top.max(over.top)..(base.top + base_rows).min(over.top + over_rows) {
        for x in left..right {
            let source = over.pixels[(y - over.top) * over.width + x - over.left];
            let under = &mut base.pixels[(y - base.top) * base.width + x - base.left];
            let alpha = source[3] * layer.opacity;
            let made = layer.mode.blend([under[0], under[1], under[2]], [source[0], source[1], source[2]]);
            for c in 0..3 {
                under[c] += (made[c] - under[c]) * alpha;
            }
        }
    }
}

/// Where `from..to` and `start..start + length` meet, on the canvas.
fn overlap(from: i32, to: i32, start: usize, length: usize) -> Option<(usize, usize)> {
    let (from, to) = (i64::from(from).max(start as i64), i64::from(to).min((start + length) as i64));
    (from < to).then_some((from as usize, to as usize))
}

/// A stretch of the canvas that is inside `rect`, counted from its corner.
fn within(rect: Rect, left: usize, top: usize, width: usize, height: usize) -> Area {
    let from = |at: usize, corner: i32| (at as i64 - i64::from(corner)) as usize;
    Area { left: from(left, rect.left), top: from(top, rect.top), width, height }
}
