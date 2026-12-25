// -*- mode: Bluespec; -*-
//
// Fingers on the playlist: what a press begins, and what takes it back.
//
// The same few events -- a finger down, a second, one lifted, 80 ms gone by,
// half a second gone by, a fader brought up over the window and put away, the
// component under a finger gone, Esc, another song -- come in any order, and
// each part of the app sees only some of them. The bugs have all been orders
// nobody had tried:
//
//   * the first finger of two drew a note on the way into every scroll, and
//     one lifted from a scroll and put back drew (fixed in 585c0ec8)
//   * the touch that puts the volume's fader away started the long press's
//     ring, which its lifting did not stop (6155c8cb)
//   * and those this spec found, the last six of the constants below
//
// What is modelled, and where it is in the code:
//
//   down, on           the two fingers, and the component JUCE gives each
//                      one's events to from its press until it lifts
//   one                OneFinger and FingerEdit: one finger on the grid, from
//                      its press until it lifts or a second comes
//   sel                PlaylistComponent's selectedClips: the song's clip, the
//                      one just put down, or nothing
//   held               FirstFingerWait: a press on a knob, kept back for 80 ms
//   scrollDown, swallowing    TwoFingerScroll's down[] and swallowing
//   tap                FingerTaps: the fingers there may yet be tapping. (Two
//                      undo. A tap's 300 ms are longer than one wait of 80
//                      and shorter than a long press.)
//   drag, noLongPress  PlaylistComponent's drag and noLongPressProperty
//   drags, asks        what the user has set (TouchSettings.h): what a drag
//                      from anything not selected does, and whether a long
//                      press on a clip opens a menu instead of clearing it.
//                      One of the six ways from the start of a run on;
//                      `init` is the app's own, `initAny` any of them
//   popup              VolumeFaderPopup: whose fader is up, over the window
//   timing             LongPressAsRightClick: its timer runs (so does its
//                      ring, a little later), and on what
//   doc, history, open the song, a stack of the songs undo goes back to, and
//                      whether the current transaction has anything in it
//
// Places a finger can land: empty grid (a tap puts a clip down), the clip the song
// starts with (a tap selects it, and then a drag moves it; a long press
// clears it), the volume knob of row 0
// or 1, the space outside the playlist (a toolbar, another panel), and,
// with the fader up, the fader. The popup covers the window but lets a touch
// on a knob through; anywhere else puts it away.
//
// Not modelled: where a view scrolls to (that it is what a finger moves, is),
// the select tool (this is the pen, set each way it can be), a pencil that draws along a drag, the mouse, the piano roll and the flipbook's canvas (the
// same TwoFingerScroll, with a drag of one kind), and two fingers moving the
// one volume at once.
//
// Constants, each a version of the code:
//
//   WAITS          a first finger is kept back (false: before 585c0ec8)
//   REJOINS        a finger put back goes on with the scroll (likewise)
//   DISMISS_TIMES  the press that puts the fader away is timed as a long
//                  press (true: before 6155c8cb)
//   OTHERS_FIRST   a second finger whose first is on something else takes
//                  back "the first one's gesture" anyway: the last edit
//   KEEPS_OFF      a volume drag cut off (Esc, another song) leaves the long
//                  press off for the playlist's next press
//   HALF_BACK      the window turned with the knob held: the fader goes, and
//                  the drag goes on in an undo step of its own
//   EMPTY_STEP     a knob drag taken back with the fader up is written back,
//                  and leaves a step that undoes nothing
//   TIMES_BESIDE   a press is timed as a long press though another finger is
//                  down: one put back into a scroll and held still has its
//                  ring, and clears the clip under it once the other lifts
//   HELD_OVER      a press kept back is played into the song opened since,
//                  and a long press begun before it clears a clip there
//   DRAGS_EDIT     a drag from empty grid paints and one from a clip moves
//                  it, selected or not, as under a mouse (before the touch
//                  editing was made over)
//   HOLD_ASKS      a long press on a clip opens its menu, and leaves it there,
//                  though the user did not ask for that
//   TAP_LETS_GO    a tap on empty grid with a clip selected only lets go of it
//   SCROLL_UNDOES  two fingers up undo, whatever they did before
//
// quint-ci: test --main=touchFixed
// quint-ci: run --main=touchFixed --init=initAny --invariant=holds --max-steps=25 --max-samples=60000
// quint-ci: violates --main=touchNoWait --invariant=scrollBeginsNothing --max-steps=8 --max-samples=30000
// quint-ci: violates --main=touchNoRejoin --invariant=scrollBeginsNothing --max-steps=10 --max-samples=30000
// quint-ci: violates --main=touchDismissTimes --invariant=onlyAHeldPressIsTimed --max-steps=10 --max-samples=30000
// quint-ci: violates --main=touchOthersFirst --invariant=editsStay --max-steps=12 --max-samples=30000
// quint-ci: violates --main=touchKeepsOff --invariant=restIsRest --max-steps=12 --max-samples=30000
// quint-ci: violates --main=touchHalfBack --invariant=oneStep --max-steps=15 --max-samples=30000
// quint-ci: violates --main=touchEmptyStep --invariant=noEmptyStep --max-steps=15 --max-samples=30000
// quint-ci: violates --main=touchTimesBeside --invariant=scrollBeginsNothing --max-steps=15 --max-samples=60000
// quint-ci: violates --main=touchHeldOver --invariant=pressStaysInItsSong --max-steps=10 --max-samples=30000
// quint-ci: violates --main=touchDragsEdit --invariant=onlyThePickedMove --max-steps=8 --max-samples=30000
// quint-ci: violates --main=touchHoldAsks --invariant=holdClears --max-steps=8 --max-samples=30000
// quint-ci: violates --main=touchTapLetsGo --invariant=tapsPaint --max-steps=8 --max-samples=30000
// quint-ci: violates --main=touchScrollUndoes --invariant=onlyATapUndoes --max-steps=10 --max-samples=30000

