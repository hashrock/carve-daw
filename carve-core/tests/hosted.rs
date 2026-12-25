//! A hosted instrument with a fake host: the notes and the clip's other MIDI
//! (a SysEx, a controller) reach it as MIDI at the right samples, what it renders is the track's sound, and every instance
//! it creates is destroyed.

use std::ffi::{CStr, c_char, c_void};
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering};

use carve_core::instruments::hosted::{CarveHostEvent, CarveInstrumentHost};
use carve_core::render;
use carve_core::song::Song;

static CREATED: AtomicUsize = AtomicUsize::new(0);
static DESTROYED: AtomicUsize = AtomicUsize::new(0);
/// Blocks given to an effect with its sidechain input.
static SIDECHAINED: AtomicUsize = AtomicUsize::new(0);
/// (sample position, MIDI bytes) of every event, across renders.
static SEEN: Mutex<Vec<(u64, Vec<u8>)>> = Mutex::new(Vec::new());
/// Every `locate` an instance made with "logLocate" was given.
static LOCATED: Mutex<Vec<i64>> = Mutex::new(Vec::new());

struct Fake {
    /// An effect's gain: then it scales what it is given instead of playing.
    gain: Option<f32>,
    /// An effect's latency: it delays what it is given by this many samples.
    delay: std::collections::VecDeque<f32>,
    level: f32,
    gate: bool,
    at: u64,
    log_locate: bool,
}

unsafe extern "C" fn create(_: *mut c_void, spec: *const c_char, err: *mut c_char, err_len: usize) -> *mut c_void {
    let spec: serde_json::Value = serde_json::from_str(unsafe { CStr::from_ptr(spec) }.to_str().unwrap()).unwrap();
    if spec["plugin"] == "missing" {
        let msg = b"no such plugin\0";
        unsafe { std::ptr::copy_nonoverlapping(msg.as_ptr().cast(), err, msg.len().min(err_len)) };
        return std::ptr::null_mut();
    }
    CREATED.fetch_add(1, Ordering::SeqCst);
    let gain = spec["gain"].as_f64().map(|g| g as f32);
    let level = spec["level"].as_f64().unwrap_or(0.0) as f32;
    let delay = std::iter::repeat_n(0.0, spec["latency"].as_u64().unwrap_or(0) as usize).collect();
    let log_locate = spec["logLocate"] == true;
    Box::into_raw(Box::new(Fake { gain, delay, level, gate: false, at: 0, log_locate })).cast()
}

unsafe extern "C" fn prepare(_: *mut c_void, _: f64, _: u32) {}

unsafe extern "C" fn latency(i: *mut c_void) -> u32 {
    unsafe { &*i.cast::<Fake>() }.delay.len() as u32
}

unsafe extern "C" fn render(i: *mut c_void, ev: *const CarveHostEvent, n_ev: usize, l: *mut f32, r: *mut f32, n: u32) {
    let f = unsafe { &mut *i.cast::<Fake>() };
    let events = unsafe { std::slice::from_raw_parts(ev, n_ev) };
    let (l, r) = unsafe { (std::slice::from_raw_parts_mut(l, n as usize), std::slice::from_raw_parts_mut(r, n as usize)) };
    if let Some(g) = f.gain {
        assert_eq!(n_ev, 0, "an effect is given no events");
        // Mono is enough here: both channels get the same.
        for (a, b) in l.iter_mut().zip(r.iter_mut()) {
            let x = *a * g;
            let y = if f.delay.is_empty() {
                x
            } else {
                f.delay.push_back(x);
                f.delay.pop_front().unwrap()
            };
            *a = y;
            *b = y;
        }
        return;
    }
    let mut next = 0;
    for s in 0..n as usize {
        while next < events.len() && events[next].offset as usize == s {
            let e = events[next];
            let bytes = unsafe { std::slice::from_raw_parts(e.data, e.size as usize) }.to_vec();
            match bytes[0] & 0xf0 {
                0x90 => f.gate = true,
                0x80 => f.gate = false,
                _ => {}
            }
            SEEN.lock().unwrap().push((f.at + s as u64, bytes));
            next += 1;
        }
        // A DC level while a note is held: easy to find in the mix.
        let x = if f.gate { f.level } else { 0.0 };
        l[s] = x;
        r[s] = x;
    }
    f.at += u64::from(n);
}

