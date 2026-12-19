// -*- mode: Bluespec; -*-
//
// Play, stop and everything in between: carve-core's player, steered from
// the UI thread while the audio thread plays the song block by block.
//
//   UI thread    play, stop, seek, loop, an edit reloaded while it plays
//                (Session::load: prepared against the version before it,
//                Controller::replace), another document opened
//                (MainComponent::loadSong: stop, Session::start_over, seek
//                to 0, load), the sound reset (MainComponent::resetSound:
//                Session::start_over, load), keys played live (Session::live), keys whose
//                release never comes, and the UI timer (collect_garbage)
//   queue        rtrb, COMMAND_CAPACITY slots (QCAP here, so it fills), and
//                the Controller's backlog behind it (send, wait, flush)
//   audio thread Player::process: apply_commands, the pending releases of a
//                loop's wrap on the last block's end, the song's events for
//                the block (loop wraps inside it or on its end), and the
//                instruments rendering what they were sent
//
// What sounds is kept per instrument: clip keys, live keys, and the notes a
// singer (UTAU, Modelled Voice) sings. A singer's notes are started by a
// trigger SysEx, not a key: no release ends them, only their own length
// or a halt (Event::Halt, effects::HALT).
//
// Where each piece comes from (carve-core/src/player.rs unless said
// otherwise):
//
//   send, wait, flush   Controller: a command the queue has no room for
//               waits in the backlog, in order; a seek or a loop change
//               right behind one of its own kind replaces it
//   Play, Stop, Seek, SetLoop, Live, Replace   Player::apply_commands
//   release     release_all / push_releases: a NoteOff for every key the
//               track's `active` counts, at an offset in the block, or
//               owed (flush_pending) when the jump fell on the block's end
//   halt        Arrangement::halt, after a stop's or a seek's releases (not
//               a loop's wrap): the singers' sung notes end
//               (utau.rs Utau::halt, vocal_model/kernel.rs halt); a key
//               played live sings on
//   take over   Arrangement::take_over: a track of the new version, prepared
//               against the playing one (Source::TakeOver { from }), takes
//               the instrument at index `from` with what it holds: a held
//               key the new version still has sounding at the position
//               (`alive`) carries on, the rest is released now; what the
//               old track was sent this block goes with the instrument.
//               An instrument not taken over goes with the old version.
//   schedule    Player::process_with_stems: the block's events from the
//               track's notes (as MIDI bytes, as the app sends them: one
//               release ends every note on its key), releases before notes
//               at one position, triggers after; after a start or a jump
//               (`jumped`), the notes already under way struck again
//               (strike_held), after what falls on the block's first sample
//   Session     load = prepare_against(layout) + replace, then
//               layout := the new one; start_over: layout := None, so the
//               next load takes over nothing; live: the track's index in
//               the layout, or nothing sent when it has none
//   CorePlayback  play/stop/setPosition/startOver/playLive
//               (src/sync/CoreRender.cpp) send the commands above
//
// Time is in units (a block is 1 or 2 of them). A note [s, e) is struck at
// unit s and released at unit e. Positions past the song's end (END) play
// nothing more. The player has no latency here, so a stop stops where it is.
//
// Four constants select the old code each of the bugs fixed here lived in:
//
//   DROP_WHEN_FULL    before fdf5d78: a command the full queue refused was
//                     dropped (a stop, a key's release)
//   START_OVER        89137b1: opening a document makes the next load take
//                     over nothing; without it, a track with the same id
//                     took over the old document's instrument, a stuck key
//                     and all
//   HALT              ed8cdf2: a stop or a seek halts the singers
//   COALESCE_REPLACE  before this model: a song waiting in the backlog was
//                     replaced by the next one, which was prepared against
//                     it, not against what the player had; its tracks took
//                     over the wrong instruments, or none
//
// See spec/README.md for how to run it.
//
// quint-ci: test --main=transportFixed --max-samples=100
// quint-ci: test --main=transportDropWhenFull --max-samples=100
// quint-ci: test --main=transportNoStartOver --max-samples=100
// quint-ci: test --main=transportNoHalt --max-samples=100
// quint-ci: test --main=transportCoalesceReplace --max-samples=100
// quint-ci: run --main=transportFixed --invariant=holds --max-steps=30 --max-samples=30000
// quint-ci: violates --main=transportDropWhenFull --invariant=transportAgrees --max-steps=12 --max-samples=4000
// quint-ci: violates --main=transportNoStartOver --invariant=liveHeld --max-steps=12 --max-samples=4000
// quint-ci: violates --main=transportNoHalt --invariant=singersHalted --max-steps=12 --max-samples=4000
// quint-ci: violates --main=transportCoalesceReplace --invariant=takeoverMatches --max-steps=16 --max-samples=4000

module transport {
  const DROP_WHEN_FULL: bool
  const START_OVER: bool
  const HALT: bool
  const COALESCE_REPLACE: bool

  pure val IDS = Set(0, 1)              // track ids, the same in every document
  pure val KEYS = Set(0, 1)
  pure val KEYLIST = [0, 1]               // in the order the player goes through keys
  pure val KINDS = Set("synth", "singer")
  pure val SONG = 4                     // the song's notes lie in 0 .. SONG
  pure val END = SONG + 1               // past the song: nothing more plays
  pure val QCAP = 2                     // COMMAND_CAPACITY
  pure val NOLOOP = (-1, -1)
  pure val LOOPS = Set((0, 2), (1, 4), NOLOOP)