module touch {
  const WAITS: bool
  const REJOINS: bool
  const DISMISS_TIMES: bool
  const OTHERS_FIRST: bool
  const KEEPS_OFF: bool
  const HALF_BACK: bool
  const EMPTY_STEP: bool
  const TIMES_BESIDE: bool
  const HELD_OVER: bool
  const DRAGS_EDIT: bool
  const HOLD_ASKS: bool
  const TAP_LETS_GO: bool
  const SCROLL_UNDOES: bool

  // Places, and components: "grid", "knob0", "knob1", "fader", "away".
  // `on` has them too, as "playlist", "fader", "away", or "" for nobody (the
  // component went while the finger was on it).
  pure val PLACES = Set("grid", "clip", "knob0", "knob1", "fader", "away")

  // clips: how many were painted. clip, at: the one the song starts with, and
  // how many bars it has been moved. vol: the rows' faders, down from 0.
  type Doc = { clips: int, clip: bool, at: int, vol: int -> int }

  // kind: "none", "paint", "move", "band", "volume"; and, begun on the clip,
  // "over", a drawing that stays within it and so draws nothing, and "around",
  // a range that picks it. `back`: the volume to go back to where
  // the fader was up already (VolumeDrag::dbToGoBackTo), else 1.
  type Drag = { kind: str, row: int, back: int }

  // A press on a knob, kept back: how often it has moved, and in which song.
  type Held = { is: bool, place: str, moves: int, song: int }

  // phase: "none"; "pressed", still where it came down; "waiting", moved
  // before the 80 ms were over; "scroll"; "edit"; "held", a long press
  // on empty grid (or, set to ask, on a clip); "spent", one that cleared a clip.
  // on: "empty", "item" (a clip not selected), "selected". alone: the 80 ms
  // are over. before: what was selected as it came down.
  type One = { phase: str, on: str, alone: bool, moves: int, song: int, before: Sel }

  // kind: "none", "clip", "new" (the painted clip numbered `number`).
  type Sel = { kind: str, number: int }

  type State = {
    down: int -> bool,
    on: int -> str,
    held: Held,
    one: One,
    sel: Sel,
    scrollDown: int -> bool,
    swallowing: bool,
    tap: bool,
    drag: Drag,
    noLongPress: bool,
    popup: int,         // the row whose fader is up, or -1
    popupFrom: int,     // its volume as it came up
    timing: str,        // what a long press is timed on, or ""
    timedAt: int,       // where the clip was then
    timedSong: int,
    song: int,          // how many have been opened
    doc: Doc,
    history: List[Doc],
    open: bool,
    drags: str,         // "scroll", "paint" or "band"
    asks: bool
  }

  var s: State
  var lastAction: { name: str, finger: int, place: str }

  // What the invariants compare with: kept beside the state, not in the app.
  //   base     the song and undo's depth as this gesture began, or, with the
  //            fader up, the one that brought it up
  //   still    no finger on the playlist has moved, been put back or held
  //            long since the first came down, and the song is still that one
  //   wrong    names of what went wrong at the last step
  var base: { doc: Doc, depth: int }
  var still: bool
  var wrong: Set[str]

  pure val noDrag: Drag = { kind: "none", row: -1, back: 1 }
  pure val noHeld: Held = { is: false, place: "", moves: 0, song: 0 }
  pure val noSel: Sel = { kind: "none", number: 0 }
  pure val noOne: One = { phase: "none", on: "", alone: false, moves: 0, song: 0, before: noSel }
  pure val emptyDoc: Doc = { clips: 0, clip: true, at: 0, vol: Map(0 -> 0, 1 -> 0) }

  pure def isKnob(place: str): bool = place == "knob0" or place == "knob1"
  pure def rowOf(place: str): int = if (place == "knob1") 1 else 0

  // ---- The undo history (juce::UndoManager) ----

  pure def beginStep(t: State): State = { ...t, open: false }

  pure def write(t: State, now: Doc): State =
    if (now == t.doc) t
    else {
      ...t,
      doc: now,
      history: if (t.open) t.history else t.history.append(t.doc),
      open: true
    }

  // undoCurrentTransactionOnly: nothing, where nothing was done since the
  // last beginNewTransaction.
  pure def undoOpen(t: State): State =
    if (not(t.open)) t
    else {
      ...t,
      doc: t.history[t.history.length() - 1],
      history: t.history.slice(0, t.history.length() - 1),
      open: false
    }

  // juce::UndoManager::undo: the whole of the last step.
  pure def undo(t: State): State =
    if (t.history.length() == 0) t
    else {
      ...t,
      doc: t.history[t.history.length() - 1],
      history: t.history.slice(0, t.history.length() - 1),
      open: false
    }

  // PlaylistComponent::pruneSelection, after whatever changed the song.
  pure def prune(t: State): State =
    if ((t.sel.kind == "new" and t.sel.number > t.doc.clips) or (t.sel.kind == "clip" and not(t.doc.clip))) { ...t, sel: noSel }
    else t

  // ---- The volume's fader and the knob ----

  // Whatever was under a finger that is there no more.
  pure def orphan(t: State, what: str): State =
    { ...t, on: t.on.keys().mapBy(f => if (t.on.get(f) == what) "" else t.on.get(f)) }

  pure def closePopup(t: State): State =
    if (t.popup < 0) t
    else { ...t, popup: -1, popupFrom: -1, open: false }.orphan("fader")

  pure def takeBackVolume(t: State): State =
    if (t.drag.back > 0) undoOpen(t)
    // Back to where the fader came up at: the whole of its step goes.
    else if (not(EMPTY_STEP) and t.drag.back == t.popupFrom) undoOpen(t)
    else write(t, { ...t.doc, vol: t.doc.vol.set(t.drag.row, t.drag.back) })

  pure def endDrag(t: State): State = { ...t, drag: noDrag, noLongPress: false }

  // ---- The playlist's own mouse callbacks, past TwoFingerScroll ----

  pure def playlistDown(t0: State, place: str): State = {
    val goesOn = isKnob(place) and t0.popup == rowOf(place)
    val t1 = if (goesOn) t0 else beginStep(closePopup(t0))
    val t = { ...t1, drag: noDrag, noLongPress: false }
    if (isKnob(place)) {
      val row = rowOf(place)
      {
        ...t,
        drag: { kind: "volume", row: row, back: if (goesOn) t.doc.vol.get(row) else 1 },
        noLongPress: true,
        popup: row,
        popupFrom: if (goesOn) t.popupFrom else t.doc.vol.get(row)
      }
    }
    else t
  }

