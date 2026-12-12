// -*- mode: Bluespec; -*-
//
// Note-on and note-off: every note an instrument is sounding is one that
// something will end. Two places start notes, and each has its own module:
//
//   playback  the song's MIDI clips, played by the engine, edited while they
//             play (EditSync rebuilding the clips after every edit)
//   live      keys played on the computer keyboard or a MIDI device
//             (MidiInputController), while the selection moves, generators
//             come and go and instruments are replaced
//
// A note one of them starts and nothing ends rings for ever: that is the bug
// both models look for. They share nothing but the idea, so each has its own
// state and its own properties.
//
// See spec/README.md for how to run it.
//
// quint-ci: test --main=playbackFixed --max-samples=100
// quint-ci: test --main=playbackLegacy --max-samples=100
// quint-ci: test --main=liveFixed --max-samples=100
// quint-ci: test --main=liveLegacy --max-samples=100
// quint-ci: run --main=playbackFixed --invariant=holds --max-steps=20 --max-samples=30000
// quint-ci: run --main=playbackNoIds --invariant=holds --max-steps=20 --max-samples=30000
// quint-ci: violates --main=playbackLegacy --invariant=noStrayNote --max-steps=10 --max-samples=10000
// quint-ci: violates --main=playbackMidiNode --invariant=noStrayNote --max-steps=10 --max-samples=10000
// quint-ci: run --main=liveFixed --invariant=holds --max-steps=20 --max-samples=30000
// quint-ci: violates --main=liveLegacy --invariant=releaseSilences --max-steps=16 --max-samples=20000
// quint-ci: violates --main=liveLegacy --invariant=heldReleasable --max-steps=10 --max-samples=10000

//============================================================================
// Playback
//
// One generator's track: a pattern placed on the playlist, played block by
// block, edited while it plays. Where each piece comes from:
//
//   edit        a change to the song (a note added or removed in the
//               pattern, a placement added, removed or moved); EditSync only
//               schedules a resync, so the engine keeps playing the old
//               clips until it runs
//   resync      ClipSync's rebuildClips: one te::MidiClip per placement,
//               matched to its placement by the id stamped on it
//               (carvePlaylistClipId); a clip whose placement is gone is
//               removed, one whose start or notes changed is rewritten in
//               place. tracktion then rebuilds the playback graph: a clip's
//               node keeps its EditItemID, so the new node finds the old one
//   tick        one block, every clip's node processed for it
//               (LoopingMidiNode::process -> GeneratorAndNoteList::
//               processSection), the instrument hearing what they send
//   CombiningNode  a LoopingMidiNode gone from the rebuilt graph has note-offs
//               sent for everything its ActiveNoteList holds
//               (CombiningNode::prepareToPlay, tracktion_CombiningNode.cpp)
//   play, seek, stop  a PlayHead::setPosition, which PlayHeadState reports
//               as a jump: every PluginNode passes isAllNotesOff to its
//               plugin, and every instrument of ours stops everything
//               (WavetablePlugin, PianoPlugin, ...); a loop wrapping back is
//               not a jump, only a block not contiguous with the last
//   instrument  a set of pitches: a note-on adds one, a note-off for that
//               pitch ends it however many times it was started (Wavetable's
//               Synth::noteOff releases every voice on the note)
//
// Time is in blocks. A pattern note [s, e) starts at the beginning of block
// s and ends at the end of block e - 1 of its clip; a placement never runs
// past the loop's end.
//
// LOOPING selects tracktion's LoopingMidiNode for every MIDI clip, which is
// what PlaybackOnlyEngineBehaviour::newClipAdded does by clearing
// canUseProxy. Without it tracktion plays a clip through its MidiNode, which
// keeps no list of the notes it started: its note-offs come from whatever
// sequence it has now, and a node that leaves the graph sends nothing.
//
// BY_ID selects matching clips to placements by id. Without it rebuildClips
// matched them by position: removing a placement rewrote every clip after it
// with its neighbour's and removed the last one.
//
// Both were added by 783c237; before it, four of the six scenarios of
// carve-render --check-note-offs (then tests/NoteOffPlayback.cpp, on
// tracktion's playback; now carve-core's, tests/CorePlaybackCheck.cpp) left
// a note ringing.

