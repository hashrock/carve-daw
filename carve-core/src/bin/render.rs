//! carve-core-render <song.json> <out.wav>

use std::time::Instant;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 3 {
        eprintln!("usage: carve-core-render <song.json> <out.wav>");
        eprintln!("instrument types: {}", carve_core::instruments::type_names().collect::<Vec<_>>().join(", "));
        std::process::exit(2);
    }
    if let Err(e) = run(&args[1], &args[2]) {
        eprintln!("error: {e}");
        std::process::exit(1);
    }
}

fn run(song_path: &str, out_path: &str) -> Result<(), String> {
    let text = std::fs::read_to_string(song_path).map_err(|e| format!("{song_path}: {e}"))?;
    let song = carve_core::song::Song::from_json(&text)?;

    let t0 = Instant::now();
    let out = carve_core::render::render(&song)?;
    let took = t0.elapsed().as_secs_f64();

    let file = std::fs::File::create(out_path).map_err(|e| format!("{out_path}: {e}"))?;
    carve_core::wav::write_float_stereo(std::io::BufWriter::new(file), out.sample_rate as u32, &out.left, &out.right)
        .map_err(|e| format!("{out_path}: {e}"))?;

    let secs = out.left.len() as f64 / out.sample_rate;
    let peak = out.left.iter().chain(&out.right).fold(0.0f32, |m, s| m.max(s.abs()));
    println!("{out_path}: {secs:.2} s, peak {:.2} dBFS, rendered in {took:.3} s ({:.0}x realtime)", 20.0 * peak.max(1e-9).log10(), secs / took);
    Ok(())
}
