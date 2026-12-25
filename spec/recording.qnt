// -*- mode: Bluespec; -*-
//
// A recording from a microphone, from the button to the clip.
//
// The system's question is answered whenever the user gets to it, the input
// opens a turn of the message loop later, the transport is stopped by
// anything, and the microphone can be pulled out at any moment. What must
// hold whatever the order: nothing heard is lost, nothing is recorded after
// it was ended, and the microphone is not left open.
//
// What is modelled, and where it is in the code (src/app/AudioRecording.cpp):
//
//   state, turn     the same there
//   questions       askPermission's callbacks not answered yet, each with the
//                   turn it was asked in (0: asked by setListening)
//   opening         prepare()'s callAsync not delivered yet, by its turn
//   isIn            RecordingInput::isOpen
//   listening       the same there
//   playing         the transport
//   heard, kept     blocks of the song (after the count-in, if any) in the take now running, and takes placed
//   owed            takes that had something in them when they ended
//
// Constants:
//
//   ONE_SESSION     iPhone, iPad: the input opens and closes with the output
//   CHECKS_TURN     an answer or an opening for a take that has ended since
//                   is dropped (false: the first way it could be written)
//
// tests/AudioRecordingTests.cpp puts the real class through the same events
// in any order.
//
// quint-ci: run --main=phone --invariant=holds --max-steps=25 --max-samples=20000
// quint-ci: run --main=mac --invariant=holds --max-steps=25 --max-samples=20000
// quint-ci: violates --main=unchecked --invariant=holds --max-steps=25 --max-samples=20000

module recording {
  const ONE_SESSION: bool
  const CHECKS_TURN: bool

  type State = Idle | Asking | Opening | Recording
  type Permission = Undecided | Allowed | Denied

  var state: State
  var permission: Permission
  var turn: int
  var questions: Set[int]
  var opening: Set[int]
  var isIn: bool
  var plugged: bool
  var listening: bool
  var playing: bool
  var heard: int
  var kept: int
  var owed: int
  var answeredFor: int   // the turn whose opening began the take running, or 0
  var settled: bool      // the timer has looked since anything changed

  action init = all {
    state' = Idle, nondet p = Set(Undecided, Allowed, Denied).oneOf() permission' = p,
    turn' = 0, questions' = Set(), opening' = Set(), isIn' = false, plugged' = true,
    listening' = false, playing' = false, heard' = 0, kept' = 0, owed' = 0,
    answeredFor' = 0, settled' = true,
  }

  // letGoOfInput, with the state and listening it leaves behind.
  def stillIn(s: State, l: bool, p: bool): bool =
    isIn and (l or s != Idle or (ONE_SESSION and p))

  // finish(), whatever ended it; `l` and `p`: listening and playing after.
  action finishing(l: bool, p: bool): bool = all {
    state' = Idle,
    turn' = if (state != Idle) turn + 1 else turn,
    kept' = if (state == Recording and heard > 0) kept + 1 else kept,
    owed' = if (heard > 0) owed + 1 else owed,
    heard' = 0, answeredFor' = 0,
    isIn' = stillIn(Idle, l, p),
    listening' = l, playing' = p,
  }

  // prepare(), for turn `t`: opens the input, stopping the song first where
  // that would cut it off.
  action preparing(t: int): bool = all {
    if (plugged or isIn) all {
      state' = Opening, opening' = opening.union(Set(t)), isIn' = true,
      playing' = if (ONE_SESSION and not(isIn)) false else playing,
    } else all {
      state' = Idle, opening' = opening, isIn' = isIn, playing' = playing,
    },
    turn' = turn, heard' = 0, kept' = kept, owed' = owed, answeredFor' = 0, listening' = listening,
  }

  // setListening (true), allowed.
  action listeningOn: bool = all {
    listening' = (plugged or isIn),
    isIn' = (plugged or isIn),
    playing' = if (ONE_SESSION and not(isIn) and plugged) false else playing,
    state' = state, turn' = turn, heard' = heard, kept' = kept, owed' = owed,
    answeredFor' = answeredFor, opening' = opening,
  }

  action start = all {
    state == Idle,
    permission != Denied,
    permission' = permission, plugged' = plugged, settled' = false,
    if (permission == Allowed) all {
      all {
        if (plugged or isIn) all {
          state' = Opening, opening' = opening.union(Set(turn + 1)), isIn' = true,
          playing' = if (ONE_SESSION and not(isIn)) false else playing,
        } else all {
          state' = Idle, opening' = opening, isIn' = isIn, playing' = playing,
        },
        turn' = turn + 1, heard' = 0, kept' = kept, owed' = owed, answeredFor' = 0, listening' = listening,
      },
      questions' = questions,
    } else all {
      state' = Asking, turn' = turn + 1, questions' = questions.union(Set(turn + 1)),
      opening' = opening, isIn' = isIn, playing' = playing, heard' = heard, kept' = kept, owed' = owed,
      answeredFor' = 0, listening' = listening,
    },
  }

