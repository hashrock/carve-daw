//! The Rust half of reference/drums/compare.sh: renders every case in
//! cases.json the way the C++ driver (reference/drums/ref_render.cpp) does --
//! 512-sample blocks, events at their sample offset within the block -- and
//! writes the left channel as raw little-endian f32, one file per case.
//!
//!   cargo run --release --example drums_reference -- cases.json <outdir>
//!
//! Prints one line per case: name, prepare seconds, render seconds.

use std::time::Instant;

use carve_core::event::{Event, TimedEvent};

const BLOCK: usize = 512;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 3 {
        eprintln!("usage: drums_reference <cases.json> <outdir>");
        std::process::exit(2);
    }
    let cases: Vec<serde_json::Value> = serde_json::from_str(&std::fs::read_to_string(&args[1]).unwrap()).unwrap();
    let out_dir = std::path::Path::new(&args[2]);
    std::fs::create_dir_all(out_dir).unwrap();

    for c in &cases {
        let name = c["name"].as_str().unwrap();
        let rate = c["rate"].as_f64().unwrap();
        let total = c["samples"].as_u64().unwrap() as usize;
        let repeat = c.get("repeat").and_then(|r| r.as_u64()).unwrap_or(1);
        let events: Vec<(usize, u8, u8)> = c["events"]
            .as_array()
            .unwrap()
            .iter()
            .map(|e| (e[0].as_u64().unwrap() as usize, e[1].as_u64().unwrap() as u8, e[2].as_u64().unwrap() as u8))
            .collect();

        let mut out = vec![0.0f32; total];
        let (mut prepare_s, mut render_s) = (0.0, 0.0);

        for _ in 0..repeat {
            let t0 = Instant::now();
            let mut inst = carve_core::instruments::create(&c["instrument"]).unwrap_or_else(|e| panic!("{name}: {e}"));
            inst.prepare(rate, BLOCK);
            prepare_s += t0.elapsed().as_secs_f64();

            let t1 = Instant::now();
            let mut right = vec![0.0f32; BLOCK];
            let mut block_events = Vec::with_capacity(events.len());
            let mut next = 0;
            let mut start = 0;
            while start < total {
                let n = BLOCK.min(total - start);
                block_events.clear();
                while next < events.len() && events[next].0 < start + n {
                    let (at, note, vel) = events[next];
                    block_events.push(TimedEvent { offset: at - start, event: Event::NoteOn { note, velocity: Event::velocity_from_midi(vel) } });
                    next += 1;
                }
                inst.render(&block_events, &mut out[start..start + n], &mut right[..n]);
                assert!(out[start..start + n] == right[..n], "{name}: channels differ");
                start += n;
            }
            render_s += t1.elapsed().as_secs_f64();
        }

        let bytes: Vec<u8> = out.iter().flat_map(|s| s.to_le_bytes()).collect();
        std::fs::write(out_dir.join(format!("{name}.f32")), bytes).unwrap();
        println!("{name}\t{:.6}\t{:.6}", prepare_s / repeat as f64, render_s / repeat as f64);
    }
}
