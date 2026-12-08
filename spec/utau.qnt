// -*- mode: Bluespec; -*-
//
// The UTAU singer's resynthesis queue: the message thread asks for notes on
// every resync pass, holds what it asked for back while the passes keep
// coming, and hands it to a pool of worker threads; a note that has left the
// song by the time its synthesis would start is skipped, and sent again if it
// comes back. The two threads meet on two atomics per snippet, `wanted` and
// `skipped`, and the code's claim is that exactly one of them goes on to
// synthesise.
//
// Where each piece comes from (src/plugins/UtauPlugin.cpp):
//   pass        ClipSync's rebuildClips: beginPreparing, prepare (each note),
//               endPreparing -- a new key gets a slot and a Snippet and is
//               submitted (snippetFor); a key with a slot is reused
//               (snippetFor / reuseSlot): wanted := true, then
//               skipped.exchange (false), resubmitting if it was set
//   endPreparing  a slot not asked for this pass: wanted := false
//   submit      ++pending, onto `queued` (FlushTimer starts)
//   flush       flushQueued: unwanted -> skipped := true, --pending;
//               wanted -> addJob
//   job         addJob's lambda, one atomic step per state below
//   retire      timerCallback (20 s unwanted) and dropAllSnippets (a new
//               voicebank or none): the slot goes, wanted := false, the
//               table entry cleared
//
// Each atomic load, store or exchange on the worker side is a step of its
// own, so the simulator interleaves the message thread between any two. On
// the message thread a pass is two steps: the stores of `wanted` for every
// note, then the exchanges of `skipped` (a worker can run between the two
// for one note, which is the race the code's comment is about).
//
// NAIVE drops the job's second look: a job that finds its snippet unwanted
// marks it skipped and stops. That is the obvious way to write it, and the
// model shows why the code does not: a note brought back in the moment
// between the job's look and its mark is never synthesised.
//
// quint-ci: test --main=utauQueue --max-samples=100
// quint-ci: test --main=utauNaive --max-samples=100
// quint-ci: run --main=utauQueue --invariant=holds --max-steps=20 --max-samples=20000
// quint-ci: violates --main=utauNaive --invariant=noSilentNote --max-steps=20 --max-samples=20000

module utau {
  const NAIVE: bool

  pure val KEYS = Set(0, 1)        // two notes (a note's key: what it sounds like)

  type Snippet = { wanted: bool, skipped: bool, ready: bool, writes: int }

  // A job's place in addJob's lambda:
  //   "start"   about to load wanted
  //   "mark"    saw it unwanted, about to store skipped := true
  //   "recheck" about to load wanted again
  //   "take"    about to exchange skipped (false)
  //   "synth"   synthesising: writing the snippet's audio
  //   "done"
  type Job = { s: int, pc: str }

  var song: Set[int]               // the notes the last pass was given
  var slots: int -> int            // key -> snippet, for the keys that have a slot
  var unwanted: Set[int]           // keys whose slot was not asked for last pass
  var snippets: int -> Snippet
  var queued: List[int]
  var jobs: List[Job]
  var pending: int
  var exchanging: Set[int]         // snippets reused by the pass in progress
  var nextSnippet: int
  var lastAction: str

  pure def countWhere(l: List[Job], p: Job => bool): int =
    l.foldl(0, (n, j) => if (p(j)) n + 1 else n)

  action init = all {
    song' = Set(), slots' = Map(), unwanted' = Set(), snippets' = Map(),
    queued' = [], jobs' = [], pending' = 0, exchanging' = Set(), nextSnippet' = 0,
    lastAction' = "init",
  }

  val passing: bool = exchanging != Set() or lastAction == "passWanted"

  //--------------------------------------------------------------------------
  // The message thread

