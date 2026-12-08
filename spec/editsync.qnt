// -*- mode: Bluespec; -*-
//
// EditSync's incremental sync, as the app runs it: every change to the song
// tree reaches EditSync's ValueTree listener at once, and the listener either
// takes a cheap path on the spot or schedules a full resync for later.
//
// Where each piece comes from (src/sync/EditSync.h and .cpp):
//   listener      EditSync::valueTreePropertyChanged, childListChanged
//   schedule      EditSync::scheduleResync: stopped, an AsyncUpdater on the
//                 next message-loop tick; playing, at most one resync per
//                 playingResyncIntervalMs, the rest gathered by a Timer
//   full resync   EditSync::resyncNow -> syncSongToEdit (the track layout by
//                 generator stamp, then rebuildClips / syncAudioClips)
//   cheap paths   applyMixerStateOnly (generator tracks, by position),
//                 applyTempoOnly (every audio track, by position, with
//                 repositionPatternClips and syncAudioClips)
//   modes         EditSync::setAudition (Pattern mode), which resyncs on the spot
//   undo, redo    juce::UndoManager replays a transaction's changes, each
//                 one reaching the listener before the next is made
//
// A generator is one of three kinds: "notes" (an instrument, MIDI clips in
// beats), "timed" (a singer or a break, whose clips are in seconds and
// which applyTempoOnly hands to a full resync) and "audio" (wave clips).
// A placement is a flag on the generator; a clip in the edit remembers the
// tempo it was placed with, which is all a tempo change can get wrong.
//
// FIXED selects this branch's EditSync. FIXED = false is the code before it:
//   * applyTempoOnly handed every generator to syncAudioClips, which keeps
//     nothing but wave clips -- a tempo marker moved took every MIDI clip
//     off its track;
//   * in Pattern mode it left the auditioned clips at the old tempo's length;
//   * the cheap paths match generators to tracks by position even while a
//     full resync is still due, when the tracks are the old song's.
//
// See spec/README.md for how to run it.
//
// quint-ci: test --main=editsyncFixed --max-samples=100
// quint-ci: test --main=editsyncLegacy --max-samples=100
// quint-ci: run --main=editsyncFixed --invariant=holds --max-steps=12 --max-samples=10000
// quint-ci: violates --main=editsyncLegacy --invariant=agreesWhenQuiet --max-steps=6 --max-samples=10000
// quint-ci: violates --main=editsyncLegacy --invariant=busTracksHaveNoClips --max-steps=12 --max-samples=30000
// quint-ci: violates --main=editsyncLegacy --invariant=noMisdirectedWrites --max-steps=8 --max-samples=10000

module editsync {
  const FIXED: bool

  //--------------------------------------------------------------------------
  // The song

  type Gen = { id: int, kind: str, vol: int, placed: bool }

  pure val KINDS = Set("notes", "timed", "audio")
  pure val VOLS = 0.to(1)
  pure val BPMS = 0.to(1)       // a TEMPO node's bpm: two values are enough
  pure val MAX_GENS = 3

  // One change to the tree, as the undo manager records it. The index is
  // where the generator sits in GENERATORS.
  type Change =
    | AddGen((int, Gen))
    | RemoveGen((int, Gen))
    | SetVol((int, int, int))          // generator id, from, to
    | SetPlaced((int, bool, bool))     // generator id, from, to
    | SetTempo((int, int))             // a TEMPO node's bpm, from, to
    | SetReturn((bool, bool))          // a return bus there or not

  //--------------------------------------------------------------------------
  // The edit

  // A clip of a generator's: "pattern" (a playlist placement's MIDI clip),
  // "audition" (Pattern mode's) or "wave". `tempo` is the tempo its position
  // was worked out with.
  type Clip = { owner: int, kind: str, tempo: int }

  // stamp: the generator the track was made for, or -1 for the return bus.
  type Track = { stamp: int, vol: int, clips: Set[Clip] }

  pure def isBus(t: Track): bool = t.stamp < 0

