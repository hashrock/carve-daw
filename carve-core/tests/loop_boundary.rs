//! A loop's jump inside a block: the notes, the audio clips, the faders'
//! curves and the effects all jump on the same sample. What the player puts
//! out in fixed blocks is, to the bit, what it puts out when the caller ends
//! a block wherever the loop does.

use std::ffi::{CStr, c_char, c_void};

use carve_core::instruments::hosted::{CarveHostEvent, CarveInstrumentHost};
use carve_core::player::{self, Arrangement};
use carve_core::song::Song;

const RATE: f64 = 44100.0;

/// An effect whose gain is the song's position, so one told the wrong place
/// is heard, less what its sidechain hears.
struct Place {
    at: i64,
    delay: std::collections::VecDeque<(f32, f32)>,
}

impl Place {
    fn process(&mut self, l: &mut [f32], r: &mut [f32], side: Option<(&[f32], &[f32])>) {
        for s in 0..l.len() {
            let gain = 0.5 + (self.at + s as i64) as f32 * 1.0e-5;
            let (sl, sr) = side.map_or((0.0, 0.0), |(sl, sr)| (sl[s], sr[s]));
            self.delay.push_back((l[s] * gain - sl, r[s] * gain - sr));
            (l[s], r[s]) = self.delay.pop_front().unwrap();
        }
    }
}

unsafe extern "C" fn create(_: *mut c_void, spec: *const c_char, _: *mut c_char, _: usize) -> *mut c_void {
    let spec: serde_json::Value = serde_json::from_str(unsafe { CStr::from_ptr(spec) }.to_str().unwrap()).unwrap();
    let mut delay = std::collections::VecDeque::with_capacity(1024);
    delay.extend(std::iter::repeat_n((0.0, 0.0), spec["latency"].as_u64().unwrap_or(0) as usize));
    Box::into_raw(Box::new(Place { at: 0, delay })).cast()
}

unsafe extern "C" fn prepare(_: *mut c_void, _: f64, _: u32) {}

unsafe extern "C" fn latency(i: *mut c_void) -> u32 {
    unsafe { &*i.cast::<Place>() }.delay.len() as u32
}

unsafe extern "C" fn render(i: *mut c_void, _: *const CarveHostEvent, _: usize, l: *mut f32, r: *mut f32, n: u32) {
    let (l, r) = unsafe { (std::slice::from_raw_parts_mut(l, n as usize), std::slice::from_raw_parts_mut(r, n as usize)) };
    unsafe { &mut *i.cast::<Place>() }.process(l, r, None);
}

unsafe extern "C" fn render_sidechain(i: *mut c_void, l: *mut f32, r: *mut f32, sl: *const f32, sr: *const f32, n: u32) {
    let n = n as usize;
    let (l, r) = unsafe { (std::slice::from_raw_parts_mut(l, n), std::slice::from_raw_parts_mut(r, n)) };
    let side = unsafe { (std::slice::from_raw_parts(sl, n), std::slice::from_raw_parts(sr, n)) };
    unsafe { &mut *i.cast::<Place>() }.process(l, r, Some(side));
}

unsafe extern "C" fn locate(i: *mut c_void, sample: i64) {
    unsafe { &mut *i.cast::<Place>() }.at = sample;
}

unsafe extern "C" fn destroy(i: *mut c_void) {
    drop(unsafe { Box::from_raw(i.cast::<Place>()) });
}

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

/// A mono 16-bit WAV of a rising tone, so no two places in it are alike.
fn wav(name: &str, rate: u32) -> std::path::PathBuf {
    let path = std::env::temp_dir().join(format!("carve-core-loop-{name}-{}.wav", std::process::id()));
    let frames: Vec<i16> = (0..rate).map(|i| ((i as f32 * (0.02 + i as f32 * 1.0e-6)).sin() * 12000.0) as i16).collect();
    let data = (frames.len() * 2) as u32;
    let mut bytes = Vec::new();
    for chunk in [&b"RIFF"[..], &(36 + data).to_le_bytes(), b"WAVEfmt ", &16u32.to_le_bytes(), &1u16.to_le_bytes(), &1u16.to_le_bytes(), &rate.to_le_bytes(), &(rate * 2).to_le_bytes(), &2u16.to_le_bytes(), &16u16.to_le_bytes(), b"data", &data.to_le_bytes()] {
        bytes.extend_from_slice(chunk);
    }
    for f in &frames {
        bytes.extend_from_slice(&f.to_le_bytes());
    }
    std::fs::write(&path, bytes).unwrap();
    path
}

