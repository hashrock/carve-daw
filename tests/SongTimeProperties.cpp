// Properties of the song's time axis: beats to seconds, beats to bars, and
// back again.
//
// These four conversions (Song::secondsFromBeats, beatsFromSeconds,
// toBarsAndBeats, beatOfBar) are the only place in the model that turns a
// musical position into a physical one, and every one of them is a walk over a
// list of changes with a floating-point cursor. That shape is what property
// testing is for: the interesting cases are combinations of tempo and time
// signature changes that nobody writes out by hand.
//
// Written against RapidCheck's rc::check() rather than its Catch integration,
// which targets Catch2 v2; a failing property fails the enclosing test case.

#include <algorithm>
#include <tuple>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "PropertyGenerators.h"
#include "sync/SongTempo.h"

namespace
{

using carve::model::Song;
using carve::model::TimeSignature;
using carve::test::genBpm;

// Beats land on a sixteenth-note grid, which is what every gesture in the app
// snaps to, over a range of a few hundred bars. Arbitrary doubles would only
// buy floating-point noise the app can never produce.
constexpr double gridUnit = 0.25;
constexpr int maxGridSteps = 2048;          // 512 beats

// Beats are doubles all the way through, so every comparison needs a hair of
// slack. Generous next to the ~1e-12 these walks actually accumulate.
constexpr double tolerance = 1.0e-6;

// A tempo change, as (beat, bpm). Kept as primitives rather than as a model
// type so RapidCheck can both print and shrink a counterexample.
using TempoSpecs = std::vector<std::pair<double, double>>;

// A time signature change, as (step since the previous change, numerator,
// denominator). A step is counted in bars or in grid units depending on which
// shape the song is being built in -- see sigChanges. Bars have to be a step
// rather than an absolute beat because where a bar line falls is a function of
// every signature before it.
using SigSteps = std::vector<std::tuple<int, int, int>>;

// What those steps turn into: the changes as the model stores them.
using SigChanges = std::vector<std::pair<double, TimeSignature>>;

rc::Gen<double> genBeat()
{
    return carve::test::genGridBeat (gridUnit, maxGridSteps - 1);
}

// A pair of beats already in order, for the properties that say a later
// position is never an earlier anything.
rc::Gen<std::pair<double, double>> genOrderedBeats()
{
    return rc::gen::map (rc::gen::pair (genBeat(), genBeat()),
                         [] (const std::pair<double, double>& beats)
                         {
                             return std::make_pair (std::min (beats.first, beats.second),
                                                    std::max (beats.first, beats.second));
                         });
}

// Tempo changes, unconstrained: two specs may name the same beat.
//
// They used to be de-duplicated here, because two changes on one beat would
// fight over which of them wins and the model had no opinion about it. It has
// one now -- addTempoChange keeps the change already on the beat and makes no
// second -- so a duplicate is a thing to feed the model rather than a thing to
// generate around, and these songs exercise that. SongStateProperties holds
// the rule itself; here it only means the walks below still see one change per
// beat however the specs came out.
//
// Bar alignment is the other rule the playlist enforces, but that one is not
// arbitrary below it: toBarsAndBeats and beatOfBar both spell out what a
// mid-bar change does (it cuts the bar it lands in short), so the properties
// here hold it to that rather than generating around it. See sigChanges.
rc::Gen<TempoSpecs> genTempoChanges()
{
    return rc::gen::container<TempoSpecs> (rc::gen::pair (genBeat(), genBpm()));
}

rc::Gen<SigSteps> genSigSteps()
{
    // Denominators are the ones a signature is written with; a numerator past
    // 16 is not a signature anyone plays in.
    const auto denominator = rc::gen::map (rc::gen::inRange (0, 5),
                                           [] (int i) { return 1 << i; });

    return rc::gen::container<SigSteps> (rc::gen::tuple (rc::gen::inRange (0, 17),
                                                         rc::gen::inRange (1, 17),
                                                         denominator));
}

// Turns the generated steps into the (beat, signature) changes the model
// stores.
//
// Both shapes come out of the same steps: bar-aligned, which is all the app
// writes, and mid-bar, which the model defines behaviour for and a song
// arriving from anywhere else can hold. Reading one generated value two ways
// rather than generating two keeps a counterexample down to the steps plus
// which way they were read.
SigChanges sigChanges (const SigSteps& steps, bool barAligned)
{
    SigChanges changes;
    double beat = 0.0;
    TimeSignature current;                  // 4/4 until the first change

    for (const auto& [step, numerator, denominator] : steps)
    {
        // Only the first change may sit where the cursor already is, which is
        // beat 0 -- a change there states what the song is in rather than
        // changing it. Every one after that has to advance: a step of zero
        // would name a beat that already has a change, and the model would
        // keep the one already there while this walk carried on in the
        // signature it did not write.
        const auto advance = changes.empty() ? step : std::max (1, step);

        beat += advance * (barAligned ? current.getBeatsPerBar() : gridUnit);
        current = { numerator, denominator };
        changes.emplace_back (beat, current);
    }

    return changes;
}

Song makeSong (double tempo, const TempoSpecs& tempoChanges, const SigChanges& changes)
{
    auto song = Song::create ("property test");
    song.setTempo (tempo, nullptr);

    for (const auto& [beat, bpm] : tempoChanges)
        song.addTempoChange (beat, bpm, nullptr);

    for (const auto& [beat, sig] : changes)
        song.addTimeSigChange (beat, sig, nullptr);

    return song;
}

// The song the bar properties below run against: nothing but signature
// changes, in whichever of the two shapes sigChanges builds. Drawn here rather
// than at each of the call sites, which only ever want one or the other.
Song generateSigSong()
{
    return makeSong (120.0, {}, sigChanges (*genSigSteps(), *rc::gen::arbitrary<bool>()));
}

} // namespace