  // Everything the listener reads and writes, as one value: a transaction
  // or an undo applies several changes, and the listener runs between them.
  type World = {
    gens: List[Gen], hasReturn: bool, tempo: int,
    tracks: List[Track], editTempo: int,
    asyncPending: bool, timerRunning: bool,
    misdirected: bool,
  }

  //--------------------------------------------------------------------------
  // List helpers

  pure def insertAt(l: List[Gen], i: int, g: Gen): List[Gen] =
    l.slice(0, i).append(g).concat(l.slice(i, l.length()))
  pure def removeAt(l: List[Gen], i: int): List[Gen] =
    l.slice(0, i).concat(l.slice(i + 1, l.length()))
  pure def indexOfGen(l: List[Gen], id: int): int =
    range(0, l.length()).foldl(-1, (acc, i) => if (l[i].id == id) i else acc)
  pure def min(a: int, b: int): int = if (a < b) a else b

  pure def generatorTracks(ts: List[Track]): List[Track] = ts.select(t => not(isBus(t)))
  pure def busTracks(ts: List[Track]): List[Track] = ts.select(isBus)

  //--------------------------------------------------------------------------
  // The full resync: syncSongToEdit

  // What rebuildClips and syncAudioClips leave on a generator's track.
  pure def desiredClips(g: Gen, patternMode: bool, tempo: int): Set[Clip] =
    if (g.kind == "audio")
      if (g.placed) Set({ owner: g.id, kind: "wave", tempo: tempo }) else Set()
    else if (patternMode) Set({ owner: g.id, kind: "audition", tempo: tempo })
    else if (g.placed) Set({ owner: g.id, kind: "pattern", tempo: tempo })
    else Set()

  // The layout finds each generator's track by its stamp and makes the
  // missing ones; tracks of generators that are gone go. Bus tracks are
  // matched by their own stamp and nothing about their clips is touched.
  pure def fullSync(w: World, patternMode: bool): World =
    val bus = w.tracks.busTracks()
    val buses: List[Track] =
      if (not(w.hasReturn)) []
      else if (bus.length() > 0) [bus[0]]
      else [{ stamp: -1, vol: 0, clips: Set() }]
    w.with("tracks", w.gens.foldl([], (acc, g) =>
                       acc.append({ stamp: g.id, vol: g.vol, clips: desiredClips(g, patternMode, w.tempo) }))
                       .concat(buses))
     .with("editTempo", w.tempo)
     .with("asyncPending", false)
     .with("timerRunning", false)

  //--------------------------------------------------------------------------
  // scheduleResync

  pure def schedule(w: World, playing: bool, recent: bool): World =
    if (not(playing)) w.with("asyncPending", true)
    else if (w.timerRunning or w.asyncPending) w
    else if (not(recent)) w.with("asyncPending", true)
    else w.with("timerRunning", true)

  pure def pending(w: World): bool = w.asyncPending or w.timerRunning

  //--------------------------------------------------------------------------
  // The cheap paths

  // applyMixerStateOnly: generators[i] onto the i-th generator track.
  pure def applyMixer(w: World, playing: bool, recent: bool): World =
    if (FIXED and pending(w)) schedule(w, playing, recent)
    else
      val gt = w.tracks.generatorTracks()
      val n = min(w.gens.length(), gt.length())
      val wrong = range(0, n).foldl(false, (acc, i) => acc or gt[i].stamp != w.gens[i].id)
      // Generator tracks come first in the edit, so index i of the generator
      // tracks is index i of all of them.
      val ts = range(0, n).foldl(w.tracks, (acc, i) => acc.replaceAt(i, acc[i].with("vol", w.gens[i].vol)))
      w.with("tracks", ts).with("misdirected", w.misdirected or wrong)

  // repositionPatternClips: the placement's MIDI clip, found by its id on
  // this track, moved to the new tempo; false when there is none to move.
  pure def reposition(g: Gen, t: Track, tempo: int): (bool, Track) =
    if (g.kind == "audio" or not(g.placed)) (true, t)
    else
      val mine = t.clips.filter(c => c.owner == g.id and c.kind == "pattern")
      if (mine.size() == 0) (false, t)
      else (true, t.with("clips", t.clips.map(c =>
                    if (c.owner == g.id and c.kind == "pattern") c.with("tempo", tempo) else c)))