  // What a finger on the grid turned out to do, as the playlist's press.
  pure def editDown(t0: State, what: str): State = {
    val t = { ...beginStep(t0), drag: { ...noDrag, kind: what } }
    if (what == "move") { ...t, sel: { kind: "clip", number: 0 } }
    else if (Set("band", "around", "over").contains(what)) { ...t, sel: noSel }
    else write({ ...t, sel: { kind: "new", number: t.doc.clips + 1 } }, { ...t.doc, clips: t.doc.clips + 1 })
  }

  pure def playlistMove(t: State): State =
    if (t.drag.kind == "volume")
      write(t, { ...t.doc, vol: t.doc.vol.setBy(t.drag.row, v => v - 1) })
    else if (t.drag.kind == "paint")
      write(t, { ...t.doc, clips: t.doc.clips + 1 })   // paints on
    else if (t.drag.kind == "move")
      write(t, { ...t.doc, at: t.doc.at + 1 })
    else if (t.drag.kind == "around") { ...t, sel: { kind: "clip", number: 0 } }
    else t

  pure def playlistUp(t: State): State =
    if (t.drag.kind == "volume") endDrag(t) else { ...t, drag: noDrag }

  // PlaylistComponent::cancelGesture
  pure def cancelGesture(t: State): State =
    if (t.drag.kind == "volume") closePopup(endDrag(takeBackVolume(t)))
    else { ...undoOpen(t), drag: noDrag, sel: t.one.before }.prune()

  // ---- OneFinger ----

  pure def onePress(t: State, place: str): State = {
    ...t,
    noLongPress: true,
    one: {
      phase: "pressed",
      on: if (place == "grid") "empty" else if (t.sel.kind == "clip") "selected" else "item",
      alone: not(WAITS),
      moves: 0,
      song: t.song,
      before: t.sel
    }
  }

  pure def endOne(t: State): State = { ...t, one: noOne, noLongPress: false }

  pure def dragOf(t: State): str = {
    val one = t.one
    if (one.phase == "held") if (one.on == "empty") "band" else "around"
    else if (one.on == "selected") "move"
    else if (not(DRAGS_EDIT))
      if (one.on == "empty" or t.drags == "scroll") t.drags
      else if (t.drags == "band") "around" else "over"
    else if (one.on == "empty") "paint" else "move"
  }

  // The press and the moves that waited, played at once.
  pure def beginEdit(t: State, what: str, moves: int): State =
    range(0, moves).foldl(editDown({ ...t, one: { ...t.one, phase: "edit", alone: true } }, what), (u, _) => playlistMove(u))

  pure def oneMove(t: State): State = {
    val what = dragOf(t)
    if (t.one.phase == "held") beginEdit(t, what, 1)
    else if (t.one.phase == "waiting") { ...t, one: { ...t.one, moves: t.one.moves + 1 } }
    else if (t.one.phase == "edit") playlistMove(t)
    else if (t.one.phase == "scroll" or t.one.phase == "spent") t
    else if (what == "scroll") { ...t, one: { ...t.one, phase: "scroll" } }
    else if (t.one.alone) beginEdit(t, what, 1)
    else { ...t, one: { ...t.one, phase: "waiting", moves: 1 } }
  }

  pure def oneWaited(t: State): State =
    if (t.one.phase == "waiting") beginEdit(t, dragOf(t), t.one.moves)
    else { ...t, one: { ...t.one, alone: true } }

  // A tap: what is there is selected, and empty grid has a clip put down,
  // whatever is selected.
  pure def oneTap(t: State): State =
    if (t.one.on != "empty") { ...beginStep(t), sel: { kind: "clip", number: 0 } }
    else if (TAP_LETS_GO and t.sel.kind == "clip") { ...beginStep(t), sel: noSel }
    else editDown(t, "paint")

  pure def oneLift(t: State): State = {
    val u = if (t.one.phase == "pressed") oneTap(t)
            else if (t.one.phase == "waiting") beginEdit(t, dragOf(t), t.one.moves)
            else t   // and one held on empty grid has its menu
    endOne({ ...u, drag: noDrag })
  }

  pure def asksAt(t: State): bool = HOLD_ASKS or t.asks

  pure def oneHeld(t: State): State = {
    ...t,
    tap: false,
    one: { ...t.one, phase: if (t.one.on == "empty" or asksAt(t)) "held" else "spent" }
  }

  // ---- TwoFingerScroll and FirstFingerWait ----

  pure def playHeld(t: State, lifts: bool): State =
    if (not(t.held.is)) t
    else {
      val h = t.held
      val pressed = playlistDown({ ...t, held: noHeld }, h.place)
      val moved = range(0, h.moves).foldl(pressed, (u, _) => playlistMove(u))
      if (lifts) playlistUp(moved) else moved
    }

  pure def scrollPress(t0: State, finger: int, place: str): State =
    if (finger == 0) {
      val t = { ...t0, scrollDown: t0.scrollDown.set(0, true) }
      if (REJOINS and t.swallowing and t.scrollDown.get(1)) { ...t, tap: false }
      else if (not(isKnob(place))) onePress({ ...t, swallowing: false, tap: true }, place)
      else if (WAITS) { ...t, swallowing: false, tap: true, held: { is: true, place: place, moves: 0, song: t.song } }
      else playlistDown({ ...t, swallowing: false, tap: true }, place)
    }
    // The first finger is on something else: this is no second one.
    else if (not(OTHERS_FIRST) and not(t0.scrollDown.get(0))) t0
    else {
      val one = t0.one.phase
      val began = if (one != "none") one == "edit" else not(t0.held.is)
      val t = { ...t0, held: noHeld }
      val taken = if (began and not(t.swallowing)) cancelGesture(t) else t
      val called = if (one != "none") endOne(taken) else taken
      { ...called, scrollDown: called.scrollDown.set(1, true), swallowing: true, tap: t.tap and not(t.swallowing) }
    }