/// A sidechained effect: its gain, less what the sidechain hears.
unsafe extern "C" fn render_sidechain(i: *mut c_void, l: *mut f32, r: *mut f32, sl: *const f32, sr: *const f32, n: u32) {
    let f = unsafe { &mut *i.cast::<Fake>() };
    SIDECHAINED.fetch_add(1, Ordering::SeqCst);
    let n = n as usize;
    let (l, r) = unsafe { (std::slice::from_raw_parts_mut(l, n), std::slice::from_raw_parts_mut(r, n)) };
    let (sl, sr) = unsafe { (std::slice::from_raw_parts(sl, n), std::slice::from_raw_parts(sr, n)) };
    let g = f.gain.unwrap_or(1.0);
    for s in 0..n {
        l[s] = l[s] * g - sl[s];
        r[s] = r[s] * g - sr[s];
    }
}

/// Where the song is: in an export, where the fake's own count has it.
unsafe extern "C" fn locate(i: *mut c_void, sample: i64) {
    let f = unsafe { &mut *i.cast::<Fake>() };
    if f.gain.is_none() && !f.log_locate {
        assert_eq!(f.at as i64, sample, "a render that never jumps locates where the samples counted are");
    }
    f.at = sample as u64;
    if f.log_locate {
        LOCATED.lock().unwrap().push(sample);
    }
}

unsafe extern "C" fn destroy(i: *mut c_void) {
    DESTROYED.fetch_add(1, Ordering::SeqCst);
    drop(unsafe { Box::from_raw(i.cast::<Fake>()) });
}

/// The fake host's table. No `external`: its instances count as external
/// plugins, let allocate on the audio thread (the fake's logs do).
fn host() -> CarveInstrumentHost {
    CarveInstrumentHost {
        context: std::ptr::null_mut(),
        create,
        prepare,
        render,
        destroy,
        latency,
        render_sidechain: Some(render_sidechain),
        locate: Some(locate),
        external: None,
        bind: None,
        unbind: None,
        set_delay: None,
        lend_audio: None,
        lend_font: None,
        release: None,
        lend_loop: None,
        lend_sfz: None,
    }
}

/// The contexts `create_noting` was called with, in order.
static CONTEXTS: Mutex<Vec<usize>> = Mutex::new(Vec::new());

unsafe extern "C" fn create_noting(context: *mut c_void, spec: *const c_char, err: *mut c_char, err_len: usize) -> *mut c_void {
    CONTEXTS.lock().unwrap().push(context as usize);
    unsafe { create(context, spec, err, err_len) }
}

/// Carve's own plugins: their audio calls stay under the allocation check.
unsafe extern "C" fn not_external(_: *mut c_void) -> i32 {
    0
}

fn song(plugin: &str) -> Song {
    Song::from_json(
        &serde_json::json!({
            "bpm": 120, "sampleRate": 48000, "tail": 0.1, "panLaw": "linear",
            "tracks": [{ "name": "Plugin", "volumeDb": 0,
                         "instrument": { "type": "hosted", "plugin": plugin, "level": 0.25 },
                         "clips": [{ "start": 0, "length": 4,
                                     "notes": [{ "beat": 1, "length": 1, "note": 60, "velocity": 100 }],
                                     "midi": [{ "beat": 1, "data": [0xf0, 0x7d, 1, 0xf7] },
                                              { "beat": 3, "data": [0xb0, 7, 64] },
                                              { "beat": 5, "data": [0xb0, 7, 0] }] }] }]
        })
        .to_string(),
    )
    .unwrap()
}

