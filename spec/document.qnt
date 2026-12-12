// -*- mode: Bluespec; -*-
//
// Saving, editing and undo for one generator, as the app does them: the song
// tree with JUCE's history (which remembers a child by its index), the live
// instrument the sync builds from it, the capture that copies the live knobs
// into the song without the undo manager, and the unsaved check that compares
// a captured copy with the one taken at the last save or load.
//
// Since the knobs moved into the song (m3-13a), the sync writes a state for
// an instrument the song has none for (on the end, without the undo manager),
// a knob is an undoable edit of that state, and the live instrument follows
// the song; since m3-13a2 so is every other setting, and there is no capture
// (only an external plugin's chunk is read back, which this does not model).
// `legacy` keeps the knob in the plugin, and the capture.
//
// Where each piece comes from:
//   replace     GeneratorController::replaceInstrument, Generator::replaceInstrument
//   capture     legacy only: sync::captureLivePluginState, Generator::setInternalState
//               (now sync::storeHostedPluginStates, external plugins only)
//   sync        InstrumentSync's ensureInternalInstrument (reads getInternalState (type)),
//               sync::bindPluginStates (writes one when there is none)
//   turnKnob    plugins::Parameter (writes the song's state, undoably),
//               sync::applyModelPluginState (the plugin follows)
//   undo, redo  MainComponent::undoOrRedo
//   save        MainComponent::writeSongTo, markSaved, capturedDocument
//   load        MainComponent (sync::dropStaleInstrumentStates, history cleared)
//   unsaved     model::isSameDocument on capturedDocument copies
//
// `legacy` is the same with the capture, replace and undo from before 754e660,
// kept to show the model finds the bug that commit fixed.
//
// See spec/README.md for how to run it.
//
// What CI simulates (scripts/check-specs.sh): `current` must hold, and
// `legacy` must still break the properties the old code broke.
//
// quint-ci: run      --main=current --invariant=holds             --max-steps=20 --max-samples=50000
// quint-ci: violates --main=legacy  --invariant=knobsKept         --max-steps=5  --max-samples=50000
// quint-ci: violates --main=legacy  --invariant=saveReloadsAsSeen --max-steps=8  --max-samples=50000

module document {
  const LEGACY: bool

  //--------------------------------------------------------------------------
  // The song

  // An instrument state holder (INSTRUMENT, one per plugin type) or a
  // sampler's sounds (SOUNDS, which replaceInstrument takes out).
  type Node = { kind: str, t: str, knob: int }

  type Doc = { gtype: str, other: int, children: List[Node] }

  // A step of JUCE's history. Insert and Remove carry the index the history
  // remembers; Remove also the node it expects to find there.
  // SetKnob is a property of one holder: JUCE's step keeps the node itself,
  // which is the holder of that type (one per type, written in place).
  type Op =
    | SetType((str, str))
    | SetOther((int, int))
    | Insert((int, Node))
    | Remove((int, Node))
    | SetKnob((str, int, int))

  pure val TYPES = Set("synth", "piano", "sampler")
  pure val KNOBS = 0.to(2)

  // A sampler keeps sounds rather than a plugin state.
  pure def keeps(t: str): bool = t != "sampler"

  pure def holder(t: str, knob: int): Node = { kind: "INSTRUMENT", t: t, knob: knob }
  pure val SOUNDS: Node = { kind: "SOUNDS", t: "", knob: 0 }

  pure def firstIndex(l: List[Node], p: Node => bool): int =
    range(0, l.length()).foldl(-1, (acc, i) => if (acc < 0 and p(l[i])) i else acc)
  pure def lastIndex(l: List[Node], p: Node => bool): int =
    range(0, l.length()).foldl(-1, (acc, i) => if (p(l[i])) i else acc)

  pure def insertAt(l: List[Node], i: int, n: Node): List[Node] =
    val j = if (i > l.length()) l.length() else i
    l.slice(0, j).append(n).concat(l.slice(j, l.length()))
  pure def removeAt(l: List[Node], i: int): List[Node] =
    l.slice(0, i).concat(l.slice(i + 1, l.length()))

  pure def isHolder(n: Node): bool = n.kind == "INSTRUMENT"
  pure def soundsIndex(d: Doc): int = d.children.firstIndex(n => n.kind == "SOUNDS")
  pure def hasSounds(d: Doc): bool = d.soundsIndex() >= 0

