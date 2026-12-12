//! Groups and returns: what a bus does to the mix that can be worked out
//! without tracktion to compare against.

use carve_core::render::{self, Rendered};
use carve_core::song::Song;
use serde_json::{Value, json};

fn demo() -> Value {
    let mut v: Value = serde_json::from_str(&std::fs::read_to_string("songs/all-demo.json").unwrap()).unwrap();
    // At the centre, the linear law leaves a fader at 0 dB exactly unity.
    v["panLaw"] = json!("linear");
    v
}

fn render(v: &Value) -> Rendered {
    render::render(&Song::from_json(&v.to_string()).unwrap()).unwrap()
}

fn track<'a>(v: &'a mut Value, name: &str) -> &'a mut Value {
    v["tracks"].as_array_mut().unwrap().iter_mut().find(|t| t["name"] == name).unwrap()
}

fn same(a: &Rendered, b: &Rendered) -> bool {
    a.left == b.left && a.right == b.right
}

#[test]
fn a_unity_group_changes_nothing() {
    let mut v = demo();
    let plain = render(&v);
    v["groups"] = json!([{ "id": "g", "name": "Group" }]);
    // The last track, so the mix adds its tracks in the order it did.
    let last = v["tracks"].as_array().unwrap().last().unwrap()["name"].as_str().unwrap().to_string();
    track(&mut v, &last)["group"] = json!("g");
    assert!(same(&plain, &render(&v)));
}

#[test]
fn a_muted_group_silences_its_tracks() {
    let mut v = demo();
    let names: Vec<String> = v["tracks"].as_array().unwrap().iter().map(|t| t["name"].as_str().unwrap().to_string()).collect();
    v["groups"] = json!([{ "id": "g", "mute": true }]);
    for n in &names {
        track(&mut v, n)["group"] = json!("g");
    }
    let r = render(&v);
    assert!(r.left.iter().chain(&r.right).all(|&s| s == 0.0));
}

#[test]
fn a_group_no_track_names_is_not_there() {
    let plain = render(&demo());
    let mut v = demo();
    v["groups"] = json!([{ "id": "g", "volumeDb": -20.0 }]);
    assert!(same(&plain, &render(&v)));
}

#[test]
fn a_unity_send_into_a_unity_return_doubles_a_track() {
    let mut v = demo();
    let names: Vec<String> = v["tracks"].as_array().unwrap().iter().map(|t| t["name"].as_str().unwrap().to_string()).collect();
    for n in &names[1..] {
        track(&mut v, n)["mute"] = json!(true);
    }
    let plain = render(&v);
    v["returns"] = json!([{ "id": "r" }]);
    track(&mut v, &names[0])["sends"] = json!([{ "to": "r", "gainDb": 0.0 }]);
    let doubled = render(&v);
    for (a, b) in plain.left.iter().zip(&doubled.left).chain(plain.right.iter().zip(&doubled.right)) {
        assert_eq!(a * 2.0, *b);
    }
}

#[test]
fn sends_from_a_muted_track_and_to_nowhere_are_silent() {
    let mut v = demo();
    let plain = render(&v);
    let names: Vec<String> = v["tracks"].as_array().unwrap().iter().map(|t| t["name"].as_str().unwrap().to_string()).collect();
    v["returns"] = json!([{ "id": "r" }]);
    track(&mut v, &names[0])["sends"] = json!([{ "to": "elsewhere" }]);
    assert!(same(&plain, &render(&v)));

    let mut m = demo();
    track(&mut m, &names[1])["mute"] = json!(true);
    let muted = render(&m);
    m["returns"] = json!([{ "id": "r" }]);
    track(&mut m, &names[1])["sends"] = json!([{ "to": "r", "gainDb": 0.0 }]);
    assert!(same(&muted, &render(&m)));
}
