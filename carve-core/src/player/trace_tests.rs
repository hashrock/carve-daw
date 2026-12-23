//! spec/transport.qnt's traces (tests/traces/transport/, written by
//! scripts/quint-traces.py) replayed on the real player: each step's
//! commands sent through a real Session and Controller, each block played by
//! a real Player, and after every step what the code has compared with the
//! state the spec says comes next -- the backlog and the queue, whether it
//! plays and where, what every track was sent in the last block, the keys it
//! counts as held, its owed releases, and which instrument it plays (made
//! for which track, of which kind, in which document).
//!
//! The spec's units are UNIT samples, times the song's tempo (a unit is a beat
//! there, and a tempo seconds a beat): a block of n units is as long as n
//! beats of the song it plays. Seeks and loops go in the seconds the spec
//! says were sent. The spec's synth is testTone, its singer
//! wavetable (another type, so a change of kind makes a new instrument). A
//! synth's notes go as MIDI bytes, as the app sends them; a singer's as a
//! SysEx standing for a trigger (no instrument here sings it: only the
//! events are compared, and the spec's instruments follow from them).

use super::*;
use serde_json::{Value, json};
use std::collections::HashMap;

/// Samples per unit of the spec's time, at its tempo 1 (seconds a beat).
const UNIT: usize = 128;
/// 960 bpm at this rate is a quarter of a beat a unit; 0.1 ms is a sample here, so
/// the notes a jump strikes again come after what starts the block, as in
/// the spec (and in the app, at any real rate).
const RATE: f64 = 8192.0;
const BPM: f64 = 960.0;
const BEATS_PER_UNIT: f64 = 0.25;
/// Two units at the slower of the spec's TEMPOS. No more than SCRATCH: past
/// that a track is rendered in parts, and its events' offsets with them.
const MAX_BLOCK: usize = 4 * UNIT;
/// The spec's QCAP.
const QUEUE: usize = 2;
/// The spec's END: past the song, where its position stays.
const END: u64 = 5;
/// The spec's key k is this MIDI note plus k.
const BASE: u8 = 60;

fn int(v: &Value) -> i64 {
    v["#bigint"].as_str().and_then(|s| s.parse().ok()).unwrap_or_else(|| panic!("not an int: {v}"))
}

fn items<'a>(v: &'a Value, tag: &str) -> &'a Vec<Value> {
    v[tag].as_array().unwrap_or_else(|| panic!("no {tag}: {v}"))
}

fn track_id(id: i64) -> String {
    format!("t{id}")
}

/// The spec's song as carve-core reads it.
fn song_of(song: &Value, tempo: i64) -> Song {
    let tracks: Vec<Value> = song
        .as_array()
        .unwrap()
        .iter()
        .map(|t| {
            let singer = t["kind"] == "singer";
            let mut midi = Vec::new();
            for n in items(&t["notes"], "#set") {
                let k = int(&n["k"]) as u8;
                let (s, e) = (int(&n["s"]) as f64 * BEATS_PER_UNIT, int(&n["e"]) as f64 * BEATS_PER_UNIT);
                if singer {
                    midi.push(json!({ "beat": s, "data": [0xf0, 0x7d, 0x55, k, 0xf7] }));
                } else {
                    midi.push(json!({ "beat": s, "data": [0x90, BASE + k, 100] }));
                    midi.push(json!({ "beat": e, "data": [0x80, BASE + k, 0] }));
                }
            }
            let instrument = if singer { json!({ "type": "wavetable" }) } else { json!({ "type": "testTone", "release": 0.001 }) };
            json!({ "id": track_id(int(&t["id"])), "instrument": instrument,
                    "clips": [ { "start": 0, "length": END as f64 * BEATS_PER_UNIT, "notes": [], "midi": midi } ] })
        })
        .collect();
    Song::from_json(&json!({ "bpm": BPM / tempo as f64, "tail": 0, "tracks": tracks }).to_string()).unwrap()
}

/// What an instrument is, as the spec has it: (made, kind, document, track id).
type Tag = (bool, String, i64, i64);

fn address(t: &TrackState) -> Option<usize> {
    t.instrument.as_deref().map(|i| i as *const dyn Instrument as *const () as usize)
}

struct Replay {
    session: Session,
    player: Player,
    /// Every instrument a load made, by address, as the spec tags it.
    tags: HashMap<usize, Tag>,
}