#[test]
fn a_hosted_instrument_plays_its_notes_and_is_freed() {
    // Without a host: a clear error, not a crash.
    assert!(render::render(&song("fake")).err().unwrap().contains("no instrument host"));


    // The host's own error comes back as the song's.
    assert!(render::render_hosted(&song("missing"), Some(&host())).err().unwrap().contains("no such plugin"));

    let out = render::render_hosted(&song("fake"), Some(&host())).unwrap();

    // Note on at beat 1 = sample 24000, off at beat 2 = 48000 (120 bpm, 48
    // kHz). The SysEx on the note's sample comes after it, as in tracktion;
    // the controller past the clip's end never comes.
    let seen = SEEN.lock().unwrap().clone();
    let expected: Vec<(u64, Vec<u8>)> = vec![
        (24000, vec![0x90, 60, 100]),
        (24000, vec![0xf0, 0x7d, 1, 0xf7]),
        (48000, vec![0x80, 60, 0]),
        (72000, vec![0xb0, 7, 64]),
    ];
    assert_eq!(seen, expected, "{seen:?}");

    // The fake's level, through a 0 dB fader at the centre of the linear law.
    let gain = out.left[30000];
    assert!((gain - 0.25).abs() < 1e-3, "{gain}");
    assert_eq!(out.left[23999], 0.0);
    assert_eq!(out.left[48001], 0.0);

    // Every instance made (the export's) is gone with the render.
    assert_eq!(CREATED.load(Ordering::SeqCst), DESTROYED.load(Ordering::SeqCst));
    assert!(CREATED.load(Ordering::SeqCst) >= 1);

    // Effects on the track (before its fader) and on the master (before its
    // volume) process the sound in order: 0.25 * 0.5 * 3.
    let mut with_effects = song("fake");
    with_effects.tracks[0].effects = vec![serde_json::json!({ "type": "hosted", "gain": 0.5 })];
    with_effects.master_effects = vec![serde_json::json!({ "type": "hosted", "gain": 3.0 })];
    let out = render::render_hosted(&with_effects, Some(&host())).unwrap();
    let level = out.left[30000];
    assert!((level - 0.375).abs() < 1e-3, "{level}");
    assert_eq!(CREATED.load(Ordering::SeqCst), DESTROYED.load(Ordering::SeqCst));

    // A track whose effect has latency, beside one with none, and a master
    // effect with latency too: the other track waits for it, and the render
    // drops the lag, so both notes still start on beat 1 (sample 24000).
    let mut late = song("fake");
    let mut other = late.tracks[0].clone();
    other.id = Some("other".into());
    other.instrument = serde_json::json!({ "type": "hosted", "level": 0.125 });
    late.tracks[0].effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0, "latency": 100 })];
    late.tracks.push(other);
    late.master_effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0, "latency": 30 })];
    let out = render::render_hosted(&late, Some(&host())).unwrap();
    assert_eq!(out.left[23999], 0.0);
    assert!((out.left[24000] - 0.375).abs() < 1e-3, "{}", out.left[24000]);
    assert_eq!(out.left.len(), render::render_hosted(&song("fake"), Some(&host())).unwrap().left.len());

    // A sidechain hears its source after the fader, even with the source
    // muted (as tracktion taps it before its mute): 0.125 less 0.25 * 0.5
    // (-6 dB). The muted source plays no part in the mix and has no stem.
    let mut keyed = song("fake");
    keyed.tracks[0].mute = true;
    keyed.tracks[0].volume_db = 20.0 * 0.5f64.log10();
    let mut listener = keyed.tracks[0].clone();
    listener.id = Some("listener".into());
    listener.mute = false;
    listener.volume_db = 0.0;
    listener.instrument = serde_json::json!({ "type": "hosted", "level": 0.125 });
    listener.effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0, "sidechain": "Plugin" })];
    keyed.tracks.push(listener);
    let (mix, stems) = render::render_stems_hosted(&keyed, Some(&host())).unwrap();
    assert!(mix.left[30000].abs() < 1e-6, "{}", mix.left[30000]);
    assert_eq!(stems.len(), 1);
    assert_eq!(stems[0].track, 1);
    assert_eq!(stems[0].left, mix.left);

    // A sidechain on a track the song does not have (a stem leaves it out)
    // hears silence, as tracktion's graph does a track it does not render:
    // still a sidechained effect, not one on its own.
    let mut unheard = keyed.clone();
    unheard.tracks.remove(0);
    let before = SIDECHAINED.load(Ordering::SeqCst);
    let out = render::render_hosted(&unheard, Some(&host())).unwrap();
    assert!(SIDECHAINED.load(Ordering::SeqCst) > before);
    assert!((out.left[30000] - 0.125).abs() < 1e-6, "{}", out.left[30000]);

    // Two tracks that hear each other cannot be ordered.
    let mut looped = keyed.clone();
    looped.tracks[0].mute = false;
    looped.tracks[0].effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0, "sidechain": "listener" })];
    assert!(render::render_hosted(&looped, Some(&host())).err().unwrap().contains("loop"));

    re_rendering_only_the_changed_tracks();
    located_as_playback_jumps();
    the_same_song_swapped_in_while_playing_changes_nothing();
    the_playhead_shows_what_is_heard();
    a_seek_strikes_what_is_held();
    playing_on_after_a_stop_releases_what_it_strikes();
    each_engine_has_its_own_host();
    assert_eq!(CREATED.load(Ordering::SeqCst), DESTROYED.load(Ordering::SeqCst));
}