/// The mix (left, right), then each track's stem (left, right).
type Out = Vec<Vec<f32>>;

/// `total` samples of `song` looping over `region`, in blocks of `block`;
/// `split`: a block also ends where the loop does.
fn play(song: &Song, region: (u64, u64), total: usize, block: usize, split: bool) -> Out {
    let (mut c, mut p) = player::new(block);
    let host = host();
    let (arrangement, _, _) = Arrangement::prepare_against(song, RATE, block, None, Some(&host)).unwrap();
    c.replace(arrangement).unwrap();
    c.set_loop(Some(region)).unwrap();
    c.seek(region.0).unwrap();
    c.play().unwrap();

    let tracks = song.tracks.len();
    let mut out: Out = vec![Vec::new(); 2 + 2 * tracks];
    let (mut l, mut r) = (vec![0.0; block], vec![0.0; block]);
    let (mut sl, mut sr) = (vec![0.0; block * tracks], vec![0.0; block * tracks]);
    let mut done = 0;
    while done < total {
        let mut n = block.min(total - done);
        if split {
            let length = (region.1 - region.0) as usize;
            n = n.min(length - done % length).min(block - done % block);
        }
        p.process_with_stems(&mut l[..n], &mut r[..n], &mut sl[..n * tracks], &mut sr[..n * tracks]);
        out[0].extend_from_slice(&l[..n]);
        out[1].extend_from_slice(&r[..n]);
        for t in 0..tracks {
            out[2 + 2 * t].extend_from_slice(&sl[t * n..(t + 1) * n]);
            out[3 + 2 * t].extend_from_slice(&sr[t * n..(t + 1) * n]);
        }
        done += n;
    }
    out
}

#[test]
fn everything_jumps_on_the_loops_last_sample() {
    let (same_rate, resampled) = (wav("same", 44100), wav("resampled", 48000));
    let curve = |a: f64, b: f64| serde_json::json!([{ "beat": 0, "value": a }, { "beat": 1, "value": b }]);
    let effect = |latency: usize| serde_json::json!({ "type": "hosted", "latency": latency });
    let song = Song::from_json(
        &serde_json::json!({
            "bpm": 120, "tail": 0,
            "tracks": [
                { "id": "tone", "instrument": { "type": "testTone", "release": 0.001 }, "group": "g",
                  "clips": [{ "start": 0, "length": 8, "notes": [{ "beat": 0, "length": 0.1, "note": 69 }, { "beat": 0.2, "length": 4, "note": 72 }] }],
                  "volumeAutomation": curve(0.1, 0.9), "sends": [{ "to": "r", "gainDb": -3 }] },
                { "id": "clip", "instrument": { "type": "silence" }, "panAutomation": curve(-1.0, 1.0),
                  "audioClips": [{ "start": 0, "length": 1, "file": same_rate.to_str().unwrap() }],
                  "effects": [effect(0), { "type": "hosted", "sidechain": "tone" }] },
                { "id": "late", "instrument": { "type": "silence" }, "effects": [effect(100)],
                  "audioClips": [{ "start": 0.005, "length": 1, "file": resampled.to_str().unwrap() }] }
            ],
            "groups": [{ "id": "g", "effects": [effect(30)] }],
            "returns": [{ "id": "r", "effects": [effect(0)] }],
            "masterEffects": [effect(0)]
        })
        .to_string(),
    )
    .unwrap();

    // Loops of several blocks, from the song's start and from inside it, one
    // shorter than a block, and one whose end is a block's.
    for (region, block) in [((0, 5000), 512), ((1000, 7001), 512), ((1000, 7001), 1024), ((300, 500), 512), ((0, 2048), 512)] {
        let whole = play(&song, region, 40000, block, false);
        let split = play(&song, region, 40000, block, true);
        assert!(whole.iter().all(|c| c.iter().any(|&x| x != 0.0)), "a silent output checks nothing");
        for (c, (a, b)) in whole.iter().zip(&split).enumerate() {
            let first = a.iter().zip(b).position(|(a, b)| a.to_bits() != b.to_bits());
            assert_eq!(first, None, "loop {region:?} in blocks of {block}: output {c} differs");
        }
    }
    let _ = (std::fs::remove_file(same_rate), std::fs::remove_file(resampled));
}
