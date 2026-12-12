//! carve-core-play <song.json> [options]
//!
//! Plays a song on the default output device. Commands on stdin (one per
//! line): `p` play/stop, `0` back to the start, `r` reload the song while it
//! plays, `q` quit.
//!
//!   --seconds S        play for S seconds, then quit (no stdin)
//!   --loop A:B         loop beats A..B
//!   --buffer N         ask the device for N-frame buffers
//!   --watch            reload whenever the file changes
//!   --swap-every S     reload every S seconds (a stress test of swapping)

use std::io::BufRead;
use std::sync::mpsc;
use std::time::{Duration, Instant, SystemTime};

use carve_core::audio::Output;
use carve_core::player::{self, Arrangement, Session};
use carve_core::song::Song;

struct Options {
    path: String,
    seconds: Option<f64>,
    looping: Option<(f64, f64)>,
    buffer: Option<u32>,
    watch: bool,
    swap_every: Option<f64>,
}

fn parse() -> Result<Options, String> {
    let mut args = std::env::args().skip(1);
    let mut o = Options { path: String::new(), seconds: None, looping: None, buffer: None, watch: false, swap_every: None };
    let num = |v: Option<String>, what: &str| v.and_then(|s| s.parse::<f64>().ok()).ok_or(format!("{what} needs a number"));
    while let Some(a) = args.next() {
        match a.as_str() {
            "--seconds" => o.seconds = Some(num(args.next(), "--seconds")?),
            "--buffer" => o.buffer = Some(num(args.next(), "--buffer")? as u32),
            "--swap-every" => o.swap_every = Some(num(args.next(), "--swap-every")?),
            "--watch" => o.watch = true,
            "--loop" => {
                let v = args.next().ok_or("--loop needs A:B")?;
                let (a, b) = v.split_once(':').ok_or("--loop needs A:B")?;
                o.looping = Some((a.parse().map_err(|_| "bad loop start")?, b.parse().map_err(|_| "bad loop end")?));
            }
            _ if o.path.is_empty() && !a.starts_with("--") => o.path = a,
            _ => return Err(format!("unknown argument {a}")),
        }
    }
    if o.path.is_empty() {
        return Err("usage: carve-core-play <song.json> [--seconds S] [--loop A:B] [--buffer N] [--watch] [--swap-every S]".into());
    }
    Ok(o)
}

fn read(path: &str) -> Result<Song, String> {
    let text = std::fs::read_to_string(path).map_err(|e| format!("{path}: {e}"))?;
    Song::from_json(&text)
}

fn modified(path: &str) -> Option<SystemTime> {
    std::fs::metadata(path).and_then(|m| m.modified()).ok()
}

fn main() {
    if let Err(e) = run() {
        eprintln!("error: {e}");
        std::process::exit(1);
    }
}

fn run() -> Result<(), String> {
    let o = parse()?;
    let output = Output::open_default(o.buffer)?;
    let rate = output.sample_rate();
    println!("device: {} at {} Hz, {} channels", output.device_name(), rate, output.channels());

    let (controller, player) = player::new(carve_core::player::SCRATCH);
    let mut session = Session::new(controller, rate, player.max_block());
    let song = read(&o.path)?;
    let t0 = Instant::now();
    session.load(&song)?;
    println!("prepared in {:.0} ms", t0.elapsed().as_secs_f64() * 1e3);
    let end = Arrangement::prepare(&song, rate, 1).map(|a| a.end()).unwrap_or(0);
    if let Some((a, b)) = o.looping {
        let tempo = player::TempoMap::new(&song, rate);
        session.controller().set_loop(Some((tempo.beat_to_sample(a), tempo.beat_to_sample(b))))?;
    }

    let running = output.start(player)?;
    session.controller().play()?;

    // stdin on its own thread, so the status line keeps ticking.
    let (tx, rx) = mpsc::channel::<String>();
    if o.seconds.is_none() {
        println!("commands: p play/stop, 0 start, r reload, q quit");
        std::thread::spawn(move || {
            for line in std::io::stdin().lock().lines().map_while(Result::ok) {
                if tx.send(line).is_err() {
                    break;
                }
            }
        });
    }

    let started = Instant::now();
    let mut last_swap = Instant::now();
    let mut last_status = Instant::now();
    let mut mtime = modified(&o.path);
    let mut swaps = 0u32;
    let mut worst_load = 0.0f64;

    loop {
        std::thread::sleep(Duration::from_millis(20));
        session.controller().collect_garbage();

        let mut reload = false;
        while let Ok(cmd) = rx.try_recv() {
            match cmd.trim() {
                "p" if session.controller().status().is_playing() => session.controller().stop()?,
                "p" => session.controller().play()?,
                "0" => session.controller().seek(0)?,
                "r" => reload = true,
                "q" => return finish(&running, swaps, worst_load),
                other => println!("? {other}"),
            }
        }
        if o.watch && modified(&o.path) != mtime {
            mtime = modified(&o.path);
            reload = true;
        }
        if o.swap_every.is_some_and(|s| last_swap.elapsed().as_secs_f64() >= s) {
            reload = true;
        }
        if reload {
            last_swap = Instant::now();
            let t0 = Instant::now();
            match read(&o.path).and_then(|song| session.load(&song)) {
                Ok(reuse) => {
                    swaps += 1;
                    if o.swap_every.is_none() {
                        println!(
                            "reloaded in {:.0} ms: {} tracks kept, {} updated, {} rebuilt",
                            t0.elapsed().as_secs_f64() * 1e3,
                            reuse.kept,
                            reuse.updated,
                            reuse.created
                        );
                    }
                }
                // A half-saved file: keep playing what there is.
                Err(e) => println!("reload failed, still playing the last song: {e}"),
            }
        }

        if last_status.elapsed() >= Duration::from_millis(500) {
            last_status = Instant::now();
            let st = session.controller().status().clone();
            let load = running.stats.take_peak_load();
            worst_load = worst_load.max(load);
            println!(
                "{} {:7.2} s / {:.2} s  peak load {:5.1}%  overruns {}  buffer {} frames",
                if st.is_playing() { ">" } else { "■" },
                st.position() as f64 / rate,
                end as f64 / rate,
                load * 100.0,
                running.stats.overruns(),
                running.stats.max_frames()
            );
        }
        if o.seconds.is_some_and(|s| started.elapsed().as_secs_f64() >= s) {
            return finish(&running, swaps, worst_load);
        }
    }
}

fn finish(running: &carve_core::audio::Running, swaps: u32, worst_load: f64) -> Result<(), String> {
    let s = &running.stats;
    println!(
        "done: {} callbacks, {} overruns, {} device errors, worst peak load {:.1}%, {} swaps",
        s.callbacks(),
        s.overruns(),
        s.errors(),
        worst_load.max(s.take_peak_load()) * 100.0,
        swaps
    );
    Ok(())
}
