//! A song that plays files, and the files, for scripts/check-web-song.sh:
//!
//!   files_song <folder>
//!
//! writes files.carve there: a sampler, a drum kit, an SF2 player, break
//! slicers and audio clips. The sounds are made here: none is in the repository.

use std::fmt::Write;
use std::path::Path;

/// Low byte first (WAV) or high (AIFF), 16 or 24 bits.
fn sound(path: &Path, rate: u32, channels: u16, bits: u16, seconds: f64, pitch: f64) -> std::io::Result<()> {
    let aiff = path.extension().is_some_and(|e| e == "aiff");
    let frames = (seconds * f64::from(rate)) as u32;
    let mut data: Vec<u8> = Vec::new();
    for i in 0..frames {
        let t = f64::from(i) / f64::from(rate);
        for c in 0..channels {
            // A pluck four times a second, brighter to the right.
            let env = (-12.0 * (t * 4.0).fract()).exp();
            let wave = (std::f64::consts::TAU * pitch * t).sin() + 0.4 * (std::f64::consts::TAU * pitch * (2.0 + f64::from(c)) * t).sin();
            let v = ((0.5 * env * wave) * f64::from((1u32 << (bits - 1)) - 1)) as i32;
            let bytes = v.to_le_bytes();
            let bytes = &bytes[..usize::from(bits / 8)];
            if aiff { data.extend(bytes.iter().rev()) } else { data.extend(bytes) }
        }
    }
    let mut out = Vec::new();
    if aiff {
        out.extend(b"FORM");
        out.extend((46 + data.len() as u32).to_be_bytes());
        out.extend(b"AIFFCOMM\0\0\0\x12");
        out.extend(channels.to_be_bytes());
        out.extend(frames.to_be_bytes());
        out.extend(bits.to_be_bytes());
        out.extend((16383u16 + 63 - u64::from(rate).leading_zeros() as u16).to_be_bytes());
        out.extend((u64::from(rate) << u64::from(rate).leading_zeros()).to_be_bytes());
        out.extend(b"SSND");
        out.extend((8 + data.len() as u32).to_be_bytes());
        out.extend([0; 8]);
    } else {
        out.extend(b"RIFF");
        out.extend((36 + data.len() as u32).to_le_bytes());
        out.extend(b"WAVEfmt \x10\0\0\0\x01\0");
        out.extend(channels.to_le_bytes());
        out.extend(rate.to_le_bytes());
        out.extend((rate * u32::from(channels * bits / 8)).to_le_bytes());
        out.extend((channels * bits / 8).to_le_bytes());
        out.extend(bits.to_le_bytes());
        out.extend(b"data");
        out.extend((data.len() as u32).to_le_bytes());
    }
    out.extend(data);
    std::fs::write(path, out)
}

