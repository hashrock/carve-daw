//! A song that plays files, and the files, for scripts/check-web-song.sh:
//!
//!   files_song <folder>
//!
//! writes files.carve there: a sampler, a drum kit, an SF2 player, break
//! slicers and audio clips; voice.carve, sung by a UTAU voicebank; and
//! sfz.carve, played by an SFZ instrument. The sounds are made here: none is in the repository.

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
    voice(folder)?;
    instrument(folder)
}

/// An SFZ with a bit of everything its player acts on, played and turned.
fn instrument(folder: &Path) -> Result<(), Box<dyn std::error::Error>> {
    let samples = folder.join("Strings/Samples");
    std::fs::create_dir_all(&samples)?;
    sound(&samples.join("long.wav"), 44100, 2, 16, 2.0, 220.0)?;
    sound(&samples.join("short tone.wav"), 48000, 1, 24, 0.7, 330.0)?;
    sound(&folder.join("Strings/off.aiff"), 32000, 2, 16, 0.3, 110.0)?;
    std::fs::write(folder.join("Strings/more.sfzh"), "<region> sample=*silence key=$LOW group=2\n<region> sample=not there.wav key=96\n")?;
    let text = r#"// Every line here is acted on, but for the filter.
<control> default_path=Samples\ label_cc72=Tone set_cc72=63.5 label_cc20=Attack
#define $LOW 40
<curve> curve_index=8 v000=0 v064=0.8 v127=1
<global> sw_lokey=c1 sw_hikey=d1 sw_default=c1 ampeg_release=0.15 amp_velcurve_1=0.2 amp_velcurve_90=1 cutoff=900
tune_oncc72=100 tune_curvecc72=1 ampeg_attack_oncc20=0.3 ampeg_attack_curvecc20=8
<group> sw_last=c1 sw_label=Long loop_mode=loop_sustain loop_start=4410 loop_end=44100 seq_length=2
<region> sample=long.wav lokey=$LOW hikey=95 pitch_keycenter=57 seq_position=1 pan=-40
<region> sample=long.wav lokey=$LOW hikey=95 pitch_keycenter=57 seq_position=2 pan=40 volume=-3 bend_up=700
<group> sw_label=Short sw_last=d1 loop_mode=one_shot off_by=2 off_mode=normal
<region> sample=short tone.wav lokey=$LOW hikey=66 pitch_keycenter=e4 hirand=0.5
<region> sample=short tone.wav lokey=$LOW hikey=66 pitch_keycenter=e4 lorand=0.5 transpose=12 width=0
<region> sample=short tone.wav lokey=67 hikey=95 pitch_keycenter=e4 lovel=60 offset=1000
<master> trigger=release
<region> sample=../off.aiff lokey=60 hikey=95 volume=-12 ampeg_release=0.05
#include "more.sfzh"
"#;
    std::fs::write(folder.join("Strings/Strings.sfz"), text)?;
    std::fs::write(folder.join("Strings/Plain.sfz"), "<region> sample=Samples/long.wav pitch_keycenter=57\n")?;
    // Middle C is c4 here: c1 is 24 and d1 26.
    let pitches = [(0.0, 24), (0.1, 60), (1.0, 64), (2.0, 67), (3.0, 62), (3.9, 26), (4.0, 60), (4.5, 64), (5.0, 72), (5.5, 40), (6.0, 66), (7.0, 70)];
    let notes: String = pitches.iter().enumerate().map(|(i, (start, pitch))| format!(r#"<NOTE start="{start}" length="0.8" pitch="{pitch}" velocity="{}"/>"#, 40 + i * 7)).collect();
    let song = format!(
        r#"<SONG name="Strings" tempo="118"><GENERATORS><GENERATOR id="s" name="Strings" type="sfz"><SOUNDS><SOUND id="1" file="{}"/></SOUNDS><INSTRUMENT><PLUGIN type="carveSfz" attack="0.02" release="12" velocity="80" tune="-30" level="-2" cc20="40"/></INSTRUMENT><AUTOMATION><LANE target="instrument" param="cc72"><POINT beat="0" value="40"/><POINT beat="8" value="100"/></LANE></AUTOMATION><PATTERNS><PATTERN id="p" lengthBeats="8">{notes}<CTRL kind="bend" beat="2" value="0"/><CTRL kind="bend" beat="3" value="1"/><CTRL kind="bend" beat="4" value="0"/></PATTERN></PATTERNS></GENERATOR></GENERATORS><PLAYLIST><CLIP id="c" generatorId="s" patternId="p" start="0" length="16"/></PLAYLIST></SONG>"#,
        folder.join("Strings/Strings.sfz").display()
    );
    std::fs::write(folder.join("sfz.carve"), song)?;
    Ok(())
}

/// A second of hiss, then of a vowel: (its formants), 16-bit mono.
fn syllable(path: &Path, hiss: f64, pitch: f64, formants: [f64; 2]) -> std::io::Result<()> {
    const RATE: u32 = 44100;
    let mut noise = 1u32;
    let mut data = Vec::new();
    for i in 0..RATE * 3 / 2 {
        let t = f64::from(i) / f64::from(RATE);
        noise = noise.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        let harmonic = |h: u32| {
            let f = pitch * f64::from(h);
            let near = |formant: f64| (-((f - formant) / 180.0).powi(2)).exp();
            (0.05 + near(formants[0]) + 0.6 * near(formants[1])) * (std::f64::consts::TAU * f * t).sin()
        };
        let sung = if t < 0.1 + hiss { 0.0 } else { (1..16).map(harmonic).sum::<f64>() * 0.12 };
        let hissed = if t > 0.1 && t < 0.1 + hiss { f64::from(noise >> 16) / 65536.0 * 0.2 - 0.1 } else { 0.0 };
        data.extend((((sung + hissed) * 32767.0) as i16).to_le_bytes());
    }
    let mut out = b"RIFF".to_vec();
    out.extend((36 + data.len() as u32).to_le_bytes());
    out.extend(b"WAVEfmt \x10\0\0\0\x01\0\x01\0");
    out.extend(RATE.to_le_bytes());
    out.extend((RATE * 2).to_le_bytes());
    out.extend(b"\x02\0\x10\0data");
    out.extend((data.len() as u32).to_le_bytes());
    out.extend(data);
    std::fs::write(path, out)
}

/// A CVVC bank recorded at two pitches, and one of single sounds for Korean.
fn voice(folder: &Path) -> Result<(), Box<dyn std::error::Error>> {
    let bank = folder.join("ボイス");
    for (register, pitch) in [("low", 196.0), ("high", 330.0)] {
        let inner = bank.join(register);
        std::fs::create_dir_all(&inner)?;
        let mut oto = String::new();
        for (kana, hiss, formants) in [("あ", 0.0, [800.0, 1200.0]), ("か", 0.05, [800.0, 1200.0]), ("い", 0.0, [300.0, 2300.0]), ("さ", 0.12, [800.0, 1200.0])] {
            syllable(&inner.join(format!("{kana}.wav")), hiss, pitch, formants)?;
            writeln!(oto, "{kana}.wav={kana}_{register},100,{},-1200,{},{}", 60.0 + hiss * 1000.0, 20.0 + hiss * 1000.0, 15.0 + hiss * 200.0)?;
        }
        for (vowel, consonant, file) in [("a", "k", "か"), ("a", "s", "さ"), ("i", "k", "か")] {
            writeln!(oto, "{file}.wav={vowel} {consonant}_{register},60,80,-160,60,30")?;
        }
        std::fs::write(inner.join("oto.ini"), oto)?;
    }
    let map: String = (24..108).map(|n: i32| {
        let name = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"][n as usize % 12];
        format!("{name}{}\t\t{}\n", n / 12 - 1, if n < 62 { "_low" } else { "_high" })
    }).collect();
    std::fs::write(bank.join("prefix.map"), map)?;
    // The high take is also a voice colour, for every note.
    std::fs::write(bank.join("character.yaml"), "subbanks:\n- color: ''\n  suffix: _low\n- color: Power\n  suffix: _high\n  tone_ranges:\n  - C1-B7\n")?;

    let lyrics = ["か", "あ", "さ", "い", "", "か", "ない", "さ"];
    let notes: String = lyrics.iter().enumerate().map(|(i, lyric)| {
        // Touching, but for a breath after the fourth; two with settings of
        // their own, and a chord on the last.
        let length = if i == 3 { 0.6 } else { 1.0 };
        let own = ["", r#"singVib="60" singPorta="50""#, r#"singCons="70" singPre="20" singOvl="-10""#][i % 3];
        let own = [own, match i { 1 => r#" singColour="Power""#, 4 => r#" singColour="""#, 6 => r#" singColour="not there""#, _ => "" }].concat();
        format!(r#"<NOTE start="{i}" length="{length}" pitch="{}" velocity="{}" lyric="{lyric}" {own}/>"#, [57, 60, 64, 62, 59, 67, 60, 65][i], 70 + i * 6)
    }).collect();
    let drawn = r#"<CTRL kind="pitch" beat="1.5" value="0"/><CTRL kind="pitch" beat="2" value="1.4"/><CTRL kind="pitch" beat="2.6" value="0"/><CTRL kind="dyn" beat="0" value="0"/><CTRL kind="dyn" beat="5" value="-8"/>"#;
    let row = |id: &str, style: &str| format!(
        r#"<GENERATOR id="{id}" name="{id}" type="utau" {style}><SOUNDS><SOUND id="1" file="{}"/></SOUNDS><PATTERNS><PATTERN id="p{id}" lengthBeats="8">{notes}<NOTE start="7" length="1" pitch="60" velocity="80" lyric="い"/>{drawn}</PATTERN></PATTERNS></GENERATOR>"#,
        bank.display()
    );
    let words: String = ["hello", "+", "bright", "morning", "+", "[hh ay1]"].iter().enumerate().map(|(i, w)| format!(r#"<NOTE start="{i}" length="1" pitch="{}" velocity="90" lyric="{w}"/>"#, 60 + i * 2)).collect();
    let english = format!(r#"<GENERATOR id="english" name="english" type="vocal-model-en"><PATTERNS><PATTERN id="penglish" lengthBeats="8">{words}</PATTERN></PATTERNS></GENERATOR>"#);
    // A cover, for examples/ust.rs: what of a .ust only a voicebank can say.
    let ust = "[#SETTING]\nTempo=150\nVoiceDir=%VOICE%ボイス\n\
        [#0000]\nLength=480\nLyric=R\n\
        [#0001]\nLength=480\nLyric=か\nNoteNum=60\nPreUtterance=90\nVoiceOverlap=10\nStartPoint=12\nPBS=-60;-20\nPBW=80,60\nPBY=3,0\nPBM=,r\n\
        [#0002]\nLength=960\nLyric=さ\nNoteNum=64\nVelocity=140\nVoiceOverlap=35\nPBS=-40\nPBW=90\nVBR=60,170,40,20,20,0,10\nTempo=132\n\
        [#0003]\nLength=480\nLyric=い\nNoteNum=62\nIntensity=70\nEnvelope=5,200,90,40,100,60,20,%,30\n\
        [#0004]\nLength=720\nLyric=か\nNoteNum=59\nEnvelope=0,5,300,0,100,50,0,%,80\nFlags=g5\n[#TRACKEND]\n";
    std::fs::write(folder.join("voice.ust"), ust)?;
    let song = format!(
        r#"<SONG name="Voice" tempo="121"><TEMPOS><TEMPO start="10" bpm="97"/></TEMPOS><GENERATORS>{}{}{english}</GENERATORS><PLAYLIST><CLIP id="4" generatorId="english" patternId="penglish" start="2"/><CLIP id="1" generatorId="plain" patternId="pplain" start="0" length="17"/><CLIP id="2" generatorId="styled" patternId="pstyled" start="4" offset="1.5" transpose="-4"/><CLIP id="3" generatorId="styled" patternId="pstyled" start="12"/></PLAYLIST></SONG>"#,
        row("plain", ""),
        row("styled", r#"voiceGender="20" voiceBreath="70" voiceBrightness="-15" voiceModulation="30" voiceNormalize="40" voiceGain="-3.5" voiceVibrato="35" voiceVibratoRate="6" voicePortamento="70" voiceSnap="25" voiceOvershoot="60" voiceScoop="80" voiceColour="Power""#),
    );
    std::fs::write(folder.join("voice.carve"), song)?;
    Ok(())
}