  type Note = { k: int, s: int, e: int }
  pure val NOTES: Set[Note] =
    tuples(KEYS, 0.to(SONG - 1), 1.to(SONG))
      .filter(t => t._2 < t._3)
      .map(t => { k: t._1, s: t._2, e: t._3 })

  // Two notes on one key of a track never overlap: the app's MIDI leaves out
  // the release of a note another on its key overlaps (CoreSong.cpp), and
  // the player pairs what it gets back into notes the same way.
  pure def overlaps(x: Note, y: Note): bool = x != y and x.k == y.k and x.s < y.e and y.s < x.e
  pure def fits(ns: Set[Note], x: Note): bool = ns.forall(y => not(overlaps(x, y)))

  // The song, as the UI has it.
  type Track = { id: int, kind: str, notes: Set[Note] }
  // What a layout keeps of a track to prepare the next version against.
  type Key = { id: int, kind: str }

  // An instrument and what it sounds. `ok` false: none (a track whose
  // instrument is still to be taken over, or found none). A singer's sung
  // note: how long it still sounds, and the stop or seek it was struck
  // after (a ghost, for singersHalted).
  type Voice = { rem: int, epoch: int }
  type Inst = { ok: bool, kind: str, doc: int, id: int, clip: Set[int], live: Set[int], sung: Set[Voice] }

  // What a track is sent in one block (TimedEvent): "on", "off", "halt",
  // "trigger" (a singer's SysEx, `len` units of singing).
  type Ev = { kind: str, k: int, live: bool, len: int, off: int }

  // TrackState. `from`: the playing version's index it takes over from, or
  // -1 for an instrument of its own (Source::Own). `ev`: block_events.
  type TrackSt = {
    id: int, kind: str, notes: Set[Note], from: int, inst: Inst,
    active: int -> int, flush: bool, ev: List[Ev],
    heard: List[Ev],                    // a ghost: what it was sent in the last block
  }
  type Arr = { doc: int, tracks: List[TrackSt] }

  type Cmd = { serial: int, kind: str, arg: int, region: (int, int), arr: Arr, track: int, k: int, on: bool }
  type Sent = { serial: int, kind: str, arg: int }

  pure val NONE: Inst = { ok: false, kind: "", doc: -1, id: -1, clip: Set(), live: Set(), sung: Set() }
  pure val EMPTY: Arr = { doc: -1, tracks: [] }
  pure val ZERO: int -> int = KEYS.mapBy(k => 0)

  // The UI
  var song: List[Track]
  var doc: int
  var dirty: bool                       // edited since the last load
  var uiPlaying: bool
  var uiLoop: (int, int)
  var down: Set[(int, int, int)]        // keys held: (document, track id, key)
  var lost: Set[(int, int, int)]        // keys whose release never came

  // Session
  var layout: List[Key]
  var hasLayout: bool

  // Controller
  var queue: List[Cmd]
  var backlog: List[Cmd]
  var serial: int
  var sent: List[Sent]                  // a ghost: every command sent, in order

  // Player
  var arr: Arr
  var playing: bool
  var pos: int
  var region: (int, int)                // the loop, or NOLOOP
  var jumped: bool
  var jumps: int                        // a ghost: stops and seeks applied
  var applied: List[int]                // a ghost: the commands applied, in order
  var missing: int                      // Status::missing

  var lastAction: str

  //--------------------------------------------------------------------------
  // Helpers

  pure def mapList(l: List[a], f: a => b): List[b] = l.foldl([], (acc, x) => acc.append(f(x)))

  pure def indexWhere(l: List[a], pred: a => bool): int =
    range(0, l.length()).foldl(-1, (acc, j) => if (acc < 0 and pred(l[j])) j else acc)

  pure def ev(kind: str, k: int, live: bool, len: int, off: int): Ev =
    { kind: kind, k: k, live: live, len: len, off: off }

  pure def pushEv(t: TrackSt, e: Ev): TrackSt = t.with("ev", t.ev.append(e))

  pure def fresh(kind: str, d: int, id: int): Inst =
    { ok: true, kind: kind, doc: d, id: id, clip: Set(), live: Set(), sung: Set() }

  pure def keysOf(s: List[Track]): List[Key] = mapList(s, t => { id: t.id, kind: t.kind })

  pure def cmd(kind: str): Cmd =
    { serial: 0, kind: kind, arg: 0, region: NOLOOP, arr: EMPTY, track: 0, k: 0, on: false }

  //--------------------------------------------------------------------------
  // Session::load: Arrangement::prepare_against the layout (none after a
  // start over). A track the layout has, of the same kind, takes over;
  // anything else makes its instrument now.

  pure def prepare(s: List[Track], d: int, against: List[Key], has: bool): Arr =
    { doc: d, tracks: mapList(s, t => {
        val from = if (has) indexWhere(against, x => x.id == t.id) else -1
        val take = from >= 0 and against[from].kind == t.kind
        {
          id: t.id, kind: t.kind, notes: t.notes,
          from: if (take) from else -1,
          inst: if (take) NONE else fresh(t.kind, d, t.id),
          active: ZERO, flush: false, ev: [], heard: [],
        }
      }) }