/// Playing from inside notes strikes them again 0.1 ms in, as tracktion's
/// MIDI clips do, after the pitch bend and controllers set by then (by
/// number); a note ending within that 0.1 ms is not. Notes struck together
/// come again in the order they were struck, and a key struck twice at once
/// once (JUCE pairs the first with the second's note-on). Notes pair by key
/// and channel: the same key on another channel does not end one.
fn a_seek_strikes_what_is_held() {
    use carve_core::player::{self, Arrangement};

    let mut s = song("fake");
    s.tracks[0].instrument = serde_json::json!({ "type": "hosted", "level": 0.25, "logLocate": true });
    s.tracks[0].clips = serde_json::from_value(serde_json::json!([{
        "start": 0, "length": 4,
        "notes": [{ "beat": 1, "length": 2, "note": 60, "velocity": 100 }],
        "midi": [{ "beat": 0.5, "data": [0xb0, 64, 127] },
                 { "beat": 0.5, "data": [0xe0, 0, 80] },
                 { "beat": 1, "data": [0x90, 62, 90] },
                 { "beat": 1.5, "data": [0xb0, 7, 64] },
                 { "beat": 1.5, "data": [0xe0, 0, 70] },
                 { "beat": 1.25, "data": [0x90, 64, 90] },
                 { "beat": 1.5, "data": [0x91, 62, 50] },
                 { "beat": 1.6, "data": [0x81, 62, 0] },
                 { "beat": 1.75, "data": [0x90, 70, 90] },
                 { "beat": 1.75, "data": [0x90, 67, 90] },
                 { "beat": 1.75, "data": [0x90, 67, 91] },
                 { "beat": 2.00005, "data": [0x80, 64, 0] },
                 { "beat": 2.5, "data": [0x80, 67, 0] },
                 { "beat": 3, "data": [0x80, 70, 0] },
                 { "beat": 3, "data": [0x80, 62, 0] }] }]))
    .unwrap();
    let (mut controller, mut player) = player::new(512);
    controller.replace(Arrangement::prepare_hosted(&s, 48000.0, 512, Some(&host())).unwrap()).unwrap();
    SEEN.lock().unwrap().clear();
    controller.seek(48_000).unwrap(); // beat 2
    controller.play().unwrap();
    let (mut l, mut r) = (vec![0.0f32; 512], vec![0.0f32; 512]);
    player.process(&mut l, &mut r);
    let seen = SEEN.lock().unwrap().clone();
    let at = 48_005; // 0.1 ms at 48 kHz, rounded
    let expected: Vec<(u64, Vec<u8>)> = vec![
        (at, vec![0xe0, 0, 70]),
        (at, vec![0xb0, 7, 64]),
        (at, vec![0xb0, 64, 127]),
        (at, vec![0x90, 60, 100]),
        (at, vec![0x90, 62, 90]),
        (at, vec![0x90, 70, 90]),
        (at, vec![0x90, 67, 91]),
    ];
    assert_eq!(seen, expected, "{seen:?}");
    assert_eq!(l[4], 0.0);
    assert!(l[5] > 0.0, "the held notes were not struck again");
    drop(player);
    controller.collect_garbage();
    LOCATED.lock().unwrap().clear();
}

