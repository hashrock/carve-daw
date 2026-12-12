//! 32-bit float stereo WAV, the one format the renderer writes. Float so a
//! render compared against carve-daw's is not blurred by dither or rounding.

use std::io::{self, Write};

pub fn write_float_stereo(mut w: impl Write, sample_rate: u32, left: &[f32], right: &[f32]) -> io::Result<()> {
    assert_eq!(left.len(), right.len());
    let frames = left.len() as u64;
    let data_bytes = frames * 2 * 4;
    if data_bytes + 36 > u64::from(u32::MAX) {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "too long for a WAV file"));
    }
    let data_bytes = data_bytes as u32;

    w.write_all(b"RIFF")?;
    w.write_all(&(36 + data_bytes).to_le_bytes())?;
    w.write_all(b"WAVEfmt ")?;
    w.write_all(&16u32.to_le_bytes())?;
    w.write_all(&3u16.to_le_bytes())?; // IEEE float
    w.write_all(&2u16.to_le_bytes())?;
    w.write_all(&sample_rate.to_le_bytes())?;
    w.write_all(&(sample_rate * 8).to_le_bytes())?;
    w.write_all(&8u16.to_le_bytes())?;
    w.write_all(&32u16.to_le_bytes())?;
    w.write_all(b"data")?;
    w.write_all(&data_bytes.to_le_bytes())?;

    let mut buf = Vec::with_capacity(left.len() * 8);
    for (l, r) in left.iter().zip(right) {
        buf.extend_from_slice(&l.to_le_bytes());
        buf.extend_from_slice(&r.to_le_bytes());
    }
    w.write_all(&buf)
}
