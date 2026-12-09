// -*- mode: Bluespec; -*-
//
// Bringing a MIDI file in as a song, and the limits around the long patterns
// that makes. Three small models, each with the code as it was first written
// (`...Legacy`) and as it is now (`...Fixed`):
//
//   tempoImport   midiio::addToSong's takeTempoAndSignature
//                 (src/model/MidiSongImport.cpp): after the import the song
//                 must play at the file's tempo on every beat. A MIDI file
//                 means 120bpm until its first tempo event, and of several
//                 events on one beat the last in the file is the one in
//                 force. The song may have had a tempo map of its own.
//   lengthLimits  the piano roll ruler's drag (PianoRollRuler::mouseDrag) and
//                 the clip panel's length steppers (ClipPropertiesPanel's
//                 showLength) against maxEditableBars, with patterns an
//                 import made longer than that.
//   splitPieces   patternsplit::splitClip's maxPieces: how many placements
//                 one split makes, counted the way splitClip builds them;
//                 that the Split menu offers exactly the splits the model
//                 makes; and that no piece is too short for a pattern.
//   curveSplit    copySpan's curves: a bend plays the same after a split.
//
// Signatures go into the song the same way tempos do (one change per beat,
// the last one written wins), so tempoImport stands for both.
//
// See spec/README.md for how to run it.
//
// quint-ci: run --main=tempoImportFixed --invariant=tempoMatches --max-steps=3 --max-samples=20000
// quint-ci: violates --main=tempoImportLegacy --invariant=tempoMatches --max-steps=3 --max-samples=20000
// quint-ci: run --main=lengthLimitsFixed --invariant=holds --max-steps=12 --max-samples=20000
// quint-ci: violates --main=lengthLimitsLegacy --invariant=rulerNeverShortens --max-steps=6 --max-samples=20000
// quint-ci: violates --main=lengthLimitsLegacy --invariant=stepperCeiling --max-steps=6 --max-samples=20000
// quint-ci: run --main=splitPiecesFixed --invariant=holds --max-steps=2 --max-samples=20000
// quint-ci: violates --main=splitPiecesLegacy --invariant=withinMaxPieces --max-steps=2 --max-samples=20000
// quint-ci: violates --main=splitPiecesReviewed --invariant=menuAgrees --max-steps=2 --max-samples=20000
// quint-ci: violates --main=splitPiecesReviewed --invariant=noShortSlice --max-steps=2 --max-samples=20000
// quint-ci: run --main=curveSplitFixed --invariant=playsTheSame --max-steps=2 --max-samples=20000
// quint-ci: violates --main=curveSplitLegacy --invariant=playsTheSame --max-steps=2 --max-samples=20000

//============================================================================
// Tempo
//
// Beats are whole numbers here, 0..4, which is all it takes to tell "from
// the start" from "later", and two events on one beat from one.

module tempoImport {
  const FIXED: bool

  pure val MIDI_DEFAULT_BPM = 120
  pure val BEATS = 0.to(4)

  type Event = { beat: int, bpm: int }

  var songTempo: int              // Song::getTempo, until the first change
  var songChanges: int -> int     // beat -> bpm, Song's tempo changes (beat > 0)
  var file: List[Event]           // ImportedSong::tempos: in beat order, file order within a beat
  var imported: bool

  // What a song plays at on a beat: the latest change at or before it.
  def songTempoAt(b: int): int =
    0.to(b).fold(songTempo, (bpm, at) => if (songChanges.keys().contains(at)) songChanges.get(at) else bpm)

  // What the file means on a beat: the last event at or before it, in file
  // order; 120 before the first.
  def fileTempoAt(b: int): int =
    file.foldl(MIDI_DEFAULT_BPM, (bpm, e) => if (e.beat <= b) e.bpm else bpm)

  // Song::addTempoChange returns the change already on a beat, and the
  // import sets the bpm on what comes back: the last write wins.
  pure def addChange(changes: int -> int, e: Event): int -> int =
    if (e.beat > 0) changes.put(e.beat, e.bpm) else changes