//==============================================================================
// Beats and seconds

TEST_CASE ("Time is monotonic in beats", "[song][time]")
{
    REQUIRE (rc::check ("a later beat is never an earlier second", [] {
        const auto song = makeSong (*genBpm(), *genTempoChanges(), {});
        const auto [earlier, later] = *genOrderedBeats();

        RC_ASSERT (song.secondsFromBeats (earlier) <= song.secondsFromBeats (later) + tolerance);
    }));
}

TEST_CASE ("Beats survive a trip through seconds", "[song][time]")
{
    REQUIRE (rc::check ("beatsFromSeconds undoes secondsFromBeats", [] {
        const auto song = makeSong (*genBpm(), *genTempoChanges(), {});
        const auto beat = *genBeat();

        RC_ASSERT (std::abs (song.beatsFromSeconds (song.secondsFromBeats (beat)) - beat) < tolerance);
    }));
}

TEST_CASE ("Seconds survive a trip through beats", "[song][time]")
{
    REQUIRE (rc::check ("secondsFromBeats undoes beatsFromSeconds", [] {
        const auto song = makeSong (*genBpm(), *genTempoChanges(), {});

        // The beat generator read as seconds: the same range, which at the
        // tempos in play covers the same stretch of song.
        const auto seconds = *genBeat();

        RC_ASSERT (std::abs (song.secondsFromBeats (song.beatsFromSeconds (seconds)) - seconds) < tolerance);
    }));
}

TEST_CASE ("The tempo at a beat is the tempo time passes at", "[song][time]")
{
    REQUIRE (rc::check ("getTempoAt is the slope of secondsFromBeats", [] {
        const auto song = makeSong (*genBpm(), *genTempoChanges(), {});
        const auto beat = *genBeat();

        // Deliberately not a second walk over the change list: that would only
        // check two copies of the same scan against each other. What getTempoAt
        // is *for* is saying how fast time passes at a beat, so this measures
        // that -- over the stretch up to the next change, where the tempo it
        // reports is the only one in force.
        auto until = beat + 4.0;            // a bar of 4/4, when nothing follows

        for (const auto& change : song.getTempoChanges())
            if (change.getStartBeat() > beat)
            {
                until = change.getStartBeat();
                break;
            }

        const auto slope = (song.secondsFromBeats (until) - song.secondsFromBeats (beat))
                               / (until - beat);

        RC_ASSERT (std::abs (slope - 60.0 / song.getTempoAt (beat)) < tolerance);
    }));
}

//==============================================================================
// Beats and bars

TEST_CASE ("Bar lines round-trip", "[song][bars]")
{
    REQUIRE (rc::check ("toBarsAndBeats undoes beatOfBar", [] {
        const auto song = generateSigSong();
        const auto bar = *rc::gen::inRange (0, 256);

        const auto bars = song.toBarsAndBeats (song.beatOfBar (bar));

        RC_ASSERT (bars.bar == bar);
        RC_ASSERT (std::abs (bars.beat) < tolerance);
    }));
}