  // The knob stored for plugin type t, or -1 for none: the last holder of
  // that type (getInternalState (type)); before 754e660, the first holder
  // whatever its type, which counts only if it is t's.
  pure def stored(d: Doc, t: str): int =
    if (LEGACY)
      val i = d.children.firstIndex(isHolder)
      if (i >= 0 and d.children[i].t == t) d.children[i].knob else -1
    else
      val i = d.children.lastIndex(n => n.isHolder() and n.t == t)
      if (i >= 0) d.children[i].knob else -1

  // What a freshly built instrument of type t starts with.
  pure def knobFor(d: Doc, t: str): int =
    if (not(keeps(t))) 0 else if (stored(d, t) >= 0) stored(d, t) else 0

  // The capture, without the undo manager: the live knob of the type the
  // generator plays into the song.
  pure def capture(d: Doc, liveType: str, knob: int): Doc =
    if (not(keeps(liveType)) or liveType != d.gtype) d
    else if (LEGACY)
      // Took the first INSTRUMENT out and appended a new one.
      val i = d.children.firstIndex(isHolder)
      val rest = if (i >= 0) d.children.removeAt(i) else d.children
      d.with("children", rest.append(holder(liveType, knob)))
    else
      // Gone (m3-13a2): every setting of Carve's plugins is in the song
      // already, and a save or a comparison copies nothing of theirs.
      d

  // The sync's state for an instrument the song keeps none for: the knob the
  // plugin was built with, on the end. Before m3-13a nothing did this.
  pure def seed(d: Doc, knob: int): Doc =
    if (LEGACY or not(keeps(d.gtype)) or stored(d, d.gtype) >= 0) d
    else d.with("children", d.children.append(holder(d.gtype, knob)))

  // Only the holder the generator's type reads (dropStaleInstrumentStates).
  // Before 754e660 nothing did this.
  pure def dropStale(d: Doc): Doc =
    if (LEGACY) d
    else
      val keep = if (keeps(d.gtype)) d.children.lastIndex(n => n.isHolder() and n.t == d.gtype) else -1
      val kept = range(0, d.children.length()).foldl([], (acc, i) =>
        if (d.children[i].isHolder() and i != keep) acc else acc.append(d.children[i]))
      d.with("children", kept)

  //--------------------------------------------------------------------------
  // What the user sees, and what a reload of a file would show

  type View = { gtype: str, other: int, knob: int, sounds: bool }

  pure def reloadView(file: Doc): View =
    val d = dropStale(file)
    { gtype: d.gtype, other: d.other, knob: knobFor(d, d.gtype), sounds: hasSounds(d) }

  //--------------------------------------------------------------------------
  // State

  var doc: Doc
  var liveType: str          // the instrument the sync built
  var liveKnob: int          // its knob, which only the live plugin holds
  var history: List[List[Op]]
  var pos: int               // transactions before pos can be undone, from pos redone
  var file: Doc              // what the last save wrote
  var savedCompare: Doc      // capturedDocument() at the last save or load

  // Ghosts, for the properties.
  var corrupt: bool          // the history removed a node it did not expect
  var lastKnob: str -> int   // the knob the user last had on each type
  var justSaved: bool
  var lastAction: str

  val viewNow: View =
    { gtype: doc.gtype, other: doc.other, knob: if (keeps(doc.gtype)) liveKnob else 0, sounds: hasSounds(doc) }

  val unsaved: bool = savedCompare != dropStale(capture(doc, liveType, liveKnob))

  //--------------------------------------------------------------------------
  // Applying history steps

  pure def applyOp(d: Doc, op: Op): (Doc, bool) =
    match op {
      | SetType(p) => (d.with("gtype", p._2), false)
      | SetOther(p) => (d.with("other", p._2), false)
      | Insert(p) => (d.with("children", d.children.insertAt(p._1, p._2)), false)
      | Remove(p) =>
          // JUCE removes whatever is at the index.
          if (p._1 < d.children.length())
            (d.with("children", d.children.removeAt(p._1)), d.children[p._1] != p._2)
          else (d, true)
      | SetKnob(p) =>
          val i = d.children.lastIndex(n => n.isHolder() and n.t == p._1)
          if (i >= 0) (d.with("children", d.children.replaceAt(i, holder(p._1, p._3))), false)
          else (d, true)
    }

  pure def inverse(op: Op): Op =
    match op {
      | SetType(p) => SetType((p._2, p._1))
      | SetOther(p) => SetOther((p._2, p._1))
      | Insert(p) => Remove(p)
      | Remove(p) => Insert(p)
      | SetKnob(p) => SetKnob((p._1, p._3, p._2))
    }