  // As first written: the first event's tempo from the start, the rest added
  // on top of whatever the song had.
  action importLegacy = all {
    songTempo' = if (file.length() > 0) file[0].bpm else songTempo,
    songChanges' = if (file.length() > 0) file.slice(1, file.length()).foldl(songChanges, addChange)
                   else songChanges,
  }

  // Now: the song's own changes go, the tempo from the start is what the file
  // means on beat 0, and every later event is a change.
  action importFixed = all {
    songTempo' = fileTempoAt(0),
    songChanges' = file.foldl(Map(), addChange),
  }

  action init = {
    nondet first = 0.to(2).oneOf()
    nondet step2 = 0.to(1).oneOf()
    nondet step3 = 0.to(1).oneOf()
    nondet bpm1 = Set(90, 120, 140).oneOf()
    nondet bpm2 = Set(90, 120, 140).oneOf()
    nondet bpm3 = Set(90, 120, 140).oneOf()
    nondet count = 0.to(3).oneOf()
    nondet own = Set(Map(), Map(2 -> 80)).oneOf()
    nondet ownTempo = Set(100, 150).oneOf()
    val events = [{ beat: first, bpm: bpm1 },
                  { beat: first + step2, bpm: bpm2 },
                  { beat: first + step2 + step3, bpm: bpm3 }]
    all {
      songTempo' = ownTempo,
      songChanges' = own,
      file' = events.slice(0, count),
      imported' = false,
    }
  }

  action step = any {
    all { not(imported), if (FIXED) importFixed else importLegacy, file' = file, imported' = true },
    all { imported, songTempo' = songTempo, songChanges' = songChanges, file' = file, imported' = imported },
  }

  val tempoMatches: bool = imported implies BEATS.forall(b => songTempoAt(b) == fileTempoAt(b))
}

module tempoImportFixed {
  import tempoImport(FIXED = true).*
}

module tempoImportLegacy {
  import tempoImport(FIXED = false).*
}

//============================================================================
// Length limits
//
// One pattern, its length in bars. An import can make it longer than LIMIT
// (a part past maxPieces cuts comes in whole). The ruler drags it; the panel
// shows it, or another clip, in a stepper whose ceiling the panel moves.

module lengthLimits {
  const FIXED: bool

  pure val LIMIT = 1024
  pure val LENGTHS = Set(4, 1500, 3000)

  var pattern: int        // the pattern's length in bars
  var before: int         // its length before the last action
  var dragTo: int         // where the last ruler drag was aimed; 0 if the last action was not one
  var ceiling: int        // the stepper's maximum
  var shown: int          // what the stepper shows

  pure def max(a: int, b: int): int = if (a > b) a else b
  pure def min(a: int, b: int): int = if (a < b) a else b

