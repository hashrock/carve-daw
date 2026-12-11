//! The Rust half of reference/wavetable/compare.sh.
//!
//!   wavetable_reference cases <cases.json> <outdir>
//!       For each case: writes <name>.case, the resolved settings and the
//!       events as plain text for the C++ driver (ref_render.cpp), and
//!       <name>.rust.f32, the Rust render (left then right, raw f32). Both
//!       sides render in 512-sample blocks with each event at its offset.
//!       Prints one line per case: name, seconds of audio, render seconds.
//!   wavetable_reference table <index> <out.f32>
//!       A factory table's frames, then every band-limited copy, raw f32, as
//!       `ref_render --table` writes it.
//!   wavetable_reference diff <a.f32> <b.f32>
//!       Max abs difference, how many samples differ, the first that does.
//!
//! A case: { "name", "instrument": { "type": "wavetable", ... }, "seconds",
//!   "notes": [[at, length, note, velocity], ...]   (samples, 0..127),
//!   "events": [[at, "bend", 0..16383] | [at, "cc", number, value], ...],
//!   "repeat": n }   (renders n times, for timing; the output is the last)

use std::fmt::Write as _;
use std::time::Instant;

use carve_core::event::{Event, TimedEvent};
use carve_core::instruments::wavetable::settings;
use carve_core::instruments::wavetable::synth::{EnvSettings, Settings};

const BLOCK: usize = 512;
const RATE: f64 = 44100.0;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    match args.get(1).map(String::as_str) {
        Some("cases") if args.len() == 4 => cases(&args[2], &args[3]),
        Some("diff") if args.len() == 4 => diff(&args[2], &args[3]),
        Some("table") if args.len() == 4 => table(args[2].parse().unwrap(), &args[3]),
        _ => {
            eprintln!("usage: wavetable_reference cases <cases.json> <outdir> | table <index> <out.f32> | diff <a.f32> <b.f32>");
            std::process::exit(2);
        }
    }
}

/// (sample, event, the same as the C++ driver's text)
fn case_events(c: &serde_json::Value) -> Vec<(usize, Event, String)> {
    let mut ev = Vec::new();
    for n in c["notes"].as_array().map(Vec::as_slice).unwrap_or_default() {
        let at = n[0].as_u64().unwrap() as usize;
        let len = n[1].as_u64().unwrap() as usize;
        let note = n[2].as_u64().unwrap() as u8;
        let vel = n[3].as_u64().unwrap() as u8;
        ev.push((at, Event::NoteOn { note, velocity: Event::velocity_from_midi(vel) }, format!("on {note} {vel}")));
        ev.push((at + len.max(1), Event::NoteOff { note }, format!("off {note}")));
    }
    for e in c["events"].as_array().map(Vec::as_slice).unwrap_or_default() {
        let at = e[0].as_u64().unwrap() as usize;
        match e[1].as_str().unwrap() {
            "bend" => {
                let v = e[2].as_i64().unwrap() as i32;
                // As JUCE's Engine::handle converts the wheel.
                ev.push((at, Event::PitchBend((v - 8192) as f32 / 8192.0), format!("bend {v}")));
            }
            "cc" => {
                let (number, value) = (e[2].as_u64().unwrap() as u8, e[3].as_u64().unwrap() as u8);
                ev.push((at, Event::Controller { number, value }, format!("cc {number} {value}")));
            }
            other => panic!("unknown event '{other}'"),
        }
    }
    // By time; at the same sample, note-offs first (as the song renderer
    // does), otherwise in the order given.
    let rank = |e: &Event| if matches!(e, Event::NoteOff { .. }) { 0 } else { 1 };
    ev.sort_by(|a, b| a.0.cmp(&b.0).then(rank(&a.1).cmp(&rank(&b.1))));
    ev
}

fn bits(x: f32) -> String {
    format!("{:08x}", x.to_bits())
}

/// The resolved settings, every field, in a form the C++ reads exactly.
fn dump_settings(s: &Settings, tables: [usize; 2], out: &mut String) {
    let mut f = |k: &str, v: f32| writeln!(out, "f {k} {}", bits(v)).unwrap();
    for (o, os) in s.osc.iter().enumerate() {
        f(&format!("osc{o}.position"), os.position);
        f(&format!("osc{o}.semitones"), os.semitones);
        f(&format!("osc{o}.cents"), os.cents);
        f(&format!("osc{o}.level"), os.level);
        f(&format!("osc{o}.pan"), os.pan);
        f(&format!("osc{o}.detune"), os.detune);
        f(&format!("osc{o}.blend"), os.blend);
        f(&format!("osc{o}.width"), os.width);
        f(&format!("osc{o}.phase"), os.phase);
        f(&format!("osc{o}.randomPhase"), os.random_phase);
        f(&format!("osc{o}.warpAmount"), os.warp_amount);
    }
    f("subLevel", s.sub_level);
    f("noiseLevel", s.noise_level);
    f("noiseColour", s.noise_colour);
    f("cutoff", s.cutoff);
    f("resonance", s.resonance);
    f("drive", s.drive);
    f("keyTrack", s.key_track);
    f("envAmount", s.env_amount);
    let mut env = |name: &str, e: &EnvSettings| {
        f(&format!("{name}.attack"), e.attack);
        f(&format!("{name}.decay"), e.decay);
        f(&format!("{name}.sustain"), e.sustain);
        f(&format!("{name}.release"), e.release);
    };
    env("amp", &s.amp);
    env("env2", &s.env2);
    env("env3", &s.env3);
    for (i, l) in s.lfo.iter().enumerate() {
        f(&format!("lfo{i}.rateHz"), l.rate_hz);
    }
    for (i, m) in s.mod_slots.iter().enumerate() {
        f(&format!("mod{i}.amount"), m.amount);
    }
    f("glide", s.glide);
    f("bendRange", s.bend_range);
    f("velocity", s.velocity);
    f("volume", s.volume);

    let mut i = |k: &str, v: i32| writeln!(out, "i {k} {v}").unwrap();
    i("tableA", tables[0] as i32);
    i("tableB", tables[1] as i32);
    for (o, os) in s.osc.iter().enumerate() {
        i(&format!("osc{o}.on"), os.on as i32);
        i(&format!("osc{o}.voices"), os.voices);
        i(&format!("osc{o}.warp"), os.warp as i32);
    }
    i("subOn", s.sub_on as i32);
    i("subShape", s.sub_shape);
    i("subOctave", s.sub_octave);
    i("noiseOn", s.noise_on as i32);
    i("filter", s.filter as i32);
    for (n, l) in s.lfo.iter().enumerate() {
        i(&format!("lfo{n}.shape"), l.shape as i32);
        i(&format!("lfo{n}.retrigger"), l.retrigger as i32);
    }
    for (n, m) in s.mod_slots.iter().enumerate() {
        i(&format!("mod{n}.source"), m.source);
        i(&format!("mod{n}.dest"), m.dest);
    }
    i("polyphony", s.polyphony);
    i("legato", s.legato as i32);
}