  //--------------------------------------------------------------------------
  // The Controller

  pure def flushed(q: List[Cmd], b: List[Cmd]): (List[Cmd], List[Cmd]) =
    val n = if (QCAP - q.length() < b.length()) QCAP - q.length() else b.length()
    (q.concat(b.slice(0, n)), b.slice(n, b.length()))

  // Controller::wait.
  pure def waitIn(b: List[Cmd], c: Cmd): List[Cmd] =
    val n = b.length()
    val r = indexWhere(b, w => w.kind == "replace")
    if (n > 0 and ((c.kind == "seek" and b[n - 1].kind == "seek") or (c.kind == "loop" and b[n - 1].kind == "loop")))
      b.slice(0, n - 1).append(c)
    else if (COALESCE_REPLACE and c.kind == "replace" and r >= 0)
      b.replaceAt(r, c)
    else b.append(c)

  // Controller::send (collect_garbage's flush first).
  pure def sendOne(qb: (List[Cmd], List[Cmd]), c: Cmd): (List[Cmd], List[Cmd]) =
    val f = flushed(qb._1, qb._2)
    if (DROP_WHEN_FULL)
      if (f._1.length() < QCAP) (f._1.append(c), f._2) else f
    else if (f._2.length() == 0 and f._1.length() < QCAP) (f._1.append(c), f._2)
    else (f._1, waitIn(f._2, c))

  action unchangedPlayer = all {
    arr' = arr, playing' = playing, pos' = pos, region' = region, jumped' = jumped,
    jumps' = jumps, applied' = applied, missing' = missing,
  }

  action unchangedUi = all {
    song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = uiLoop,
    down' = down, lost' = lost,
  }

  // The commands, numbered and sent one after another.
  action send(cs: List[Cmd]): bool = {
    val numbered = range(0, cs.length()).foldl([], (l, i) => l.append(cs[i].with("serial", serial + i)))
    val qb = numbered.foldl((queue, backlog), (acc, c) => sendOne(acc, c))
    all {
      queue' = qb._1,
      backlog' = qb._2,
      serial' = serial + cs.length(),
      sent' = sent.concat(mapList(numbered, c => { serial: c.serial, kind: c.kind, arg: c.arg })),
    }
  }

  action unchangedController = all { queue' = queue, backlog' = backlog, serial' = serial, sent' = sent }

  //--------------------------------------------------------------------------
  // The audio thread

  pure def releases(t: TrackSt, off: int): TrackSt =
    KEYLIST.foldl(t, (acc, k) =>
      if (acc.active.get(k) > 0) acc.with("active", acc.active.set(k, 0)).pushEv(ev("off", k, false, 0, off))
      else acc)

  // release_all: at `off`, or owed to the next block when that is its end.
  pure def releaseAll(a: Arr, off: int, n: int): Arr =
    a.with("tracks", mapList(a.tracks, t => if (off >= n) t.with("flush", true) else releases(t, off)))

  def halted(a: Arr): Arr =
    if (HALT) a.with("tracks", mapList(a.tracks, t => t.pushEv(ev("halt", 0, false, 0, 0)))) else a

  // How many of the track's notes on key k sound at `p`, struck before it
  // (a take-over's `alive`). A singer's triggers are not notes.
  pure def aliveAt(t: TrackSt, k: int, p: int): int =
    if (t.kind == "singer") 0 else t.notes.filter(x => x.k == k and x.s < p and x.e >= p).size()

  type TakeOver = { nw: List[TrackSt], od: List[TrackSt], missing: int }

  // Arrangement::take_over, then what the old tracks were sent this block.
  pure def takeOver(nw: Arr, old: Arr, p: int): (Arr, int) =
    val r = range(0, nw.tracks.length()).foldl({ nw: nw.tracks, od: old.tracks, missing: 0 }, (acc, i) => {
      val t = acc.nw[i]
      if (t.from < 0) acc
      else if (t.from >= acc.od.length() or not(acc.od[t.from].inst.ok)) acc.with("missing", acc.missing + 1)
      else {
        val o = acc.od[t.from]
        val t2 = KEYLIST.foldl(t.with("inst", o.inst), (tt, k) =>
          if (o.active.get(k) == 0) tt
          else if (o.flush or aliveAt(t, k, p) == 0) tt.pushEv(ev("off", k, false, 0, 0))
          else tt.with("active", tt.active.set(k, if (o.active.get(k) < aliveAt(t, k, p)) o.active.get(k) else aliveAt(t, k, p))))
        acc.with("nw", acc.nw.replaceAt(i, t2))
           .with("od", acc.od.replaceAt(t.from, o.with("inst", NONE).with("active", ZERO).with("flush", false)))
      }
    })
    val carried = mapList(r.nw, t =>
      if (t.from >= 0 and t.from < old.tracks.length()) t.with("ev", t.ev.concat(old.tracks[t.from].ev)) else t)
    (nw.with("tracks", carried), r.missing)

  type P = {
    arr: Arr, playing: bool, pos: int, region: (int, int), jumped: bool,
    jumps: int, applied: List[int], missing: int,
  }

