//! A break slicer's cuts, changed (src/model/BreakModel.cpp). A cut's number
//! is the key that plays it, so notes move along with what they play; and a
//! pattern that plays the loop as it was recorded goes on doing so.

use serde::Deserialize;

use crate::document::list;
use crate::load::{NOTE_MIN_LENGTH, PATTERN_MIN_LENGTH};
use crate::tree::Tree;

/// The first cut's key.
const FIRST_NOTE: i32 = 36;
const MAX_CUTS: usize = 64;
/// Seconds between two cuts, at least.
const MIN_CUT: f64 = 0.005;
const VELOCITY: i32 = 100;

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum Cut {
    /// All of them, where each begins in the loop, in seconds.
    Set(Vec<f64>),
    Move(usize, f64),
    Add(f64),
    Remove(usize),
    Bars(i32),
    /// Another loop: how long the one before was, where that is known. When no
    /// pattern played that one, `pattern` plays it if it is still empty, or
    /// else a new one, of the id and name given.
    Load { was: Option<f64>, bars: i32, starts: Vec<f64>, pattern: Option<String>, id: String, name: String },
}

fn bars_of(row: &Tree) -> i32 {
    row.int("breakBars", 4).clamp(1, 64)
}

fn cuts_of(row: &Tree) -> Vec<f64> {
    let mut cuts: Vec<f64> = row.list("SLICES", "SLICE").map(|s| s.number("start", 0.0).max(0.0)).collect();
    cuts.sort_by(f64::total_cmp);
    cuts
}

fn set_cuts(row: &mut Tree, cuts: &[f64]) {
    row.children.retain(|c| c.name != "SLICES");
    let mut slices = Tree::new("SLICES");
    slices.children = cuts
        .iter()
        .map(|start| {
            let mut slice = Tree::new("SLICE");
            slice.set("start", start);
            slice
        })
        .collect();
    row.children.push(slices);
}

/// Setting them all: what is off the loop or too near another is left out.
fn kept(mut starts: Vec<f64>, seconds: f64) -> Vec<f64> {
    starts.sort_by(f64::total_cmp);
    let mut kept: Vec<f64> = Vec::new();
    for start in starts {
        if start >= 0.0 && start <= seconds - MIN_CUT && kept.last().is_none_or(|last| start - last >= MIN_CUT) && kept.len() < MAX_CUTS {
            kept.push(start);
        }
    }
    kept
}

fn patterns(row: &mut Tree) -> impl Iterator<Item = &mut Tree> {
    row.children.iter_mut().filter(|c| c.name == "PATTERNS").flat_map(|p| &mut p.children).filter(|p| p.name == "PATTERN")
}

/// Every note from the first cut's key up, those over the last too: left where
/// it was, one that played nothing would play a cut added under it.
fn renumber(row: &mut Tree, to: impl Fn(i32) -> i32) {
    for note in patterns(row).flat_map(|p| &mut p.children).filter(|n| n.name == "NOTE") {
        let cut = note.int("pitch", 0) - FIRST_NOTE;
        if cut >= 0 && to(cut) != cut {
            note.set("pitch", (FIRST_NOTE + to(cut)).min(127));
        }
    }
}

/// Start, length and key of what plays the loop as it was recorded.
fn as_recorded(cuts: &[f64], seconds: f64, beats: f64) -> Vec<(f64, f64, i32)> {
    let ends = cuts.iter().skip(1).copied().chain([seconds]);
    let notes = cuts.iter().zip(ends).zip(FIRST_NOTE..).map(|((start, end), key)| (start / seconds * beats, (end - start) / seconds * beats, key));
    notes.filter(|(start, length, _)| *start < beats && *length > 0.0).map(|(s, l, k)| (s, l.max(NOTE_MIN_LENGTH), k)).collect()
}