TEST_CASE ("Bar lines advance", "[song][bars]")
{
    REQUIRE (rc::check ("a later bar starts later", [] {
        const auto song = generateSigSong();
        const auto bar = *rc::gen::inRange (0, 256);

        RC_ASSERT (song.beatOfBar (bar) < song.beatOfBar (bar + 1));
    }));
}

TEST_CASE ("A position is its bar line plus its offset into the bar", "[song][bars]")
{
    REQUIRE (rc::check ("beatOfBar and toBarsAndBeats agree", [] {
        const auto song = generateSigSong();
        const auto beat = *genBeat();

        const auto bars = song.toBarsAndBeats (beat);

        RC_ASSERT (std::abs (song.beatOfBar (bars.bar) + bars.beat - beat) < tolerance);
    }));
}

TEST_CASE ("An offset into a bar stays inside that bar", "[song][bars]")
{
    REQUIRE (rc::check ("toBarsAndBeats never reports a whole bar", [] {
        const auto song = generateSigSong();
        const auto beat = *genBeat();

        const auto bars = song.toBarsAndBeats (beat);
        const auto beatsPerBar = song.getTimeSigAt (beat).getBeatsPerBar();

        RC_ASSERT (bars.beat >= 0.0);
        RC_ASSERT (bars.beat < beatsPerBar + tolerance);
    }));
}

TEST_CASE ("Bar numbers are monotonic in beats", "[song][bars]")
{
    REQUIRE (rc::check ("a later beat is never an earlier bar", [] {
        const auto song = generateSigSong();
        const auto [earlier, later] = *genOrderedBeats();

        RC_ASSERT (song.toBarsAndBeats (earlier).bar <= song.toBarsAndBeats (later).bar);
    }));
}

TEST_CASE ("A bar is as long as its signature says", "[song][bars]")
{
    REQUIRE (rc::check ("bar-aligned changes leave every bar a whole bar", [] {
        // Bar-aligned only: a change that lands mid-bar cuts the bar it lands
        // in short on purpose, so this says nothing about that shape.
        const auto song = makeSong (120.0, {}, sigChanges (*genSigSteps(), true));
        const auto bar = *rc::gen::inRange (0, 256);

        const auto start = song.beatOfBar (bar);
        const auto length = song.beatOfBar (bar + 1) - start;

        RC_ASSERT (std::abs (length - song.getTimeSigAt (start).getBeatsPerBar()) < tolerance);
    }));
}

TEST_CASE ("A bar-aligned signature change lands on a bar line", "[song][bars]")
{
    REQUIRE (rc::check ("every change the app could write starts a bar", [] {
        const auto changes = sigChanges (*genSigSteps(), true);
        const auto song = makeSong (120.0, {}, changes);

        for (const auto& [beat, sig] : changes)
            RC_ASSERT (std::abs (song.toBarsAndBeats (beat).beat) < tolerance);
    }));
}

// Found by the song fuzzer (fuzz/corpus/song/bars-beyond-int.carve): a song
// can arrive with a beat further out than an int counts bars, and casting
// that many to one was undefined behaviour.
TEST_CASE ("A beat past any song still has a bar number", "[song][bars]")
{
    const auto song = Song::create ("Far");
    CHECK (song.toBarsAndBeats (1.0e12).bar == 1000000000);
    CHECK (song.toBarsAndBeats (-1.0e12).bar == -1000000000);
    CHECK (song.toBarsAndBeats (8.0).bar == 2);
}

//==============================================================================
// The song as it is played
//
// sync::tempoSequenceOf is a second walk over the same changes: what clips,
// exports and hosted plugins are placed by. It counted a beat as the time
// signature's denominator while the model, and carve-core, counted quarter
// notes, so a song in 6/8 was exported at half its length. These hold the two
// to one another, over every signature and tempo a song can have.

namespace
{

// A tempo that another follows is kept as a float (see TempoSequence), so the
// two walks part by a few parts in 1e8 of the time so far.
double playedTolerance (double at)
{
    return tolerance + at * 1.0e-7;
}

// Tempo and signature changes both, the signatures in either shape.
Song generatePlayedSong()
{
    return makeSong (*genBpm(), *genTempoChanges(), sigChanges (*genSigSteps(), *rc::gen::arbitrary<bool>()));
}

} // namespace