  def applyCmd(p: P, c: Cmd, n: int): P =
    val q = p.with("applied", p.applied.append(c.serial))
    if (c.kind == "play")
      q.with("jumped", q.jumped or not(q.playing)).with("playing", true)
    else if (c.kind == "stop")
      q.with("playing", false).with("arr", halted(releaseAll(q.arr, 0, n))).with("jumps", q.jumps + 1)
    else if (c.kind == "seek")
      q.with("pos", c.arg).with("jumped", true).with("arr", halted(releaseAll(q.arr, 0, n))).with("jumps", q.jumps + 1)
    else if (c.kind == "loop")
      q.with("region", c.region)
    else if (c.kind == "live")
      if (c.track < q.arr.tracks.length())
        q.with("arr", q.arr.with("tracks", q.arr.tracks.replaceAt(c.track,
          q.arr.tracks[c.track].pushEv(ev(if (c.on) "on" else "off", c.k, true, 0, 0)))))
      else q
    else // replace
      val cleared = c.arr.with("tracks", mapList(c.arr.tracks, t => t.with("ev", [])))
      val r = takeOver(cleared, q.arr, q.pos)
      q.with("arr", r._1).with("missing", q.missing + r._2)

  // The song's events at position `at`, `off` into the block.
  pure def eventsAt(t: TrackSt, at: int, off: int): TrackSt =
    if (t.kind == "singer")
      t.notes.filter(x => x.s == at).fold(t, (acc, x) => acc.pushEv(ev("trigger", x.k, false, x.e - x.s, off)))
    else
      val t1 = t.notes.filter(x => x.e == at).map(x => x.k).fold(t, (acc, k) =>
        // As bytes: one release ends every note on its key.
        if (acc.active.get(k) > 0) acc.with("active", acc.active.set(k, 0)).pushEv(ev("off", k, false, 0, off))
        else acc)
      t.notes.filter(x => x.s == at).fold(t1, (acc, x) =>
        acc.with("active", acc.active.setBy(x.k, c => c + 1)).pushEv(ev("on", x.k, false, 0, off)))

  // strike_held.
  pure def strikeHeld(t: TrackSt, at: int, off: int): TrackSt =
    if (t.kind == "singer") t
    else t.notes.filter(x => x.s < at and x.e > at).fold(t, (acc, x) =>
      acc.with("active", acc.active.setBy(x.k, c => c + 1)).pushEv(ev("on", x.k, false, 0, off)))

  type Sch = { tracks: List[TrackSt], pos: int, strike: bool }

  // One unit of a playing block, `off` into it.
  pure def unit(st: Sch, off: int, n: int, loop: (int, int)): Sch =
    val p = st.pos
    if (p >= END) st.with("strike", false)
    else
      val ts1 = mapList(st.tracks, t => eventsAt(t, p, off))
      val ts2 = if (st.strike) mapList(ts1, t => strikeHeld(t, p, off)) else ts1
      if (loop != NOLOOP and p < loop._2 and p + 1 == loop._2)
        // The loop's wrap: its releases at the next unit, or owed to the
        // next block when this one ends here; no halt.
        val ts3 = mapList(ts2, t => if (off + 1 >= n) t.with("flush", true) else releases(t, off + 1))
        { tracks: ts3, pos: loop._1, strike: false }
      else
        { tracks: ts2, pos: p + 1, strike: false }

  // What an instrument does with the block's events.
  pure def renderInst(i: Inst, evs: List[Ev], n: int, epoch: int): Inst =
    if (not(i.ok)) i
    else
      val aged = i.with("sung", i.sung.map(v => v.with("rem", v.rem - n)).filter(v => v.rem > 0))
      evs.foldl(aged, (acc, e) =>
        if (e.kind == "on")
          // A singer hears every key as one played live.
          if (acc.kind == "synth" and not(e.live)) acc.with("clip", acc.clip.union(Set(e.k)))
          else acc.with("live", acc.live.union(Set(e.k)))
        else if (e.kind == "off")
          acc.with("clip", acc.clip.exclude(Set(e.k))).with("live", acc.live.exclude(Set(e.k)))
        else if (e.kind == "halt")
          if (acc.kind == "singer") acc.with("sung", Set()) else acc
        else if (acc.kind == "singer" and e.len - (n - e.off) > 0)
          acc.with("sung", acc.sung.union(Set({ rem: e.len - (n - e.off), epoch: epoch })))
        else acc)

  // Player::process for a block of n units.
  action render(n: int): bool = {
    val p0: P = {
      arr: arr, playing: playing, pos: pos, region: region, jumped: jumped,
      jumps: jumps, applied: applied, missing: missing,
    }
    val p1 = queue.foldl(p0, (p, c) => applyCmd(p, c, n))
    val owed = mapList(p1.arr.tracks, t => if (t.flush) releases(t.with("flush", false), 0) else t)
    val sch0: Sch = { tracks: owed, pos: p1.pos, strike: p1.jumped }
    val sch = if (p1.playing) range(0, n).foldl(sch0, (s, off) => unit(s, off, n, p1.region)) else sch0
    val done = mapList(sch.tracks, t => t.with("inst", renderInst(t.inst, t.ev, n, p1.jumps)).with("heard", t.ev).with("ev", []))
    all {
      arr' = p1.arr.with("tracks", done),
      playing' = p1.playing,
      pos' = sch.pos,
      region' = p1.region,
      jumped' = if (p1.playing) false else p1.jumped,
      jumps' = p1.jumps,
      applied' = p1.applied,
      missing' = p1.missing,
      queue' = [],
      backlog' = backlog, serial' = serial, sent' = sent,
      unchangedUi,
      layout' = layout, hasLayout' = hasLayout,
      lastAction' = if (n == 1) "render1" else "render2",
    }
  }

