//! The file's structure: its header, its colour profile and its layers. The
//! pixels stay packed until they are painted (Plane).

use super::blend::Mode;
use super::colour::Profile;
use super::paint::Area;

/// What a file has that is not drawn, or not as Photoshop would: bits.
pub mod unsupported {
    pub const ADJUSTMENT: u32 = 1;
    pub const EFFECTS: u32 = 2;
    pub const FILL: u32 = 4;
    pub const DISSOLVE: u32 = 8;
    pub const COMPRESSION: u32 = 16;
}

/// The most pixels a canvas may have: four times a 4K one. A few bytes of
/// header can claim ninety billion.
const MAX_CANVAS: u64 = 40_000_000;
/// The format's own limit on a side is higher (300 000 in a .psb).
const MAX_SIDE: u32 = 30_000;
/// More than any drawing has, and few enough to walk for every frame.
const MAX_LAYERS: usize = 8_000;

/// One channel of a layer, still packed: where in the file its rows are.
#[derive(Clone, Copy, Debug)]
pub struct Plane {
    pub(super) compression: u16,
    pub(super) start: usize,
    pub(super) end: usize,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Rect {
    pub top: i32,
    pub left: i32,
    pub bottom: i32,
    pub right: i32,
}

impl Rect {
    pub fn width(&self) -> usize {
        (i64::from(self.right) - i64::from(self.left)).clamp(0, i64::from(u32::MAX)) as usize
    }

    pub fn height(&self) -> usize {
        (i64::from(self.bottom) - i64::from(self.top)).clamp(0, i64::from(u32::MAX)) as usize
    }
}

#[derive(Clone, Debug)]
pub(super) struct Mask {
    pub rect: Rect,
    /// Outside the rectangle.
    pub outside: u8,
    pub inverted: bool,
    pub plane: Option<Plane>,
}

/// A layer or a group of them.
#[derive(Clone, Debug)]
pub struct Layer {
    /// As the file has it: UTF-8, or, when `name_is_utf8` is false, in the
    /// code page of whoever wrote it, which the file does not say.
    pub name: Vec<u8>,
    pub name_is_utf8: bool,
    /// The group it is in, which comes after everything in it.
    pub parent: Option<usize>,
    pub is_group: bool,
    /// As it was saved.
    pub visible: bool,
    pub rect: Rect,
    /// What of it is not drawn as Photoshop would (`unsupported`).
    pub unsupported: u32,
    pub(super) mode: Mode,
    /// 0..=1, with the fill's.
    pub(super) opacity: f32,
    pub(super) clipped: bool,
    pub(super) mask: Option<Mask>,
    /// Red, green, blue, and how opaque.
    pub(super) planes: [Option<Plane>; 4],
}

/// An opened file. Never changed once made.
pub struct Psd {
    pub(super) bytes: Vec<u8>,
    pub(super) large: bool,
    pub width: u32,
    pub height: u32,
    /// None: the colours are sRGB, or do not say.
    pub profile: Option<Profile>,
    /// From the back to the front, a group after what is in it.
    pub layers: Vec<Layer>,
}

/// Reads forward through a stretch of the file, never past its end.
struct Reader<'a> {
    bytes: &'a [u8],
    at: usize,
    end: usize,
}

const CUT_SHORT: &str = "the file is cut short";

impl<'a> Reader<'a> {
    fn new(bytes: &'a [u8]) -> Self {
        Self { bytes, at: 0, end: bytes.len() }
    }

    fn left(&self) -> usize {
        self.end - self.at
    }

