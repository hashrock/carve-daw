//! On files put together here, small enough to work out by hand: none of the
//! ones singers are drawn in may be handed on.

use super::*;

type Rgba = [u8; 4];

const RED: Rgba = [255, 0, 0, 255];
const GREEN: Rgba = [0, 255, 0, 255];
const BLUE: Rgba = [0, 0, 255, 255];

#[derive(Clone, Copy, PartialEq)]
enum Packing {
    Raw,
    Rle,
}

/// A layer to write: one colour over a rectangle.
#[derive(Clone)]
struct Drawn {
    name: Vec<u8>,
    unicode: bool,
    rect: Rect4,
    colour: Rgba,
    key: [u8; 4],
    opacity: u8,
    fill: Option<u8>,
    clipped: bool,
    visible: bool,
    /// Its rectangle, what is inside it, what is outside, and the flags.
    mask: Option<(Rect4, u8, u8, u8)>,
    /// lsct's kind, and the group's blend mode.
    divider: Option<(u32, [u8; 4])>,
    extra: Vec<(&'static [u8; 4], Vec<u8>)>,
}

/// Top, left, bottom, right.
type Rect4 = [i32; 4];

fn drawn(name: &str, rect: Rect4, colour: Rgba) -> Drawn {
    Drawn {
        name: name.into(),
        unicode: true,
        rect,
        colour,
        key: *b"norm",
        opacity: 255,
        fill: None,
        clipped: false,
        visible: true,
        mask: None,
        divider: None,
        extra: Vec::new(),
    }
}

/// A group of them, as the records it takes, from the back.
fn group(name: &str, key: &[u8; 4], inside: Vec<Drawn>) -> Vec<Drawn> {
    let mut bottom = drawn("</Layer group>", [0; 4], [0; 4]);
    bottom.divider = Some((3, *b"norm"));
    let mut top = drawn(name, [0; 4], [0; 4]);
    top.divider = Some((1, *key));
    std::iter::once(bottom).chain(inside).chain(std::iter::once(top)).collect()
}

struct File {
    size: (u32, u32),
    large: bool,
    packing: Packing,
    icc: Vec<u8>,
    layers: Vec<Drawn>,
}

fn file(layers: Vec<Drawn>) -> File {
    File { size: (4, 4), large: false, packing: Packing::Rle, icc: Vec::new(), layers }
}

impl File {
    fn length(&self, n: usize) -> Vec<u8> {
        if self.large { (n as u64).to_be_bytes().to_vec() } else { (n as u32).to_be_bytes().to_vec() }
    }

    fn plane(&self, rect: Rect4, value: u8) -> Vec<u8> {
        let (height, width) = ((rect[2] - rect[0]) as usize, (rect[3] - rect[1]) as usize);
        match self.packing {
            Packing::Raw => [vec![0, 0], vec![value; width * height]].concat(),
            Packing::Rle => {
                // A row as a byte by itself, a no-op, then a run of the rest.
                let row = if width > 2 { vec![0, value, 128, (258 - width) as u8, value] } else { [vec![width as u8 - 1], vec![value; width]].concat() };
                let size = if self.large { (row.len() as u32).to_be_bytes().to_vec() } else { (row.len() as u16).to_be_bytes().to_vec() };
                [vec![0, 1], size.repeat(height), row.repeat(height)].concat()
            }
        }
    }