  //--------------------------------------------------------------------------
  // The UI thread

  def songOf(k0: str, k1: str, a: Note, b: Note, c: Note, swap: bool): List[Track] =
    val t0 = { id: 0, kind: k0, notes: if (overlaps(a, b)) Set(a) else Set(a, b) }
    val t1 = { id: 1, kind: k1, notes: Set(c) }
    if (swap) [t1, t0] else [t0, t1]

  action init = {
    nondet k0 = KINDS.oneOf()
    nondet k1 = KINDS.oneOf()
    nondet a = NOTES.oneOf()
    nondet b = NOTES.oneOf()
    nondet c = NOTES.oneOf()
    val s = songOf(k0, k1, a, b, c, false)
    all {
      song' = s, doc' = 0, dirty' = false, uiPlaying' = false, uiLoop' = NOLOOP,
      down' = Set(), lost' = Set(),
      layout' = keysOf(s), hasLayout' = true,
      queue' = [], backlog' = [], serial' = 0, sent' = [],
      arr' = prepare(s, 0, [], false),
      playing' = false, pos' = 0, region' = NOLOOP, jumped' = false,
      jumps' = 0, applied' = [], missing' = 0,
      lastAction' = "init",
    }
  }

  action ui(cs: List[Cmd], name: str): bool = all {
    send(cs), unchangedPlayer, layout' = layout, hasLayout' = hasLayout, lastAction' = name,
  }

  action play = all {
    ui([cmd("play")], "play"),
    song' = song, doc' = doc, dirty' = dirty, uiPlaying' = true, uiLoop' = uiLoop, down' = down, lost' = lost,
  }

  action stop = all {
    ui([cmd("stop")], "stop"),
    song' = song, doc' = doc, dirty' = dirty, uiPlaying' = false, uiLoop' = uiLoop, down' = down, lost' = lost,
  }

  action seek = nondet at = 0.to(SONG - 1).oneOf() all {
    ui([cmd("seek").with("arg", at)], "seek"),
    unchangedUi,
  }

  // CorePlayback::setLoop sends only a change.
  action setLoop = nondet l = LOOPS.oneOf() all {
    l != uiLoop,
    ui([cmd("loop").with("region", l)], "loop"),
    song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = l, down' = down, lost' = lost,
  }

  action edited(s: List[Track], name: str): bool = all {
    song' = s, dirty' = true,
    doc' = doc, uiPlaying' = uiPlaying, uiLoop' = uiLoop, down' = down, lost' = lost,
    unchangedController, unchangedPlayer, layout' = layout, hasLayout' = hasLayout,
    lastAction' = name,
  }

  action edit = {
    nondet i = 0.to(1).oneOf()
    nondet x = NOTES.oneOf()
    nondet id = IDS.oneOf()
    nondet kind = KINDS.oneOf()
    any {
      all { i < song.length(), not(song[i].notes.contains(x)), fits(song[i].notes, x),
            edited(song.replaceAt(i, song[i].with("notes", song[i].notes.union(Set(x)))), "addNote") },
      all { i < song.length(), song[i].notes.contains(x),
            edited(song.replaceAt(i, song[i].with("notes", song[i].notes.exclude(Set(x)))), "removeNote") },
      all { i < song.length(), kind != song[i].kind,
            edited(song.replaceAt(i, song[i].with("kind", kind)), "changeKind") },
      all { i < song.length(), song.length() > 1,
            edited(song.slice(0, i).concat(song.slice(i + 1, song.length())), "removeTrack") },
      all { indexWhere(song, t => t.id == id) < 0,
            edited(song.append({ id: id, kind: kind, notes: Set(x) }), "addTrack") },
      all { song.length() == 2, edited([song[1], song[0]], "swapTracks") },
    }
  }

  // MainComponent::reloadCorePlayback -> Session::load.
  action load = all {
    dirty,
    send([cmd("replace").with("arr", prepare(song, doc, layout, hasLayout))]),
    layout' = keysOf(song), hasLayout' = true,
    song' = song, doc' = doc, dirty' = false, uiPlaying' = uiPlaying, uiLoop' = uiLoop, down' = down, lost' = lost,
    unchangedPlayer,
    lastAction' = "load",
  }

  // MainComponent::loadSong: the transport stopped, playback started over,
  // the position put back to 0; the song itself is loaded on the next turn
  // of the message loop (`load`).
  action openDocument = {
    nondet k0 = KINDS.oneOf()
    nondet k1 = KINDS.oneOf()
    nondet a = NOTES.oneOf()
    nondet b = NOTES.oneOf()
    nondet c = NOTES.oneOf()
    nondet swap = Set(false, true).oneOf()
    all {
      send([cmd("stop"), cmd("seek").with("arg", 0)]),
      unchangedPlayer,
      layout' = if (START_OVER) [] else layout,
      hasLayout' = if (START_OVER) false else hasLayout,
      song' = songOf(k0, k1, a, b, c, swap), doc' = doc + 1, dirty' = true,
      uiPlaying' = false, uiLoop' = uiLoop, down' = down, lost' = lost,
      lastAction' = "openDocument",
    }
  }