  pure def applyAll(d: Doc, ops: List[Op]): (Doc, bool) =
    ops.foldl((d, false), (acc, op) =>
      val r = applyOp(acc._1, op)
      (r._1, acc._2 or r._2))

  pure def reversed(ops: List[Op]): List[Op] =
    ops.foldl([], (acc, op) => [op].concat(acc))

  // The sync: a generator whose type changed gets a new instrument, built
  // from the state the song stores for that type; then the song gets a state
  // for it if it had none (seed), and the instrument follows what is stored.
  action syncTo(d: Doc, knobBefore: int): bool = all {
    val built = if (d.gtype != liveType) knobFor(d, d.gtype) else knobBefore
    val d2 = seed(d, built)
    all {
      doc' = d2,
      liveType' = d.gtype,
      liveKnob' = if (LEGACY or not(keeps(d.gtype))) built else knobFor(d2, d.gtype),
    },
  }

  // The knobs the user last had, after a step of history that moved some.
  pure def knobsAfter(ops: List[Op], d: Doc, before: str -> int): str -> int =
    TYPES.mapBy(t =>
      if (ops.foldl(false, (acc, op) => acc or (match op { | SetKnob(p) => p._1 == t | _ => false })))
        stored(d, t)
      else before.get(t))

  //--------------------------------------------------------------------------
  // Actions

  // The song as made, after its first sync.
  pure val INITIAL: Doc = seed({ gtype: "synth", other: 0, children: [] }, 0)

  action init = all {
    doc' = INITIAL,
    liveType' = "synth",
    liveKnob' = 0,
    history' = [],
    pos' = 0,
    file' = INITIAL,
    savedCompare' = dropStale(capture(INITIAL, "synth", 0)),
    corrupt' = false,
    lastKnob' = TYPES.mapBy(_ => 0),
    justSaved' = false,
    lastAction' = "init",
  }

  // An undoable edit: a new transaction, the redo tail dropped.
  action commit(ops: List[Op], d: Doc, knob: int): bool = all {
    val r = applyAll(d, ops)
    all {
      syncTo(r._1, knob),
      history' = history.slice(0, pos).append(ops),
      pos' = pos + 1,
      corrupt' = (corrupt or r._2),
    },
  }

  // Legacy: the plugin's own knob, which only a capture copies into the
  // song. Now: an undoable edit of the song's state, which the plugin follows.
  action turnKnob = all {
    keeps(doc.gtype),
    nondet k = KNOBS.oneOf()
    all {
      k != liveKnob,
      lastKnob' = lastKnob.set(liveType, k),
      if (LEGACY) all {
        liveKnob' = k,
        doc' = doc, liveType' = liveType, history' = history, pos' = pos, corrupt' = corrupt,
      } else
        commit([SetKnob((liveType, liveKnob, k))], doc, liveKnob),
      file' = file, savedCompare' = savedCompare,
      justSaved' = false, lastAction' = "turnKnob",
    },
  }

  action editOther = all {
    nondet v = KNOBS.oneOf()
    all {
      v != doc.other,
      commit([SetOther((doc.other, v))], doc, liveKnob),
      lastKnob' = lastKnob, file' = file, savedCompare' = savedCompare,
      justSaved' = false, lastAction' = "editOther",
    },
  }

  // A sampler given a sample: its SOUNDS made on the end, undoably.
  action loadSample = all {
    doc.gtype == "sampler",
    not(hasSounds(doc)),
    commit([Insert((doc.children.length(), SOUNDS))], doc, liveKnob),
    lastKnob' = lastKnob, file' = file, savedCompare' = savedCompare,
    justSaved' = false, lastAction' = "loadSample",
  }

  // The live knobs into the song first, then the replace as one transaction.
  action replace = all {
    nondet t = TYPES.oneOf()
    all {
      t != doc.gtype,
      val d0 = capture(doc, liveType, liveKnob)
      val s = soundsIndex(d0)
      val removeSounds = if (s >= 0) [Remove((s, SOUNDS))] else []
      val d1 = if (s >= 0) d0.with("children", d0.children.removeAt(s)) else d0
      // Before 754e660 the replace also took the first INSTRUMENT out.
      val h = d1.children.firstIndex(isHolder)
      val removeHolder = if (LEGACY and h >= 0) [Remove((h, d1.children[h]))] else []
      commit(removeSounds.concat(removeHolder).concat([SetType((doc.gtype, t))]), d0, liveKnob),
      lastKnob' = lastKnob, file' = file, savedCompare' = savedCompare,
      justSaved' = false, lastAction' = "replace",
    },
  }