module playback {
  const LOOPING: bool
  const BY_ID: bool

  pure val PITCHES = Set(0, 1)
  pure val LEN = 2                          // the pattern's length, in blocks
  pure val SONG = 4                         // the loop, blocks 0 .. SONG - 1
  pure val STARTS = 0.to(SONG - LEN)        // where a placement can start
  pure val MAX_PLACEMENTS = 3

  type Note = { p: int, s: int, e: int }    // [s, e) in pattern blocks

  pure val NOTES: Set[Note] =
    tuples(PITCHES, 0.to(LEN - 1), 1.to(LEN))
      .filter(t => t._2 < t._3)
      .map(t => { p: t._1, s: t._2, e: t._3 })

  type Placement = { id: int, start: int }

  // A te::MidiClip and the node that plays it. `key` is its EditItemID, which
  // is what the rebuilt graph's node finds the old one by. `active` is the
  // node's ActiveNoteList (LoopingMidiNode only); `dirty` its
  // shouldSendNoteOffsForNotesNoLongerPlaying, `regen` its
  // shouldCreateMessagesForTime.
  type Clip = { key: int, start: int, notes: Set[Note], active: Set[int], dirty: bool, regen: bool }

  // The song
  var notes: Set[Note]
  var placements: List[Placement]
  var nextId: int
  var stale: bool                  // edited since the last resync

  // The engine
  var clips: List[Clip]
  var nextKey: int
  var playing: bool
  var pos: int                     // the next block to play
  var contiguous: bool             // the next block follows on from the last one played
  var jumped: bool                 // the playhead was set since the last block
  var sounding: Set[int]           // what the instrument is sounding
  var lastBlock: int
  var lastAction: str

  pure def pitchesOf(ns: Set[Note]): Set[int] = ns.map(n => n.p)

  pure def removeAt(l: List[a], i: int): List[a] = l.slice(0, i).concat(l.slice(i + 1, l.length()))

  // The song's notes still sounding at the end of block t: started in it or
  // before, ending after it.
  def under(t: int): Set[int] =
    placements.foldl(Set(), (acc, q) =>
      acc.union(pitchesOf(notes.filter(n => q.start + n.s <= t and q.start + n.e > t + 1))))

  //--------------------------------------------------------------------------
  // One node, one block

  type Out = { clip: Clip, startOffs: Set[int], ons: Set[int], endOffs: Set[int] }

  // GeneratorAndNoteList::processSection.
  pure def processLooping(c: Clip, t: int, cont: bool): Out =
    val local = t - c.start
    if (local < 0 or local >= LEN)
      // Not in the clip: everything it started ends.
      { clip: c.with("active", Set()), startOffs: c.active, ons: Set(), endOffs: Set() }
    else
      // The sequence changed: what it no longer has sounding here ends
      // (getNotesOnAtTime).
      val onNow = pitchesOf(c.notes.filter(n => n.s <= local and local < n.e))
      val offs1 = if (c.dirty) c.active.exclude(onNow) else Set()
      val a1 = c.active.exclude(offs1)
      // A jump, a loop's start or the clip's own start: everything ends and
      // is started again from the sequence.
      val restart = not(cont) or local == 0
      val offs2 = if (restart) a1 else Set()
      val a2 = if (restart) Set() else a1
      // createMessagesForTime: the notes already under way.
      val ons1 = if (c.regen or restart) pitchesOf(c.notes.filter(n => n.s < local and local < n.e)).exclude(a2) else Set()
      val a3 = a2.union(ons1)
      // The block's own events; EventGenerator starts only what is not
      // active and ends only what is.
      val ons2 = pitchesOf(c.notes.filter(n => n.s == local)).exclude(a3)
      val a4 = a3.union(ons2)
      val ends = pitchesOf(c.notes.filter(n => n.e == local + 1)).intersect(a4)
      {
        clip: c.with("active", a4.exclude(ends)).with("dirty", false).with("regen", false),
        startOffs: offs1.union(offs2), ons: ons1.union(ons2), endOffs: ends,
      }

