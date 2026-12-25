//! Beats, seconds and bars: src/sync/TempoSequence.cpp and SongTempo.cpp, sum
//! for sum, so a clip lands on the sample it lands on in the app.

use crate::tree::Tree;

pub const MIN_BPM: f64 = 20.0;
pub const MAX_BPM: f64 = 999.0;

#[derive(Clone, Debug)]
struct Section {
    bpm: f64,
    numerator: i32,
    denominator: i32,
    start_time: f64,
    start_beat: f64,
    seconds_per_beat: f64,
    beats_per_second: f64,
    beats_until_first_bar: f64,
}

impl Section {
    fn beats_per_bar(&self) -> f64 {
        f64::from(self.numerator) * 4.0 / f64::from(self.denominator)
    }
}

#[derive(Clone, Debug)]
pub struct Tempo {
    sections: Vec<Section>,
    /// The song's own list, for `song_seconds`.
    first: f64,
    changes: Vec<(f64, f64)>,
}

/// The song's tempo at its start, as it says (Song::getTempo).
pub fn song_bpm(song: &Tree) -> f64 {
    let bpm = song.number("tempo", 0.0);
    if bpm > 1.0 { bpm } else { 1.0 }
}

/// The later tempos, (beat, bpm), in beat order (Song::getTempoChanges).
pub fn tempo_changes(song: &Tree) -> Vec<(f64, f64)> {
    let mut list: Vec<_> = song
        .list("TEMPOS", "TEMPO")
        .map(|t| (t.number("start", 0.0), t.number("bpm", 0.0).max(1.0)))
        .collect();
    list.sort_by(|a, b| a.0.total_cmp(&b.0));
    list
}

/// (beat, numerator, denominator), in beat order.
pub fn signatures(song: &Tree) -> Vec<(f64, i32, i32)> {
    let mut list: Vec<_> = song
        .list("TIMESIGS", "TIMESIG")
        .map(|t| (t.number("start", 0.0), t.int("numerator", 4).max(1), t.int("denominator", 4).max(1)))
        .collect();
    list.sort_by(|a, b| a.0.total_cmp(&b.0));
    list
}

impl Tempo {
    pub fn of(song: &Tree) -> Tempo {
        let changes = tempo_changes(song);
        let mut tempos = vec![(0.0, song_bpm(song))];
        for &(beat, bpm) in &changes {
            if beat <= 0.0 {
                tempos[0].1 = bpm;
            } else {
                tempos.push((beat, bpm));
            }
        }
        let mut sigs = vec![(0.0, 4, 4)];
        for s in signatures(song) {
            if s.0 <= 0.0 {
                sigs[0] = (0.0, s.1, s.2);
                continue;
            }
            // Two on one beat are the last.
            if sigs[sigs.len() - 1].0 == s.0 {
                sigs.pop();
            }
            sigs.push(s);
        }

        let mut beats: Vec<f64> = tempos.iter().map(|t| t.0).chain(sigs.iter().map(|s| s.0)).collect();
        beats.sort_by(f64::total_cmp);
        beats.dedup();

        let (mut time, mut beat_num) = (0.0, 0.0);
        let (mut t, mut s) = (1, 1);
        let (mut tempo, mut sig) = (tempos[0], sigs[0]);
        let mut sections: Vec<Section> = Vec::new();
        for (i, &beat) in beats.iter().enumerate() {
            while t < tempos.len() && tempos[t].0 == beat {
                tempo = tempos[t];
                t += 1;
            }
            let new_signature = s < sigs.len() && sigs[s].0 == beat;
            if new_signature {
                sig = sigs[s];
                s += 1;
            }
            // A tempo that another follows is a float in the app, as it was
            // under tracktion (TempoSequence.cpp).
            let bpm = if t < tempos.len() { f64::from(tempo.1 as f32) } else { tempo.1 };
            let num_beats = beats.get(i + 1).map_or(1.0e6, |next| next - beat);
            let seconds_per_beat = 60.0 / bpm;
            let mut it = Section {
                bpm,
                numerator: sig.1,
                denominator: sig.2,
                start_time: time,
                start_beat: beat_num,
                seconds_per_beat,
                beats_per_second: 1.0 / seconds_per_beat,
                beats_until_first_bar: 0.0,
            };
            if let (Some(prev), false) = (sections.last(), new_signature) {
                let known = prev.start_beat + prev.beats_until_first_bar;
                let bars = ((it.start_beat - known) / prev.beats_per_bar() - 1.0e-5).ceil();
                it.beats_until_first_bar = known + bars * prev.beats_per_bar() - it.start_beat;
            }
            sections.push(it);
            time += num_beats * seconds_per_beat;
            beat_num += num_beats;
        }
        Tempo { sections, first: song_bpm(song), changes }
    }