fn font() -> Vec<u8> {
    let wave: Vec<i16> = (0..4410).map(|i| (12000.0 * (f64::from(i) * std::f64::consts::TAU / 100.0).sin()) as i16).collect();
    // Looped (54: 1), for two presets, the second an octave up (51: coarse tune).
    let zone = |tune: u16| vec![vec![(54, 1), (51, tune), (53, 0)]];
    carve_core::instruments::soundfont::write_sf2(&[("Low", 0, 0, zone(0)), ("High", 0, 5, zone(12))], &wave, &[(0, 4410, 100, 4300, 44100, 69, 0)])
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let folder = std::env::args().nth(1).ok_or("files_song <folder>")?;
    let folder = Path::new(&folder);
    sound(&folder.join("a.wav"), 44100, 2, 16, 2.0, 220.0)?;
    sound(&folder.join("b.wav"), 48000, 1, 24, 1.5, 330.0)?;
    sound(&folder.join("c.aiff"), 32000, 2, 16, 1.0, 110.0)?;
    std::fs::write(folder.join("d.sf2"), font())?;
    let file = |name: &str| format!(r#"file="{}""#, folder.join(name).display());
    let note = |start: f64, length: f64, pitch: i32, more: &str| format!(r#"<NOTE start="{start}" length="{length}" pitch="{pitch}" velocity="{}" {more}/>"#, 70 + pitch % 40);

    let mut rows = String::new();
    let mut clips = String::new();
    let mut row = |id: &str, kind: &str, more: &str, inside: &str, notes: String| {
        write!(rows, r#"<GENERATOR id="{id}" name="{id}" type="{kind}" {more}>{inside}<PATTERNS><PATTERN id="p{id}" lengthBeats="8">{notes}</PATTERN></PATTERNS></GENERATOR>"#).unwrap();
        write!(clips, r#"<CLIP id="c{id}" generatorId="{id}" patternId="p{id}" start="0" length="12"/>"#).unwrap();
    };
    let tune: String = (0..8).map(|i| note(f64::from(i), 0.9, 55 + i * 3, "")).collect();
    let sounds = format!(
        r#"<SOUNDS><SOUND id="1" {} rootNote="60" maxNote="66" gainDb="-3" pan="-0.4"/><SOUND id="2" {} rootNote="70" minNote="64" start="0.25" span="0.7" length="0.5"/><SOUND id="3" {} minNote="70"/><SOUND id="4" {}/></SOUNDS>"#,
        file("a.wav"), file("b.wav"), file("c.aiff"), file("not there.wav")
    );
    row("sampler", "sampler", "", &sounds, tune.clone());
    row("drums", "drum-sampler", r#"pan="0.2""#, &format!(r#"<SOUNDS><SOUND id="1" {} rootNote="36" minNote="36" maxNote="36"/></SOUNDS>"#, file("b.wav")), (0..8).map(|i| note(f64::from(i) + 0.5, 0.25, 36, "")).collect());
    let bent = format!(r#"{tune}<CTRL kind="bend" beat="1" value="0"/><CTRL kind="bend" beat="3" value="0.8"/>"#);
    row("font", "soundfont", "", &format!(r#"<SOUNDS><SOUND id="1" {} bank="0" program="5"/></SOUNDS>"#, file("d.sf2")), bent);
    let how = ["", r#"play="reverse""#, r#"play="stop""#, r#"play="fadein" tune="-3""#, r#"play="fadeout" retrig="4" rollDyn="cresc""#, r#"play="buzz" buzz="60" buzzRamp="1""#, r#"retrig="6" rollStep="2" rollDyn="decresc""#, r#"play="buzz" tune="5" retrig="3""#];
    let cut: String = how.iter().enumerate().map(|(i, how)| note(i as f64, 0.95, 36 + i as i32, how)).collect();
    let loop_of = |name: &str| format!(r#"<SOUNDS><SOUND id="1" {}/></SOUNDS><SLICES>{}</SLICES>"#, file(name), (0..8).map(|i| format!(r#"<SLICE start="{}"/>"#, f64::from(7 - i) * 0.25)).collect::<String>());
    row("cut", "break", r#"breakBars="1""#, &loop_of("a.wav"), cut.clone());
    row("pitched", "break", r#"breakBars="2" breakRepitch="1""#, &loop_of("b.wav"), cut);

    let mut audio = |id: &str, kind: &str, placed: &[(&str, f64, f64, f64)]| {
        write!(rows, r#"<GENERATOR id="{id}" name="{id}" type="{kind}"/>"#).unwrap();
        for (i, (name, start, length, offset)) in placed.iter().enumerate() {
            write!(clips, r#"<AUDIOCLIP id="{id}{i}" generatorId="{id}" {} start="{start}" length="{length}" offset="{offset}"/>"#, file(name)).unwrap();
        }
    };
    audio("audio", "audio", &[("b.wav", 5.3, 1.1, 0.2), ("a.wav", 0.0, 1.7, 0.0), ("c.aiff", 14.0, 3.0, 0.1), ("a.wav", 1.0, 0.8, 0.5), ("not there.wav", 2.0, 1.0, 0.0)]);
    let song = format!(
        r#"<SONG name="Files" tempo="117"><TEMPOS><TEMPO start="6" bpm="140"/></TEMPOS><TIMESIGS><TIMESIG start="0" numerator="3" denominator="4"/></TIMESIGS><GENERATORS>{rows}</GENERATORS><PLAYLIST>{clips}</PLAYLIST></SONG>"#
    );
    std::fs::write(folder.join("files.carve"), song)?;
    Ok(())
}
