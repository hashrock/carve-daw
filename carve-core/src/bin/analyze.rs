//! carve-core-analyze <song.json> [--json]
//!
//! Renders the song with every track's stem and reports what the mix needs
//! looking at: where tracks (and the master) clip, and which tracks share a
//! low band at once, and how the energy spreads over the spectrum and the
//! tracks. --json prints the whole report for a UI to draw.

use std::collections::BTreeMap;
use std::time::Instant;

use carve_core::analysis::{self, position};

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let json = args.iter().any(|a| a == "--json");
    let Some(path) = args.iter().find(|a| !a.starts_with("--")) else {
        eprintln!("usage: carve-core-analyze <song.json> [--json]");
        std::process::exit(2);
    };
    if let Err(e) = run(path, json) {
        eprintln!("error: {e}");
        std::process::exit(1);
    }
}

fn run(path: &str, json: bool) -> Result<(), String> {
    let text = std::fs::read_to_string(path).map_err(|e| format!("{path}: {e}"))?;
    let song = carve_core::song::Song::from_json(&text)?;

    let t0 = Instant::now();
    let (mix, stems) = carve_core::render::render_stems(&song)?;
    let rendered = t0.elapsed().as_secs_f64();
    let t1 = Instant::now();
    let report = analysis::analyse(&song, &mix, &stems, &analysis::Settings::default());
    let analysed = t1.elapsed().as_secs_f64();

    if json {
        println!("{}", serde_json::to_string_pretty(&report).map_err(|e| e.to_string())?);
        return Ok(());
    }

    let secs = mix.left.len() as f64 / mix.sample_rate;
    println!("{path}: {secs:.1} s, rendered with stems in {rendered:.2} s, analysed in {analysed:.2} s\n");

    println!("Peaks (dBFS)");
    println!("  {:<12} {:>7.2}{}", "master", report.master.peak_db, clip_note(report.master.clips.len()));
    for t in &report.tracks {
        println!("  {:<12} {:>7.2}{}", t.name, t.levels.peak_db, clip_note(t.levels.clips.len()));
    }

    for (name, levels) in std::iter::once(("master", &report.master)).chain(report.tracks.iter().map(|t| (t.name.as_str(), &t.levels))) {
        if levels.clips.is_empty() {
            continue;
        }
        println!("\nClipping: {name}");
        for c in levels.clips.iter().take(8) {
            let notes = if c.notes.is_empty() { String::new() } else { format!(", notes {:?}", c.notes) };
            println!("  {} .. {}  peak {:+.2} dB, {} samples{notes}", position(c.start_beat), position(c.end_beat), c.peak_db, c.samples);
        }
        if levels.clips.len() > 8 {
            println!("  ... {} more", levels.clips.len() - 8);
        }
    }

    // Overlaps by pair and band: how long in all, and where.
    let mut groups: BTreeMap<(String, String, &str), Vec<&analysis::Overlap>> = BTreeMap::new();
    for o in &report.overlaps {
        groups.entry((o.tracks[0].clone(), o.tracks[1].clone(), o.band)).or_default().push(o);
    }
    println!("\nLow-band overlaps (both loud, within 6 dB of each other)");
    if groups.is_empty() {
        println!("  none");
    }
    let mut groups: Vec<_> = groups.into_iter().collect();
    let beats = |v: &Vec<&analysis::Overlap>| v.iter().map(|o| o.end_beat - o.start_beat).sum::<f64>();
    groups.sort_by(|a, b| beats(&b.1).total_cmp(&beats(&a.1)));
    for ((a, b, band), list) in groups {
        let total = beats(&list);
        println!("  {a} + {b}, {band}: {total:.1} beats in {} places", list.len());
        for o in list.iter().take(4) {
            println!("    {} .. {}  {:.1} / {:.1} dB", position(o.start_beat), position(o.end_beat), o.levels_db[0], o.levels_db[1]);
        }
        if list.len() > 4 {
            println!("    ...");
        }
    }
    print_spectrum(&report.spectrum);
    Ok(())
}

fn print_spectrum(s: &carve_core::spectrum::Spectrum) {
    let label = |hz: f64| if hz >= 1000.0 { format!("{}k", hz / 1000.0) } else { format!("{hz}") };
    let bands: Vec<String> = s.edges_hz.windows(2).map(|e| format!("{}-{}", label(e[0]), label(e[1]))).collect();

    println!("\nTonal balance (dB per octave; pink noise is flat)");
    print!("  {:<12}", "");
    for b in &bands {
        print!(" {b:>8}");
    }
    println!();
    for line in std::iter::once(&s.master).chain(&s.tracks) {
        print!("  {:<12}", line.name);
        for d in &line.db {
            if *d <= -150.0 { print!(" {:>8}", "-") } else { print!(" {d:>8.1}") }
        }
        println!();
    }

    // Who the low end belongs to, and how wide it is.
    println!("\nLow end: share of the tracks' power, and side against mid");
    for b in 0..3 {
        let mut owners: Vec<(&str, f64)> = s.tracks.iter().map(|t| (t.name.as_str(), t.share[b])).filter(|(_, x)| *x >= 0.05).collect();
        owners.sort_by(|a, b| b.1.total_cmp(&a.1));
        let owners: Vec<String> = owners.iter().map(|(n, x)| format!("{n} {:.0}%", x * 100.0)).collect();
        let side = s.master.side_db[b];
        let side = if side <= -150.0 { "mono".to_string() } else { format!("side {side:+.1} dB") };
        println!("  {:<8} {:<15} {}", bands[b], side, if owners.is_empty() { "-".to_string() } else { owners.join(", ") });
    }
}

fn clip_note(n: usize) -> String {
    if n == 0 { String::new() } else { format!("  CLIPS ({n})") }
}