  // MidiNode::process: the sequence it has now, nothing remembered. (Its
  // note-offs at the last block of a loop are for notes crossing the loop's
  // end, which no placement here does.)
  pure def processMidiNode(c: Clip, t: int, cont: bool): Out =
    val local = t - c.start
    if (local < 0 or local >= LEN)
      { clip: c, startOffs: Set(), ons: Set(), endOffs: Set() }
    else
      val restart = c.regen or not(cont) or local == 0
      val ons1 = if (restart) pitchesOf(c.notes.filter(n => n.s < local and local < n.e)) else Set()
      {
        clip: c.with("regen", false),
        startOffs: Set(),
        ons: ons1.union(pitchesOf(c.notes.filter(n => n.s == local))),
        endOffs: pitchesOf(c.notes.filter(n => n.e == local + 1)),
      }

  pure def process(c: Clip, t: int, cont: bool): Out =
    if (LOOPING) processLooping(c, t, cont) else processMidiNode(c, t, cont)

  //--------------------------------------------------------------------------
  // Actions

  // Some song, synced, stopped: the edits during playback are what matter.
  action init = {
    nondet ns = NOTES.powerset().oneOf()
    nondet starts = STARTS.powerset().oneOf()
    val ps = starts.fold([], (l, st) => l.append({ id: l.length(), start: st }))
    all {
      notes' = ns,
      placements' = ps,
      nextId' = ps.length(),
      stale' = false,
      clips' = ps.foldl([], (l, q) =>
        l.append({ key: q.id, start: q.start, notes: ns, active: Set(), dirty: false, regen: true })),
      nextKey' = ps.length(),
      playing' = false,
      pos' = 0,
      contiguous' = false,
      jumped' = false,
      sounding' = Set(),
      lastBlock' = -1,
      lastAction' = "init",
    }
  }

  action unchangedEngine = all {
    clips' = clips, nextKey' = nextKey, playing' = playing, pos' = pos,
    contiguous' = contiguous, jumped' = jumped, sounding' = sounding, lastBlock' = lastBlock,
  }

  action unchangedSong = all {
    notes' = notes, placements' = placements, nextId' = nextId, stale' = stale,
  }

  action edited(ns: Set[Note], ps: List[Placement], name: str): bool = all {
    notes' = ns, placements' = ps, stale' = true,
    nextId' = if (ps.length() > placements.length()) nextId + 1 else nextId,
    unchangedEngine,
    lastAction' = name,
  }

  action addNote = nondet n = NOTES.oneOf() all {
    not(notes.contains(n)),
    edited(notes.union(Set(n)), placements, "addNote"),
  }

  action removeNote = nondet n = NOTES.oneOf() all {
    notes.contains(n),
    edited(notes.exclude(Set(n)), placements, "removeNote"),
  }

  action addPlacement = nondet st = STARTS.oneOf() all {
    placements.length() < MAX_PLACEMENTS,
    edited(notes, placements.append({ id: nextId, start: st }), "addPlacement"),
  }

  action removePlacementAt(i: int): bool = all {
    i < placements.length(),
    edited(notes, placements.removeAt(i), "removePlacement"),
  }

  action removePlacement = nondet i = 0.to(MAX_PLACEMENTS - 1).oneOf() removePlacementAt(i)

  action movePlacement = {
    nondet i = 0.to(MAX_PLACEMENTS - 1).oneOf()
    nondet st = STARTS.oneOf()
    all {
      i < placements.length(),
      placements[i].start != st,
      edited(notes, placements.replaceAt(i, placements[i].with("start", st)), "movePlacement"),
    }
  }

  // A clip rebuilt for this placement: the same node if it had one, its
  // content rewritten if it changed.
  def rebuilt(c: Clip, start: int): Clip =
    if (c.start == start and c.notes == notes) c
    else c.with("start", start).with("notes", notes)
          // LoopingMidiNode::prepareToPlay: the old node's list, taken over,
          // with the content compared. MidiNode::prepareToPlay only starts
          // afresh for an id it has not seen.
          .with("dirty", LOOPING).with("regen", LOOPING)

  def fresh(key: int, start: int): Clip =
    { key: key, start: start, notes: notes, active: Set(), dirty: false, regen: true }

  action resync = all {
    stale,
    val byId = placements.foldl([], (l, q) => {
      val old = clips.select(c => c.key == q.id)
      l.append(if (old.length() > 0) rebuilt(old[0], q.start) else fresh(q.id, q.start))
    })
    val byPosition = range(0, placements.length()).foldl([], (l, i) =>
      l.append(if (i < clips.length()) rebuilt(clips[i], placements[i].start)
               else fresh(nextKey + i, placements[i].start)))
    val newClips = if (BY_ID) byId else byPosition
    val kept = newClips.foldl(Set(), (s, c) => s.union(Set(c.key)))
    // CombiningNode: the nodes that are gone have their notes turned off.
    val goneNotes = clips.foldl(Set(), (s, c) => if (kept.contains(c.key)) s else s.union(c.active))
    all {
      clips' = newClips,
      nextKey' = nextKey + placements.length(),
      sounding' = if (LOOPING) sounding.exclude(goneNotes) else sounding,
      stale' = false,
      notes' = notes, placements' = placements, nextId' = nextId,
      playing' = playing, pos' = pos, contiguous' = contiguous, jumped' = jumped,
      lastBlock' = lastBlock,
      lastAction' = "resync",
    },
  }

  action tick = all {
    playing,
    val outs = clips.foldl([], (l, c) => l.append(process(c, pos, contiguous)))
    val startOffs = outs.foldl(Set(), (s, o) => s.union(o.startOffs))
    val ons = outs.foldl(Set(), (s, o) => s.union(o.ons))
    val endOffs = outs.foldl(Set(), (s, o) => s.union(o.endOffs))
    // isAllNotesOff first, then the block's messages in time order.
    val before = if (jumped) Set() else sounding
    all {
      sounding' = before.exclude(startOffs).union(ons).exclude(endOffs),
      clips' = outs.foldl([], (l, o) => l.append(o.clip)),
      pos' = (pos + 1) % SONG,
      contiguous' = pos + 1 < SONG,      // the loop wrapping round is not
      jumped' = false,
      lastBlock' = pos,
      nextKey' = nextKey, playing' = playing,
      unchangedSong,
      lastAction' = "tick",
    },
  }

  // TransportControl::play, or a seek while playing: either way the playhead
  // is set.
  action playFrom(t: int): bool = all {
    playing' = true, pos' = t, contiguous' = false, jumped' = true,
    clips' = clips, nextKey' = nextKey, sounding' = sounding, lastBlock' = lastBlock,
    unchangedSong,
    lastAction' = "play",
  }

  action play = nondet t = 0.to(SONG - 1).oneOf() playFrom(t)

  // PlayHead::stop sets the position too, so the instrument is told to stop
  // everything; a LoopingMidiNode, given an empty block, ends its notes.
  action stop = all {
    playing,
    playing' = false,
    sounding' = Set(),
    clips' = clips.foldl([], (l, c) => l.append(c.with("active", Set()))),
    pos' = pos, contiguous' = false, jumped' = false, nextKey' = nextKey, lastBlock' = lastBlock,
    unchangedSong,
    lastAction' = "stop",
  }

  action edit = any { addNote, removeNote, addPlacement, removePlacement, movePlacement }

  action step = any { edit, resync, tick, tick, tick, play, stop }

  //--------------------------------------------------------------------------
  // Properties

  // After a block played from a synced song, the instrument sounds nothing
  // the song does not have under the playhead. A note nothing will end
  // breaks this at the first block it should have been silent in.
  val noStrayNote: bool =
    (lastAction == "tick" and not(stale)) implies sounding.subseteq(under(lastBlock))

  // What the instrument sounds, some node has started and still remembers:
  // a node will send the note-off.
  val ownedByANode: bool =
    LOOPING implies sounding.subseteq(clips.foldl(Set(), (s, c) => s.union(c.active)))

  val holds: bool = and { noStrayNote, ownedByANode }

  //--------------------------------------------------------------------------
  // Named scenarios, the ones carve-render --check-note-offs plays.

  // One note held across most of three placements, playing into the first.
  action scenarioInit = all {
    notes' = Set({ p: 0, s: 0, e: 2 }),
    placements' = [{ id: 0, start: 0 }, { id: 1, start: 1 }, { id: 2, start: 2 }],
    nextId' = 3,
    stale' = false,
    clips' = [0, 1, 2].foldl([], (l, i) =>
      l.append({ key: i, start: i, notes: Set({ p: 0, s: 0, e: 2 }), active: Set(), dirty: false, regen: true })),
    nextKey' = 3,
    playing' = false, pos' = 0, contiguous' = false, jumped' = false,
    sounding' = Set(), lastBlock' = -1,
    lastAction' = "init",
  }

  run soundingSetup = scenarioInit.then(playFrom(0)).then(tick)

  run deleteSoundingNoteScenario =
    soundingSetup
      .expect(sounding == Set(0))
      .then(removeNote).then(resync).then(tick)

  run deleteSoundingClipScenario =
    soundingSetup
      .then(removePlacementAt(0)).then(resync).then(tick).then(tick).then(tick)
}

