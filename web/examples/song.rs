//! A `.carve` through this crate, for scripts/check-web-song.sh to compare
//! with the app:
//!
//!   song <in.carve> <song.json> <out.f32> [rate]
//!
//! writes the song handed to carve-core and its export (interleaved floats).

use std::rc::Rc;

use std::path::Path;

use carve_web_app::files::{Files, decode};
use carve_web_app::singer::Singing;

/// UTF-8, or else the Shift_JIS of Windows' UTAU, which the page's browser reads
/// and here the system's iconv does.
fn text_of(path: &Path) -> String {
    let bytes = std::fs::read(path).unwrap_or_default();
    String::from_utf8(bytes).unwrap_or_else(|_| {
        let read = std::process::Command::new("iconv").args(["-c", "-f", "CP932", "-t", "UTF-8"]).arg(path).output();
        read.map(|o| String::from_utf8_lossy(&o.stdout).into_owned()).unwrap_or_default()
    })
}

/// A voicebank's text as the page reads it (www/voicebank.js): the folder's own
/// oto.ini, its subfolders', and theirs.
fn bank_text(folder: &Path) -> std::io::Result<String> {
    let read = |path: &Path| path.is_file().then(|| text_of(path)).unwrap_or_default();
    let inside = |folder: &Path| -> std::io::Result<Vec<_>> {
        let mut folders: Vec<_> = std::fs::read_dir(folder)?.filter_map(|e| Some(e.ok()?.path())).filter(|p| p.is_dir()).collect();
        folders.sort();
        Ok(folders)
    };
    let mut folders = vec![folder.to_path_buf()];
    for sub in inside(folder)? {
        folders.push(sub.clone());
        folders.extend(inside(&sub)?);
    }
    let otos: Vec<_> = folders
        .iter()
        .filter(|f| f.join("oto.ini").is_file())
        .map(|f| (f.strip_prefix(folder).unwrap().to_str().unwrap(), read(&f.join("oto.ini"))))
        .collect();
    Ok(serde_json::json!({ "otos": otos, "prefixMap": read(&folder.join("prefix.map")), "characterYaml": read(&folder.join("character.yaml")) }).to_string())
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let [song, json, audio, rest @ ..] = &args[..] else { return Err("song <in.carve> <song.json> <out.f32> [rate]".into()) };
    let rate = rest.first().map_or(Ok(44100.0), |r| r.parse())?;
    let dictionary = std::fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join("../assets/voice/en-dict.txt"))?;
    carve_core::singing::english::set_dictionary(dictionary.leak());
    let xml = std::fs::read_to_string(song)?;
    let mut app = carve_web_app::App::new(rate);
    // The files it names, as the page is given them.
    let view: serde_json::Value = serde_json::from_str(&carve_web_app::describe(&carve_web_app::load::song_from_xml(&xml)?)?)?;
    let files: Rc<Files> = Rc::default();
    for row in view["rows"].as_array().unwrap() {
        for item in row["sounds"].as_array().unwrap().iter().chain(row["clips"].as_array().unwrap()) {
            let Some(key) = item["key"].as_str() else { continue };
            if Path::new(key).is_dir() {
                for files in [&*files, app.files()] {
                    files.give_bank(key, &bank_text(Path::new(key))?)?;
                }
                continue;
            }
            // The app has nothing to play for one that is not there either.
            let Ok(bytes) = std::fs::read(key) else { continue };
            for files in [&*files, app.files()] {
                match decode(&bytes) {
                    Some(sound) => files.give_sound(key, sound),
                    None => files.give_font(key, &bytes)?,
                }
            }
        }
    }
    std::fs::write(json, carve_web_app::core_song_json(&xml, rate, &files)?)?;
    app.open(&xml)?;
    let mut singing = Singing::default();
    for ask in app.asks() {
        if !singing.has(&ask.path) {
            singing.give(&ask.path, &decode(&std::fs::read(Path::new(&ask.bank).join(&ask.path))?).ok_or("not a WAV")?);
        }
        match singing.sing(&ask.path, &ask.request) {
            Ok(sung) => app.give_sung(ask.serial, sung),
            // The app leaves such a note silent too.
            Err(e) => eprintln!("{e}"),
        }
    }
    let samples = app.export(rate)?;
    std::fs::write(audio, samples.iter().flat_map(|s| s.to_le_bytes()).collect::<Vec<u8>>())?;
    Ok(())
}