  // One that was no second finger as it came down is none as it moves or
  // lifts: the first may have come to the playlist since.
  pure def isStray(t: State, finger: int): bool = finger == 1 and not(t.scrollDown.get(1))

  pure def scrollMove(t0: State, finger: int): State = {
    val t = { ...t0, tap: false }
    if (isStray(t0, finger)) t0
    else if (finger == 0 and t.one.phase != "none") oneMove(t)
    else if (t.held.is) { ...t, held: { ...t.held, moves: t.held.moves + 1 } }
    else if (t.swallowing) t
    else playlistMove(t)
  }

  pure def scrollLift(t0: State, finger: int): State = {
    val t = { ...t0, scrollDown: t0.scrollDown.set(finger, false) }
    if (isStray(t0, finger)) t0
    else if (finger == 0 and t.one.phase != "none") oneLift(t)
    else if (t.held.is) playHeld(t, true)
    else if (t.swallowing) {
      val stays = t.scrollDown.get(0) or t.scrollDown.get(1)
      val u = { ...t, swallowing: stays }
      // PlaylistComponent's onTap: a fader up may be of the level that goes.
      if (not(stays) and (t.tap or SCROLL_UNDOES)) prune(undo(closePopup(u))) else u
    }
    else playlistUp(t)
  }

  // ---- What a finger lands on ----

  pure def componentAt(t: State, place: str): str =
    if (place == "away" or place == "fader") place else "playlist"

  // The popup covers everything but the knobs.
  pure def putsAway(t: State, place: str): bool =
    t.popup >= 0 and (place == "grid" or place == "clip" or place == "away")

  // VolumeFaderPopup::onDismiss
  pure def dismiss(t: State, takesBack: bool): State =
    if (t.drag.kind != "volume") closePopup(t)
    else if (takesBack) closePopup(endDrag(takeBackVolume(t)))
    else if (HALF_BACK) closePopup(t)
    else closePopup(endDrag(t))

  // LongPressAsRightClick::mouseDown, which hears of a press after what it
  // was on did.
  pure def timed(t: State, finger: int, place: str, gone: bool): State =
    if (finger == 1 or (not(TIMES_BESIDE) and t.down.get(1))) { ...t, timing: "" }
    else if (gone) { ...t, timing: if (DISMISS_TIMES) "window" else "" }
    else if (place == "fader") { ...t, timing: "" }
    else if (place == "away") { ...t, timing: "away" }
    else { ...t, timing: if (t.noLongPress) "" else place }

  pure def pressed(t0: State, finger: int, place: str): State = {
    val t = {
      ...t0,
      down: t0.down.set(finger, true),
      timedAt: if (finger == 0) t0.doc.at else t0.timedAt,
      timedSong: if (finger == 0) t0.song else t0.timedSong
    }
    if (putsAway(t, place))
      timed({ ...dismiss(t, finger == 1), on: dismiss(t, finger == 1).on.set(finger, "") }, finger, place, true)
    else {
      val c = componentAt(t, place)
      val u = { ...t, on: t.on.set(finger, c) }
      timed(if (c == "playlist") scrollPress(u, finger, place) else u, finger, place, false)
    }
  }

  // ---- Actions ----

  pure def lift(t0: State, finger: int): State = {
    val c = t0.on.get(finger)
    val t = { ...t0, down: t0.down.set(finger, false), on: t0.on.set(finger, "") }
    val u = if (c == "playlist") scrollLift(t, finger) else t
    // Nobody hears of a lift where the component has gone.
    if (finger == 0 and c != "") { ...u, timing: "" } else u
  }

  pure def move(t: State, finger: int): State = {
    val c = t.on.get(finger)
    val u = if (c == "playlist") scrollMove(t, finger)
            else if (c == "fader") write(t, { ...t.doc, vol: t.doc.vol.setBy(t.popup, v => v - 1) })
            else t
    if (finger == 0 and c != "") { ...u, timing: "" } else u
  }

  // 80 ms are over.
  pure def waitOver(t: State): State = if (t.one.phase != "none") oneWaited(t)
  else {
    val u = playHeld(t, false)
    // The timer's next tick sees that the press is a hold of the knob.
    if (u.noLongPress and u.timing != "away" and u.timing != "window") { ...u, timing: "" } else u
  }

  // Half a second is, with one finger still on the grid: OneFinger's, which
  // clears the clip it is on there and then. Off it,
  // the app's long press: the drag ended, then a right click where it was,
  // which clears the clip under it.
  pure def longPress(t0: State): State =
    if (t0.one.phase == "pressed")
      if (not(asksAt(t0)) and t0.one.on != "empty") prune(write(beginStep(oneHeld(t0)), { ...t0.doc, clip: false })) else oneHeld(t0)
    else {
      val at = t0.timing
      val t = { ...t0, timing: "", tap: false }
      if (at == "away" or at == "window") t
      else {
        val ended = scrollLift({ ...t, held: noHeld, tap: false }, 0)
        // Begun on another song, it is nothing to this one.
        if (not(HELD_OVER) and ended.timedSong != ended.song) ended
        // The right click is a press too, and with the other finger still down
        // it goes on with the scroll.
        else if (REJOINS and ended.swallowing and ended.scrollDown.get(1)) ended
        else if (at == "clip" and ended.doc.clip and ended.doc.at == ended.timedAt)
          prune(write(beginStep(ended), { ...ended.doc, clip: false }))
        else beginStep(ended)
      }
    }

  // PlaylistComponent::cancelDrag and keyPressed
  pure def escape(t: State): State = {
    val u = if (t.drag.kind == "volume")
              { ...takeBackVolume(t), drag: noDrag, noLongPress: if (KEEPS_OFF) t.noLongPress else false }
            // A range lets go of what it had picked.
            else if (t.drag.kind == "around") { ...t, drag: noDrag, sel: noSel }
            else if (t.drag.kind != "none") prune({ ...undoOpen(t), drag: noDrag })
            else t
    closePopup(u)
  }