module playbackFixed {
  import playback(LOOPING = true, BY_ID = true).*

  run deleteSoundingNoteTest = deleteSoundingNoteScenario.expect(sounding == Set() and holds)
  run deleteSoundingClipTest = deleteSoundingClipScenario.expect(holds)
}

module playbackLegacy {
  import playback(LOOPING = false, BY_ID = false).*

  run deleteSoundingNoteTest = deleteSoundingNoteScenario.expect(sounding == Set(0) and not(noStrayNote))
}

// The two halves of 783c237 on their own, to see which one the model needs.
module playbackNoIds {
  import playback(LOOPING = true, BY_ID = false).*
}

module playbackMidiNode {
  import playback(LOOPING = false, BY_ID = true).*
}

//============================================================================
// Live input
//
// Keys played on the computer keyboard or a MIDI device, sounding on the
// selected generator's instrument. Where each piece comes from
// (src/app/MidiInputController.cpp unless said otherwise):
//
//   source      a juce::MidiKeyboardState: TypingKeyboard::state (the
//               on-screen keyboard plays into it too) and each MIDI input's
//               te::MidiInputDevice::keyboardState. A state keeps one bit
//               per channel and note: noteOn tells its listeners every time,
//               noteOff only when the bit was set (juce_MidiKeyboardState.cpp)
//   press       a key goes down: the bit set, handleNoteOn, handleEvent:
//               sound on the target as it is now, remembered in `held`
//   release     a key comes up: handleNoteOff, handleEvent: the press it
//               ends is found in `held`, and the note-off goes where that
//               press went
//   sound       sound(): sync::findGeneratorTrack, injectLiveMidiMessage; a
//               generator with no track sounds nothing
//   retarget    setTarget (the selection moved)
//   delete, restore  a generator removed and put back (undo): EditSync
//               deletes its track, instrument and all, and makes a new one
//               with the same stamp
//   replace     InstrumentSync: the old instrument deleteFromParent, a new
//               one in its place
//   disable, enable  refreshDevices: a MIDI input switched off in the
//               settings or unplugged stops being listened to; switched on
//               again, it is listened to again. A device not listened to
//               delivers nothing, so its bits stay as they were
//   jump        the transport stopping or seeking: every instrument is told
//               to stop everything (see the playback model)
//
// The MIDI thread's queue (push, handleAsyncUpdate) is not modelled: a press
// or release is handled in the step it happens. The queue's cap, which drops
// events rather than grow behind a modal dialog, is a known way to lose a
// note-off and is left out.
//
// BY_SOURCE selects the fix (6bf5d3e): `held` keyed by source and note, a second
// note-on for a key the state already has down ending the first, and a
// device's held notes ended when it stops being listened to. Without it,
// as before the fix, a release ends the first press of the same pitch
// whichever source it came from.

