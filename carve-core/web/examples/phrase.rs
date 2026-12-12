//! Writes `render_phrase` of one preset, natively, as raw little-endian f32
//! (interleaved stereo): what check.mjs compares the wasm's with.
//!
//!   cargo run --release --example phrase -- carveWavetable "Bass: Reese" 48000 out.f32

use carve_web::{patch, render_phrase};

fn main() -> Result<(), String> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let [app_type, preset, rate, out] = args.as_slice() else {
        return Err("usage: phrase <app type> <preset name> <rate> <out.f32>".into());
    };
    let g = patch::generator(app_type).ok_or("no such generator")?;
    let p = g["presets"]
        .as_array()
        .unwrap()
        .iter()
        .find(|p| p["name"] == preset.as_str())
        .ok_or("no such preset")?;
    let frames = render_phrase(app_type, &p["settings"], rate.parse().map_err(|_| "rate")?)?;
    let bytes: Vec<u8> = frames.iter().flat_map(|x| x.to_le_bytes()).collect();
    std::fs::write(out, bytes).map_err(|e| e.to_string())
}