  // Another song: another history, and what a finger was doing is over.
  pure def openSong(t: State): State = {
    ...orphan(t, "fader"),
    song: t.song + 1,
    doc: emptyDoc,
    history: [],
    open: false,
    tap: false,
    drag: noDrag,
    noLongPress: if (KEEPS_OFF) t.noLongPress else false,
    one: if (HELD_OVER) t.one else noOne,
    sel: noSel,
    popup: -1,
    popupFrom: -1,
    held: if (HELD_OVER) t.held else noHeld
  }

  pure def resting(t: State): bool = not(t.down.get(0)) and not(t.down.get(1))

  // The last finger of a scroll lifts: the one step in it that may undo.
  pure def endsScroll(t: State, name: str, finger: int): bool =
    name == "lift" and t.swallowing and t.on.get(finger) == "playlist" and t.scrollDown.get(finger)
      and not(t.scrollDown.get(1 - finger))

  // The step from `t` to `u`, checked for what only a step can show.
  pure def faults(t: State, u: State, from: { doc: Doc, depth: int }, wasStill: bool, name: str, finger: int): Set[str] =
    Set(
      // Fingers that scrolled, or stayed, or came back undo nothing; two that
      // only touched undo the last step, whatever the first had begun.
      if (endsScroll(t, name, finger) and not(wasStill) and u.history != t.history) "onlyATapUndoes" else "",
      if (endsScroll(t, name, finger) and wasStill
            and (u.doc != undo(t).doc or u.history != undo(t).history)) "tapUndoes" else "",
      // Held still on a clip a finger clears it at once, as one step; on
      // empty grid, or set to ask, it changes nothing.
      if (name == "longPress" and t.one.phase == "pressed"
            and (if (t.one.on == "empty" or t.asks) u.doc != t.doc or u.history != t.history
                 else u.doc != { ...t.doc, clip: false } or u.history != t.history.append(t.doc))) "holdClears" else "",
      // A tap on empty grid puts a clip down, whatever is selected.
      if (name == "lift" and finger == 0 and t.one.phase == "pressed" and t.one.on == "empty"
            and u.doc != { ...t.doc, clips: t.doc.clips + 1 }) "tapsPaint" else "",
      // One that moves the view changes nothing in the song or its undo.
      if (finger == 0 and Set("move", "lift", "wait").contains(name) and (t.one.phase == "scroll" or u.one.phase == "scroll")
            and (u.doc != t.doc or u.history != t.history)) "viewMovesNothing" else "",
      // Nor does one that picks a range.
      if (finger == 0 and Set("move", "lift", "wait").contains(name)
            and (Set("band", "around").contains(t.drag.kind) or Set("band", "around").contains(u.drag.kind))
            and (u.doc != t.doc or u.history != t.history)) "rangeChangesNothing" else "",
      // A second finger takes back what the first one's drag had begun.
      if (name == "press" and finger == 1 and u.scrollDown.get(1) and t.one.phase == "edit"
            and (u.doc != from.doc or u.history.length() != from.depth)) "joinTakesBack" else "",
      // A clip moves only if it was selected before the finger came.
      if (u.doc.at != t.doc.at and Set("move", "lift", "wait").contains(name) and t.one.phase != "none"
            and t.one.on != "selected") "onlyThePickedMove" else "",
      // A finger landing beside another that is on something else, on a
      // playlist at rest, changes nothing in the song.
      if (name == "press" and finger == 1 and t.drag.kind == "none" and not(t.held.is) and t.one.phase == "none"
            and u.doc != t.doc) "editsStay" else "",
      if (name != "song" and u.doc != t.doc and ((t.held.is and t.held.song != t.song) or (t.one.phase != "none" and t.one.song != t.song)
            or (name == "longPress" and t.timedSong != t.song))) "pressStaysInItsSong" else "",
      // Two fingers scrolling: nothing is drawn, whoever moves or lifts. (One
      // put back on the fader, which can be up still, does move that.)
      if (t.on.get(1) == "playlist" and t.scrollDown.get(1) and name != "escape" and name != "song"
            and t.on.get(0) != "fader" and not(endsScroll(t, name, finger))
            and u.doc != t.doc) "scrollBeginsNothing" else "",
      // Nor by a finger of the scroll that stays when the other has gone.
      if (name == "longPress" and t.swallowing and u.doc != t.doc) "scrollBeginsNothing" else "",
      // Nor by the first finger of two, however soon the second.
      if (name == "press" and finger == 1 and not(WAITS) and t.drag.kind != "none" and u.scrollDown.get(1)) "scrollBeginsNothing" else "",
      // A volume drag taken back leaves no step that undoes nothing.
      if (u.history.length() > 0 and not(u.open) and u.doc == u.history[u.history.length() - 1]
            and t.drag.kind == "volume" and u.drag.kind == "none" and t.drag.back == t.popupFrom
            and Set("press", "escape").contains(name)) "noEmptyStep" else ""
    ).exclude(Set(""))

  action become(u: State, name: str, finger: int, place: str): bool = all {
    s' = u,
    lastAction' = { name: name, finger: finger, place: place },
    wrong' = faults(s, u, base, still, name, finger),
    // Only what the playlist's own fingers do: one that is on a toolbar by
    // now, or that was no second finger as it came down, is not of the tap.
    still' = if (Set("longPress", "song").contains(name)) false
             else if (name == "press" and u.on.get(finger) == "playlist" and u.scrollDown.get(finger))
               if (finger == 0) not(s.swallowing and s.scrollDown.get(1)) else still and not(s.swallowing)
             else if (name == "move" and s.on.get(finger) == "playlist" and s.scrollDown.get(finger)) false
             else still,
    base' = if (name == "song" or name == "longPress" or endsScroll(s, name, finger) or (s.popup >= 0 and u.popup < 0 and u.drag.kind == "none"))
              { doc: u.doc, depth: u.history.length() }
            else if ((name == "press" and finger == 0 and s.popup < 0) or (u.popup >= 0 and u.popup != s.popup))
              { doc: s.doc, depth: s.history.length() }
            else base
  }

  action init = initWith("scroll", false)

  action initAny = {
    nondet drags = oneOf(Set("scroll", "paint", "band"))
    nondet asks = oneOf(Set(true, false))
    initWith(drags, asks)
  }

