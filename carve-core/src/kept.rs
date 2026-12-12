//! A track's signal kept over a whole render (its dry signal, or its signal
//! after its fader), without its silent stretches.
//!
//! Most tracks are silent much of a song (a third to a half, in the songs
//! measured), and a render-long stereo float signal is 20 MB a minute. The
//! signal is kept a block at a time, and a block all of whose samples are
//! exactly +0.0 in both channels is not stored: reading it gives the same
//! bits back. Lossless on purpose: a replay must come out bit for bit as a
//! full render, so the samples are not narrowed (to f16, say) either.

/// Samples a block: silence is skipped in steps of this.
const BLOCK: usize = 512;
/// `index` for a silent block.
const SILENT: u32 = u32::MAX;

#[derive(Debug, Clone, Default)]
pub struct KeptSignal {
    len: usize,
    /// Per block, where its samples start in `data` (left then right, a
    /// block's length each), or SILENT.
    index: Vec<u32>,
    data: Vec<f32>,
}

impl KeptSignal {
    /// Keeps `left` and `right`, which are as long as each other.
    pub fn new(left: &[f32], right: &[f32]) -> Self {
        let len = left.len().min(right.len());
        let mut index = Vec::with_capacity(len.div_ceil(BLOCK));
        let mut data = Vec::new();
        for start in (0..len).step_by(BLOCK) {
            let end = (start + BLOCK).min(len);
            let (l, r) = (&left[start..end], &right[start..end]);
            if l.iter().chain(r).all(|x| x.to_bits() == 0) {
                index.push(SILENT);
                continue;
            }
            index.push(u32::try_from(data.len()).expect("kept signal over 2^32 samples"));
            data.extend_from_slice(l);
            data.extend_from_slice(r);
        }
        data.shrink_to_fit();
        KeptSignal { len, index, data }
    }

    /// Samples kept.
    pub fn len(&self) -> usize {
        self.len
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }

    /// Bytes held: what keeping it costs.
    pub fn bytes(&self) -> usize {
        self.data.len() * size_of::<f32>() + self.index.len() * size_of::<u32>()
    }

    /// Samples `at..` into `left` and `right` (as long as each other), zeros
    /// past the end. On the audio thread: no allocation.
    pub fn read(&self, at: usize, left: &mut [f32], right: &mut [f32]) {
        let n = left.len().min(right.len());
        let mut done = 0;
        while done < n {
            let pos = at + done;
            if pos >= self.len {
                left[done..n].fill(0.0);
                right[done..n].fill(0.0);
                return;
            }
            let block = pos / BLOCK;
            let start = block * BLOCK;
            let size = BLOCK.min(self.len - start);
            let off = pos - start;
            let take = (size - off).min(n - done);
            match self.index[block] {
                SILENT => {
                    left[done..done + take].fill(0.0);
                    right[done..done + take].fill(0.0);
                }
                i => {
                    let i = i as usize;
                    left[done..done + take].copy_from_slice(&self.data[i + off..i + off + take]);
                    right[done..done + take].copy_from_slice(&self.data[i + size + off..i + size + off + take]);
                }
            }
            done += take;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_back_the_same_bits_from_anywhere() {
        // Sound, silence, a -0.0 (kept: not the same bits as silence), and a
        // short last block.
        let len = BLOCK * 5 + 100;
        let mut left = vec![0.0f32; len];
        let mut right = vec![0.0f32; len];
        for i in 0..BLOCK {
            left[i] = i as f32 * 0.001;
            right[i + 3 * BLOCK] = -(i as f32);
        }
        left[2 * BLOCK + 7] = -0.0;
        left[len - 1] = 0.5;
        let k = KeptSignal::new(&left, &right);
        assert_eq!(k.len(), len);
        assert!(k.bytes() < (left.len() + right.len()) * 4);
        for (at, n) in [(0, 512), (300, 512), (BLOCK - 1, 3), (2 * BLOCK, 64), (len - 50, 512), (len + 10, 8), (7, 2000)] {
            let (mut l, mut r) = (vec![1.0f32; n], vec![1.0f32; n]);
            k.read(at, &mut l, &mut r);
            for s in 0..n {
                let want = |v: &[f32]| v.get(at + s).copied().unwrap_or(0.0).to_bits();
                assert_eq!(l[s].to_bits(), want(&left), "left {} from {at}", at + s);
                assert_eq!(r[s].to_bits(), want(&right), "right {} from {at}", at + s);
            }
        }
    }
}