  // MainComponent::undoOrRedo captures the live knobs first, as a replace
  // does; before #153 nothing did, and a knob turned on a replaced
  // instrument was gone after undo and redo.
  val beforeUndoOrRedo: Doc = if (LEGACY) doc else capture(doc, liveType, liveKnob)

  action undo = all {
    pos > 0,
    val ops = reversed(history[pos - 1]).foldl([], (acc, op) => acc.append(inverse(op)))
    val r = applyAll(beforeUndoOrRedo, ops)
    all {
      syncTo(r._1, liveKnob),
      corrupt' = (corrupt or r._2),
      lastKnob' = knobsAfter(ops, r._1, lastKnob),
    },
    pos' = pos - 1,
    history' = history,
    file' = file, savedCompare' = savedCompare,
    justSaved' = false, lastAction' = "undo",
  }

  action redo = all {
    pos < history.length(),
    val r = applyAll(beforeUndoOrRedo, history[pos])
    all {
      syncTo(r._1, liveKnob),
      corrupt' = (corrupt or r._2),
      lastKnob' = knobsAfter(history[pos], r._1, lastKnob),
    },
    pos' = pos + 1,
    history' = history,
    file' = file, savedCompare' = savedCompare,
    justSaved' = false, lastAction' = "redo",
  }

  // An export: a capture, not an edit and not a save.
  action exportSong = all {
    doc' = capture(doc, liveType, liveKnob),
    liveType' = liveType, liveKnob' = liveKnob, history' = history, pos' = pos,
    file' = file, savedCompare' = savedCompare, corrupt' = corrupt, lastKnob' = lastKnob,
    justSaved' = false, lastAction' = "export",
  }

  action save = all {
    val d = capture(doc, liveType, liveKnob)
    all {
      doc' = d,
      file' = d,
      savedCompare' = dropStale(capture(d, liveType, liveKnob)),
    },
    liveType' = liveType, liveKnob' = liveKnob, history' = history, pos' = pos,
    corrupt' = corrupt, lastKnob' = lastKnob,
    justSaved' = true, lastAction' = "save",
  }

  // Reopen the saved file: no history, the stale states dropped, the
  // instrument built from what is stored.
  action load = all {
    val d = seed(dropStale(file), 0)
    val k = knobFor(d, d.gtype)
    all {
      doc' = d,
      liveType' = d.gtype,
      liveKnob' = k,
      savedCompare' = dropStale(capture(d, d.gtype, k)),
      lastKnob' = TYPES.mapBy(t => knobFor(d, t)),
    },
    history' = [], pos' = 0, file' = file, corrupt' = false,
    justSaved' = false, lastAction' = "load",
  }

  action step = any {
    turnKnob, editOther, loadSample, replace, undo, redo, exportSong, save, load,
  }

  //--------------------------------------------------------------------------
  // Properties

  // The history never takes out a node other than the one it recorded.
  val historyIntact: bool = not(corrupt)

  // One state per plugin type in the song.
  val oneHolderPerType: bool = TYPES.forall(t =>
    range(0, doc.children.length()).foldl(0, (n, i) =>
      if (doc.children[i].isHolder() and doc.children[i].t == t) n + 1 else n) <= 1)

  // Reopening what was just saved shows what was on screen.
  val saveReloadsAsSeen: bool = justSaved implies reloadView(file) == viewNow

  // The "*" is shown exactly when reopening the file would show something
  // other than what is on screen.
  val noFalseUnsaved: bool = reloadView(file) == viewNow implies not(unsaved)
  val noMissedUnsaved: bool = not(unsaved) implies reloadView(file) == viewNow

  // Undo, redo and replace never lose a knob: an instrument comes back
  // with the knob the user last had on it (or, now, the one an undo of a
  // knob turn put back).
  val knobsKept: bool = keeps(liveType) implies liveKnob == lastKnob.get(liveType)

  // The live instrument plays what the song stores for it (not legacy, where
  // the plugin holds the knob until a capture).
  val liveFollowsSong: bool =
    LEGACY or not(keeps(liveType)) or liveType != doc.gtype or liveKnob == stored(doc, liveType)

  val holds: bool = and {
    historyIntact, oneHolderPerType, saveReloadsAsSeen, noFalseUnsaved, noMissedUnsaved, knobsKept,
    liveFollowsSong,
  }
}

module current {
  import document(LEGACY = false).*
}

module legacy {
  import document(LEGACY = true).*
}