fn plays(pattern: &Tree, wanted: &[(f64, f64, i32)], beats: f64) -> bool {
    let near = |a: f64, b: f64| (a - b).abs() <= 1.0e-6;
    !wanted.is_empty()
        && pattern.all("NOTE").count() == wanted.len()
        && near(pattern.number("lengthBeats", 0.0), beats)
        && pattern.all("NOTE").zip(wanted).all(|(n, w)| n.int("pitch", 0) == w.2 && near(n.number("start", 0.0), w.0) && near(n.number("length", 0.0), w.1))
}

fn fill(pattern: &mut Tree, notes: &[(f64, f64, i32)], beats: f64) {
    pattern.children.retain(|c| c.name != "NOTE");
    pattern.set("lengthBeats", beats.max(PATTERN_MIN_LENGTH));
    for (start, length, key) in notes {
        let mut note = Tree::new("NOTE");
        note.set("start", start);
        note.set("length", length);
        note.set("pitch", key);
        note.set("velocity", VELOCITY);
        pattern.children.push(note);
    }
}

/// `seconds` is the loop's length, `bar` the song's first bar's in beats.
pub fn edit(row: &mut Tree, seconds: f64, bar: f64, cut: Cut) -> Result<(), String> {
    if row.text("type") != "break" || seconds.is_nan() || seconds <= 0.0 {
        return Err("no loop to cut".into());
    }
    let mut cuts = cuts_of(row);
    let before = if let Cut::Load { was, .. } = &cut { was.unwrap_or(0.0) } else { seconds };
    let beats = f64::from(bars_of(row)) * bar;
    let wanted = if before > 0.0 { as_recorded(&cuts, before, beats) } else { Vec::new() };
    let mut whole: Vec<String> = patterns(row).filter(|p| plays(p, &wanted, beats)).map(|p| p.text("id").to_string()).collect();
    match cut {
        Cut::Set(starts) => cuts = kept(starts, seconds),
        Cut::Bars(bars) => row.set("breakBars", bars.clamp(1, 64)),
        Cut::Move(i, to) => {
            let low = if i > 0 { cuts.get(i - 1).ok_or("no such cut")? + MIN_CUT } else { 0.0 };
            let high = cuts.get(i + 1).unwrap_or(&seconds) - MIN_CUT;
            let moved = cuts.get_mut(i).ok_or("no such cut")?;
            if high >= low {
                *moved = to.clamp(low, high);
            }
        }
        Cut::Add(at) => {
            let i = cuts.partition_point(|c| *c < at);
            let near = |c: Option<&f64>| c.is_some_and(|c| (at - c).abs() < MIN_CUT);
            if cuts.len() >= MAX_CUTS || at < 0.0 || at > seconds - MIN_CUT || near(cuts.get(i)) || (i > 0 && near(cuts.get(i - 1))) {
                return Ok(());
            }
            cuts.insert(i, at);
            renumber(row, |n| if n >= i as i32 { n + 1 } else { n });
        }
        Cut::Remove(i) => {
            if cuts.len() < 2 || i >= cuts.len() {
                return Ok(());
            }
            cuts.remove(i);
            renumber(row, |n| if n >= i as i32 { (n - 1).max(0) } else { n });
        }
        Cut::Load { bars, starts, pattern, id, name, .. } => {
            row.set("breakBars", bars.clamp(1, 64));
            cuts = kept(starts, seconds);
            if whole.is_empty() {
                let empty = patterns(row).find(|p| pattern.as_deref() == Some(p.text("id")) && p.all("NOTE").next().is_none());
                if let Some(empty) = empty {
                    whole.push(empty.text("id").to_string());
                } else if id.is_empty() || patterns(row).any(|p| p.text("id") == id) {
                    return Err("a pattern needs an id of its own".into());
                } else {
                    let mut fresh = Tree::new("PATTERN");
                    fresh.set("id", &id);
                    fresh.set("name", name);
                    list(row, "PATTERNS").children.push(fresh);
                    whole.push(id);
                }
            }
        }
    }
    set_cuts(row, &cuts);
    let beats = f64::from(bars_of(row)) * bar;
    let notes = as_recorded(&cuts, seconds, beats);
    for pattern in patterns(row).filter(|p| whole.iter().any(|id| p.text("id") == id)) {
        fill(pattern, &notes, beats);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn row(notes: &str) -> Tree {
        crate::tree::parse(&format!(r#"<GENERATOR type="break" breakBars="1"><SLICES><SLICE start="0"/><SLICE start="1"/></SLICES><PATTERNS><PATTERN id="p" lengthBeats="4">{notes}</PATTERN></PATTERNS></GENERATOR>"#)).unwrap()
    }
    fn keys(row: &Tree) -> Vec<(f64, i32)> {
        row.list("PATTERNS", "PATTERN").next().unwrap().all("NOTE").map(|n| (n.number("start", 0.0), n.int("pitch", 0))).collect()
    }
    fn after(notes: &str, cut: Cut) -> (Vec<f64>, Vec<(f64, i32)>) {
        let mut row = row(notes);
        edit(&mut row, 2.0, 4.0, cut).unwrap();
        (cuts_of(&row), keys(&row))
    }
    const AS_RECORDED: &str = r#"<NOTE start="0" length="2" pitch="36" velocity="100"/><NOTE start="2" length="2" pitch="37" velocity="100"/>"#;
    const PLAYED: &str = r#"<NOTE start="1" length="1" pitch="37" velocity="90"/><NOTE start="3" length="1" pitch="38" velocity="90"/><NOTE start="0" length="1" pitch="20" velocity="90"/>"#;

    #[test]
    fn a_loop_played_as_recorded_still_is() {
        assert_eq!(after(AS_RECORDED, Cut::Move(1, 1.5)), (vec![0.0, 1.5], vec![(0.0, 36), (3.0, 37)]));
        assert_eq!(after(AS_RECORDED, Cut::Add(0.5)), (vec![0.0, 0.5, 1.0], vec![(0.0, 36), (1.0, 37), (2.0, 38)]));
        assert_eq!(after(AS_RECORDED, Cut::Remove(0)), (vec![1.0], vec![(2.0, 36)]));
        assert_eq!(after(AS_RECORDED, Cut::Bars(2)).1, [(0.0, 36), (4.0, 37)]);
    }

    #[test]
    fn notes_keep_what_they_play() {
        assert_eq!(after(PLAYED, Cut::Add(0.5)).1, [(1.0, 38), (3.0, 39), (0.0, 20)]);
        assert_eq!(after(PLAYED, Cut::Remove(1)).1, [(1.0, 36), (3.0, 37), (0.0, 20)]);
        assert_eq!(after(PLAYED, Cut::Move(1, 1.5)).1, [(1.0, 37), (3.0, 38), (0.0, 20)]);
    }

    #[test]
    fn cuts_keep_apart_and_on_the_loop() {
        assert_eq!(after("", Cut::Move(0, 3.0)).0, [0.995, 1.0]);
        assert_eq!(after("", Cut::Move(1, 9.0)).0, [0.0, 1.995]);
        assert_eq!(after("", Cut::Add(1.002)).0, [0.0, 1.0]);
        assert_eq!(after("", Cut::Set(vec![1.0, 0.0, 1.001, -1.0, 2.0])).0, [0.0, 1.0]);
        assert!(edit(&mut row(""), 2.0, 4.0, Cut::Move(2, 1.0)).is_err());
    }

    #[test]
    fn a_new_loop_is_heard_at_once() {
        let load = || Cut::Load { was: Some(2.0), bars: 2, starts: vec![0.0, 1.5], pattern: Some("p".into()), id: "n".into(), name: "New".into() };
        // In the pattern that played the old one, or in one still empty.
        for notes in [AS_RECORDED, ""] {
            let mut row = row(notes);
            edit(&mut row, 3.0, 4.0, load()).unwrap();
            assert_eq!((row.list("PATTERNS", "PATTERN").count(), keys(&row)), (1, vec![(0.0, 36), (4.0, 37)]));
        }
        // Beside one's own.
        let mut row = row(PLAYED);
        edit(&mut row, 3.0, 4.0, load()).unwrap();
        assert_eq!((row.list("PATTERNS", "PATTERN").count(), keys(&row).len()), (2, 3));
    }
}
