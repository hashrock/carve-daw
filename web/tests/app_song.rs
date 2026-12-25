//! The song this crate makes of everything.carve is the one the app makes of
//! it: everything.json is the app's (`CARVE_DUMP_SONG=web/tests/everything.json
//! carve-render web/tests/everything.carve out.wav`). It needs no app here, so
//! it runs in CI; scripts/check-web-song.sh asks the app itself, and compares
//! the sound too.

use serde_json::Value;

/// The app writes some numbers as strings with every digit.
fn number(v: &Value) -> Option<f64> {
    match v {
        Value::String(s) => s.parse().ok(),
        other => other.as_f64(),
    }
}

/// What a song that leaves it out means.
fn is_default(key: &str, v: &Value) -> bool {
    v.is_null() || (key == "pan" && number(v) == Some(0.0))
}

fn compare(app: &Value, web: &Value, at: &str, found: &mut Vec<String>) {
    match (app, web) {
        (Value::Object(a), Value::Object(b)) => {
            for key in a.keys().chain(b.keys().filter(|k| !a.contains_key(*k))) {
                match (a.get(key), b.get(key)) {
                    (Some(x), Some(y)) => compare(x, y, &format!("{at}.{key}"), found),
                    (Some(v), None) | (None, Some(v)) if is_default(key, v) => {}
                    (x, _) => found.push(format!("{at}.{key}: only in the {}'s", if x.is_some() { "app" } else { "web" })),
                }
            }
        }
        (Value::Array(a), Value::Array(b)) => {
            if a.len() != b.len() {
                found.push(format!("{at}: {} in the app's, {} in the web's", a.len(), b.len()));
            }
            for (i, (x, y)) in a.iter().zip(b).enumerate() {
                compare(x, y, &format!("{at}[{i}]"), found);
            }
        }
        _ => {
            // Other platforms' libm, and floats printed as doubles or not.
            let same = match (number(app), number(web)) {
                (Some(x), Some(y)) => (x - y).abs() <= 1e-7 * x.abs().max(1.0),
                _ => app == web,
            };
            if !same {
                found.push(format!("{at}: {app} in the app's, {web} in the web's"));
            }
        }
    }
}

#[test]
fn everything_is_the_song_the_app_makes_of_it() {
    let app: Value = serde_json::from_str(include_str!("everything.json")).unwrap();
    let web: Value = serde_json::from_str(&carve_web_app::core_song_json(include_str!("everything.carve"), 44100.0, &Default::default()).unwrap()).unwrap();
    let mut found = Vec::new();
    compare(&app, &web, "", &mut found);
    assert!(found.is_empty(), "{} differences:\n{}", found.len(), found[..found.len().min(20)].join("\n"));
}

fn problems(generator: &str) -> Vec<String> {
    let xml = format!(r#"<SONG><GENERATORS>{generator}</GENERATORS></SONG>"#);
    let view: Value = serde_json::from_str(&carve_web_app::describe(&carve_web_app::load::song_from_xml(&xml).unwrap()).unwrap()).unwrap();
    view["rows"][0]["problems"].as_array().unwrap().iter().map(|p| p.as_str().unwrap().to_string()).collect()
}

#[test]
fn what_cannot_be_played_says_why_and_the_song_still_opens() {
    for (generator, why) in [
        (r#"<GENERATOR id="a" type="plugin"/>"#, "plugin"),
        (r#"<GENERATOR id="a" type="from-the-future"/>"#, "plugin"),
        (r#"<GENERATOR id="a" type="internal-synth"><EFFECTS><EFFECT id="e" type="plugin"/></EFFECTS></GENERATOR>"#, "plugin"),
        (r#"<GENERATOR id="a" type="sampler"><SOUNDS><SOUND file="/a.wav"/></SOUNDS></GENERATOR>"#, "files"),
        (r#"<GENERATOR id="a" type="soundfont"><SOUNDS><SOUND relPath="a.sf2"/></SOUNDS></GENERATOR>"#, "files"),
        (r#"<GENERATOR id="a" type="sfz"><SOUNDS><SOUND file="/a.sfz"/></SOUNDS></GENERATOR>"#, "files"),
        (r#"<GENERATOR id="a" type="utau"><SOUNDS><SOUND file="/a bank"/></SOUNDS></GENERATOR>"#, "files"),
        (r#"<GENERATOR id="a" type="vocal-model-en"/>"#, "english"),
        (r#"<GENERATOR id="a" type="piano"><MODIFIERS><MODIFIER id="m"><ASSIGN target="pan"/></MODIFIER></MODIFIERS></GENERATOR>"#, "modifiers"),
    ] {
        assert_eq!(problems(generator), [why], "{generator}");
    }
    // Nothing to play is not a problem.
    for kind in ["piano", "sampler", "drum-sampler", "soundfont", "sfz", "break", "utau", "audio"] {
        assert!(problems(&format!(r#"<GENERATOR id="a" type="{kind}"/>"#)).is_empty(), "{kind}");
    }
}

/// An edit made while the song plays is heard without the rest being cut: the
/// player's sound up to the edit's place is what it was.
#[test]
fn an_edit_is_heard_from_where_it_is_and_nothing_else_changes() {
    let xml = |pitch: i32| {
        format!(
            r#"<SONG tempo="120"><GENERATORS><GENERATOR id="g" type="piano"><PATTERNS><PATTERN id="p" lengthBeats="4">
            <NOTE start="0" length="2" pitch="60" velocity="100"/><NOTE start="2" length="1" pitch="{pitch}" velocity="100"/></PATTERN></PATTERNS></GENERATOR></GENERATORS>
            <PLAYLIST><CLIP id="c" generatorId="g" patternId="p" start="0"/></PLAYLIST></SONG>"#
        )
    };
    let run = |update: bool| {
        let mut app = carve_web_app::App::new(48000.0);
        app.open(&xml(67)).unwrap();
        app.play().unwrap();
        let mut out = Vec::new();
        for block in 0..200 {
            if update && block == 40 {
                app.update(&xml(72)).unwrap();
            }
            let (mut l, mut r) = ([0.0; 480], [0.0; 480]);
            app.process(&mut l, &mut r);
            out.extend(l);
        }
        out
    };
    let (before, after) = (run(false), run(true));
    let changed = before.iter().zip(&after).position(|(a, b)| a != b).unwrap();
    assert!((47_900..48_200).contains(&changed), "first heard at sample {changed}");
}
