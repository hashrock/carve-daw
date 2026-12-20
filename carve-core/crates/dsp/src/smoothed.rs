/// JUCE's linear SmoothedValue, as tracktion's fader uses it (and the
/// Electric Bass's amp).
#[derive(Clone, Copy)]
pub struct Smoothed {
    current: f32,
    target: f32,
    step: f32,
    countdown: i32,
    steps: i32,
}

impl Smoothed {
    pub fn new(steps: i32) -> Self {
        Smoothed { current: 0.0, target: 0.0, step: 0.0, countdown: 0, steps }
    }

    pub fn is_smoothing(&self) -> bool {
        self.countdown > 0
    }

    pub fn set_current_and_target(&mut self, v: f32) {
        self.current = v;
        self.target = v;
        self.countdown = 0;
    }

    pub fn set_target(&mut self, v: f32) {
        // juce::approximatelyEqual's default tolerances.
        let diff = (v - self.target).abs();
        if diff <= f32::MIN_POSITIVE || diff <= f32::EPSILON * v.abs().max(self.target.abs()) {
            return;
        }
        if self.steps <= 0 {
            self.set_current_and_target(v);
            return;
        }
        self.target = v;
        self.countdown = self.steps;
        self.step = (self.target - self.current) / self.countdown as f32;
    }

    pub fn next(&mut self) -> f32 {
        if self.countdown <= 0 {
            return self.target;
        }
        self.countdown -= 1;
        if self.countdown > 0 {
            self.current += self.step;
        } else {
            self.current = self.target;
        }
        self.current
    }

    pub fn apply(&mut self, samples: &mut [f32]) {
        if self.countdown > 0 {
            for s in samples {
                *s *= self.next();
            }
        } else {
            for s in samples {
                *s *= self.target;
            }
        }
    }
}
