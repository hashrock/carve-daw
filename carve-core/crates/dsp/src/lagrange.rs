/// JUCE's LagrangeInterpolator (GenericInterpolator with LagrangeTraits).
#[derive(Clone)]
pub struct Lagrange {
    last: [f32; 5],
    index: usize,
    pos: f64,
}

impl Lagrange {
    pub fn new() -> Self {
        Lagrange { last: [0.0; 5], index: 0, pos: 1.0 }
    }

    fn push(&mut self, v: f32) {
        self.last[self.index] = v;
        self.index = (self.index + 1) % 5;
    }

    // LagrangeTraits::valueAtOffset: each input weighted by the product of
    // (j - 2 - offset) / (j - k) over the other four points, in that order.
    fn value_at(&self, offset: f32) -> f32 {
        let mut result = 0.0f32;
        let mut index = self.index;
        for k in 0..5i32 {
            let mut input = self.last[index];
            for j in 0..5i32 {
                if j != k {
                    input *= (j as f32 - 2.0 - offset) * (1.0f32 / (j - k) as f32);
                }
            }
            result += input;
            index = (index + 1) % 5;
        }
        result
    }

    // process: `out[i] = value`, pulling input as it goes; how much it used.
    // Past the end of `input` it reads silence (the C++ reads on into the
    // buffer, which callers size so that it never needs to).
    pub fn process(&mut self, ratio: f64, input: &[f32], out: &mut [f32]) -> usize {
        let mut used = 0;
        let mut pos = self.pos;
        for o in out.iter_mut() {
            while pos >= 1.0 {
                self.push(input.get(used).copied().unwrap_or(0.0));
                used += 1;
                pos -= 1.0;
            }
            *o = self.value_at(pos as f32);
            pos += ratio;
        }
        self.pos = pos;
        used
    }

    // processAdding: `out[i] += gain * value`, pulling input as it goes.
    pub fn process_adding(&mut self, ratio: f64, input: &[f32], out: &mut [f32], gain: f32) {
        let mut used = 0;
        let mut pos = self.pos;
        for o in out.iter_mut() {
            while pos >= 1.0 {
                self.push(input.get(used).copied().unwrap_or(0.0));
                used += 1;
                pos -= 1.0;
            }
            *o += gain * self.value_at(pos as f32);
            pos += ratio;
        }
        self.pos = pos;
    }
}