    pub fn to_seconds(&self, beat: f64) -> f64 {
        let it = self.sections.iter().rev().find(|s| beat - s.start_beat >= 0.0).unwrap_or(&self.sections[0]);
        it.start_time + it.seconds_per_beat * (beat - it.start_beat)
    }

    fn at(&self, seconds: f64) -> &Section {
        self.sections.iter().rev().find(|s| s.start_time <= seconds).unwrap_or(&self.sections[0])
    }

    pub fn to_beats(&self, seconds: f64) -> f64 {
        let it = self.at(seconds);
        it.start_beat + (seconds - it.start_time) * it.beats_per_second
    }

    pub fn beats_per_second_at(&self, seconds: f64) -> f64 {
        self.at(seconds).beats_per_second
    }

    /// (seconds, bpm) where each stretch starts.
    pub fn steps(&self) -> impl Iterator<Item = (f64, f64)> {
        self.sections.iter().map(|s| (s.start_time, s.bpm))
    }

    /// Where a beat falls by the song's own sums (Song::secondsFromBeats),
    /// which is how a plugin's curves are timed.
    pub fn song_seconds(&self, beats: f64) -> f64 {
        if beats <= 0.0 {
            return 0.0;
        }
        let (mut seconds, mut cursor, mut bpm) = (0.0, 0.0, self.first);
        for &(at, next) in &self.changes {
            if at >= beats {
                break;
            }
            if at > cursor {
                seconds += (at - cursor) * 60.0 / bpm;
                cursor = at;
            }
            bpm = next;
        }
        seconds + (beats - cursor) * 60.0 / bpm
    }

    /// The bar lines before `end`, as beats, with the bar's length: what a
    /// ruler draws. At most `most` of them.
    pub fn bars(&self, end: f64, most: usize) -> Vec<(f64, f64)> {
        let mut out = Vec::new();
        for (i, s) in self.sections.iter().enumerate() {
            let until = self.sections.get(i + 1).map_or(end, |n| n.start_beat.min(end));
            let mut beat = s.start_beat + s.beats_until_first_bar;
            while beat < until - 1.0e-9 && out.len() < most {
                out.push((beat, s.beats_per_bar()));
                beat += s.beats_per_bar();
            }
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::tree::parse;

    #[test]
    fn beats_and_seconds_go_through_the_changes_and_back() {
        let t = Tempo::of(&parse(r#"<SONG tempo="120"><TEMPOS><TEMPO start="8" bpm="60"/><TEMPO start="4" bpm="240"/></TEMPOS></SONG>"#).unwrap());
        assert_eq!(t.to_seconds(4.0), 2.0);
        assert_eq!(t.to_seconds(8.0), 3.0);
        assert_eq!(t.to_seconds(10.0), 5.0);
        for beat in [0.0, 1.5, 4.0, 7.9, 8.0, 100.0] {
            assert!((t.to_beats(t.to_seconds(beat)) - beat).abs() < 1e-9);
            assert!((t.song_seconds(beat) - t.to_seconds(beat)).abs() < 1e-9);
        }
    }

    #[test]
    fn a_signature_starts_a_bar_and_a_tempo_does_not() {
        let t = Tempo::of(&parse(r#"<SONG tempo="120"><TEMPOS><TEMPO start="6" bpm="90"/></TEMPOS><TIMESIGS><TIMESIG start="10" numerator="3" denominator="4"/></TIMESIGS></SONG>"#).unwrap());
        let bars: Vec<f64> = t.bars(17.0, 100).iter().map(|b| b.0).collect();
        assert_eq!(bars, [0.0, 4.0, 8.0, 10.0, 13.0, 16.0]);
    }
}