  action init = {
    nondet bars = LENGTHS.oneOf()
    all { pattern' = bars, before' = bars, dragTo' = 0, ceiling' = LIMIT, shown' = 0 }
  }

  // PianoRollRuler::mouseDrag: the bar under the pointer, held to the limit.
  action drag = {
    nondet aim = Set(1, 2000, 5000).oneOf()
    val top = if (FIXED) max(LIMIT, pattern) else LIMIT
    all { pattern' = min(top, aim), before' = pattern, dragTo' = aim, ceiling' = ceiling, shown' = shown }
  }

  // showLength: the panel showing a clip of some length.
  action show = {
    nondet bars = LENGTHS.oneOf()
    val top = if (FIXED) max(LIMIT, bars) else max(ceiling, bars)
    all { ceiling' = top, shown' = bars, pattern' = pattern, before' = pattern, dragTo' = 0 }
  }

  action step = any { drag, show }

  // A drag to at least the length the pattern had never makes it shorter.
  val rulerNeverShortens: bool = dragTo >= before implies pattern >= before

  // The stepper reaches past the limit only as far as what it shows.
  val stepperCeiling: bool = shown == 0 or ceiling == max(LIMIT, shown)

  val holds: bool = rulerNeverShortens and stepperCeiling
}

module lengthLimitsFixed {
  import lengthLimits(FIXED = true).*
}

module lengthLimitsLegacy {
  import lengthLimits(FIXED = false).*
}

//============================================================================
// Pieces
//
// A placement `cells` long of a pattern `period` cells long, so it repeats,
// cut at some cells. splitClip makes one placement per stretch between
// boundaries, where a boundary is a cut, or a repeat's edge next to a repeat
// a cut lands inside. A stretch inside a cut repeat ("slice") gets a pattern
// of its own, as long as the stretch -- but never shorter than MIN_LEN
// (Pattern::minLengthBeats), so a shorter one would make the placement grow
// past the next. Untouched repeats in between stay one placement of the
// original, with a length of its own. MAX stands for maxPieces.
//
// Three versions:
//   0  first written: maxPieces counted cuts; the menu counted cuts too
//   1  after the first review: maxPieces counts placements, the menu still
//      counts cuts, and any cut inside the clip is taken
//   2  now: cuts that would leave a stretch shorter than MIN_LEN are dropped
//      first (splitClip's usableCuts), and the menu asks the model
//      (patternsplit::wouldSplit) rather than counting

module splitPieces {
  const VERSION: int

  pure val MAX = 4
  pure val MIN_LEN = 2

  var period: int
  var cells: int
  var cuts: Set[int]
  var offered: bool       // the menu item
  var accepted: bool      // splitClip did something
  var placements: int
  var shortSlice: bool    // a slice shorter than MIN_LEN was made

  // A cut inside repeat r, not on its first cell.
  pure def touched(p: int, cs: Set[int], r: int): bool = cs.exists(c => c % p != 0 and c / p == r)

  pure def boundaries(p: int, l: int, cs: Set[int]): Set[int] =
    cs.union(1.to(l - 1).filter(b => b % p == 0 and (touched(p, cs, b / p - 1) or touched(p, cs, b / p))))

  // splitClip's usableCuts: in order, each cut far enough from the clip's
  // ends, from the cut kept before it, and from its repeat's edges.
  pure def usable(p: int, l: int, cs: Set[int]): Set[int] =
    range(1, l).foldl({ kept: Set(), last: 0 }, (acc, c) =>
      if (cs.contains(c) and c >= MIN_LEN and l - c >= MIN_LEN and c - acc.last >= MIN_LEN
          and (c % p == 0 or (c % p >= MIN_LEN and p - c % p >= MIN_LEN)))
        { kept: acc.kept.union(Set(c)), last: c }
      else acc).kept

  // The stretches, as (start, end), in order.
  pure def stretches(l: int, bs: Set[int]): List[(int, int)] =
    range(1, l + 1).foldl({ out: List(), from: 0 }, (acc, c) =>
      if (bs.contains(c) or c == l) { out: acc.out.append((acc.from, c)), from: c } else acc).out

  action init = {
    nondet p = Set(2, 3, 4, 5).oneOf()
    nondet l = 2.to(14).oneOf()
    nondet cs = 1.to(l - 1).powerset().oneOf()
    val kept = if (VERSION >= 2) usable(p, l, cs) else cs
    val bs = boundaries(p, l, kept)
    val pieces = stretches(l, bs)
    val made = pieces.length()
    val ok = kept != Set() and (if (VERSION == 0) size(kept) < MAX else made <= MAX)
    val menu = if (VERSION >= 2) ok else cs != Set() and size(cs) < MAX
    val short = pieces.foldl(false, (found, st) => found or (touched(p, kept, st._1 / p) and st._2 - st._1 < MIN_LEN))
    all {
      period' = p, cells' = l, cuts' = cs, offered' = menu, accepted' = ok,
      placements' = if (ok) made else 1, shortSlice' = if (ok) short else false,
    }
  }

  action step = all {
    period' = period, cells' = cells, cuts' = cuts, offered' = offered, accepted' = accepted,
    placements' = placements, shortSlice' = shortSlice,
  }

  val withinMaxPieces: bool = placements <= MAX
  val menuAgrees: bool = offered == accepted
  val noShortSlice: bool = not(shortSlice)
  val holds: bool = withinMaxPieces and menuAgrees and noShortSlice
}

module splitPiecesFixed {
  import splitPieces(VERSION = 2).*
}

module splitPiecesReviewed {
  import splitPieces(VERSION = 1).*
}

module splitPiecesLegacy {
  import splitPieces(VERSION = 0).*
}

//============================================================================
// Curves
//
// A pitch bend (or any curve) on a pattern 8 steps long, cut at one step.
// What plays is Pattern::valueOn, read the same way for the whole and for
// each piece (sync/ClipContent.cpp): 0 before the first point, a straight
// line between two, the last value after. Each piece is the curve as
// copySpan copies it (copyCurves): the points inside, and a point at each
// cut holding the value there. After the split every step must play what it
// did -- a bend that jumped must still jump, not ramp up from a point at the
// cut.
//
// FIXED: no point at the start of a piece that begins before the curve's
// first point, where the curve is at rest anyway.

module curveSplit {
  const FIXED: bool

  pure val LEN = 8

  type Point = { beat: int, value: int }

  var curve: List[Point]
  var cut: int
  var front: List[Point]
  var back: List[Point]

  // valueOn, as a fraction (num, den) so a ramp's middle compares exactly.
  pure def valueOn(points: List[Point], t: int): (int, int) =
    if (points.length() == 0 or t < points[0].beat) (0, 1)
    else {
      val i = range(0, points.length()).foldl(0, (k, j) => if (points[j].beat <= t) j else k)
      if (i == points.length() - 1) (points[i].value, 1)
      else {
        val a = points[i]
        val b = points[i + 1]
        (a.value * (b.beat - a.beat) + (b.value - a.value) * (t - a.beat), b.beat - a.beat)
      }
    }

  pure def same(x: (int, int), y: (int, int)): bool = x._1 * y._2 == y._1 * x._2

  pure def hasPointAt(points: List[Point], b: int): bool = points.foldl(false, (found, pt) => found or pt.beat == b)

  // copyCurves for the stretch [from, to) of the whole LEN.
  pure def piece(points: List[Point], from: int, upto: int, fixed: bool): List[Point] =
    if (points.length() == 0) List()
    else {
      val v = valueOn(points, from)
      val beforeFirst = from < points[0].beat
      val startPin = if (not(hasPointAt(points, from)) and not(fixed and beforeFirst))
                       List({ beat: 0, value: v._1 / v._2 }) else List()
      val inside = points.select(p => p.beat >= from and p.beat <= upto).foldl(List(), (l, p) =>
                     l.append({ beat: p.beat - from, value: p.value }))
      val w = valueOn(points, upto)
      val endPin = if (upto < LEN and not(hasPointAt(points, upto))) List({ beat: upto - from, value: w._1 / w._2 }) else List()
      val joined = startPin.concat(inside).concat(endPin)
      // At rest end upto end is no curve at all.
      if (joined.foldl(true, (rest, pt) => rest and pt.value == 0)) List() else joined
    }

  action init = {
    nondet count = 0.to(2).oneOf()
    nondet b1 = 0.to(LEN).oneOf()
    nondet gap = 2.to(4).oneOf()
    nondet v1 = Set(-4, 0, 4).oneOf()
    nondet v2 = Set(-4, 0, 4).oneOf()
    // Values on multiples of the gaps, so every pin lands on a whole value.
    val chosen = [{ beat: b1, value: v1 * 12 }, { beat: b1 + gap, value: v2 * 12 }].slice(0, count)
                   .select(p => p.beat <= LEN)
    nondet c = 1.to(LEN - 1).oneOf()
    all {
      curve' = chosen,
      cut' = c,
      front' = piece(chosen, 0, c, FIXED),
      back' = piece(chosen, c, LEN, FIXED),
    }
  }

  action step = all { curve' = curve, cut' = cut, front' = front, back' = back }

  val playsTheSame: bool =
    0.to(LEN - 1).forall(t =>
      if (t < cut) same(valueOn(front, t), valueOn(curve, t))
      else same(valueOn(back, t - cut), valueOn(curve, t)))
}

module curveSplitFixed {
  import curveSplit(FIXED = true).*
}

module curveSplitLegacy {
  import curveSplit(FIXED = false).*
}