  // MainComponent::resetSound: every key let go of as far as the UI is
  // concerned, then the song loaded again taking over nothing. Whatever was
  // stuck is made good by this, so nothing is lost any more (liveHeld).
  action resetSound = all {
    send([cmd("replace").with("arr", prepare(song, doc, [], false))]),
    layout' = keysOf(song), hasLayout' = true,
    song' = song, doc' = doc, dirty' = false, uiPlaying' = uiPlaying, uiLoop' = uiLoop, down' = Set(), lost' = Set(),
    unchangedPlayer,
    lastAction' = "resetSound",
  }

  // Session::live: the track's index in the layout, if it has the track.
  def liveTo(id: int, k: int, on: bool): List[Cmd] = {
    val i = if (hasLayout) indexWhere(layout, x => x.id == id) else -1
    if (i >= 0) [cmd("live").with("track", i).with("k", k).with("on", on)] else []
  }

  def sendsLive(id: int): bool = hasLayout and indexWhere(layout, x => x.id == id) >= 0

  action keyDown = {
    nondet id = IDS.oneOf()
    nondet k = KEYS.oneOf()
    all {
      not(down.contains((doc, id, k))),
      ui(liveTo(id, k, true), "keyDown"),
      down' = down.union(Set((doc, id, k))),
      song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = uiLoop, lost' = lost,
    }
  }

  // A release the Session has nowhere to send (no layout, or no such track
  // in it) is as good as lost: what it was for goes with the old version
  // when the next load lands.
  action keyUp = {
    nondet held = down.oneOf()
    all {
      down.size() > 0,
      ui(liveTo(held._2, held._3, false), "keyUp"),
      down' = down.exclude(Set(held)),
      lost' = if (sendsLive(held._2)) lost else lost.union(Set(held)),
      song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = uiLoop,
    }
  }

  // A key whose release never arrives (a MIDI input's queue overflowing,
  // a device gone mid-note).
  action loseKey = {
    nondet held = down.oneOf()
    all {
      down.size() > 0,
      down' = down.exclude(Set(held)),
      lost' = lost.union(Set(held)),
      song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = uiLoop,
      unchangedController, unchangedPlayer, layout' = layout, hasLayout' = hasLayout,
      lastAction' = "loseKey",
    }
  }

  // The UI timer: collect_garbage, which sends on what the backlog holds.
  action collect = {
    val f = flushed(queue, backlog)
    all {
      backlog.length() > 0,
      queue' = f._1, backlog' = f._2, serial' = serial, sent' = sent,
      unchangedUi, unchangedPlayer, layout' = layout, hasLayout' = hasLayout,
      lastAction' = "collect",
    }
  }

  // Weighted towards playing and editing while it plays, where the
  // take-overs are; a document opened stops it all.
  action step = any {
    play, play, stop, seek, setLoop, edit, edit, load, load, openDocument, resetSound,
    keyDown, keyUp, loseKey, collect,
    render(1), render(2), render(1), render(2), render(1), render(2),
  }

  //--------------------------------------------------------------------------
  // Properties. The ones about sound are looked at after a block, the ones
  // about the UI's view once every command sent has been applied.

  val rendered: bool = lastAction == "render1" or lastAction == "render2"
  val settled: bool = rendered and queue == [] and backlog == []

  // The keys a track's song still sounds at `p`, struck before it.
  pure def under(t: TrackSt, p: int): Set[int] =
    t.notes.filter(x => x.s < p and p <= x.e).map(x => x.k)

  // Stopped, nothing of the song sounds: no clip key, no sung note. Keys
  // played live are the player's to hold through a stop.
  val stopSilences: bool =
    (rendered and not(playing)) implies arr.tracks.foldl(true, (ok, t) => ok and t.inst.clip == Set() and t.inst.sung == Set())

  // A singer's sung note was struck after the last stop or seek.
  val singersHalted: bool =
    rendered implies arr.tracks.foldl(true, (ok, t) => ok and t.inst.sung.forall(v => v.epoch == jumps))

  // Every clip key an instrument sounds, its track counts as active: a
  // release (its note's end, a stop, a seek, a wrap, a take-over) will end it.
  val releasable: bool =
    rendered implies arr.tracks.foldl(true, (ok, t) => ok and t.inst.clip.forall(k => t.active.get(k) > 0))

  // Playing, an instrument sounds only clip keys its song has under the
  // playhead (or owes the release of, on a wrap at the block's end).
  val noStrayNote: bool =
    (rendered and playing) implies arr.tracks.foldl(true, (ok, t) => ok and (t.flush or t.inst.clip.subseteq(under(t, pos))))

  // Once the commands are through, a key sounds live only while it is held
  // in the document the song playing belongs to, or was let go of in a way
  // that never reached the player.
  val liveHeld: bool =
    settled implies arr.tracks.foldl(true, (ok, t) => ok and t.inst.live.forall(k =>
      down.union(lost).contains((arr.doc, t.id, k))))