/// Stop goes back to where the sound was heard (the output's latency
/// behind): playing on from there strikes a note ending in between again,
/// and its release comes again too.
fn playing_on_after_a_stop_releases_what_it_strikes() {
    use carve_core::player::{self, Arrangement};

    let mut s = song("fake");
    s.tracks[0].instrument = serde_json::json!({ "type": "hosted", "level": 0.25, "logLocate": true });
    s.master_effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0, "latency": 1000 })];
    let (mut controller, mut player) = player::new(512);
    controller.replace(Arrangement::prepare_hosted(&s, 48000.0, 512, Some(&host())).unwrap()).unwrap();
    controller.play().unwrap();
    let (mut l, mut r) = (vec![0.0f32; 512], vec![0.0f32; 512]);
    // The note is beat 1 to 2: samples 24000 to 48000. Stopped at 48640,
    // heard at 47640.
    for _ in 0..95 {
        player.process(&mut l, &mut r);
    }
    controller.stop().unwrap();
    player.process(&mut l, &mut r);
    controller.play().unwrap();
    for _ in 0..20 {
        player.process(&mut l, &mut r);
    }
    assert!(l.iter().all(|x| *x == 0.0), "the note struck again was never released: {}", l[0]);
    drop(player);
    controller.collect_garbage();
    LOCATED.lock().unwrap().clear();
}

/// Playback tells a hosted instrument where each block is in the song:
/// straight on, then after a seek, then across a loop's jump (a block that
/// wraps is rendered in two, the second located at the loop's start; the
/// next block at what played past the jump).
fn located_as_playback_jumps() {
    use carve_core::player::{self, Arrangement};

    let mut s = song("fake");
    s.tracks[0].instrument = serde_json::json!({ "type": "hosted", "level": 0.25, "logLocate": true });
    let (mut controller, mut player) = player::new(512);
    controller.replace(Arrangement::prepare_hosted(&s, 48000.0, 512, Some(&host())).unwrap()).unwrap();
    controller.play().unwrap();
    let (mut l, mut r) = (vec![0.0f32; 512], vec![0.0f32; 512]);
    let mut block = |player: &mut player::Player| player.process(&mut l, &mut r);

    block(&mut player);
    block(&mut player);
    controller.seek(10_000).unwrap();
    block(&mut player);
    controller.seek(1000).unwrap();
    controller.set_loop(Some((1000, 1600))).unwrap();
    block(&mut player);
    block(&mut player);
    block(&mut player);
    assert_eq!(*LOCATED.lock().unwrap(), [0, 512, 10_000, 1000, 1512, 1000, 1424, 1000]);
    drop(player);
    controller.collect_garbage();
}