    fn take(&mut self, n: usize) -> Result<&'a [u8], String> {
        if n > self.left() {
            return Err(CUT_SHORT.into());
        }
        let taken = &self.bytes[self.at..self.at + n];
        self.at += n;
        Ok(taken)
    }

    fn array<const N: usize>(&mut self) -> Result<[u8; N], String> {
        let mut out = [0; N];
        out.copy_from_slice(self.take(N)?);
        Ok(out)
    }

    fn u8(&mut self) -> Result<u8, String> {
        Ok(self.array::<1>()?[0])
    }

    fn u16(&mut self) -> Result<u16, String> {
        Ok(u16::from_be_bytes(self.array()?))
    }

    fn i16(&mut self) -> Result<i16, String> {
        Ok(i16::from_be_bytes(self.array()?))
    }

    fn u32(&mut self) -> Result<u32, String> {
        Ok(u32::from_be_bytes(self.array()?))
    }

    fn i32(&mut self) -> Result<i32, String> {
        Ok(i32::from_be_bytes(self.array()?))
    }

    /// A length, in the eight bytes a .psb gives some of them.
    fn length(&mut self, wide: bool) -> Result<usize, String> {
        let n = if wide { u64::from_be_bytes(self.array()?) } else { u64::from(self.u32()?) };
        usize::try_from(n).map_err(|_| CUT_SHORT.into())
    }

    /// The next `n` bytes, to be read by themselves.
    fn part(&mut self, n: usize) -> Result<Reader<'a>, String> {
        let at = self.at;
        self.take(n)?;
        Ok(Reader { bytes: self.bytes, at, end: self.at })
    }

    fn rect(&mut self) -> Result<Rect, String> {
        Ok(Rect { top: self.i32()?, left: self.i32()?, bottom: self.i32()?, right: self.i32()? })
    }
}

/// What a layer's record says of the groups: a group is a run of records
/// between a hidden one that closes it at the back and the group's own.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Divider {
    None,
    Group,
    Bottom,
}

struct Record {
    layer: Layer,
    divider: Divider,
    /// Each channel's id and how many bytes it takes.
    channels: Vec<(i16, usize)>,
}

impl Psd {
    pub fn read(bytes: Vec<u8>) -> Result<Psd, String> {
        let mut r = Reader::new(&bytes);

        if r.take(4).ok() != Some(b"8BPS") {
            return Err("not a Photoshop file".into());
        }
        let large = match r.u16()? {
            1 => false,
            2 => true,
            _ => return Err("not a Photoshop file this can read".into()),
        };
        r.take(6)?;
        let _channels = r.u16()?;
        let (height, width) = (r.u32()?, r.u32()?);
        let (depth, colours) = (r.u16()?, r.u16()?);

        if width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE || u64::from(width) * u64::from(height) > MAX_CANVAS {
            return Err("the picture is too large".into());
        }
        if depth != 8 || colours != 3 {
            return Err("only RGB with 8 bits a channel can be read".into());
        }

        let palette = r.length(false)?;
        r.take(palette)?;
        let resources = r.length(false)?;
        let profile = read_profile(r.part(resources)?);

        let section = r.length(large)?;
        let mut section = r.part(section.min(r.left()))?;
        let layers = if section.left() == 0 { Vec::new() } else { read_layers(&mut section, large)? };

        if layers.is_empty() {
            return Err("the file has no layers".into());
        }

        Ok(Psd { large, width, height, profile, layers, bytes })
    }
}

fn read_profile(mut r: Reader) -> Option<Profile> {
    // '8BIM', an id, a name padded to even, a length and that much, to even.
    while r.left() >= 12 {
        r.take(4).ok()?;
        let id = r.u16().ok()?;
        let name = usize::from(r.u8().ok()?);
        r.take(name | 1).ok()?;
        let length = r.length(false).ok()?;
        let data = r.take(length).ok()?;
        if id == 1039 {
            return Profile::read(data);
        }
        if length % 2 == 1 {
            r.take(1).ok()?;
        }
    }
    None
}

fn read_layers(section: &mut Reader, large: bool) -> Result<Vec<Layer>, String> {
    let length = section.length(large)?;
    let mut r = section.part(length.min(section.left()))?;

    if r.left() < 2 {
        return Ok(Vec::new());
    }

    // Negative: the first alpha channel is the merged picture's own.
    let count = usize::from(r.i16()?.unsigned_abs());

    if count > MAX_LAYERS {
        return Err("the file has too many layers".into());
    }

    let mut records = Vec::new();
    for _ in 0..count {
        records.push(read_record(&mut r, large)?);
    }

    // The pixels of every record follow the last of them, in the same order.
    for record in &mut records {
        for &(id, length) in &record.channels {
            let mut data = r.part(length.min(r.left()))?;
            let plane = if data.left() < 2 {
                None
            } else {
                let compression = data.u16()?;
                if compression > 1 {
                    record.layer.unsupported |= unsupported::COMPRESSION;
                }
                Some(Plane { compression, start: data.at, end: data.end })
            };
            match id {
                0..=2 => record.layer.planes[id as usize] = plane,
                -1 => record.layer.planes[3] = plane,
                // -3 is the mask as drawn when -2 is that and a path together.
                -2 => {
                    if let Some(mask) = &mut record.layer.mask {
                        mask.plane = plane;
                    }
                }
                _ => {}
            }
        }
    }

    Ok(nest(records))
}