  action answer = all {
    questions != Set(),
    nondet q = questions.oneOf()
    nondet yes = Set(true, false).oneOf()
    all {
      questions' = questions.exclude(Set(q)),
      permission' = if (yes) Allowed else Denied,
      plugged' = plugged, settled' = false,
      if (not(yes)) all {
        state' = if (state == Asking) Idle else state, listening' = false,
        turn' = turn, opening' = opening, isIn' = isIn, playing' = playing, heard' = heard,
        kept' = kept, owed' = owed, answeredFor' = answeredFor,
      } else if (q == 0) {
        if (listening) listeningOn else nothing
      } else if (not(CHECKS_TURN) or (state == Asking and q == turn)) preparing(q)
      else nothing,
    }
  }

  action nothing: bool = all {
    state' = state, listening' = listening, turn' = turn, opening' = opening, isIn' = isIn, playing' = playing,
    heard' = heard, kept' = kept, owed' = owed, answeredFor' = answeredFor,
  }

  // prepare()'s callAsync: run().
  action opened = all {
    opening != Set(),
    nondet t = opening.oneOf()
    all {
      opening' = opening.exclude(Set(t)),
      permission' = permission, questions' = questions, plugged' = plugged, settled' = false,
      if (not(CHECKS_TURN) or (state == Opening and t == turn)) all {
        nondet plays = Set(true, false).oneOf()   // a song that did not load does not
        if (isIn and (playing or plays)) all {
          state' = Recording, playing' = true, heard' = 0, answeredFor' = t,
          turn' = turn, kept' = kept, owed' = owed, isIn' = isIn, listening' = listening,
        } else finishing(listening, playing)
      } else all {
        state' = state, listening' = listening, turn' = turn, isIn' = isIn, playing' = playing,
        heard' = heard, kept' = kept, owed' = owed, answeredFor' = answeredFor,
      },
    }
  }

  action stopButton = all {
    state != Idle,
    finishing(listening, playing),
    opening' = opening, permission' = permission, questions' = questions, plugged' = plugged, settled' = false,
  }

  action listenButton = all {
    permission != Denied,
    permission' = permission, plugged' = plugged, settled' = false,
    if (listening) all {
      listening' = false, isIn' = stillIn(state, false, playing), questions' = questions,
      state' = state, turn' = turn, opening' = opening, playing' = playing, heard' = heard,
      kept' = kept, owed' = owed, answeredFor' = answeredFor,
    } else if (permission == Allowed) all { listeningOn, questions' = questions }
    else all {
      listening' = true, questions' = questions.union(Set(0)), isIn' = isIn,
      state' = state, turn' = turn, opening' = opening, playing' = playing, heard' = heard,
      kept' = kept, owed' = owed, answeredFor' = answeredFor,
    },
  }

  action transport = all {
    playing' = not(playing), settled' = false,
    state' = state, listening' = listening, turn' = turn, opening' = opening, isIn' = isIn,
    heard' = heard, kept' = kept, owed' = owed, answeredFor' = answeredFor,
    permission' = permission, questions' = questions, plugged' = plugged,
  }

  action block = all {
    state == Recording, playing, heard < 3,
    heard' = heard + 1, settled' = settled,
    state' = state, listening' = listening, turn' = turn, opening' = opening, isIn' = isIn, playing' = playing,
    kept' = kept, owed' = owed, answeredFor' = answeredFor,
    permission' = permission, questions' = questions, plugged' = plugged,
  }

  // The input pulled out (what it was is not opened again), or put back.
  action plug = all {
    plugged' = not(plugged), settled' = false,
    permission' = permission, questions' = questions, opening' = opening,
    if (plugged and isIn) finishing(false, playing)
    else all {
      state' = state, listening' = listening, turn' = turn, isIn' = isIn, playing' = playing,
      heard' = heard, kept' = kept, owed' = owed, answeredFor' = answeredFor,
    },
  }

  action tick = all {
    settled' = true,
    opening' = opening, permission' = permission, questions' = questions, plugged' = plugged,
    if (state == Recording and not(playing)) finishing(listening, playing)
    else all {
      isIn' = stillIn(state, listening, playing),
      state' = state, listening' = listening, turn' = turn, playing' = playing,
      heard' = heard, kept' = kept, owed' = owed, answeredFor' = answeredFor,
    },
  }

  action step = any { start, answer, opened, stopButton, listenButton, transport, block, plug, tick }

  // Everything heard was kept.
  val keepsAll = kept == owed
  // What runs is what was last asked for, not one the user has ended.
  val runsWhatWasAsked = state == Recording implies answeredFor == turn
  val hasInput = state == Recording implies isIn
  // Nothing wants the microphone, and it is off.
  val letsGo = (settled and state == Idle and not(listening) and not(ONE_SESSION and playing)) implies not(isIn)
  val holds = and { keepsAll, runsWhatWasAsked, hasInput, letsGo }
}

module phone     { import recording(ONE_SESSION = true, CHECKS_TURN = true).* }
module mac       { import recording(ONE_SESSION = false, CHECKS_TURN = true).* }
module unchecked { import recording(ONE_SESSION = true, CHECKS_TURN = false).* }