/// Re-rendering from the kept signals with only the changed tracks run
/// (`replay_changed`): the same bits as rendering the changed song in full,
/// as long as what changed is marked; a sidechain listening to a changed
/// track is re-rendered with it. Here rather than in its own test: the host
/// is set once per process, in the test above.
fn re_rendering_only_the_changed_tracks() {
    use carve_core::player::Arrangement;
    use carve_core::analysis::{self, Settings};
    use carve_core::render::{BLOCK_SIZE, Keep, render_prepared_stems_with};
    use std::sync::Arc;

    // A, B hearing A through a sidechain, and C on its own.
    let mut base = song("fake");
    base.tracks[0].effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0 })];
    let mut b = base.tracks[0].clone();
    b.name = "B".into();
    b.instrument = serde_json::json!({ "type": "hosted", "level": 0.125 });
    b.effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0, "sidechain": "Plugin" })];
    let mut c = base.tracks[0].clone();
    c.name = "C".into();
    c.instrument = serde_json::json!({ "type": "hosted", "level": 0.0625 });
    c.effects = Vec::new();
    base.tracks.push(b);
    base.tracks.push(c);

    let keep = Keep { dry: true, wet: true };
    let (base_mix, base_stems, _, kept) = render_prepared_stems_with(&base, Arrangement::prepare_hosted(&base, base.sample_rate, BLOCK_SIZE, Some(&host())).unwrap(), keep).unwrap();
    let (dry, wet) = (Arc::new(kept.dry), Arc::new(kept.wet));
    let (_, measured) = analysis::analyse_reusing(&base, &base_mix, &base_stems, &Settings::default(), &[]);
    assert_eq!(wet.len(), 3);

    // `changed` marked, the tracks it re-renders, and whether that comes out
    // as the full render of `song`. Where it does, measuring only the
    // re-rendered stems reports the same as measuring all of the full one.
    let replay = |song: &Song, changed: &[bool]| {
        let mut a = Arrangement::prepare_hosted(song, song.sample_rate, BLOCK_SIZE, Some(&host())).unwrap();
        let redone = a.replay_changed(&dry, Some(&wet), changed).unwrap();
        let (mix, stems, _, _) = render_prepared_stems_with(song, a, Keep::default()).unwrap();
        let (full, full_stems) = render::render_stems_hosted(song, Some(&host())).unwrap();
        let same = mix.left == full.left && mix.right == full.right && stems.iter().zip(&full_stems).all(|(x, y)| x.left == y.left && x.right == y.right);
        if same {
            let reuse: Vec<_> = (0..stems.len()).map(|i| (!redone.contains(&i)).then(|| &measured[i])).collect();
            let quick = serde_json::to_string(&analysis::analyse_reusing(song, &mix, &stems, &Settings::default(), &reuse).0).unwrap();
            let all = serde_json::to_string(&analysis::analyse(song, &full, &full_stems, &Settings::default())).unwrap();
            assert_eq!(quick, all, "measuring only {redone:?}");
        }
        (redone, same)
    };

    // Nothing changed, nothing marked: copied, and the same.
    assert_eq!(replay(&base, &[false, false, false]), (vec![], true));

    // A's effect turned down: A and B (which hears A) re-render.
    let mut quieter = base.clone();
    quieter.tracks[0].effects[0]["gain"] = serde_json::json!(0.5);
    assert_eq!(replay(&quieter, &[true, false, false]), (vec![0, 1], true));
    // ...and left unmarked, the stale copy shows: the marking is what counts.
    assert_eq!(replay(&quieter, &[false, false, false]), (vec![], false));

    // C's fader: C alone.
    let mut softer = base.clone();
    softer.tracks[2].volume_db = -6.0;
    assert_eq!(replay(&softer, &[false, false, true]), (vec![2], true));
}