TEST_CASE ("A song is played at the times the model gives", "[song][time][played]")
{
    REQUIRE (rc::check ("toSeconds and toBeats are the model's, whatever the signatures", [] {
        const auto song = generatePlayedSong();
        const auto played = carve::sync::tempoSequenceOf (song);
        const auto beat = *genBeat();
        const auto seconds = song.secondsFromBeats (beat);

        RC_ASSERT (std::abs (played.toSeconds (beat) - seconds) < playedTolerance (seconds));

        // The same slack in time, as the beats it is at the fastest tempo.
        constexpr auto mostBeatsPerSecond = carve::model::TempoChange::maxBpm / 60.0;
        RC_ASSERT (std::abs (played.toBeats (seconds) - beat) < playedTolerance (seconds) * mostBeatsPerSecond);
    }));
}

TEST_CASE ("A time signature moves no note", "[song][time][played]")
{
    REQUIRE (rc::check ("the same tempos with and without signatures give the same times", [] {
        const auto bpm = *genBpm();
        const auto tempos = *genTempoChanges();
        const auto changes = sigChanges (*genSigSteps(), *rc::gen::arbitrary<bool>());
        const auto beat = *genBeat();

        const auto plain = carve::sync::tempoSequenceOf (makeSong (bpm, tempos, {})).toSeconds (beat);
        const auto signedSong = carve::sync::tempoSequenceOf (makeSong (bpm, tempos, changes)).toSeconds (beat);

        RC_ASSERT (std::abs (signedSong - plain) < playedTolerance (plain));
    }));
}

TEST_CASE ("The tempo played at a beat is the model's", "[song][time][played]")
{
    REQUIRE (rc::check ("bpmAt and beatsPerSecondAt are getTempoAt", [] {
        const auto song = generatePlayedSong();
        const auto played = carve::sync::tempoSequenceOf (song);

        // Between grid lines, which is where changes are: on one, the last
        // bit of its time decides which side it reads as.
        const auto beat = *genBeat() + gridUnit * 0.5;
        const auto seconds = played.toSeconds (beat);
        const auto bpm = song.getTempoAt (beat);

        RC_ASSERT (std::abs (played.bpmAt (seconds) - bpm) < bpm * 1.0e-6);
        RC_ASSERT (std::abs (played.beatsPerSecondAt (seconds) * 60.0 - bpm) < bpm * 1.0e-6);
    }));
}

TEST_CASE ("A hosted plugin is told the bar the ruler shows", "[song][bars][played]")
{
    REQUIRE (rc::check ("the play head's position, bar line and signature are the model's", [] {
        const auto song = generatePlayedSong();
        const auto played = carve::sync::tempoSequenceOf (song);
        carve::sync::TempoSequence::Position position (played);

        // Two places, in either order: a Position walks from where it was.
        // Off every bar line for the reason above: the finest bar is 1/16,
        // a grid line.
        for (const auto beat : { *genBeat() + gridUnit * 0.5, *genBeat() + gridUnit * 0.5 })
        {
            position.set (played.toSeconds (beat));
            const auto sig = song.getTimeSigAt (beat);

            RC_ASSERT (std::abs (position.getPpqTime() - beat) < tolerance);
            RC_ASSERT (std::abs (position.getPpqTimeOfBarStart() - (beat - song.toBarsAndBeats (beat).beat)) < tolerance);
            RC_ASSERT (position.getTimeSignature().numerator == sig.numerator);
            RC_ASSERT (position.getTimeSignature().denominator == sig.denominator);
        }
    }));
}

TEST_CASE ("A song in 9/8 lasts as long as its quarter notes", "[song][time][played]")
{
    // Sixteen bars of 4.5 beats at 126 bpm, which were exported as half that.
    auto song = makeSong (126.0, {}, { { 0.0, { 9, 8 } } });
    auto generator = song.addGenerator ("Lead", carve::model::Generator::synthType, nullptr);
    auto pattern = generator.addPattern ("Line", 72.0, nullptr);
    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);

    CHECK (std::abs (carve::sync::songLengthSeconds (song) - 72.0 * 60.0 / 126.0) < tolerance);
}

TEST_CASE ("A song faster than 300 bpm is played at its tempo", "[song][time][played]")
{
    // The first tempo was held to 300 here and nowhere else.
    CHECK (std::abs (carve::sync::tempoSequenceOf (makeSong (400.0, {}, {})).toSeconds (400.0) - 60.0) < tolerance);
}