/// The records as layers in their groups. The file has them from the back:
/// a group's hidden end, what is in it, then the group itself.
fn nest(records: Vec<Record>) -> Vec<Layer> {
    let mut layers: Vec<Layer> = Vec::new();
    // For each group still open, the first of what is in it.
    let mut open: Vec<usize> = Vec::new();

    for Record { layer, divider, .. } in records {
        match divider {
            Divider::Bottom => open.push(layers.len()),
            Divider::None => layers.push(layer),
            Divider::Group => {
                // One that nothing opened holds nothing.
                let first = open.pop().unwrap_or(layers.len());
                let group = layers.len();
                for child in &mut layers[first..] {
                    child.parent.get_or_insert(group);
                }
                layers.push(layer);
            }
        }
    }
    layers
}

fn read_record(r: &mut Reader, large: bool) -> Result<Record, String> {
    let rect = r.rect()?;
    let mut channels = Vec::new();
    for _ in 0..r.u16()? {
        channels.push((r.i16()?, r.length(large)?));
    }
    r.take(4)?;
    let mut key: [u8; 4] = r.array()?;
    let opacity = r.u8()?;
    let clipped = r.u8()? != 0;
    let flags = r.u8()?;
    r.take(1)?;

    let extra = r.length(false)?;
    let mut extra = r.part(extra)?;

    let mask = {
        let length = extra.length(false)?;
        read_mask(extra.part(length)?)
    };
    let ranges = extra.length(false)?;
    extra.take(ranges)?;

    // Padded to four bytes, its length's own with it.
    let length = usize::from(extra.u8()?);
    let mut name = extra.take(length)?.to_vec();
    extra.take(((length + 4) & !3) - 1 - length)?;

    let mut layer = Layer {
        name: Vec::new(),
        name_is_utf8: false,
        parent: None,
        is_group: false,
        visible: flags & 2 == 0,
        rect,
        unsupported: 0,
        mode: Mode::Normal,
        opacity: f32::from(opacity) / 255.0,
        clipped,
        mask,
        planes: [None; 4],
    };
    let mut divider = Divider::None;

    while extra.left() >= 12 {
        let signature = extra.take(4)?;
        if signature != b"8BIM" && signature != b"8B64" {
            break;
        }
        let tag: [u8; 4] = extra.array()?;
        let wide = large && matches!(&tag, b"LMsk" | b"Lr16" | b"Lr32" | b"Layr" | b"Mt16" | b"Mt32" | b"Mtrn" | b"Alph"
                                           | b"FMsk" | b"lnk2" | b"FEid" | b"FXid" | b"PxSD");
        let length = extra.length(wide)?;
        let mut data = extra.part(length.min(extra.left()))?;

        match &tag {
            b"luni" => {
                let units = data.length(false)?.min(data.left() / 2);
                let units: Vec<u16> = data.take(units * 2)?.as_chunks().0.iter().map(|&c| u16::from_be_bytes(c)).collect();
                let unicode = String::from_utf16_lossy(&units);
                name = unicode.trim_end_matches('\0').as_bytes().to_vec();
                layer.name_is_utf8 = true;
            }
            b"lsct" | b"lsdk" => {
                divider = match data.u32()? {
                    1 | 2 => Divider::Group,
                    3 => Divider::Bottom,
                    _ => Divider::None,
                };
                if divider == Divider::Group && data.left() >= 8 {
                    data.take(4)?;
                    key = data.array()?;
                }
            }
            b"iOpa" => layer.opacity *= f32::from(data.u8()?) / 255.0,
            b"levl" | b"curv" | b"hue " | b"hue2" | b"brit" | b"blnc" | b"blwh" | b"phfl" | b"mixr" | b"clrL" | b"nvrt"
            | b"post" | b"thrs" | b"selc" | b"grdm" | b"expA" | b"vibA" => layer.unsupported |= unsupported::ADJUSTMENT,
            // Written for a layer with none, too: the switch for all of them
            // is some way in, and only a warning hangs on it.
            b"lfx2" | b"lmfx" => layer.unsupported |= unsupported::EFFECTS,
            b"SoCo" | b"GdFl" | b"PtFl" => layer.unsupported |= unsupported::FILL,
            _ => {}
        }

        // Padded, but by how much depends on who wrote it: to the next of
        // these signatures, at most three bytes on.
        for _ in 0..3 {
            if extra.left() < 4 || extra.bytes[extra.at..].starts_with(b"8B") {
                break;
            }
            extra.take(1)?;
        }
    }

    if !layer.name_is_utf8 && name.is_ascii() {
        layer.name_is_utf8 = true;
    }
    layer.name = name;
    layer.is_group = divider == Divider::Group;
    if &key == b"diss" {
        layer.unsupported |= unsupported::DISSOLVE;
    }
    layer.mode = Mode::from_key(key);
    // A group passes through only where it is one.
    if !layer.is_group && layer.mode == Mode::PassThrough {
        layer.mode = Mode::Normal;
    }

    Ok(Record { layer, divider, channels })
}