/// Handing the player the same song while it plays, prepared against the
/// playing one as the app does after every edit: not a sample changes,
/// with a track whose effect has latency (so the others are delayed to
/// match), a sidechain, a note held across the swap and an audio clip
/// resampled as it plays.
fn the_same_song_swapped_in_while_playing_changes_nothing() {
    use carve_core::player::{self, Arrangement};

    let mut s = song("fake");
    let mut other = s.tracks[0].clone();
    other.id = Some("other".into());
    other.name = "Other".into();
    other.instrument = serde_json::json!({ "type": "hosted", "level": 0.125 });
    other.effects = vec![serde_json::json!({ "type": "hosted", "gain": 0.5, "sidechain": "Plugin" })];
    s.tracks[0].effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0, "latency": 96 })];
    s.tracks.push(other);

    // A 44.1k file played at 48k, through a resampler with a history.
    let wav = std::env::temp_dir().join(format!("carve-core-swap-{}.wav", std::process::id()));
    let frames: Vec<i16> = (0..44100).map(|i| ((i as f32 * 0.031).sin() * 12000.0) as i16).collect();
    let mut bytes = Vec::new();
    let data = (frames.len() * 2) as u32;
    for chunk in [&b"RIFF"[..], &(36 + data).to_le_bytes(), b"WAVEfmt ", &16u32.to_le_bytes(), &1u16.to_le_bytes(), &1u16.to_le_bytes(), &44100u32.to_le_bytes(), &88200u32.to_le_bytes(), &2u16.to_le_bytes(), &16u16.to_le_bytes(), b"data", &data.to_le_bytes()] {
        bytes.extend_from_slice(chunk);
    }
    for f in &frames {
        bytes.extend_from_slice(&f.to_le_bytes());
    }
    std::fs::write(&wav, bytes).unwrap();
    let mut clips = s.tracks[0].clone();
    clips.id = Some("clips".into());
    clips.name = "Clips".into();
    clips.instrument = serde_json::json!({ "type": "silence" });
    clips.effects = Vec::new();
    clips.clips = Vec::new();
    clips.audio_clips = serde_json::from_value(serde_json::json!([{ "start": 0.5, "length": 0.9, "file": wav.to_str().unwrap() }])).unwrap();
    s.tracks.push(clips);

    let play = |swap_at: Option<usize>| {
        let (mut controller, mut player) = player::new(512);
        let (first, mut layout, _) = Arrangement::prepare_against(&s, 48000.0, 512, None, Some(&host())).unwrap();
        controller.replace(first).unwrap();
        controller.play().unwrap();
        let mut out = Vec::new();
        let (mut l, mut r) = (vec![0.0f32; 512], vec![0.0f32; 512]);
        for b in 0..200 {
            if Some(b) == swap_at {
                let (next, next_layout, reuse) = Arrangement::prepare_against(&s, 48000.0, 512, Some(&layout), Some(&host())).unwrap();
                assert_eq!(reuse.created, 0, "{reuse:?}");
                layout = next_layout;
                controller.replace(next).unwrap();
            }
            player.process(&mut l, &mut r);
            out.extend_from_slice(&l);
            out.extend_from_slice(&r);
        }
        drop(player);
        controller.collect_garbage();
        out
    };
    let plain = play(None);
    assert!(plain.iter().any(|&v| v != 0.0));
    // Beat 1 is sample 24000: block 50 is mid-note.
    let swapped = play(Some(50));
    let first = plain.iter().zip(&swapped).position(|(a, b)| a.to_bits() != b.to_bits());
    let _ = std::fs::remove_file(&wav);
    assert_eq!(first, None, "first differs at {first:?} (block {})", first.unwrap_or(0) / 1024);
}

