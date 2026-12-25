//! A `.carve` through this crate, for scripts/check-web-song.sh to compare
//! with the app:
//!
//!   song <in.carve> <song.json> <out.f32> [rate]
//!
//! writes the song handed to carve-core and its export (interleaved floats).

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let [song, json, audio, rest @ ..] = &args[..] else { return Err("song <in.carve> <song.json> <out.f32> [rate]".into()) };
    let rate = rest.first().map_or(Ok(44100.0), |r| r.parse())?;
    let xml = std::fs::read_to_string(song)?;
    std::fs::write(json, carve_web_app::core_song_json(&xml, rate)?)?;
    let mut app = carve_web_app::App::new(rate);
    app.open(&xml)?;
    let samples = app.export(rate)?;
    std::fs::write(audio, samples.iter().flat_map(|s| s.to_le_bytes()).collect::<Vec<u8>>())?;
    Ok(())
}