    fn bytes(&self) -> Vec<u8> {
        let rect = |r: Rect4| r.iter().flat_map(|v| v.to_be_bytes()).collect::<Vec<_>>();
        let mut records = Vec::new();
        let mut pixels = Vec::new();

        for layer in &self.layers {
            let mut channels = Vec::new();
            if layer.rect != [0; 4] {
                for (id, value) in [(-1i16, layer.colour[3]), (0, layer.colour[0]), (1, layer.colour[1]), (2, layer.colour[2])] {
                    channels.push((id, self.plane(layer.rect, value)));
                }
            }
            if let Some((r, inside, ..)) = layer.mask {
                channels.push((-2, self.plane(r, inside)));
            }
            records.extend(rect(layer.rect));
            records.extend((channels.len() as u16).to_be_bytes());
            for (id, data) in &channels {
                records.extend(id.to_be_bytes());
                records.extend(self.length(data.len()));
                pixels.extend(data);
            }
            records.extend(b"8BIM");
            records.extend(layer.key);
            records.extend([layer.opacity, layer.clipped.into(), if layer.visible { 0 } else { 2 }, 0]);

            let mut extra = match layer.mask {
                Some((r, _, outside, flags)) => [20u32.to_be_bytes().to_vec(), rect(r), vec![outside, flags, 0, 0]].concat(),
                None => vec![0; 4],
            };
            extra.extend([0; 4]);
            let plain = if layer.unicode { &b"?"[..] } else { &layer.name };
            extra.push(plain.len() as u8);
            extra.extend(plain);
            while !(extra.len() - if layer.mask.is_some() { 24 } else { 4 }).is_multiple_of(4) {
                extra.push(0);
            }
            let mut blocks = layer.extra.clone();
            if layer.unicode {
                let units: Vec<u16> = std::str::from_utf8(&layer.name).unwrap().encode_utf16().collect();
                let text = units.iter().flat_map(|u| u.to_be_bytes());
                blocks.push((b"luni", (units.len() as u32).to_be_bytes().into_iter().chain(text).collect()));
            }
            if let Some((kind, key)) = layer.divider {
                blocks.push((b"lsct", [&kind.to_be_bytes()[..], b"8BIM", &key].concat()));
            }
            if let Some(fill) = layer.fill {
                blocks.push((b"iOpa", vec![fill, 0, 0, 0]));
            }
            for (tag, data) in blocks {
                extra.extend(b"8BIM");
                extra.extend(tag);
                extra.extend((data.len() as u32).to_be_bytes());
                extra.extend(&data);
                extra.extend(vec![0; data.len() % 2]);
            }
            records.extend((extra.len() as u32).to_be_bytes());
            records.extend(extra);
        }

        let info = [(self.layers.len() as i16).to_be_bytes().to_vec(), records, pixels].concat();
        let section = [self.length(info.len()), info].concat();
        let resources = if self.icc.is_empty() {
            Vec::new()
        } else {
            [&b"8BIM"[..], &1039u16.to_be_bytes(), &[0, 0], &(self.icc.len() as u32).to_be_bytes(), &self.icc].concat()
        };
        [
            &b"8BPS"[..],
            &(if self.large { 2u16 } else { 1 }).to_be_bytes(),
            &[0; 6],
            &3u16.to_be_bytes(),
            &self.size.1.to_be_bytes(),
            &self.size.0.to_be_bytes(),
            &8u16.to_be_bytes(),
            &3u16.to_be_bytes(),
            &[0; 4],
            &(resources.len() as u32).to_be_bytes(),
            &resources,
            &self.length(section.len()),
            &section,
        ]
        .concat()
    }