fn read_mask(mut r: Reader) -> Option<Mask> {
    let rect = r.rect().ok()?;
    let outside = r.u8().ok()?;
    let flags = r.u8().ok()?;

    if flags & 2 != 0 {
        return None;
    }
    Some(Mask { rect, outside, inverted: flags & 4 != 0, plane: None })
}

impl Plane {
    /// `part` of this channel, counted from the corner of `rect`, which the
    /// whole of it fills: one byte a pixel. What the file does not have is
    /// left as it is.
    pub(super) fn unpack(&self, psd: &Psd, rect: Rect, part: Area, out: &mut [u8]) {
        let (width, height) = (rect.width(), rect.height());
        let Area { left, top: from, width: wide, .. } = part;
        let data = &psd.bytes[self.start..self.end];
        if wide == 0 || width == 0 {
            return;
        }

        match self.compression {
            0 => {
                for (row, out) in out.chunks_exact_mut(wide).enumerate() {
                    let start = (from + row).saturating_mul(width).saturating_add(left);
                    let Some(have) = data.get(start..) else { return };
                    let n = have.len().min(wide);
                    out[..n].copy_from_slice(&have[..n]);
                }
            }
            1 => {
                // Every row's length first, then the rows.
                let size = if psd.large { 4 } else { 2 };
                let length = |row: usize| {
                    data.get(row * size..(row + 1) * size).map(|b| b.iter().fold(0usize, |n, &b| n << 8 | usize::from(b)))
                };
                let Some(table) = height.checked_mul(size).filter(|&t| t <= data.len()) else { return };
                let mut at = table;
                for row in 0..from {
                    at = at.saturating_add(length(row).unwrap_or(0));
                }
                for (row, out) in out.chunks_exact_mut(wide).enumerate() {
                    let packed = length(from + row).unwrap_or(0);
                    let end = at.saturating_add(packed).min(data.len());
                    if at < end {
                        unpack_row(&data[at..end], left, out);
                    }
                    at = at.saturating_add(packed);
                }
            }
            _ => {}
        }
    }
}

/// One row of PackBits, from its column `left` on.
fn unpack_row(mut packed: &[u8], left: usize, out: &mut [u8]) {
    let end = left + out.len();
    let mut x = 0;

    while let Some((&head, rest)) = packed.split_first() {
        if x >= end {
            return;
        }
        packed = rest;
        let run = usize::from(head);
        match head {
            128 => {}
            0..=127 => {
                let n = (run + 1).min(packed.len());
                let (from, to) = (x.max(left), (x + n).min(end));
                if from < to {
                    out[from - left..to - left].copy_from_slice(&packed[from - x..to - x]);
                }
                packed = &packed[n..];
                x += n;
            }
            _ => {
                let Some((&value, rest)) = packed.split_first() else { return };
                packed = rest;
                let n = 257 - run;
                let (from, to) = (x.max(left), (x + n).min(end));
                if from < to {
                    out[from - left..to - left].fill(value);
                }
                x += n;
            }
        }
    }
}