impl Replay {
    fn load(&mut self, state: &Value) {
        let song = &state["song"];
        let doc = int(&state["doc"]);
        let kinds: Vec<(String, i64)> = song.as_array().unwrap().iter().map(|t| (t["kind"].as_str().unwrap().to_string(), int(&t["id"]))).collect();
        let tags = &mut self.tags;
        self.session
            .load_seen(&song_of(song, int(&state["tempo"])), |a| {
                for (t, (kind, id)) in a.tracks.iter().zip(&kinds) {
                    if let Some(at) = address(t) {
                        tags.insert(at, (true, kind.clone(), doc, *id));
                    }
                }
            })
            .unwrap();
    }

    fn block(&mut self, units: usize, tempo: i64) {
        let n = units * UNIT * tempo as usize;
        let (mut l, mut r) = ([0.0f32; MAX_BLOCK], [0.0f32; MAX_BLOCK]);
        self.player.process(&mut l[..n], &mut r[..n]);
    }
}

/// A block's events as (unit, kind, key), each run of one kind at one unit
/// in key order: the spec's sets have no order of their own.
fn normalized(mut events: Vec<(i64, &'static str, i64)>) -> Vec<(i64, &'static str, i64)> {
    let mut from = 0;
    while from < events.len() {
        let to = from + events[from..].iter().take_while(|e| (e.0, e.1) == (events[from].0, events[from].1)).count();
        events[from..to].sort();
        from = to;
    }
    events
}

fn events_of(t: &TrackState, unit: usize) -> Vec<(i64, &'static str, i64)> {
    normalized(
        t.block_events
            .iter()
            .map(|e| {
                let at = (e.offset / unit) as i64;
                let key = |note: u8| i64::from(note) - i64::from(BASE);
                match e.event {
                    Event::NoteOn { note, .. } => (at, "onLive", key(note)),
                    Event::NoteOff { note } => (at, "off", key(note)),
                    Event::Halt => (at, "halt", 0),
                    Event::Raw(r) => match (r.rank(), r.note()) {
                        (_, Some((true, note))) => (at, "onClip", key(note)),
                        (_, Some((false, note))) => (at, "off", key(note)),
                        (3, None) => (at, "trigger", i64::from(r.bytes()[3])),
                        _ => panic!("unexpected bytes {:?}", r.bytes()),
                    },
                    other => panic!("unexpected event {other:?}"),
                }
            })
            .collect(),
    )
}

fn heard_of(t: &Value) -> Vec<(i64, &'static str, i64)> {
    normalized(
        t["heard"]
            .as_array()
            .unwrap()
            .iter()
            .map(|e| {
                let kind = match (e["kind"].as_str().unwrap(), e["live"].as_bool().unwrap()) {
                    ("on", true) => "onLive",
                    ("on", false) => "onClip",
                    ("off", _) => "off",
                    ("halt", _) => "halt",
                    ("trigger", _) => "trigger",
                    (k, _) => panic!("unknown event {k}"),
                };
                (int(&e["off"]), kind, int(&e["k"]))
            })
            .collect(),
    )
}

fn compare(r: &Replay, state: &Value, at: &str) {
    let c = &r.session.controller;
    assert_eq!(c.waiting() as i64, int(&state["backlogLength"]), "{at}: commands in the backlog");
    assert_eq!((QUEUE - c.commands.slots()) as i64, int(&state["queueLength"]), "{at}: commands in the queue");

    let p = &r.player;
    assert_eq!(p.playing, state["playing"].as_bool().unwrap(), "{at}: playing");
    // What the player keeps, in samples of the song it has.
    let unit = UNIT * int(&state["arr"]["tempo"]) as usize;
    assert_eq!(p.position.min(END * unit as u64), int(&state["pos"]) as u64 * unit as u64, "{at}: position");
    // Nothing here has latency: what is heard is where it plays.
    assert_eq!(p.audible().min(END * unit as u64), int(&state["pos"]) as u64 * unit as u64, "{at}: position heard");
    assert_eq!(p.looping, loop_of(&state["region"], unit), "{at}: the loop");
    assert_eq!(p.status.missing_instruments() as i64, int(&state["missing"]), "{at}: instruments missing");

    let a = p.arrangement.as_deref().unwrap();
    let tracks = state["arr"]["tracks"].as_array().unwrap();
    assert_eq!(a.tracks.len(), tracks.len(), "{at}: tracks");
    for (i, (t, m)) in a.tracks.iter().zip(tracks).enumerate() {
        let at = format!("{at}, track {i}");
        let active: HashMap<i64, i64> = items(&m["active"], "#map").iter().map(|kv| (int(&kv[0]), int(&kv[1]))).collect();
        for note in 0..128u8 {
            let want = active.get(&(i64::from(note) - i64::from(BASE))).copied().unwrap_or(0);
            assert_eq!(i64::from(t.active[note as usize]), want, "{at}: notes held on {note}");
        }
        assert_eq!(t.flush_pending, m["flush"].as_bool().unwrap(), "{at}: releases owed");
        assert_eq!(events_of(t, unit), heard_of(m), "{at}: what it was sent in the last block");
        let inst = &m["inst"];
        let want: Tag = if inst["ok"].as_bool().unwrap() {
            (true, inst["kind"].as_str().unwrap().to_string(), int(&inst["doc"]), int(&inst["id"]))
        } else {
            (false, String::new(), -1, -1)
        };
        let have = address(t).map_or((false, String::new(), -1, -1), |i| r.tags.get(&i).cloned().expect("an instrument no load made"));
        assert_eq!(have, want, "{at}: the instrument it plays");
    }
}

/// A loop of the spec's, in samples: `unit` of them to one of its own.
fn loop_of(l: &Value, unit: usize) -> Option<(u64, u64)> {
    let l = items(l, "#tup");
    let (a, b) = (int(&l[0]), int(&l[1]));
    (a >= 0).then(|| (a as u64 * unit as u64, b as u64 * unit as u64))
}

/// CorePlayback::sendLoop: the loop in seconds, if it is not what was sent.
fn send_loop(r: &mut Replay, before: &Value, state: &Value) {
    let (was, is) = (loop_of(&before["uiSent"], UNIT), loop_of(&state["uiSent"], UNIT));
    if was != is {
        r.session.controller().set_loop(is).unwrap();
    }
}

fn down_of(state: &Value) -> Vec<(i64, i64, i64)> {
    items(&state["down"], "#set")
        .iter()
        .map(|d| {
            let t = items(d, "#tup");
            (int(&t[0]), int(&t[1]), int(&t[2]))
        })
        .collect()
}

fn replay(name: &str, trace: &Value) {
    let states = trace["states"].as_array().unwrap();
    let (controller, player) = with_capacity(MAX_BLOCK, QUEUE);
    let mut r = Replay { session: Session::new(controller, RATE, MAX_BLOCK), player, tags: HashMap::new() };

    // The spec starts with its song playing's version in place.
    r.load(&states[0]);
    r.player.apply_commands(MAX_BLOCK);
    compare(&r, &states[0], &format!("{name}, init"));

    for (i, pair) in states.windows(2).enumerate() {
        let (before, state) = (&pair[0], &pair[1]);
        let action = state["lastAction"].as_str().unwrap();
        let at = format!("{name}, step {} ({action})", i + 1);
        let c = r.session.controller();
        match action {
            "play" => c.play().unwrap(),
            "stop" => c.stop().unwrap(),
            "seek" => c.seek(int(&state["lastSent"]["arg"]) as u64 * UNIT as u64).unwrap(),
            "loop" => send_loop(&mut r, before, state),
            "load" => {
                r.load(state);
                send_loop(&mut r, before, state);
            }
            // MainComponent::resetSound.
            "resetSound" => {
                r.session.start_over();
                r.load(state);
                send_loop(&mut r, before, state);
            }
            // MainComponent::loadSong.
            "openDocument" => {
                c.stop().unwrap();
                r.session.start_over();
                r.session.controller().seek(0).unwrap();
            }
            "keyDown" | "keyUp" => {
                let (was, is) = (down_of(before), down_of(state));
                let key = if action == "keyDown" { is.iter().find(|d| !was.contains(d)) } else { was.iter().find(|d| !is.contains(d)) };
                let &(_, id, k) = key.unwrap_or_else(|| panic!("{at}: no key"));
                let velocity = (action == "keyDown").then_some(0.8);
                r.session.live(&track_id(id), BASE + k as u8, velocity).unwrap();
            }
            "collect" => c.collect_garbage(),
            "render1" => r.block(1, int(&state["arr"]["tempo"])),
            "render2" => r.block(2, int(&state["arr"]["tempo"])),
            // Edits wait for the load; a lost key is the release never sent.
            "addNote" | "removeNote" | "changeKind" | "removeTrack" | "addTrack" | "swapTracks" | "setTempo" | "loseKey" => {}
            other => panic!("{at}: unknown action {other}"),
        }
        compare(&r, state, &at);
    }
}

#[test]
fn transport_traces_replay_step_for_step_on_the_player() {
    let dir = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../tests/traces/transport");
    let mut paths: Vec<_> = std::fs::read_dir(&dir).unwrap().map(|e| e.unwrap().path()).filter(|p| p.to_string_lossy().ends_with(".itf.json")).collect();
    paths.sort();
    assert!(!paths.is_empty(), "no traces in {}", dir.display());
    for path in &paths {
        let trace: Value = serde_json::from_str(&std::fs::read_to_string(path).unwrap()).unwrap();
        replay(&path.file_name().unwrap().to_string_lossy(), &trace);
    }
}