    fn open(&self) -> Psd {
        Psd::read(self.bytes()).unwrap()
    }
}

const ALL: Rect4 = [0, 0, 4, 4];

fn whole(psd: &Psd) -> Area {
    Area { left: 0, top: 0, width: psd.width as usize, height: psd.height as usize }
}

fn painted(psd: &Psd) -> Vec<Rgba> {
    let made = psd.paint(&psd.shown_at_first(), whole(psd));
    made.iter().map(|p| { let [a, r, g, b] = p.to_be_bytes(); [r, g, b, a] }).collect()
}

/// The pixel at (x, y), to within one of what is expected.
#[track_caller]
fn is(pixels: &[Rgba], x: usize, y: usize, expected: Rgba) {
    let got = pixels[y * 4 + x];
    assert!(got.iter().zip(expected).all(|(&a, b)| a.abs_diff(b) <= 1), "({x}, {y}) is {got:?}, not {expected:?}");
}

#[test]
fn layers_cover_each_other_from_the_back() {
    for large in [false, true] {
        for packing in [Packing::Raw, Packing::Rle] {
            let mut f = file(vec![drawn("back", ALL, RED), drawn("front", [1, 1, 3, 4], [0, 0, 255, 128])]);
            f.large = large;
            f.packing = packing;
            let pixels = painted(&f.open());
            is(&pixels, 0, 0, RED);
            is(&pixels, 1, 1, [127, 0, 128, 255]);
            is(&pixels, 3, 2, [127, 0, 128, 255]);
            is(&pixels, 3, 3, RED);
        }
    }
}

#[test]
fn a_layer_reaching_past_the_canvas_is_cut_there() {
    for packing in [Packing::Raw, Packing::Rle] {
        let mut f = file(vec![drawn("wide", [-2, -3, 2, 9], GREEN)]);
        f.packing = packing;
        let pixels = painted(&f.open());
        is(&pixels, 0, 0, GREEN);
        is(&pixels, 3, 1, GREEN);
        is(&pixels, 0, 2, [0; 4]);
    }
}

#[test]
fn part_of_a_picture_is_that_part_of_the_whole() {
    // Taller than a band, so its seams are looked at too.
    let mut f = file(vec![
        drawn("a", [3, 2, 190, 60], RED),
        drawn("b", [60, 10, 70, 90], [0, 90, 200, 100]),
        drawn("c", [100, 0, 200, 33], [9, 90, 20, 200]),
    ]);
    f.size = (100, 200);
    let psd = f.open();
    let shown = psd.shown_at_first();
    let all = psd.paint(&shown, whole(&psd));
    let area = Area { left: 7, top: 55, width: 40, height: 90 };
    let part = psd.paint(&shown, area);
    for y in 0..area.height {
        let from = (y + area.top) * 100 + area.left;
        assert_eq!(part[y * area.width..][..area.width], all[from..from + area.width]);
    }
}

#[test]
fn clipped_layers_stay_on_the_one_below_them() {
    let mut line = drawn("shade", ALL, BLUE);
    line.clipped = true;
    let mut second = drawn("light", [0, 0, 4, 1], GREEN);
    second.clipped = true;
    second.opacity = 128;
    let f = file(vec![drawn("skin", [0, 0, 2, 2], [255, 0, 0, 128]), line, second]);
    let pixels = painted(&f.open());
    // As see-through as what they are on.
    is(&pixels, 1, 1, [0, 0, 128, 128]);
    is(&pixels, 0, 0, [0, 64, 64, 128]);
    is(&pixels, 2, 2, [0; 4]);
}

#[test]
fn what_is_clipped_to_a_hidden_layer_is_hidden_too() {
    let mut base = drawn("base", ALL, RED);
    base.visible = false;
    let mut on_it = drawn("on it", ALL, BLUE);
    on_it.clipped = true;
    is(&painted(&file(vec![base, on_it]).open()), 0, 0, [0; 4]);
}

#[test]
fn masks_hide_what_they_say() {
    let masked = |outside, flags| {
        let mut layer = drawn("m", ALL, RED);
        layer.mask = Some(([1, 1, 3, 3], 128, outside, flags));
        painted(&file(vec![layer]).open())
    };
    is(&masked(0, 0), 1, 1, [128, 0, 0, 128]);
    is(&masked(0, 0), 0, 0, [0; 4]);
    is(&masked(255, 0), 0, 0, RED);
    is(&masked(255, 4), 0, 0, [0; 4]);
    // Switched off.
    is(&masked(0, 2), 0, 0, RED);

    let mut inside = group("g", b"norm", vec![drawn("a", ALL, GREEN)]);
    inside[2].mask = Some(([0, 0, 4, 2], 255, 0, 0));
    let pixels = painted(&file(inside).open());
    is(&pixels, 1, 0, GREEN);
    is(&pixels, 2, 0, [0; 4]);
}

#[test]
fn a_group_blends_as_one_picture_unless_it_passes_through() {
    let with = |key: &[u8; 4]| {
        let mut multiplied = drawn("shade", ALL, [128, 128, 128, 255]);
        multiplied.key = *b"mul ";
        let mut layers = vec![drawn("back", ALL, [200, 100, 50, 255])];
        layers.extend(group("g", key, vec![multiplied]));
        painted(&file(layers).open())
    };
    is(&with(b"pass"), 0, 0, [100, 50, 25, 255]);
    is(&with(b"norm"), 0, 0, [128, 128, 128, 255]);

    let mut half = vec![drawn("back", ALL, RED)];
    half.extend(group("g", b"pass", vec![drawn("a", ALL, GREEN), drawn("b", ALL, BLUE)]));
    half[4].opacity = 128;
    is(&painted(&file(half).open()), 0, 0, [127, 0, 128, 255]);
}

#[test]
fn fill_and_opacity_both_count() {
    let mut layer = drawn("a", ALL, RED);
    layer.opacity = 128;
    layer.fill = Some(128);
    is(&painted(&file(vec![layer]).open()), 0, 0, [64, 0, 0, 64]);
}

/// Each mode over an opaque colour, worked out from its formula.
#[test]
fn blend_modes() {
    let expected: &[(&[u8; 4], [u8; 3])] = &[
        (b"norm", [51, 153, 204]),
        (b"dark", [51, 102, 51]),
        (b"mul ", [41, 61, 41]),
        (b"idiv", [0, 0, 0]),
        (b"lbrn", [0, 0, 0]),
        (b"dkCl", [204, 102, 51]),
        (b"lite", [204, 153, 204]),
        (b"scrn", [214, 194, 214]),
        (b"div ", [255, 255, 255]),
        (b"lddg", [255, 255, 255]),
        (b"lgCl", [51, 153, 204]),
        (b"over", [173, 122, 82]),
        (b"hLit", [82, 133, 173]),
        (b"lLit", [51, 153, 204]),
        (b"pLit", [102, 102, 153]),
        (b"diff", [153, 51, 153]),
        (b"smud", [173, 133, 173]),
        (b"fsub", [153, 0, 0]),
        (b"fdiv", [255, 170, 64]),
        (b"zzzz", [51, 153, 204]),
    ];
    for (key, [r, g, b]) in expected {
        let mut over = drawn("over", ALL, [51, 153, 204, 255]);
        over.key = **key;
        let pixels = painted(&file(vec![drawn("back", ALL, [204, 102, 51, 255]), over]).open());
        println!("{}", String::from_utf8_lossy(*key));
        is(&pixels, 0, 0, [*r, *g, *b, 255]);
    }

    // The four that part a colour from its brightness: over a grey, only its
    // own brightness can change it.
    for (key, expected) in [(b"hue ", 100), (b"sat ", 100)] {
        let mut over = drawn("over", ALL, [51, 153, 204, 255]);
        over.key = *key;
        let pixels = painted(&file(vec![drawn("back", ALL, [100, 100, 100, 255]), over]).open());
        is(&pixels, 0, 0, [expected, expected, expected, 255]);
    }
    let mut over = drawn("over", ALL, [200, 200, 200, 255]);
    over.key = *b"lum ";
    is(&painted(&file(vec![drawn("back", ALL, [100, 100, 100, 255]), over.clone()]).open()), 0, 0, [200, 200, 200, 255]);
    over.key = *b"colr";
    is(&painted(&file(vec![drawn("back", ALL, [100, 100, 100, 255]), over]).open()), 0, 0, [100, 100, 100, 255]);
}

#[test]
fn names_are_the_unicode_ones_where_there_are() {
    let mut old = drawn("", ALL, RED);
    // 口 in Shift_JIS.
    old.name = vec![0x8c, 0xfb];
    old.unicode = false;
    let psd = file(vec![drawn("*あ", ALL, RED), old]).open();
    assert_eq!((psd.layers[0].name.as_slice(), psd.layers[0].name_is_utf8), ("*あ".as_bytes(), true));
    assert_eq!((psd.layers[1].name.as_slice(), psd.layers[1].name_is_utf8), (&[0x8c, 0xfb][..], false));
}

#[test]
fn groups_come_after_what_is_in_them() {
    let mut inner = group("inner", b"pass", vec![drawn("x", ALL, RED)]);
    inner.push(drawn("y", ALL, RED));
    let mut layers = group("outer", b"norm", inner);
    layers.push(drawn("z", ALL, RED));
    let psd = file(layers).open();
    let names: Vec<_> = psd.layers.iter().map(|l| (String::from_utf8(l.name.clone()).unwrap(), l.parent)).collect();
    let expected = [("x", Some(1)), ("inner", Some(3)), ("y", Some(3)), ("outer", None), ("z", None)];
    assert_eq!(names, expected.map(|(n, p)| (n.to_string(), p)));
}

#[test]
fn psdtool_marks() {
    let layer = |name: &str, visible| {
        let mut l = drawn(name, ALL, RED);
        l.visible = visible;
        l
    };
    let psd = file(vec![
        layer("!body", false),
        layer("*a", true),
        layer("*b", true),
        layer("*c", false),
        layer("*b:flipx", true),
        layer("free", true),
        layer("!?", false),
    ])
    .open();
    let mut shown = psd.shown_at_first();
    // *b is above *a; its other side gives way to it.
    assert_eq!(shown, [true, false, true, false, false, true, false]);
    psd.choose(&mut shown, 3);
    assert_eq!(shown, [true, false, false, true, false, true, false]);

    // Saved with none of the choices shown, the topmost is.
    let psd = file(vec![layer("*a", false), layer("*b", false), layer("*b:flipx", false)]).open();
    assert_eq!(psd.shown_at_first(), [false, true, false]);
}

#[test]
fn choosing_a_layer_brings_the_groups_it_is_in() {
    let mut layers = group("*x", b"pass", vec![drawn("a", ALL, RED), drawn("b", ALL, RED), drawn("!c", ALL, RED)]);
    layers.extend(group("*y", b"pass", vec![drawn("d", ALL, RED)]));
    let psd = file(layers).open();
    let mut shown = psd.shown_at_first();
    assert_eq!(shown, [true, true, true, false, true, true]);
    psd.choose(&mut shown, 0);
    assert_eq!(shown, [true, true, true, true, true, false]);
}

/// A profile of three primaries (XYZ under D50) and one curve.
fn icc(primaries: [[f64; 3]; 3], curve: Vec<u8>) -> Vec<u8> {
    let fixed = |v: f64| ((v * 65536.0).round() as i32).to_be_bytes();
    let mut head = vec![0; 128];
    head[16..20].copy_from_slice(b"RGB ");
    head[20..24].copy_from_slice(b"XYZ ");
    let (mut table, mut data) = (6u32.to_be_bytes().to_vec(), Vec::new());
    let names = [b"rXYZ", b"gXYZ", b"bXYZ", b"rTRC", b"gTRC", b"bTRC"];
    for (i, name) in names.iter().enumerate() {
        let body = if i < 3 { [b"XYZ \0\0\0\0".to_vec(), primaries[i].iter().flat_map(|&v| fixed(v)).collect()].concat() } else { curve.clone() };
        table.extend(*name);
        table.extend(((132 + 6 * 12 + data.len()) as u32).to_be_bytes());
        table.extend((body.len() as u32).to_be_bytes());
        data.extend(body);
    }
    [head, table, data].concat()
}

fn srgb_curve() -> Vec<u8> {
    let numbers = [2.4, 1.0 / 1.055, 0.055 / 1.055, 1.0 / 12.92, 0.04045];
    let numbers = numbers.iter().flat_map(|v: &f64| ((v * 65536.0).round() as i32).to_be_bytes());
    b"para\0\0\0\0\0\x03\0\0".iter().copied().chain(numbers).collect()
}

const SRGB: [[f64; 3]; 3] = [[0.43607, 0.22249, 0.01392], [0.38515, 0.71687, 0.09708], [0.14307, 0.06061, 0.71410]];
const P3: [[f64; 3]; 3] = [[0.51512, 0.24120, -0.00105], [0.29198, 0.69225, 0.04189], [0.15710, 0.06657, 0.78407]];

#[test]
fn display_p3_becomes_srgb() {
    let mut f = file(vec![drawn("a", ALL, [200, 120, 100, 255])]);
    f.icc = icc(P3, srgb_curve());
    // As ColorSync has it.
    is(&painted(&f.open()), 0, 0, [213, 115, 95, 255]);

    f.layers[0].colour = [128, 128, 128, 255];
    is(&painted(&f.open()), 0, 0, [128, 128, 128, 255]);

    // sRGB's own is nothing to do, and one that makes no sense is left.
    f.icc = icc(SRGB, srgb_curve());
    assert!(f.open().profile.is_none());
    f.icc = icc(P3, b"curv\0\0\0\0\xff\xff\xff\xff".to_vec());
    assert!(f.open().profile.is_none());
}

#[test]
fn what_is_not_drawn_is_noted() {
    let mut layer = drawn("a", ALL, RED);
    layer.extra = vec![(b"levl", vec![0; 3]), (b"SoCo", vec![0; 5])];
    layer.key = *b"diss";
    let psd = file(vec![layer]).open();
    assert_eq!(psd.layers[0].unsupported, unsupported::ADJUSTMENT | unsupported::FILL | unsupported::DISSOLVE);
    // The tags after ones of an odd length are still found.
    assert_eq!(psd.layers[0].name, b"a");
}

#[test]
fn a_file_that_is_not_one_is_refused() {
    let refused = |bytes: Vec<u8>| Psd::read(bytes).err().unwrap();
    assert_eq!(refused(b"GIF89a".to_vec()), "not a Photoshop file");
    assert_eq!(refused(Vec::new()), "not a Photoshop file");
    let good = file(vec![drawn("a", ALL, RED)]).bytes();
    let changed = |at: usize, to: &[u8]| {
        let mut bytes = good.clone();
        bytes[at..at + to.len()].copy_from_slice(to);
        refused(bytes)
    };
    assert_eq!(changed(14, &[0xff; 4]), "the picture is too large");
    assert_eq!(changed(22, &[0, 16]), "only RGB with 8 bits a channel can be read");
    assert_eq!(changed(24, &[0, 4]), "only RGB with 8 bits a channel can be read");
    assert_eq!(refused(file(vec![]).bytes()), "the file has no layers");
}

/// Cut anywhere, or with any byte changed, a file opens or does not: it never
/// brings the app down.
#[test]
fn damaged_files_do_no_harm() {
    let mut masked = drawn("m", ALL, GREEN);
    masked.mask = Some(([1, 1, 3, 3], 128, 0, 0));
    masked.clipped = true;
    let mut layers = vec![drawn("a", ALL, RED), masked];
    layers.extend(group("*g", b"pass", vec![drawn("b", [-1, -1, 3, 3], BLUE)]));
    let mut f = file(layers);
    f.icc = icc(P3, srgb_curve());
    let good = f.bytes();

    let look = |bytes: Vec<u8>| {
        if let Ok(psd) = Psd::read(bytes) {
            let area = Area { left: 0, top: 0, width: (psd.width as usize).min(8), height: (psd.height as usize).min(8) };
            psd.paint(&psd.shown_at_first(), area);
        }
    };
    for n in 0..good.len() {
        look(good[..n].to_vec());
        for value in [0, 1, 0x7f, 0x80, 0xff] {
            let mut bytes = good.clone();
            bytes[n] = value;
            look(bytes);
        }
    }
}

/// The seeds of the fuzzer (fuzz/corpus/psd), written again when asked:
///   CARVE_WRITE_PSD=<folder> cargo test --release writes_seeds
#[test]
fn writes_seeds() {
    let Some(folder) = std::env::var_os("CARVE_WRITE_PSD") else { return };
    let folder = std::path::Path::new(&folder);
    // A whole character, as they are named: what the app's own tests open
    // too (tests/PortraitTests.cpp).
    let hidden = |name: &str, rect, colour| {
        let mut l = drawn(name, rect, colour);
        l.visible = false;
        l
    };
    let mouth = |name: &str, left, right, bottom| hidden(name, [10, left, bottom, right], RED);
    let mut layers = vec![drawn("!体", [2, 2, 16, 14], [250, 220, 200, 255])];
    let mut shade = drawn("影", [2, 2, 16, 6], [90, 90, 160, 90]);
    shade.clipped = true;
    shade.key = *b"mul ";
    layers.push(shade);
    let mut shut = drawn("*閉じ", [10, 6, 11, 10], RED);
    shut.mask = Some(([10, 6, 11, 10], 200, 0, 0));
    layers.extend(group("!口", b"pass", vec![
        mouth("*べー", 4, 12, 15), mouth("*お", 7, 9, 13), mouth("*え", 5, 10, 12), mouth("*う", 7, 9, 12),
        mouth("*い", 5, 11, 12), mouth("*あ", 5, 11, 14), shut,
    ]));
    // 目 and 閉じ in Shift_JIS.
    let mut eyes = group("", b"norm", vec![
        hidden("", [6, 4, 7, 12], BLUE), hidden("*涙", [6, 4, 9, 5], BLUE), hidden("*UU", [6, 4, 7, 12], BLUE), drawn("*普通", [4, 4, 8, 12], BLUE),
    ]);
    (eyes[1].name, eyes[1].unicode) = (vec![b'*', 0x95, 0xc2, 0x82, 0xb6], false);
    (eyes[5].name, eyes[5].unicode) = (vec![0x96, 0xda], false);
    layers.extend(eyes);
    let mut f = file(layers);
    f.size = (16, 16);
    f.icc = icc(P3, srgb_curve());
    for (name, large, packing) in [("mouths.psd", false, Packing::Rle), ("raw.psd", false, Packing::Raw), ("large.psb", true, Packing::Rle)] {
        f.large = large;
        f.packing = packing;
        std::fs::write(folder.join(name), f.bytes()).unwrap();
    }
}