module live {
  const BY_SOURCE: bool

  pure val PITCHES = Set(0, 1)
  pure val GENS = Set(0, 1)
  pure val TYPING = 0
  pure val DEVICE = 1
  pure val SOURCES = Set(TYPING, DEVICE)

  type Held = { src: int, p: int, gen: int }

  var present: Set[int]            // the song's generators
  var inst: int -> int             // generator -> its instrument now
  var sounding: int -> Set[int]    // instrument -> the pitches it sounds
  var nextInst: int
  var down: int -> Set[int]        // source -> the notes its state has down
  var listening: Set[int]          // the sources MidiInputController hears
  var held: List[Held]
  var target: int
  var lastAction: str

  pure def removeAt(l: List[a], i: int): List[a] = l.slice(0, i).concat(l.slice(i + 1, l.length()))

  pure def indexWhere(l: List[a], pred: a => bool): int =
    range(0, l.length()).foldl(-1, (acc, j) => if (acc < 0 and pred(l[j])) j else acc)

  // sound(): the generator's track, if it has one, hears it.
  def soundIn(snd: int -> Set[int], g: int, p: int, on: bool): int -> Set[int] =
    if (present.contains(g))
      snd.setBy(inst.get(g), s => if (on) s.union(Set(p)) else s.exclude(Set(p)))
    else snd