  // syncAudioClips: of the track's clips, the generator's wanted wave clips
  // stay (moved); everything else goes; a missing one is made.
  pure def syncAudio(g: Gen, t: Track, tempo: int): Track =
    val wanted = g.kind == "audio" and g.placed
    t.with("clips", if (wanted) Set({ owner: g.id, kind: "wave", tempo: tempo }) else Set())

  // applyTempoOnly, generator by generator over every audio track of the
  // edit (bus tracks included), stopping at the first that needs a resync.
  pure def applyTempo(w: World, playing: bool, recent: bool, patternMode: bool): World =
    if (FIXED and (pending(w) or patternMode)) schedule(w, playing, recent)
    else
      val start = w.with("editTempo", w.tempo)
      val n = min(w.gens.length(), w.tracks.length())
      val r = range(0, n).foldl((start, false), (acc, i) =>
        if (acc._2) acc
        else
          val cur = acc._1
          val g = cur.gens[i]
          val t = cur.tracks[i]
          if (g.kind == "timed") (schedule(cur, playing, recent), true)
          else
            val rp = reposition(g, t, cur.tempo)
            if (not(rp._1)) (schedule(cur, playing, recent), true)
            else
              val t2 = if (not(FIXED) or g.kind == "audio") syncAudio(g, rp._2, cur.tempo) else rp._2
              val wrong = t.stamp != g.id and t2 != t
              (cur.with("tracks", cur.tracks.replaceAt(i, t2))
                  .with("misdirected", cur.misdirected or wrong), false))
      r._1

  //--------------------------------------------------------------------------
  // One change made, and the listener's answer to it

  pure def applyChange(w: World, c: Change, playing: bool, recent: bool, patternMode: bool): World =
    match c {
      | AddGen(p) => w.with("gens", w.gens.insertAt(p._1, p._2)).schedule(playing, recent)
      | RemoveGen(p) => w.with("gens", w.gens.removeAt(p._1)).schedule(playing, recent)
      | SetVol(p) =>
          val i = w.gens.indexOfGen(p._1)
          w.with("gens", w.gens.replaceAt(i, w.gens[i].with("vol", p._3))).applyMixer(playing, recent)
      | SetPlaced(p) =>
          val i = w.gens.indexOfGen(p._1)
          w.with("gens", w.gens.replaceAt(i, w.gens[i].with("placed", p._3))).schedule(playing, recent)
      | SetTempo(p) => w.with("tempo", p._2).applyTempo(playing, recent, patternMode)
      | SetReturn(p) => w.with("hasReturn", p._2).schedule(playing, recent)
    }

  pure def inverse(c: Change): Change =
    match c {
      | AddGen(p) => RemoveGen(p)
      | RemoveGen(p) => AddGen(p)
      | SetVol(p) => SetVol((p._1, p._3, p._2))
      | SetPlaced(p) => SetPlaced((p._1, p._3, p._2))
      | SetTempo(p) => SetTempo((p._2, p._1))
      | SetReturn(p) => SetReturn((p._2, p._1))
    }

  pure def applyAll(w: World, cs: List[Change], playing: bool, recent: bool, patternMode: bool): World =
    cs.foldl(w, (acc, c) => applyChange(acc, c, playing, recent, patternMode))

  pure def reversed(cs: List[Change]): List[Change] = cs.foldl([], (acc, c) => [c].concat(acc))

  //--------------------------------------------------------------------------
  // State

  var w: World
  var patternMode: bool
  var playing: bool
  var recent: bool            // the last resync was under playingResyncIntervalMs ago
  var history: List[List[Change]]
  var pos: int
  var nextId: int
  var lastAction: str

  action unchangedRest = all {
    patternMode' = patternMode, playing' = playing,
  }