  action initWith(drags: str, asks: bool): bool = all {
    s' = {
      down: Map(0 -> false, 1 -> false),
      on: Map(0 -> "", 1 -> ""),
      held: noHeld,
      one: noOne,
      sel: noSel,
      scrollDown: Map(0 -> false, 1 -> false),
      swallowing: false,
      tap: false,
      drag: noDrag,
      noLongPress: false,
      popup: -1,
      popupFrom: -1,
      timing: "",
      timedAt: 0,
      timedSong: 0,
      song: 0,
      doc: emptyDoc,
      history: [],
      open: false,
      drags: drags,
      asks: asks
    },
    lastAction' = { name: "init", finger: 0, place: "" },
    wrong' = Set(),
    still' = false,
    base' = { doc: emptyDoc, depth: 0 }
  }

  def movesNoVolume(finger: int): bool =
    s.on.get(finger) != "fader" and (finger == 1 or (s.drag.kind != "volume" and not(s.held.is and isKnob(s.held.place))))

  // The system gives a finger the lowest number free, so a second one comes
  // down only while the first is.
  action press(finger: int, place: str): bool = all {
    not(s.down.get(finger)),
    finger == 0 or s.down.get(0),
    place == "fader" implies (s.popup >= 0 and movesNoVolume(1 - finger)),
    isKnob(place) implies s.on.get(1 - finger) != "fader" or finger == 1,
    place == "clip" implies s.doc.clip,
    become(pressed(s, finger, place), "press", finger, place)
  }

  action liftFinger(finger: int): bool = all {
    s.down.get(finger),
    become(lift(s, finger), "lift", finger, "")
  }

  action moveFinger(finger: int): bool = all {
    s.down.get(finger),
    become(move(s, finger), "move", finger, "")
  }

  action wait: bool = all {
    s.held.is or (Set("pressed", "waiting").contains(s.one.phase) and not(s.one.alone)),
    become(waitOver(s), "wait", 0, "")
  }

  // Never before the 80 ms are over.
  action hold: bool = all {
    (s.one.phase == "pressed" and s.one.alone) or (s.timing != "" and not(s.held.is) and s.one.phase == "none"),
    become(longPress(s), "longPress", 0, "")
  }

  action pressEscape: bool = all { s.drag.kind != "none" or s.popup >= 0, become(escape(s), "escape", 0, "") }
  // Twice in a run at most, and with something to interrupt: it starts over.
  action openAnother: bool = all {
    s.song < 2,
    not(resting(s)) or s.popup >= 0,
    become(openSong(s), "song", 0, "")
  }

  // The iPad turned: the popup's window has another size.
  action turn: bool = all { s.popup >= 0, become(dismiss(s, false), "turn", 0, "") }

  action step = {
    nondet finger = oneOf(Set(0, 1))
    nondet place = oneOf(PLACES)
    nondet pick = oneOf(1.to(60))
    any {
      press(finger, place),
      liftFinger(finger),
      moveFinger(finger),
      wait,
      hold,
      all { pick <= 20, pressEscape },
      all { pick > 55, openAnother },
      all { pick <= 15, turn }
    }
  }

  // ---- Invariants ----

  val scrollBeginsNothing = not(wrong.contains("scrollBeginsNothing"))
  val editsStay = not(wrong.contains("editsStay"))
  val noEmptyStep = not(wrong.contains("noEmptyStep"))
  val pressStaysInItsSong = not(wrong.contains("pressStaysInItsSong"))
  val onlyATapUndoes = not(wrong.contains("onlyATapUndoes"))
  val tapUndoes = not(wrong.contains("tapUndoes"))
  val holdClears = not(wrong.contains("holdClears"))
  val tapsPaint = not(wrong.contains("tapsPaint"))
  val viewMovesNothing = not(wrong.contains("viewMovesNothing"))
  val rangeChangesNothing = not(wrong.contains("rangeChangesNothing"))
  val joinTakesBack = not(wrong.contains("joinTakesBack"))
  val onlyThePickedMove = not(wrong.contains("onlyThePickedMove"))

  // The long press is timed on a finger that is down, on what it pressed.
  val onlyAHeldPressIsTimed = s.timing != "" implies (s.down.get(0) and s.on.get(0) != "")

  // Every finger up: nothing is under way, and a hold is a long press again.
  val restIsRest = resting(s) implies and {
    s.drag.kind == "none",
    not(s.held.is),
    s.one.phase == "none",
    not(s.swallowing),
    s.scrollDown == Map(0 -> false, 1 -> false),
    s.timing == "",
    not(s.noLongPress)
  }

  // A gesture, and all that is done with the fader up: one undo, back to how
  // it was. (A long press starts another: what it clears is a step of its
  // own, after the one that it ended.)
  val oneStep = or {
    s.history.length() == base.depth,
    s.history.length() == base.depth + 1 and s.history[base.depth] == base.doc
  }

  // A drag has its fader, once the finger is known to be on the knob.
  val dragHasItsFader = s.drag.kind == "volume" implies s.popup == s.drag.row

  val holds = and {
    scrollBeginsNothing, editsStay, noEmptyStep, pressStaysInItsSong, holdClears, tapsPaint,
    viewMovesNothing, rangeChangesNothing, joinTakesBack, onlyThePickedMove,
    onlyATapUndoes, tapUndoes,
    onlyAHeldPressIsTimed, restIsRest, oneStep, dragHasItsFader
  }

  // ---- Named scenarios ----

  action tap(place: str): bool = press(0, place).then(liftFinger(0))

  action twoTap(place: str): bool = press(0, place).then(press(1, "grid")).then(liftFinger(0)).then(liftFinger(1))

  run tapPaintsTest = init.then(tap("grid")).expect(s.doc.clips == 1 and s.history.length() == 1)

  // Every tap puts one down, with a clip selected too.
  run tapsPaintTest =
    init.then(tap("clip")).then(tap("grid")).expect(s.doc.clips == 1 and s.sel.kind == "new")
      .then(tap("grid")).then(tap("grid")).expect(s.doc.clips == 3 and s.history.length() == 3)

  // Held still on empty grid: nothing, not even to undo.
  run longPressOnEmptyTest =
    init.then(tap("grid")).then(press(0, "grid")).then(wait).expect(s.doc.clips == 1)
      .then(hold).then(liftFinger(0))
      .expect(s.doc.clips == 1 and s.history.length() == 1)

  run longPressThenRangeTest =
    init.then(tap("grid")).then(press(0, "grid")).then(wait).then(hold).then(moveFinger(0))
      .expect(s.drag.kind == "band").then(liftFinger(0))
      .expect(s.doc.clips == 1 and s.history.length() == 1 and s.sel.kind == "none")

  run slowTapPaintsTest =
    init.then(press(0, "grid")).then(wait).then(liftFinger(0))
      .expect(s.doc.clips == 1 and s.history.length() == 1)

  run dragMovesTheViewTest =
    init.then(press(0, "grid")).then(moveFinger(0)).then(moveFinger(0)).then(liftFinger(0))
      .then(press(0, "clip")).then(wait).then(moveFinger(0)).then(moveFinger(0)).then(liftFinger(0))
      .expect(s.doc == emptyDoc and s.history.length() == 0 and s.sel.kind == "none")

  run selectedMovesTest =
    init.then(tap("clip")).then(press(0, "clip")).then(moveFinger(0)).expect(s.doc.at == 0)
      .then(wait).expect(s.doc.at == 1).then(moveFinger(0)).then(liftFinger(0))
      .expect(s.doc.at == 2 and s.history.length() == 1)

  run quickMoveTest =
    init.then(tap("clip")).then(press(0, "clip")).then(moveFinger(0)).then(liftFinger(0))
      .expect(s.doc.at == 1 and s.history.length() == 1)

  // ---- The same, set otherwise ----

  // A drag from empty grid draws along itself, once there is no second finger
  // to wait for; one from the clip does not move it.
  run setToDrawTest =
    initWith("paint", false).then(press(0, "grid")).then(moveFinger(0)).expect(s.doc.clips == 0)
      .then(wait).expect(s.doc.clips == 2).then(moveFinger(0)).then(liftFinger(0))
      .expect(s.doc.clips == 3 and s.history.length() == 1)
      .then(press(0, "clip")).then(wait).then(moveFinger(0)).then(moveFinger(0)).then(liftFinger(0))
      .expect(s.doc.at == 0 and s.doc.clips == 3 and s.history.length() == 1)

  run drawingTakenBackTest =
    initWith("paint", false).then(press(0, "grid")).then(wait).then(moveFinger(0)).expect(s.doc.clips == 2)
      .then(press(1, "grid")).expect(s.doc == emptyDoc and s.history.length() == 0)
      .then(liftFinger(0)).then(liftFinger(1)).expect(s.doc == emptyDoc)

  // What is selected moves all the same, and a tap puts one down.
  run setToRangeTest =
    initWith("band", false).then(press(0, "clip")).then(wait).then(moveFinger(0)).then(liftFinger(0))
      .expect(s.sel.kind == "clip" and s.doc == emptyDoc and s.history.length() == 0)
      .then(press(0, "clip")).then(wait).then(moveFinger(0)).then(liftFinger(0)).expect(s.doc.at == 1)
      .then(tap("grid")).expect(s.doc.clips == 1)

  run setToAskTest =
    initWith("scroll", true).then(press(0, "clip")).then(wait).then(hold).expect(s.doc.clip)
      .then(liftFinger(0)).expect(s.doc == emptyDoc and s.history.length() == 0)
      .then(press(0, "clip")).then(wait).then(hold).then(moveFinger(0)).then(liftFinger(0))
      .expect(s.sel.kind == "clip" and s.doc == emptyDoc and s.history.length() == 0)

  run setToAskThenJoinedTest =
    initWith("scroll", true).then(press(0, "clip")).then(wait).then(hold).then(press(1, "grid"))
      .then(liftFinger(1)).then(liftFinger(0)).expect(s.doc == emptyDoc and s.history.length() == 0)

  // What was held is gone, and the finger does nothing more, dragged on or
  // joined by another; one undo brings it back.
  run heldThenDraggedTest =
    init.then(press(0, "clip")).then(wait).then(hold).expect(not(s.doc.clip))
      .then(moveFinger(0)).then(moveFinger(0)).then(liftFinger(0))
      .expect(not(s.doc.clip) and s.doc.clips == 0 and s.history.length() == 1)
      .then(twoTap("grid")).expect(s.doc == emptyDoc)

  run heldThenJoinedTest =
    init.then(press(0, "clip")).then(wait).then(hold).then(press(1, "grid")).then(moveFinger(1))
      .then(liftFinger(1)).then(liftFinger(0)).expect(not(s.doc.clip) and s.history.length() == 1)

  run moveTakenBackTest =
    init.then(tap("clip")).then(press(0, "clip")).then(wait).then(moveFinger(0)).then(press(1, "grid"))
      .then(liftFinger(1)).then(liftFinger(0))
      .expect(s.doc == emptyDoc and s.history.length() == 0 and s.sel.kind == "clip")

  run escapeMidMoveTest =
    init.then(tap("clip")).then(press(0, "clip")).then(wait).then(moveFinger(0)).then(pressEscape)
      .then(moveFinger(0)).then(liftFinger(0))
      .expect(s.doc == emptyDoc and s.history.length() == 0)

  run earlySecondFingerTest =
    init.then(press(0, "grid")).then(moveFinger(0)).then(press(1, "grid")).then(moveFinger(1))
      .then(liftFinger(0)).then(liftFinger(1))
      .expect(s.doc == emptyDoc and s.history.length() == 0)

  run lateSecondFingerTest =
    init.then(press(0, "grid")).then(wait).then(moveFinger(0)).then(press(1, "grid"))
      .then(liftFinger(1)).then(liftFinger(0))
      .expect(s.doc == emptyDoc and s.history.length() == 0)

  run twoTapUndoesTest =
    init.then(tap("grid")).then(tap("grid")).then(twoTap("grid"))
      .expect(s.doc.clips == 1 and s.history.length() == 1)
      .then(twoTap("clip")).then(twoTap("knob0")).expect(s.doc == emptyDoc and s.popup < 0)

  // What the first finger had begun goes too, and is no step of its own.
  run twoTapMidDragTest =
    init.then(tap("grid")).then(tap("grid")).then(press(0, "clip")).then(wait).then(press(1, "clip"))
      .then(liftFinger(1)).then(liftFinger(0))
      .expect(s.doc.clips == 1 and s.history.length() == 1)

  run twoTapTakesTheFaderTest =
    init.then(tap("grid")).then(tap("knob0")).then(press(0, "knob0")).then(press(1, "knob1"))
      .then(liftFinger(1)).then(liftFinger(0))
      .expect(s.doc == emptyDoc and s.popup < 0)

  run scrollUndoesNothingTest =
    init.then(tap("grid")).then(press(0, "grid")).then(press(1, "grid")).then(moveFinger(1))
      .then(liftFinger(0)).then(liftFinger(1))
      .expect(s.doc.clips == 1)

  run putBackUndoesNothingTest =
    init.then(tap("grid")).then(press(0, "grid")).then(press(1, "grid")).then(liftFinger(1)).then(press(1, "grid"))
      .then(liftFinger(0)).then(liftFinger(1))
      .expect(s.doc.clips == 1)

  run songOpenedMidTapTest =
    init.then(tap("grid")).then(press(0, "grid")).then(press(1, "grid")).then(openAnother)
      .then(liftFinger(0)).then(liftFinger(1))
      .expect(s.doc == emptyDoc and s.song == 1)

  run putBackTest =
    init.then(press(0, "grid")).then(press(1, "grid")).then(liftFinger(0)).then(press(0, "grid"))
      .then(moveFinger(0)).then(liftFinger(0)).then(liftFinger(1))
      .expect(s.doc == emptyDoc)

  run dismissTest =
    init.then(tap("knob0")).then(press(0, "fader")).then(moveFinger(0)).then(liftFinger(0))
      .then(press(0, "grid")).expect(s.popup < 0 and s.timing == "")
      .then(moveFinger(0)).then(liftFinger(0))
      .expect(s.doc.clips == 0 and s.doc.vol.get(0) == -1 and s.history.length() == 1)

  run dismissAndStayTest =
    init.then(tap("knob0")).then(press(0, "clip"))
      .expect(s.popup < 0 and s.timing == "" and s.doc == emptyDoc)

  // A finger resting on the fader, or on a toolbar, and another on the
  // playlist: what was done before stays done.
  run firstFingerElsewhereTest =
    init.then(tap("grid")).then(press(0, "away")).then(press(1, "grid"))
      .then(liftFinger(1)).then(liftFinger(0))
      .expect(s.doc.clips == 1)

  run firstFingerOnFaderTest =
    init.then(tap("knob0")).then(press(0, "fader")).then(moveFinger(0)).then(press(1, "knob0"))
      .then(liftFinger(1)).then(liftFinger(0))
      .expect(s.doc.vol.get(0) == -1)

  run escapeKeepsLongPressTest =
    init.then(press(0, "knob0")).then(wait).then(moveFinger(0)).then(pressEscape)
      .then(liftFinger(0)).expect(s.doc == emptyDoc)
      .then(press(0, "grid")).then(wait).then(hold).expect(s.one.phase == "held").then(liftFinger(0))
      .expect(s.doc.clips == 0)

  run turnedMidDragTest =
    init.then(press(0, "knob0")).then(wait).then(moveFinger(0)).then(turn)
      .then(moveFinger(0)).then(liftFinger(0))
      .expect(s.doc.vol.get(0) == -1 and s.history.length() == 1)

  run takenBackWithFaderUpTest =
    init.then(tap("knob1")).then(press(0, "knob1")).then(wait).then(moveFinger(0)).then(press(1, "grid"))
      .then(liftFinger(1)).then(liftFinger(0))
      .expect(s.doc == emptyDoc and s.history.length() == 0)

  run heldInAScrollTest =
    init.then(press(0, "clip")).then(press(1, "grid")).then(liftFinger(0))
      .then(press(0, "clip")).expect(s.timing == "" and s.doc.clip)

  run longPressTest =
    init.then(press(0, "clip")).then(wait).then(hold).then(liftFinger(0))
      .expect(not(s.doc.clip) and s.history.length() == 1 and s.sel.kind == "none")

  run heldAfterAScrollTest =
    init.then(press(0, "clip")).then(press(1, "grid")).then(liftFinger(0))
      .then(press(0, "clip")).then(liftFinger(1)).expect(s.timing == "" and s.doc.clip)

  run songOpenedMidHoldTest =
    init.then(press(0, "clip")).then(wait).then(openAnother).then(liftFinger(0))
      .expect(s.doc.clip)

  run songOpenedWhileWaitingTest =
    init.then(press(0, "grid")).then(openAnother).then(liftFinger(0))
      .expect(s.doc == emptyDoc)
}