  type Live = { held: List[Held], snd: int -> Set[int] }

  // handleEvent for a note-on from source s.
  def onEvent(l: Live, s: int, p: int): Live =
    val i = indexWhere(l.held, e => e.src == s and e.p == p)
    val ended =
      if (BY_SOURCE and i >= 0)
        // The state had this key down already: the first press ends.
        { held: l.held.removeAt(i), snd: soundIn(l.snd, l.held[i].gen, p, false) }
      else l
    { held: ended.held.append({ src: s, p: p, gen: target }), snd: soundIn(ended.snd, target, p, true) }

  // handleEvent for a note-off from source s.
  def offEvent(l: Live, s: int, p: int): Live =
    val i = indexWhere(l.held, e => e.p == p and (not(BY_SOURCE) or e.src == s))
    if (i >= 0)
      { held: l.held.removeAt(i), snd: soundIn(l.snd, l.held[i].gen, p, false) }
    else
      { held: l.held, snd: soundIn(l.snd, target, p, false) }

  action init = all {
    present' = GENS,
    inst' = GENS.mapBy(g => g),
    sounding' = GENS.mapBy(g => Set()),
    nextInst' = GENS.size(),
    down' = SOURCES.mapBy(s => Set()),
    listening' = SOURCES,
    held' = [],
    target' = 0,
    lastAction' = "init",
  }

  action played(l: Live, newDown: int -> Set[int], name: str): bool = all {
    held' = l.held, sounding' = l.snd, down' = newDown,
    present' = present, inst' = inst, nextInst' = nextInst, listening' = listening, target' = target,
    lastAction' = name,
  }

  // A key down. The typing keyboard's state can be told a note it already
  // has down: two keys an octave apart after Z or X, or the on-screen
  // keyboard and a typed key on the same note.
  action pressKey(s: int, p: int): bool = all {
    listening.contains(s),
    played(onEvent({ held: held, snd: sounding }, s, p), down.setBy(s, k => k.union(Set(p))), "press"),
  }

  action releaseKey(s: int, p: int): bool = all {
    listening.contains(s),
    down.get(s).contains(p),
    played(offEvent({ held: held, snd: sounding }, s, p), down.setBy(s, k => k.exclude(Set(p))), "release"),
  }

  action press = { nondet s = SOURCES.oneOf() nondet p = PITCHES.oneOf() pressKey(s, p) }
  action release = { nondet s = SOURCES.oneOf() nondet p = PITCHES.oneOf() releaseKey(s, p) }