  action init = {
    val w0: World = {
      gens: [], hasReturn: false, tempo: 0, tracks: [], editTempo: 0,
      asyncPending: false, timerRunning: false, misdirected: false,
    }
    all {
      w' = w0.fullSync(false),
      patternMode' = false, playing' = false, recent' = false,
      history' = [], pos' = 0, nextId' = 0, lastAction' = "init",
    }
  }

  // A gesture: one transaction, its changes reaching the listener one by
  // one. The message loop delivers an AsyncUpdater before the next input,
  // so gestures wait for asyncPending; the playing Timer can still be
  // running.
  action gesture(cs: List[Change], name: str): bool = all {
    not(w.asyncPending),
    cs.length() > 0,
    w' = applyAll(w, cs, playing, recent, patternMode),
    history' = history.slice(0, pos).append(cs),
    pos' = pos + 1,
    recent' = recent,
    unchangedRest,
    lastAction' = name,
  }

  action addGenerator = all {
    w.gens.length() < MAX_GENS,
    nondet kind = KINDS.oneOf()
    nondet at = 0.to(w.gens.length()).oneOf()
    nondet placed = Set(true, false).oneOf()
    val g = { id: nextId, kind: kind, vol: 0, placed: placed }
    all {
      nextId' = nextId + 1,
      gesture([AddGen((at, g))], "addGenerator"),
    },
  }