fn cases(path: &str, out_dir: &str) {
    let list: Vec<serde_json::Value> = serde_json::from_str(&std::fs::read_to_string(path).unwrap()).unwrap();
    let out_dir = std::path::Path::new(out_dir);
    std::fs::create_dir_all(out_dir).unwrap();

    for c in &list {
        let name = c["name"].as_str().unwrap();
        let total = (c["seconds"].as_f64().unwrap() * RATE).round() as usize;
        let repeat = c.get("repeat").and_then(|r| r.as_u64()).unwrap_or(1);
        let events = case_events(c);

        let resolved = settings::from_spec(&c["instrument"]).unwrap_or_else(|e| panic!("{name}: {e}"));
        let mut text = format!("samples {total}\nrepeat {repeat}\n");
        dump_settings(&resolved.settings, resolved.tables, &mut text);
        for (at, _, e) in &events {
            writeln!(text, "ev {at} {e}").unwrap();
        }
        std::fs::write(out_dir.join(format!("{name}.case")), text).unwrap();

        let (mut left, mut right) = (vec![0.0f32; total], vec![0.0f32; total]);
        let mut render_s = 0.0;
        for _ in 0..repeat {
            // Through the registry, as a song would make it; the tables are
            // built here, outside the timing.
            let mut inst = carve_core::instruments::create(&c["instrument"]).unwrap();
            inst.prepare(RATE, BLOCK);

            let t0 = Instant::now();
            let mut block_events = Vec::with_capacity(events.len());
            let mut next = 0;
            let mut start = 0;
            while start < total {
                let n = BLOCK.min(total - start);
                block_events.clear();
                while next < events.len() && events[next].0 < start + n {
                    block_events.push(TimedEvent { offset: events[next].0 - start, event: events[next].1 });
                    next += 1;
                }
                let (l, r) = (&mut left[start..start + n], &mut right[start..start + n]);
                assert_no_alloc::assert_no_alloc(|| inst.render(&block_events, l, r));
                start += n;
            }
            render_s += t0.elapsed().as_secs_f64();
        }

        let mut bytes = Vec::with_capacity(total * 8);
        for x in left.iter().chain(&right) {
            bytes.extend_from_slice(&x.to_le_bytes());
        }
        std::fs::write(out_dir.join(format!("{name}.rust.f32")), bytes).unwrap();
        println!("{name} {:.3} {:.6}", total as f64 / RATE, render_s / repeat as f64);
    }
}

fn table(index: usize, path: &str) {
    use carve_core::instruments::wavetable::table::{NUM_LEVELS, factory_table};
    let t = factory_table(index).expect("no such table");
    let mut bytes = Vec::new();
    let mut put = |x: &f32| bytes.extend_from_slice(&x.to_le_bytes());
    t.raw.iter().for_each(&mut put);
    for f in 0..t.num_frames {
        for l in 0..NUM_LEVELS {
            t.get(f, l).iter().for_each(&mut put);
        }
    }
    std::fs::write(path, bytes).unwrap();
}

fn read_f32(path: &str) -> Vec<f32> {
    std::fs::read(path).unwrap().chunks_exact(4).map(|b| f32::from_le_bytes(b.try_into().unwrap())).collect()
}

fn diff(a: &str, b: &str) {
    let (a, b) = (read_f32(a), read_f32(b));
    if a.len() != b.len() {
        println!("length differs: {} vs {}", a.len(), b.len());
        std::process::exit(1);
    }
    let (mut max, mut count, mut first) = (0.0f64, 0usize, None);
    let peak = a.iter().fold(0.0f32, |m, x| m.max(x.abs()));
    for (i, (x, y)) in a.iter().zip(&b).enumerate() {
        if x.to_bits() != y.to_bits() {
            count += 1;
            first.get_or_insert(i);
            max = max.max((f64::from(*x) - f64::from(*y)).abs());
        }
    }
    match first {
        None => println!("identical"),
        Some(i) => println!(
            "max {max:.2e} ({:.0} dB re peak) {count}/{} differ from {}{}",
            20.0 * (max / f64::from(peak)).log10(),
            a.len(),
            if i < a.len() / 2 { "L" } else { "R" },
            i % (a.len() / 2)
        ),
    }
}