  // beginPreparing and every prepare's first half: a reused slot's snippet
  // is wanted again; a new key gets a snippet, submitted.
  action passWantedWith(newSong: Set[int]): bool = all {
    not(passing),
    val reused = newSong.filter(k => slots.keys().contains(k))
    val fresh = newSong.exclude(reused)
    val freshList = fresh.fold([], (l, k) => l.append(k))
    val ids = range(0, freshList.length())
    all {
      song' = newSong,
      slots' = ids.foldl(slots, (m, i) => m.put(freshList[i], nextSnippet + i)),
      unwanted' = unwanted.exclude(newSong),
      snippets' = ids.foldl(
        reused.fold(snippets, (m, k) => m.setBy(slots.get(k), sn => sn.with("wanted", true))),
        (m, i) => m.put(nextSnippet + i, { wanted: true, skipped: false, ready: false, writes: 0 })),
      queued' = queued.concat(ids.foldl([], (l, i) => l.append(nextSnippet + i))),
      pending' = pending + freshList.length(),
      exchanging' = reused.map(k => slots.get(k)),
      nextSnippet' = nextSnippet + freshList.length(),
      jobs' = jobs,
      lastAction' = "passWanted",
    },
  }

  action passWanted = nondet newSong = KEYS.powerset().oneOf() passWantedWith(newSong)

  // Every prepare's second half (skipped.exchange (false), resubmitting a
  // skipped one), then endPreparing: the slots not asked for, unwanted.
  action passEnd = all {
    passing,
    val resubmit = exchanging.filter(s => snippets.get(s).skipped)
    val resubmitList = resubmit.fold([], (l, s) => l.append(s))
    val leaving = slots.keys().exclude(song).exclude(unwanted)
    val afterExchange = exchanging.fold(snippets, (m, s) => m.setBy(s, sn => sn.with("skipped", false)))
    all {
      snippets' = leaving.fold(afterExchange, (m, k) => m.setBy(slots.get(k), sn => sn.with("wanted", false))),
      queued' = queued.concat(resubmitList),
      pending' = pending + resubmitList.length(),
      unwanted' = unwanted.union(leaving),
      exchanging' = Set(),
      song' = song, slots' = slots, jobs' = jobs, nextSnippet' = nextSnippet,
      lastAction' = "passEnd",
    },
  }

  // flushQueued, when the passes have settled (or held too long).
  action flush = all {
    not(passing),
    queued.length() > 0,
    val wantedNow = queued.select(s => snippets.get(s).wanted)
    val dropped = queued.length() - wantedNow.length()
    all {
      snippets' = queued.foldl(snippets, (m, s) =>
        if (m.get(s).wanted) m else m.setBy(s, sn => sn.with("skipped", true))),
      jobs' = jobs.concat(wantedNow.foldl([], (l, s) => l.append({ s: s, pc: "start" }))),
      pending' = pending - dropped,
      queued' = [],
      song' = song, slots' = slots, unwanted' = unwanted, exchanging' = exchanging,
      nextSnippet' = nextSnippet, lastAction' = "flush",
    },
  }

  // A slot unwanted for keepUnwantedMs goes (timerCallback); or every slot
  // goes, the voicebank having changed (dropAllSnippets). Either way retire()
  // stores wanted := false.
  action retire = nondet ks = slots.keys().powerset().oneOf() retireWith(ks)

  action retireWith(ks: Set[int]): bool = all {
    not(passing),
    all {
      ks != Set(),
      // timerCallback takes unwanted slots only; dropAllSnippets takes all.
      ks.subseteq(unwanted) or ks == slots.keys(),
      slots' = slots.keys().exclude(ks).mapBy(k => slots.get(k)),
      unwanted' = unwanted.exclude(ks),
      snippets' = ks.fold(snippets, (m, k) => m.setBy(slots.get(k), sn => sn.with("wanted", false))),
      song' = song.exclude(ks),
      queued' = queued, jobs' = jobs, pending' = pending, exchanging' = exchanging,
      nextSnippet' = nextSnippet, lastAction' = "retire",
    },
  }

  //--------------------------------------------------------------------------
  // A worker

  action jobStep = all {
    jobs.length() > 0,
    nondet i = 0.to(jobs.length() - 1).oneOf()
    jobStepAt(i),
  }

  action jobStepAt(i: int): bool = all {
    i < jobs.length(),
    val j = jobs[i]
    val sn = snippets.get(j.s)
    all {
      j.pc != "done",
      val nx: (str, Snippet, int) =
        if (j.pc == "start")
          if (sn.wanted) ("synth", sn, 0) else ("mark", sn, 0)
        else if (j.pc == "mark")
          if (NAIVE) ("done", sn.with("skipped", true), -1)
          else ("recheck", sn.with("skipped", true), 0)
        else if (j.pc == "recheck")
          if (not(sn.wanted)) ("done", sn, -1) else ("take", sn, 0)
        else if (j.pc == "take")
          if (sn.skipped) ("synth", sn.with("skipped", false), 0) else ("done", sn.with("skipped", false), -1)
        else // synth: the audio written, ready released
          ("done", sn.with("ready", true).with("writes", sn.writes + 1), -1)
      all {
        jobs' = jobs.replaceAt(i, j.with("pc", nx._1)),
        snippets' = snippets.set(j.s, nx._2),
        pending' = pending + nx._3,
      },
      song' = song, slots' = slots, unwanted' = unwanted, queued' = queued,
      exchanging' = exchanging, nextSnippet' = nextSnippet, lastAction' = "jobStep",
    },
  }

  action step = any { passWanted, passEnd, flush, retire, jobStep }

  //--------------------------------------------------------------------------
  // Properties

  // A snippet's audio is written by one worker, once: two at a time would
  // write the same buffer, and the audio thread reads it after `ready`.
  val oneSynthesis: bool = snippets.keys().forall(s =>
    snippets.get(s).writes + jobs.countWhere(j => j.s == s and j.pc == "synth") <= 1)

  // getNumPending: what is queued plus what a worker still has. A render
  // waits for it to reach 0, so it must not stop short (or never get there).
  val pendingCounts: bool =
    pending == queued.length() + jobs.countWhere(j => j.pc != "done")

  // Once everything has settled, every note the song has can be sung: its
  // snippet is synthesised. (A note left unsynthesised is silent for good:
  // nothing sends it again unless it leaves the song and comes back.)
  val quiet: bool = not(passing) and queued == [] and jobs.countWhere(j => j.pc != "done") == 0
  val noSilentNote: bool = quiet implies song.forall(k => snippets.get(slots.get(k)).ready)

  val holds: bool = and { oneSynthesis, pendingCounts, noSilentNote }

  //--------------------------------------------------------------------------
  // Named scenarios, for quint test (see the modules below).

  // The race the job's second look exists for: note 0 leaves the song, its
  // job sees it unwanted, the note comes back (wanted := true, and skipped
  // is not set yet, so the pass resubmits nothing), and only then does the
  // job mark it skipped.
  run raceSetup =
    init
      .then(passWantedWith(Set(0))).then(passEnd)    // asked for, queued
      .then(flush)                                     // a job for it
      .then(passWantedWith(Set())).then(passEnd)       // gone: wanted := false
      .then(jobStepAt(0))                              // the job sees it unwanted
      .then(passWantedWith(Set(0))).then(passEnd)      // back: wanted := true, skipped still clear
      .then(jobStepAt(0))                              // the job marks it skipped
}

module utauQueue {
  import utau(NAIVE = false).*

  // It looks again, sees the note wanted, takes the mark back and sings it.
  run noteBackDuringSkipTest =
    raceSetup
      .then(jobStepAt(0)).then(jobStepAt(0)).then(jobStepAt(0))
      .expect(quiet and holds)
}

module utauNaive {
  import utau(NAIVE = true).*

  // It stops at the mark: the song has the note and nothing will sing it.
  run noteBackDuringSkipTest =
    raceSetup
      .expect(quiet and not(noSilentNote))
}