/// With an effect's latency, the playhead (`Status::audible`) is where the
/// sound leaving now is: held where playback starts or jumps until its sound
/// arrives, then that many samples behind, through a loop's wrap. Stopping
/// leaves the song there.
fn the_playhead_shows_what_is_heard() {
    use carve_core::player::{self, Arrangement};

    let mut s = song("fake");
    s.tracks[0].effects = vec![serde_json::json!({ "type": "hosted", "gain": 1.0, "latency": 1000 })];
    // It jumps: the fake is told to log its locates, not check them.
    s.tracks[0].instrument["logLocate"] = true.into();
    let (mut controller, mut player) = player::new(512);
    let (a, _, _) = Arrangement::prepare_against(&s, 48000.0, 512, None, Some(&host())).unwrap();
    assert_eq!(a.latency(), 1000);
    controller.replace(a).unwrap();
    let (mut l, mut r) = (vec![0.0f32; 512], vec![0.0f32; 512]);
    let mut block = |controller: &mut player::Controller| {
        player.process(&mut l, &mut r);
        (controller.status().position(), controller.status().audible())
    };

    controller.seek(10_000).unwrap();
    assert_eq!(block(&mut controller), (10_000, 10_000), "stopped, it is where it is");
    controller.play().unwrap();
    assert_eq!(block(&mut controller), (10_512, 10_000), "held until the start is heard");
    assert_eq!(block(&mut controller), (11_024, 10_024));
    for _ in 0..8 {
        block(&mut controller);
    }
    assert_eq!(block(&mut controller), (15_632, 14_632));

    // The tempo halved as it plays: twice as many samples to where it is and
    // to where it is heard, which go on from there one block at a time.
    let mut slow = s.clone();
    slow.bpm = 60.0;
    let (a, _, _) = Arrangement::prepare_against(&slow, 48000.0, 512, None, Some(&host())).unwrap();
    controller.replace(a).unwrap();
    assert_eq!(block(&mut controller), (31_776, 29_776));
    assert_eq!(block(&mut controller), (32_288, 31_288));
    // A latency on, all that is heard is at the new tempo.
    assert_eq!(block(&mut controller), (32_800, 31_800));

    // A jump: held at once, then on from there.
    controller.seek(48_000).unwrap();
    assert_eq!(block(&mut controller), (48_512, 48_000));
    assert_eq!(block(&mut controller), (49_024, 48_024));

    // A loop over 2000 samples wraps (more than once in the latency): the
    // playhead follows the wraps a latency late, never leaving the loop.
    controller.set_loop(Some((50_000, 52_000))).unwrap();
    controller.seek(51_000).unwrap();
    let mut seen = Vec::new();
    for _ in 0..12 {
        seen.push(block(&mut controller).1);
    }
    assert_eq!(seen[0], 51_000);
    assert_eq!(seen[1], 51_024, "{seen:?}");
    // Block 4 ends 2048 output samples in, heard 1048: past the wrap at 1000.
    assert_eq!(seen[3], 50_048, "{seen:?}");
    assert!(seen.iter().all(|&p| (50_000..52_000).contains(&p)), "{seen:?}");

    // Stopped: where it was heard, and playing again goes on from there.
    let heard = seen[11];
    controller.stop().unwrap();
    assert_eq!(block(&mut controller), (heard, heard));
    controller.set_loop(None).unwrap();
    controller.play().unwrap();
    assert_eq!(block(&mut controller), (heard + 512, heard));
    drop(player);
    controller.collect_garbage();
    LOCATED.lock().unwrap().clear();
}

/// Two engines in one process, each with its own host table: each song's
/// instruments are made by its own engine's host (its context), not by
/// whichever was set first. An instance the host says is its own (not
/// external) renders under the caller's allocation check like any of
/// carve-core's instruments (the fake's render allocates only to log
/// events, and this song has no notes in the block checked).
fn each_engine_has_its_own_host() {
    use carve_core::player::Arrangement;

    let (mut a, mut b) = (0u8, 0u8);
    let host_a = CarveInstrumentHost { context: (&raw mut a).cast(), create: create_noting, ..host() };
    let host_b = CarveInstrumentHost { context: (&raw mut b).cast(), create: create_noting, external: Some(not_external), ..host() };
    CONTEXTS.lock().unwrap().clear();
    let mut quiet = song("fake");
    quiet.tracks[0].clips.clear();
    let first = Arrangement::prepare_hosted(&quiet, 48000.0, 512, Some(&host_a)).unwrap();
    let second = Arrangement::prepare_hosted(&quiet, 48000.0, 512, Some(&host_b)).unwrap();
    assert_eq!(*CONTEXTS.lock().unwrap(), vec![(&raw mut a) as usize, (&raw mut b) as usize]);
    drop((first, second));

    let out = render::render_hosted(&quiet, Some(&host_b)).unwrap();
    assert!(out.left.iter().all(|&v| (v - 0.25).abs() < 1e-3 || v == 0.0));
}