  action removeGenerator = all {
    w.gens.length() > 0,
    nondet i = 0.to(w.gens.length() - 1).oneOf()
    all { nextId' = nextId, gesture([RemoveGen((i, w.gens[i]))], "removeGenerator") },
  }

  action setVolume = all {
    w.gens.length() > 0,
    nondet i = 0.to(w.gens.length() - 1).oneOf()
    nondet v = VOLS.oneOf()
    all {
      v != w.gens[i].vol,
      nextId' = nextId,
      gesture([SetVol((w.gens[i].id, w.gens[i].vol, v))], "setVolume"),
    },
  }

  action togglePlacement = all {
    w.gens.length() > 0,
    nondet i = 0.to(w.gens.length() - 1).oneOf()
    all {
      nextId' = nextId,
      gesture([SetPlaced((w.gens[i].id, w.gens[i].placed, not(w.gens[i].placed)))], "togglePlacement"),
    },
  }

  // A tempo marker's bpm (or its beat: the same listener path).
  action moveTempoMarker = all {
    nondet v = BPMS.oneOf()
    all { v != w.tempo, nextId' = nextId, gesture([SetTempo((w.tempo, v))], "moveTempoMarker") },
  }

  action toggleReturn = all {
    nextId' = nextId,
    gesture([SetReturn((w.hasReturn, not(w.hasReturn)))], "toggleReturn"),
  }

  // Undo and redo: one gesture each, however many changes they replay.
  action undo = all {
    not(w.asyncPending),
    pos > 0,
    w' = applyAll(w, reversed(history[pos - 1]).foldl([], (acc, c) => acc.append(inverse(c))),
                  playing, recent, patternMode),
    pos' = pos - 1,
    history' = history, recent' = recent, nextId' = nextId, unchangedRest,
    lastAction' = "undo",
  }

  action redo = all {
    not(w.asyncPending),
    pos < history.length(),
    w' = applyAll(w, history[pos], playing, recent, patternMode),
    pos' = pos + 1,
    history' = history, recent' = recent, nextId' = nextId, unchangedRest,
    lastAction' = "redo",
  }

  // setAudition: resyncs on the spot.
  action togglePatternMode = all {
    not(w.asyncPending),
    patternMode' = not(patternMode),
    w' = w.fullSync(not(patternMode)),
    recent' = true,
    playing' = playing,
    history' = history, pos' = pos, nextId' = nextId, lastAction' = "togglePatternMode",
  }

  action play = all {
    not(playing), not(w.asyncPending),
    playing' = true, patternMode' = patternMode,
    w' = w, recent' = recent, history' = history, pos' = pos, nextId' = nextId, lastAction' = "play",
  }

  action stop = all {
    playing, not(w.asyncPending),
    playing' = false, patternMode' = patternMode,
    w' = w, recent' = recent, history' = history, pos' = pos, nextId' = nextId, lastAction' = "stop",
  }

  // The message loop delivers the AsyncUpdater: handleAsyncUpdate -> resyncNow.
  action deliverAsync = all {
    w.asyncPending,
    w' = w.fullSync(patternMode),
    recent' = true,
    unchangedRest, history' = history, pos' = pos, nextId' = nextId, lastAction' = "deliverAsync",
  }

  // playingResyncIntervalMs passes: a running Timer fires (resyncNow), and
  // the next schedule is let straight through.
  action elapse = all {
    not(w.asyncPending),
    w' = if (w.timerRunning) w.fullSync(patternMode) else w,
    recent' = false,
    unchangedRest, history' = history, pos' = pos, nextId' = nextId, lastAction' = "elapse",
  }

  action step = any {
    addGenerator, removeGenerator, setVolume, togglePlacement, moveTempoMarker, toggleReturn,
    undo, redo, togglePatternMode, play, stop, deliverAsync, elapse,
  }

  //--------------------------------------------------------------------------
  // Properties

  // With nothing scheduled, the edit is what a full resync would make of
  // the song (sync::findSyncProblems checks the track layout part of this;
  // the clips and the tempo it leaves to playback).
  val agreesWhenQuiet: bool =
    not(pending(w)) implies (w.fullSync(patternMode).tracks == w.tracks and w.editTempo == w.tempo)

  // No clip ever lands on a bus track: nothing would take it off again.
  val busTracksHaveNoClips: bool = w.tracks.busTracks().foldl(true, (ok, t) => ok and t.clips == Set())

  // A cheap path never writes one generator's state onto another's track,
  // even for the moment until the resync puts it right.
  val noMisdirectedWrites: bool = not(w.misdirected)

  val holds: bool = and { agreesWhenQuiet, busTracksHaveNoClips, noMisdirectedWrites }

  //--------------------------------------------------------------------------
  // Named scenarios, for quint test. Each is a gesture sequence that the
  // simulator found as a shortest counterexample on the legacy code.

  // A notes generator placed on the playlist, then a tempo marker moved:
  // the legacy path took its MIDI clip off the track.
  run tempoMarkerKeepsClipsTest =
    init
      .then(all { nextId' = 1, gesture([AddGen((0, { id: 0, kind: "notes", vol: 0, placed: true }))], "addGenerator") })
      .then(deliverAsync)
      .then(moveTempoMarker)
      .expect(FIXED implies agreesWhenQuiet)
      .expect(not(FIXED) implies not(agreesWhenQuiet))

  // Pattern mode, a pattern on no playlist, a tempo marker moved: the
  // legacy path dropped the auditioned clip (and, with that fixed alone,
  // would leave it at the old tempo's length).
  run patternModeTempoTest =
    init
      .then(all { nextId' = 1, gesture([AddGen((0, { id: 0, kind: "notes", vol: 0, placed: false }))], "addGenerator") })
      .then(deliverAsync)
      .then(togglePatternMode)
      .then(moveTempoMarker)
      .then(if (w.asyncPending) deliverAsync else elapse)
      .expect(FIXED implies agreesWhenQuiet)
      .expect(not(FIXED) implies not(agreesWhenQuiet))

  // Playing, a return bus there: an audio generator added and the tempo
  // marker moved inside one resync interval (two quick redos do it). The
  // legacy tempo path took the return's track for the new generator's and
  // put its wave clip there, where no resync takes it off.
  run waveClipOnReturnTest =
    init
      .then(all { nextId' = nextId, gesture([SetReturn((false, true))], "toggleReturn") })
      .then(deliverAsync)
      .then(play)
      .then(all { nextId' = 1, gesture([AddGen((0, { id: 0, kind: "audio", vol: 0, placed: true }))], "addGenerator") })
      .then(moveTempoMarker)
      .then(elapse)
      .expect(FIXED implies holds)
      .expect(not(FIXED) implies not(busTracksHaveNoClips))
}

module editsyncFixed {
  import editsync(FIXED = true).*
}

module editsyncLegacy {
  import editsync(FIXED = false).*
}