module touchFixed {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

// Before 585c0ec8.
module touchNoWait {
  import touch(
    WAITS = false, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

// Likewise.
module touchNoRejoin {
  import touch(
    WAITS = true, REJOINS = false, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

// Before 6155c8cb.
module touchDismissTimes {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = true, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

module touchOthersFirst {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = true,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

module touchKeepsOff {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = true, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

module touchHalfBack {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = true, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

module touchEmptyStep {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = true, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

module touchTimesBeside {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = true, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

module touchHeldOver {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = true,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

// Before one finger moved the view.
module touchDragsEdit {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = true, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

// A long press on a clip opened its menu (8e34c3e9 to bf372e83).
module touchHoldAsks {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = true, TAP_LETS_GO = false, SCROLL_UNDOES = false
  ).*
}

// And a tap beside what is selected only let go of it.
module touchTapLetsGo {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = true, SCROLL_UNDOES = false
  ).*
}

module touchScrollUndoes {
  import touch(
    WAITS = true, REJOINS = true, DISMISS_TIMES = false, OTHERS_FIRST = false,
    KEEPS_OFF = false, HALF_BACK = false, EMPTY_STEP = false, TIMES_BESIDE = false, HELD_OVER = false,
    DRAGS_EDIT = false, HOLD_ASKS = false, TAP_LETS_GO = false, SCROLL_UNDOES = true
  ).*
}
