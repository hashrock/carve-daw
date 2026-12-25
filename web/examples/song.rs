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

#[path = "shared/bank_text.rs"]
mod bank_text;
use bank_text::bank_text;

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