  // Every track plays its own instrument: one made for it, in this
  // document, of its kind.
  val takeoverMatches: bool =
    rendered implies (missing == 0 and arr.tracks.foldl(true, (ok, t) =>
      ok and t.inst.ok and t.inst.id == t.id and t.inst.kind == t.kind))

  val oneDocument: bool =
    rendered implies arr.tracks.foldl(true, (ok, t) => ok and t.inst.doc == arr.doc)

  // Once the commands are through, the player plays (and loops) as the UI
  // says.
  val transportAgrees: bool =
    settled implies (playing == uiPlaying and region == uiLoop)

  // No command is lost and none overtakes another: what was applied, then
  // what waits, is what was sent, less only seeks and loop changes a later
  // one of their own kind made pointless.
  val orderKept: bool = {
    val delivered = applied.concat(mapList(queue, c => c.serial)).concat(mapList(backlog, c => c.serial))
    val r = range(0, sent.length()).foldl({ j: 0, ok: true }, (acc, i) =>
      if (acc.j < delivered.length() and delivered[acc.j] == sent[i].serial) acc.with("j", acc.j + 1)
      else acc.with("ok", acc.ok and (sent[i].kind == "seek" or sent[i].kind == "loop")
                                 and (i + 1).to(sent.length() - 1).exists(l => sent[l].kind == sent[i].kind)))
    r.ok and r.j == delivered.length()
  }

  val holds: bool = and {
    stopSilences, singersHalted, releasable, noStrayNote, liveHeld,
    takeoverMatches, oneDocument, transportAgrees, orderKept,
  }

  //--------------------------------------------------------------------------
  // Named scenarios, one per bug.

  pure val SYNTH_NOTE = { k: 0, s: 0, e: 4 }
  pure val SUNG_NOTE = { k: 1, s: 0, e: 4 }

  // Track 0 a synth with one long note, track 1 a singer with one, loaded.
  action scenarioInit = {
    val s = [{ id: 0, kind: "synth", notes: Set(SYNTH_NOTE) }, { id: 1, kind: "singer", notes: Set(SUNG_NOTE) }]
    all {
      song' = s, doc' = 0, dirty' = false, uiPlaying' = false, uiLoop' = NOLOOP,
      down' = Set(), lost' = Set(),
      layout' = keysOf(s), hasLayout' = true,
      queue' = [], backlog' = [], serial' = 0, sent' = [],
      arr' = prepare(s, 0, [], false),
      playing' = false, pos' = 0, region' = NOLOOP, jumped' = false,
      jumps' = 0, applied' = [], missing' = 0,
      lastAction' = "init",
    }
  }

  action seekTo(at: int): bool = all { ui([cmd("seek").with("arg", at)], "seek"), unchangedUi }

  action keyDownOn(id: int, k: int): bool = all {
    ui(liveTo(id, k, true), "keyDown"),
    down' = down.union(Set((doc, id, k))),
    song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = uiLoop, lost' = lost,
  }

  action keyUpOn(id: int, k: int): bool = all {
    ui(liveTo(id, k, false), "keyUp"),
    down' = down.exclude(Set((doc, id, k))),
    lost' = if (sendsLive(id)) lost else lost.union(Set((doc, id, k))),
    song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = uiLoop,
  }

  action loseKeyOn(d: int, id: int, k: int): bool = all {
    down' = down.exclude(Set((d, id, k))),
    lost' = lost.union(Set((d, id, k))),
    song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = uiLoop,
    unchangedController, unchangedPlayer, layout' = layout, hasLayout' = hasLayout,
    lastAction' = "loseKey",
  }

  // The same document opened again.
  action reopen = all {
    send([cmd("stop"), cmd("seek").with("arg", 0)]),
    unchangedPlayer,
    layout' = if (START_OVER) [] else layout,
    hasLayout' = if (START_OVER) false else hasLayout,
    song' = song, doc' = doc + 1, dirty' = true,
    uiPlaying' = false, uiLoop' = uiLoop, down' = down, lost' = lost,
    lastAction' = "openDocument",
  }

  action changeKindOf(i: int, kind: str): bool = edited(song.replaceAt(i, song[i].with("kind", kind)), "changeKind")
  action addNoteTo(i: int, x: Note): bool = edited(song.replaceAt(i, song[i].with("notes", song[i].notes.union(Set(x)))), "addNote")

  // The device stalls while the playhead is dragged and a key is released.
  run droppedReleaseScenario =
    scenarioInit
      .then(keyDownOn(0, 1)).then(render(1))
      .then(seekTo(1)).then(seekTo(2)).then(keyUpOn(0, 1))
      .then(render(1))

  // The device stalls while the playhead is dragged and stop is pressed.
  run droppedStopScenario =
    scenarioInit
      .then(play).then(render(1))
      .then(seekTo(1)).then(seekTo(2)).then(stop)
      .then(render(1))

  // A key whose release never came; the same document opened again.
  run reopenedScenario =
    scenarioInit
      .then(keyDownOn(0, 1)).then(render(1))
      .then(loseKeyOn(0, 0, 1))
      .then(reopen).then(load).then(render(1)).then(collect).then(render(1))