  action unchangedInput = all { down' = down, listening' = listening, held' = held }

  action retargetTo(g: int): bool = all {
    present.contains(g),
    target' = g,
    present' = present, inst' = inst, sounding' = sounding, nextInst' = nextInst,
    unchangedInput,
    lastAction' = "retarget",
  }

  action retarget = nondet g = GENS.oneOf() retargetTo(g)

  action deleteGen = nondet g = GENS.oneOf() all {
    present.contains(g),
    present' = present.exclude(Set(g)),
    sounding' = sounding.set(inst.get(g), Set()),     // the instrument goes with the track
    inst' = inst, nextInst' = nextInst, target' = target,
    unchangedInput,
    lastAction' = "delete",
  }

  action restoreGen = nondet g = GENS.oneOf() all {
    not(present.contains(g)),
    present' = present.union(Set(g)),
    inst' = inst.set(g, nextInst),
    sounding' = sounding.put(nextInst, Set()),
    nextInst' = nextInst + 1,
    target' = target,
    unchangedInput,
    lastAction' = "restore",
  }

  action replaceInstrumentOf(g: int): bool = all {
    present.contains(g),
    inst' = inst.set(g, nextInst),
    sounding' = sounding.set(inst.get(g), Set()).put(nextInst, Set()),
    nextInst' = nextInst + 1,
    present' = present, target' = target,
    unchangedInput,
    lastAction' = "replace",
  }

  action replaceInstrument = nondet g = GENS.oneOf() replaceInstrumentOf(g)

  action disableDevice = all {
    listening.contains(DEVICE),
    listening' = listening.exclude(Set(DEVICE)),
    val mine = held.select(e => e.src == DEVICE)
    val ended = mine.foldl(sounding, (snd, e) => soundIn(snd, e.gen, e.p, false))
    all {
      held' = if (BY_SOURCE) held.select(e => e.src != DEVICE) else held,
      sounding' = if (BY_SOURCE) ended else sounding,
    },
    down' = down,
    present' = present, inst' = inst, nextInst' = nextInst, target' = target,
    lastAction' = "disable",
  }

  action enableDevice = all {
    not(listening.contains(DEVICE)),
    listening' = listening.union(Set(DEVICE)),
    held' = held, down' = down, sounding' = sounding,
    present' = present, inst' = inst, nextInst' = nextInst, target' = target,
    lastAction' = "enable",
  }

  action jump = all {
    sounding' = sounding.keys().mapBy(i => Set()),
    present' = present, inst' = inst, nextInst' = nextInst, target' = target,
    unchangedInput,
    lastAction' = "jump",
  }

  action step = any {
    press, press, release, release, retarget,
    deleteGen, restoreGen, replaceInstrument, disableDevice, enableDevice, jump,
  }

  //--------------------------------------------------------------------------
  // Properties

  // Let go of every key MidiInputController can still hear, now: nothing is
  // left sounding. A note this breaks for is one only a jump (stopping the
  // transport) would ever end.
  val releaseSilences: bool = {
    val pressed = tuples(SOURCES, PITCHES).filter(t => listening.contains(t._1) and down.get(t._1).contains(t._2))
    val after = pressed.fold({ held: held, snd: sounding }, (l, t) => offEvent(l, t._1, t._2))
    present.forall(g => after.snd.get(inst.get(g)) == Set())
  }

  // Every press MidiInputController remembers has a release still to come.
  // One without lingers in `held`: the next release of its pitch ends it
  // instead of the press it was for (and a recording writes the note from
  // the stale press's start).
  val heldReleasable: bool = PITCHES.forall(p =>
    held.select(e => e.p == p).length()
      <= SOURCES.filter(s => listening.contains(s) and down.get(s).contains(p)).size())

  val holds: bool = and { releaseSilences, heldReleasable }

  //--------------------------------------------------------------------------
  // Named scenarios

  // Two typed keys on the same note (A, then Z and K), both let go; the
  // other generator selected; the note played again.
  run doublePressScenario =
    init
      .then(pressKey(TYPING, 0))
      .then(pressKey(TYPING, 0))
      .then(releaseKey(TYPING, 0))
      .then(retargetTo(1))
      .then(pressKey(TYPING, 0))
      .then(releaseKey(TYPING, 0))

  // A key held on a MIDI keyboard that is then switched off.
  run deviceOffScenario =
    init
      .then(pressKey(DEVICE, 1))
      .then(disableDevice)
}

module liveFixed {
  import live(BY_SOURCE = true).*

  run doublePressTest = doublePressScenario.expect(held == [] and sounding.get(1) == Set() and holds)
  run deviceOffTest = deviceOffScenario.expect(sounding.get(0) == Set() and holds)
}

module liveLegacy {
  import live(BY_SOURCE = false).*

  // The release ended the stale press on generator 0; generator 1 rings.
  run doublePressTest = doublePressScenario.expect(sounding.get(1) == Set(0) and not(releaseSilences))
  run deviceOffTest = deviceOffScenario.expect(sounding.get(0) == Set(1) and not(releaseSilences))
}
