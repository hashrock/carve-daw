//! A song begun from a .ust or a .ustx as the page begins one, compared with the one
//! `carve-render --ust-song` made of it ("none" for no
//! notes in it): ust <in.ust(x)> <the app's.carve>
//! [voicebank folder]. For scripts/check-web-song.sh.

use std::path::Path;

use carve_web_app::document::Document;
use carve_web_app::tree::{Tree, parse};
use carve_web_app::{ust, ustx};
use serde_json::json;

#[path = "shared/bank_text.rs"]
mod bank_text;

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
    for kind in ["NOTE", "CTRL", "TEMPO", "TIMESIG"] {
        let (a, b): (Vec<_>, Vec<_>) = (app.all(kind).collect(), web.all(kind).collect());
        if a.len() != b.len() {
            found.push(format!("{at}: {} {kind} in the app's, {} in the web's", a.len(), b.len()));
        }
        for (i, (a, b)) in a.iter().zip(b).enumerate() {
            compare(a, b, &format!("{kind} {i}"), found);
        }
    }
}

fn patterns(song: &Tree) -> Vec<&Tree> {
    song.list("GENERATORS", "GENERATOR").filter_map(|g| g.list("PATTERNS", "PATTERN").next()).collect()
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = std::env::args().collect();
    let text = bank_text::text_of(Path::new(&args[1]));
    let bank = args.get(3).map(|folder| bank_text::bank_text(Path::new(folder))).transpose()?;
    let is_project = args[1].ends_with(".ustx");
    let made = std::fs::read_to_string(&args[2])?;
    // What the app finds no notes in, the page must not either.
    if made.trim() == "none" {
        let read = if is_project { ustx::parse(&text).is_some() } else { ust::parse(&text).is_some() };
        return if read { Err("the app reads nothing in it".into()) } else { Ok(println!("  neither reads it")) };
    }
    let (count, tempos, signatures) = if is_project {
        let project = ustx::parse(&text).ok_or("not a project")?;
        (project.parts.len(), project.parts[0].1.tempos.clone(), project.signatures)
    } else {
        (1, ust::parse(&text).ok_or("not a UST")?.tempos, Vec::new())
    };
    let mut song = Document::open("<SONG tempo=\"120\"><GENERATORS/><PLAYLIST/></SONG>")?;
    let mut ops = vec![json!({ "op": "tempos", "tempos": tempos, "signatures": signatures })];
    for i in 0..count {
        let row = format!("g{i}");
        ops.push(json!({ "op": "addGenerator", "id": row, "name": "x", "kind": "utau" }));
        ops.push(json!({ "op": "ust", "generator": row, "id": format!("p{i}"), "name": "x", "text": text, "part": is_project.then_some(i), "tempos": tempos, "bank": bank }));
    }
    song.edit(&json!(ops).to_string(), "")?;

    let app = parse(&made)?;
    let (theirs, ours) = (patterns(&app), patterns(song.tree()));
    let mut found = Vec::new();
    if theirs.len() != ours.len() {
        found.push(format!("{} parts in the app's, {} in the web's", theirs.len(), ours.len()));
    }
    for (i, (theirs, ours)) in theirs.iter().zip(&ours).enumerate() {
        let mut ours = (*ours).clone();
        ours.set("name", theirs.text("name"));
        compare(theirs, &ours, &format!("part {i}"), &mut found);
    }
    for changes in ["TEMPOS", "TIMESIGS"] {
        let none = Tree::new(changes);
        compare(app.child(changes).unwrap_or(&none), song.tree().child(changes).unwrap_or(&none), changes, &mut found);
    }
    if (app.number("tempo", 0.0) - song.tree().number("tempo", 0.0)).abs() > 1.0e-6 {
        found.push("another tempo".into());
    }
    if !found.is_empty() {
        eprintln!("{} differences:\n{}", found.len(), found[..found.len().min(12)].join("\n"));
        std::process::exit(1);
    }
    let sum = |kind: &str| ours.iter().map(|p| p.all(kind).count()).sum::<usize>();
    println!("  the same song ({} parts, {} notes, {} points)", ours.len(), sum("NOTE"), sum("CTRL"));
    Ok(())
}