  // Everything sounds -- the song's note, a singer, a key whose release
  // never came -- and the sound is reset while it plays.
  run resetSoundScenario =
    scenarioInit
      .then(play).then(keyDownOn(0, 1)).then(render(1))
      .then(loseKeyOn(0, 0, 1))
      .expect(arr.tracks[0].inst.live == Set(1) and arr.tracks[1].inst.sung.size() == 1)
      .then(resetSound).then(render(1))

  // The singer sings; stop.
  run stopSingerScenario =
    scenarioInit
      .then(play).then(render(1))
      .expect(arr.tracks[1].inst.sung.size() == 1)
      .then(stop).then(render(1))

  action removeNoteFrom(i: int, x: Note): bool = edited(song.replaceAt(i, song[i].with("notes", song[i].notes.exclude(Set(x)))), "removeNote")
  action setLoopTo(l: (int, int)): bool = all {
    ui([cmd("loop").with("region", l)], "loop"),
    song' = song, doc' = doc, dirty' = dirty, uiPlaying' = uiPlaying, uiLoop' = l, down' = down, lost' = lost,
  }

  // Edits while a note sounds: one that keeps it (it plays on), one that
  // removes it (released as the new version takes over).
  run editWhileSoundingScenario =
    scenarioInit
      .then(play).then(render(1))
      .then(addNoteTo(1, { k: 0, s: 2, e: 3 })).then(load).then(render(1))
      .expect(arr.tracks[0].active.get(0) == 1 and arr.tracks[0].heard == [])
      .then(removeNoteFrom(0, SYNTH_NOTE)).then(load).then(render(1))

  // A loop's wrap on a block's end owes its releases; a new version lands
  // before they are paid, at a position where the note it held is alive.
  run wrapThenLoadScenario =
    scenarioInit
      .then(setLoopTo((1, 4))).then(play).then(render(2)).then(render(2))
      .expect(arr.tracks[0].flush and pos == 1)
      .then(addNoteTo(1, { k: 0, s: 2, e: 3 })).then(load).then(render(1))

  // While the device stalls: two edits, the second prepared against the
  // first (track 0 made a singer, then given a note).
  run twoEditsScenario =
    scenarioInit
      .then(seekTo(1)).then(seekTo(2)).then(play)
      .then(changeKindOf(0, "singer")).then(load)
      .then(addNoteTo(0, { k: 1, s: 1, e: 2 })).then(load)
      .then(collect).then(render(1)).then(collect).then(render(1))
}

module transportFixed {
  import transport(DROP_WHEN_FULL = false, START_OVER = true, HALT = true, COALESCE_REPLACE = false).*

  run droppedReleaseTest = droppedReleaseScenario.then(collect).then(render(1)).expect(arr.tracks[0].inst.live == Set() and holds)
  run droppedStopTest = droppedStopScenario.then(collect).then(render(1)).expect(not(playing) and holds)
  run reopenedTest = reopenedScenario.expect(arr.tracks[0].inst.live == Set() and holds)
  run resetSoundTest = resetSoundScenario.expect(
    playing and pos == 2 and arr.tracks.foldl(true, (ok, t) =>
      ok and t.inst.clip == Set() and t.inst.live == Set() and t.inst.sung == Set()) and holds)
  run stopSingerTest = stopSingerScenario.expect(arr.tracks[1].inst.sung == Set() and holds)
  run twoEditsTest = twoEditsScenario.expect(arr.tracks[0].inst.kind == "singer" and holds)
  run editWhileSoundingTest = editWhileSoundingScenario.expect(
    arr.tracks[0].active.get(0) == 0 and arr.tracks[0].inst.clip == Set() and holds)
  run wrapThenLoadTest = wrapThenLoadScenario.expect(
    arr.tracks[0].heard.select(e => e.kind == "off").length() == 1 and arr.tracks[0].inst.clip == Set() and holds)
}

module transportDropWhenFull {
  import transport(DROP_WHEN_FULL = true, START_OVER = true, HALT = true, COALESCE_REPLACE = false).*

  // The release was dropped: the key sounds on, held by no one.
  run droppedReleaseTest = droppedReleaseScenario.expect(arr.tracks[0].inst.live == Set(1) and not(liveHeld))
  run droppedStopTest = droppedStopScenario.expect(playing and not(transportAgrees))
}

module transportNoStartOver {
  import transport(DROP_WHEN_FULL = false, START_OVER = false, HALT = true, COALESCE_REPLACE = false).*

  // The new document's track 0 took over the old one's instrument, key and all.
  run reopenedTest = reopenedScenario.expect(arr.tracks[0].inst.live == Set(1) and not(liveHeld) and not(oneDocument))
}

module transportNoHalt {
  import transport(DROP_WHEN_FULL = false, START_OVER = true, HALT = false, COALESCE_REPLACE = false).*

  run stopSingerTest = stopSingerScenario.expect(arr.tracks[1].inst.sung.size() == 1 and not(singersHalted) and not(stopSilences))
}

module transportCoalesceReplace {
  import transport(DROP_WHEN_FULL = false, START_OVER = true, HALT = true, COALESCE_REPLACE = true).*

  // The second edit took the first's place and took over from the song
  // before both: track 0, now a singer, plays on with the synth.
  run twoEditsTest = twoEditsScenario.expect(arr.tracks[0].inst.kind == "synth" and not(takeoverMatches))
}
