//! The audio device: a `Player` driven by cpal's output callback, on macOS,
//! iOS, Windows and Linux alike. tracktion's DeviceManager, reduced to the
//! default output device.
//!
//! The callback splits the device's buffer into blocks of at most the
//! player's `max_block`, renders, and interleaves. It also times itself:
//! the share of the buffer's duration spent rendering is the CPU load, and a
//! callback over 100% is a dropout the listener heard.

use std::sync::Arc;
use std::sync::atomic::{AtomicU32, AtomicU64, Ordering};
use std::time::Instant;

use cpal::traits::{DeviceTrait, HostTrait, StreamTrait};

use crate::player::Player;

/// Measured by the callback; read and reset from any thread.
#[derive(Default)]
pub struct CallbackStats {
    callbacks: AtomicU64,
    /// Callbacks that took longer than the audio they produced lasts.
    overruns: AtomicU64,
    /// Highest load since the last `take_peak_load`, in millionths.
    peak_load_ppm: AtomicU32,
    /// Largest buffer the device asked for, in frames.
    max_frames: AtomicU32,
    errors: AtomicU64,
}

impl CallbackStats {
    pub fn callbacks(&self) -> u64 {
        self.callbacks.load(Ordering::Relaxed)
    }
    pub fn overruns(&self) -> u64 {
        self.overruns.load(Ordering::Relaxed)
    }
    pub fn max_frames(&self) -> u32 {
        self.max_frames.load(Ordering::Relaxed)
    }
    pub fn errors(&self) -> u64 {
        self.errors.load(Ordering::Relaxed)
    }
    /// The highest load (1.0 = the whole buffer's duration) since the last call.
    pub fn take_peak_load(&self) -> f64 {
        f64::from(self.peak_load_ppm.swap(0, Ordering::Relaxed)) / 1e6
    }
}

/// The default output device, before it is started: its rate is what the
/// song must be prepared at.
pub struct Output {
    device: cpal::Device,
    config: cpal::StreamConfig,
}

/// A running output. Dropping it stops the sound.
pub struct Running {
    _stream: cpal::Stream,
    pub stats: Arc<CallbackStats>,
}

impl Output {
    /// `buffer_frames`: ask the device for this buffer size; `None` for its
    /// default.
    pub fn open_default(buffer_frames: Option<u32>) -> Result<Output, String> {
        let host = cpal::default_host();
        let device = host.default_output_device().ok_or("no output device")?;
        let supported = device.default_output_config().map_err(|e| e.to_string())?;
        if supported.sample_format() != cpal::SampleFormat::F32 {
            return Err(format!("device wants {:?} samples; only f32 is supported", supported.sample_format()));
        }
        let mut config = supported.config();
        if let Some(n) = buffer_frames {
            config.buffer_size = cpal::BufferSize::Fixed(n);
        }
        Ok(Output { device, config })
    }

    pub fn sample_rate(&self) -> f64 {
        f64::from(self.config.sample_rate)
    }

    pub fn channels(&self) -> usize {
        usize::from(self.config.channels)
    }

    pub fn device_name(&self) -> String {
        self.device.description().map(|d| d.to_string()).unwrap_or_else(|_| "?".into())
    }

    pub fn start(self, mut player: Player) -> Result<Running, String> {
        let stats = Arc::new(CallbackStats::default());
        let cb_stats = stats.clone();
        let err_stats = stats.clone();
        let channels = self.channels();
        let rate = self.sample_rate();
        let block = player.max_block();
        // Allocated here, moved into the callback: it never allocates.
        let mut left = vec![0.0f32; block];
        let mut right = vec![0.0f32; block];

        let callback = move |data: &mut [f32], _: &cpal::OutputCallbackInfo| {
            let started = Instant::now();
            let frames = data.len() / channels;
            assert_no_alloc::assert_no_alloc(|| {
                for chunk in data.chunks_mut(block * channels) {
                    let n = chunk.len() / channels;
                    let (l, r) = (&mut left[..n], &mut right[..n]);
                    player.process(l, r);
                    interleave(l, r, chunk, channels);
                }
            });
            let load = started.elapsed().as_secs_f64() / (frames as f64 / rate);
            cb_stats.callbacks.fetch_add(1, Ordering::Relaxed);
            cb_stats.max_frames.fetch_max(frames as u32, Ordering::Relaxed);
            cb_stats.peak_load_ppm.fetch_max((load * 1e6).min(f64::from(u32::MAX)) as u32, Ordering::Relaxed);
            if load > 1.0 {
                cb_stats.overruns.fetch_add(1, Ordering::Relaxed);
            }
        };
        let on_error = move |e: cpal::Error| {
            err_stats.errors.fetch_add(1, Ordering::Relaxed);
            eprintln!("audio device error: {e}");
        };

        let stream = self.device.build_output_stream::<f32, _, _>(self.config, callback, on_error, None).map_err(|e| e.to_string())?;
        stream.play().map_err(|e| e.to_string())?;
        Ok(Running { _stream: stream, stats })
    }
}

fn interleave(l: &[f32], r: &[f32], out: &mut [f32], channels: usize) {
    match channels {
        1 => out.iter_mut().zip(l.iter().zip(r)).for_each(|(o, (a, b))| *o = 0.5 * (a + b)),
        _ => {
            for (frame, (a, b)) in out.chunks_mut(channels).zip(l.iter().zip(r)) {
                frame[0] = *a;
                frame[1] = *b;
                frame[2..].fill(0.0);
            }
        }
    }
}
