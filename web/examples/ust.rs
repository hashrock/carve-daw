//! A song begun from a .ust as the page begins one, compared with the one
//! `carve-render --ust-song` made of it: ust <in.ust> <the app's.carve>
//! [voicebank folder]. For scripts/check-web-song.sh.

use std::path::Path;

use carve_web_app::document::Document;
use carve_web_app::tree::{Tree, parse};
use carve_web_app::ust;
use serde_json::json;

#[path = "shared/bank_text.rs"]
mod bank_text;

fn pattern(song: &Tree) -> Option<&Tree> {
    song.list("GENERATORS", "GENERATOR").next()?.list("PATTERNS", "PATTERN").next()
}

/// The app writes a number to 15 digits or so; a curve's are floats.
fn compare(app: &Tree, web: &Tree, at: &str, found: &mut Vec<String>) {
    let mut keys: Vec<&str> = app.props().chain(web.props()).map(|p| p.0).collect();
    keys.sort_unstable();
    keys.dedup();
    for key in keys.into_iter().filter(|k| !matches!(*k, "id" | "color" | "colour")) {
        let (a, b) = (app.text(key), web.text(key));
        let near = matches!((a.parse::<f64>(), b.parse::<f64>()), (Ok(a), Ok(b)) if (a - b).abs() < 1.0e-6);
        if a != b && !near {
            found.push(format!("{at} {key}: {a:?} in the app's, {b:?} in the web's"));
        }
    }
    for kind in ["NOTE", "CTRL", "TEMPO"] {
        let (a, b): (Vec<_>, Vec<_>) = (app.all(kind).collect(), web.all(kind).collect());
        if a.len() != b.len() {
            found.push(format!("{at}: {} {kind} in the app's, {} in the web's", a.len(), b.len()));
        }
        for (i, (a, b)) in a.iter().zip(b).enumerate() {
            compare(a, b, &format!("{kind} {i}"), found);
        }
    }
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = std::env::args().collect();
    let text = bank_text::text_of(Path::new(&args[1]));
    let bank = args.get(3).map(|folder| bank_text::bank_text(Path::new(folder))).transpose()?;
    let tempos = ust::parse(&text).ok_or("not a UST")?.tempos;
    let mut song = Document::open("<SONG tempo=\"120\"><GENERATORS/><PLAYLIST/></SONG>")?;
    let start = |bank: &Option<String>| json!({ "op": "ust", "generator": "g", "id": "p", "name": "x", "text": text, "tempos": tempos, "bank": bank });
    song.edit(&json!([{ "op": "tempos", "tempos": tempos }, { "op": "addGenerator", "id": "g", "name": "x", "kind": "utau" }, start(&bank)]).to_string(), "")?;

    let app = parse(&std::fs::read_to_string(&args[2])?)?;
    let (theirs, ours) = (pattern(&app).ok_or("the app made no pattern")?, pattern(song.tree()).ok_or("no pattern")?);
    let mut found = Vec::new();
    let mut ours = ours.clone();
    ours.set("name", theirs.text("name"));
    compare(theirs, &ours, "the pattern", &mut found);
    if let (Some(a), Some(b)) = (app.child("TEMPOS").or(Some(&Tree::new("TEMPOS"))), song.tree().child("TEMPOS").or(Some(&Tree::new("TEMPOS")))) {
        compare(a, b, "the tempos", &mut found);
    }
    if (app.number("tempo", 0.0) - song.tree().number("tempo", 0.0)).abs() > 1.0e-6 {
        found.push("another tempo".into());
    }
    if !found.is_empty() {
        eprintln!("{} differences:\n{}", found.len(), found[..found.len().min(12)].join("\n"));
        std::process::exit(1);
    }
    println!("  the UST is the same song ({} notes, {} points)", ours.all("NOTE").count(), ours.all("CTRL").count());
    Ok(())
}
