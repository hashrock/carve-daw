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
//                 one split makes, counted the way splitClip builds them.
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
// quint-ci: run --main=splitPiecesFixed --invariant=withinMaxPieces --max-steps=2 --max-samples=20000
// quint-ci: violates --main=splitPiecesLegacy --invariant=withinMaxPieces --max-steps=2 --max-samples=20000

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
// A placement `cells` long of a pattern P cells long, so it repeats, cut
// at some cells. splitClip makes one placement per stretch between
// boundaries, where a boundary is a cut, or a repeat's edge next to a repeat
// a cut lands inside (those repeats become patterns of their own; untouched
// repeats in between stay one placement of the original). MAX stands for
// maxPieces, small enough to reach.

module splitPieces {
  const FIXED: bool

  pure val MAX = 4

  var period: int
  var cells: int
  var cuts: Set[int]
  var accepted: bool
  var placements: int

  // A cut inside repeat r, not on its first cell.
  def touched(p: int, cs: Set[int], r: int): bool = cs.exists(c => c % p != 0 and c / p == r)

  def boundaries(p: int, l: int, cs: Set[int]): Set[int] =
    cs.union(1.to(l - 1).filter(b => b % p == 0 and (touched(p, cs, b / p - 1) or touched(p, cs, b / p))))

  action init = {
    nondet p = Set(2, 3).oneOf()
    nondet l = 2.to(12).oneOf()
    nondet cs = 1.to(l - 1).powerset().oneOf()
    val made = size(boundaries(p, l, cs)) + 1
    // As first written the cuts were counted; now the placements are.
    val ok = cs != Set() and (if (FIXED) made <= MAX else size(cs) < MAX)
    all { period' = p, cells' = l, cuts' = cs, accepted' = ok, placements' = if (ok) made else 1 }
  }

  action step = all {
    period' = period, cells' = cells, cuts' = cuts, accepted' = accepted, placements' = placements,
  }

  val withinMaxPieces: bool = placements <= MAX
}

module splitPiecesFixed {
  import splitPieces(FIXED = true).*
}

module splitPiecesLegacy {
  import splitPieces(FIXED = false).*
}
