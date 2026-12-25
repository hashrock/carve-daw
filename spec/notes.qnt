// -*- mode: Bluespec; -*-
//
// Note-on and note-off of keys played live: every note an instrument is
// sounding is one that something will end. One that nothing ends rings for
// ever: that is the bug the model looks for.
//
// (The playback of the song's clips had a model here too, of tracktion's
// nodes. It went with tracktion; transport.qnt has carve-core's player.)
//
// See spec/README.md for how to run it.
//
// quint-ci: test --main=liveFixed --max-samples=100
// quint-ci: test --main=liveLegacy --max-samples=100
// quint-ci: run --main=liveFixed --invariant=holds --max-steps=20 --max-samples=30000
// quint-ci: violates --main=liveLegacy --invariant=releaseSilences --max-steps=16 --max-samples=20000
// quint-ci: violates --main=liveLegacy --invariant=heldReleasable --max-steps=10 --max-samples=10000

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
//               to stop everything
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
