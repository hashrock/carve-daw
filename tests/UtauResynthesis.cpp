// See UtauResynthesis.h. Counts, not audio: what is checked is that an edit
// to one note re-synthesises the notes it touched and no others, and how a
// drag through a lane loads the synthesis workers.

#include "UtauResynthesis.h"

#include <cstdio>
#include <functional>
#include <vector>

#include "model/SongModel.h"
#include "plugins/UtauPlugin.h"
#include "sync/EditSync.h"

namespace te = tracktion;

namespace carve::test
{
namespace
{

using SingParam = model::Note::SingParam;

void pump (int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
}

plugins::UtauSinger* findSinger (te::Edit& edit)
{
    for (auto* track : te::getAudioTracks (edit))
        if (auto* singer = track->pluginList.findFirstPluginOfType<plugins::UtauPlugin>())
            return &singer->getSinger();

    return nullptr;
}

struct Counts
{
    int submitted = 0, synthesised = 0, skipped = 0;
    double cpuSeconds = 0.0;

    static Counts of (const plugins::UtauSinger& singer)
    {
        return { singer.getNumSubmitted(), singer.getNumSynthesised(), singer.getNumSkipped(),
                 singer.getBackgroundSeconds() };
    }

    Counts operator- (const Counts& o) const
    {
        return { submitted - o.submitted, synthesised - o.synthesised, skipped - o.skipped, cpuSeconds - o.cpuSeconds };
    }
};

// Lets EditSync's resync run, then waits for the workers. A sync can be held
// back behind a timer, so the loop is pumped until nothing new has been sent
// for a while and nothing is pending.
double settle (plugins::UtauSinger& singer)
{
    const auto start = juce::Time::getMillisecondCounterHiRes();
    int lastSubmitted = -1, quiet = 0;

    while (quiet < 5 && juce::Time::getMillisecondCounterHiRes() - start < 600000.0)
    {
        pump (20);
        const auto submitted = singer.getNumSubmitted();

        if (submitted == lastSubmitted && singer.getNumPending() == 0)
            ++quiet;
        else
            quiet = 0;

        lastSubmitted = submitted;
    }

    return (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
}

// A long part -- forty phrases, 480 notes -- edited one note at a time. Every
// edit makes a pass over the whole part (EditSync cannot know which notes
// the edit reached without asking each of them), so what is measured is
// what that pass costs on the message thread, and that it still sends only
// the note that changed.
int checkLongPart (te::Engine& engine, const juce::File& voicebankFolder)
{
    constexpr int numPhrases = 40, perPhrase = 12;
    const char* lyrics[] = { "さ", "く", "ら", "さ", "く", "ら", "や", "よ", "い", "の", "そ", "ら" };

    juce::UndoManager um;
    auto song = model::Song::create ("utau-long");
    auto generator = song.addGenerator ("Vocal", model::Generator::utauType, nullptr);
    generator.setVoicebankFolder (voicebankFolder, nullptr);
    auto pattern = generator.addPattern ("P", numPhrases * 16.0, nullptr);
    std::vector<model::Note> notes;

    for (int p = 0; p < numPhrases; ++p)
        for (int i = 0; i < perPhrase; ++i)
        {
            auto note = pattern.addNote (p * 16.0 + i, 1.0, 60 + (p * 5 + i * 7) % 12, 100, nullptr);
            note.setLyric (juce::String::fromUTF8 (lyrics[i]), nullptr);
            notes.push_back (note);
        }

    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);

    auto edit = te::Edit::createSingleTrackEdit (engine);
    sync::EditSync editSync (song, *edit);
    pump (50);

    auto* singer = findSinger (*edit);

    if (singer == nullptr || singer->getVoicebank() == nullptr)
        return 1;

    const auto wall = settle (*singer);
    const auto first = Counts::of (*singer);
    std::printf ("\nLong part: %d notes, first sing %d synthesised, %.1f s worker CPU, %.1f s to wait\n",
                 (int) notes.size(), first.synthesised, first.cpuSeconds, wall);

    int failures = 0;

    // A note with a VC part after it is two snippets (see the checks above).
    auto piecesOf = [&] (int index)
    {
        const auto i = index % perPhrase;

        if (i + 1 >= perPhrase)
            return 1;

        return singer->getVoicebank()->resolveVC (juce::String::fromUTF8 (lyrics[i]), juce::String::fromUTF8 (lyrics[i + 1]),
                                                  notes[(size_t) index].getPitch()) != nullptr ? 2 : 1;
    };

    // One edit, settled.
    {
        const auto before = Counts::of (*singer);
        um.beginNewTransaction();
        notes[200].setSingParam (SingParam::vibrato, 50, &um);
        settle (*singer);
        const auto spent = Counts::of (*singer) - before;
        std::printf ("  Vibrato on note 200: %d synthesised (expected %d); the pass went through %d notes in %.2f ms\n",
                     spent.synthesised, piecesOf (200), singer->getLastPassNotes(), singer->getLastPassMillis());

        if (spent.synthesised != piecesOf (200))
            ++failures;
    }

    // A drag on it: a pass per pointer move, each timed.
    {
        const auto before = Counts::of (*singer);
        double total = 0.0, most = 0.0;
        int passes = 0;
        um.beginNewTransaction();

        for (int step = 0; step <= 30; ++step)
        {
            notes[200].setSingParam (SingParam::vibrato, 50 + step, &um);
            pump (16);
            total += singer->getLastPassMillis();
            most = juce::jmax (most, singer->getLastPassMillis());
            ++passes;
        }

        settle (*singer);
        const auto spent = Counts::of (*singer) - before;
        std::printf ("  Drag of it, 31 moves: passes avg %.2f ms, max %.2f ms; %d synthesised, %d dropped\n",
                     total / passes, most, spent.synthesised, spent.skipped);
    }

    // With a pitch drawn over the whole part: every note reads it, and an
    // edit elsewhere must still find its neighbours unchanged.
    {
        std::vector<model::Pattern::ControllerPoint> points;

        for (double beat = 0.0; beat <= pattern.getLengthBeats(); beat += 1.0 / 32.0)
            points.push_back ({ beat, 0.3f * (float) std::sin (beat * 3.0) });

        um.beginNewTransaction();
        pattern.replaceControllerSpan (model::Pattern::Controller::singPitch, 0.0, pattern.getLengthBeats(), points, &um);
        settle (*singer);

        const auto before = Counts::of (*singer);
        um.beginNewTransaction();
        notes[300].setSingParam (SingParam::vibrato, 30, &um);
        settle (*singer);
        const auto spent = Counts::of (*singer) - before;
        std::printf ("  With %d points of pitch drawn over it: vibrato on note 300, %d synthesised (expected %d); "
                     "pass %.2f ms\n", (int) points.size(), spent.synthesised, piecesOf (300), singer->getLastPassMillis());

        if (spent.synthesised != piecesOf (300))
            ++failures;
    }

    return failures;
}

} // namespace

int runUtauResynthesisChecks (te::Engine& engine, const juce::File& voicebankFolder)
{
    if (! voicebankFolder.isDirectory())
    {
        std::printf ("No voicebank folder: %s\n", voicebankFolder.getFullPathName().toRawUTF8());
        return 1;
    }

    juce::UndoManager um;
    auto song = model::Song::create ("utau-resynthesis");
    auto generator = song.addGenerator ("Vocal", model::Generator::utauType, nullptr);
    generator.setVoicebankFolder (voicebankFolder, nullptr);
    auto pattern = generator.addPattern ("P", 16.0, nullptr);

    // Two phrases of six quarter notes, a breath between them: notes 0 and 6
    // start a phrase, the rest follow on.
    const char* lyrics[] = { "さ", "く", "ら", "さ", "く", "ら", "や", "よ", "い", "の", "そ", "ら" };
    const int pitches[] = { 69, 69, 71, 69, 69, 71, 69, 71, 72, 71, 69, 65 };
    std::vector<model::Note> notes;

    for (int i = 0; i < 12; ++i)
    {
        const auto start = (i < 6 ? 0.0 : 8.0) + (i % 6);
        auto note = pattern.addNote (start, 1.0, pitches[i], 100, nullptr);
        note.setLyric (juce::String::fromUTF8 (lyrics[i]), nullptr);
        notes.push_back (note);
    }

    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);

    auto edit = te::Edit::createSingleTrackEdit (engine);
    sync::EditSync editSync (song, *edit);
    pump (50);

    auto* singer = findSinger (*edit);

    if (singer == nullptr || singer->getVoicebank() == nullptr)
    {
        std::printf ("The voicebank did not load: %s\n",
                     singer != nullptr ? singer->getLoadError().toRawUTF8() : "no singer on the track");
        return 1;
    }

    int failures = 0;

    {
        const Counts before;    // from the plugin's first pass, made during the pump above
        const auto wall = settle (*singer);
        const auto spent = Counts::of (*singer) - before;
        std::printf ("Voicebank: %s (%d aliases)\n", singer->getVoicebank()->getName().toRawUTF8(),
                     singer->getVoicebank()->getNumAliases());
        std::printf ("First sing: %d notes synthesised, %.2f s of worker CPU (%.1f ms a note), %.2f s to wait\n\n",
                     spent.synthesised, spent.cpuSeconds, 1000.0 * spent.cpuSeconds / juce::jmax (1, spent.synthesised), wall);

        if (singer->getNumFailed() > 0)
            std::printf ("  %d failed: %s\n", singer->getNumFailed(), singer->getLastRenderError().toRawUTF8());
    }

    struct Case
    {
        const char* title;
        std::function<void()> make;
        int expected;    // notes re-synthesised; -1 to only report
        bool atMost = false;
    };

    auto setParam = [&] (int index, SingParam param, int value)
    {
        um.beginNewTransaction();
        notes[(size_t) index].setSingParam (param, value, &um);
    };

    const auto numJoined = 12;       // notes with one straight before or after: every one of the two phrases'

    // A CVVC bank sings a note that runs into a consonant as two snippets:
    // its CV, and the VC into the next one (UtauPlugin::Prepared::more).
    // What an edit synthesises again counts both.
    auto hasVC = [&] (int i, const char* lyric = nullptr)
    {
        if (i % 6 == 5 || i + 1 >= 12)
            return 0;   // the end of a phrase: nothing runs on

        return singer->getVoicebank()->resolveVC (juce::String::fromUTF8 (lyric != nullptr ? lyric : lyrics[i]),
                                                  juce::String::fromUTF8 (lyrics[i + 1]), pitches[i]) != nullptr ? 1 : 0;
    };

    auto pieces = [&] (int i) { return 1 + hasVC (i); };
    int numVC = 0;

    for (int i = 0; i < 12; ++i)
        numVC += hasVC (i);

    // A bump of pitch drawn from one beat to another, as the roll's pen does.
    using Controller = model::Pattern::Controller;

    auto pitchStroke = [&] (double from, double to, float semitones)
    {
        std::vector<model::Pattern::ControllerPoint> points;

        for (auto beat = from; beat <= to + 1.0e-9; beat += 1.0 / 32.0)
            points.push_back ({ beat, semitones * (float) std::sin (juce::MathConstants<double>::pi * (beat - from) / (to - from)) });

        pattern.replaceControllerSpan (Controller::singPitch, from, to, points, &um);
    };

    const Case edits[] = {
        { "Vibrato +40 on note 3 (mid-phrase)",              [&] { setParam (3, SingParam::vibrato, 40); }, pieces (3) },
        { "Portamento +60 ms on note 6 (starts a phrase)",   [&] { setParam (6, SingParam::portamento, 60); }, 0 },
        // Note 6's tail glides into it too, the line handing over there.
        { "Portamento +60 ms on note 7 (follows on)",        [&] { setParam (7, SingParam::portamento, 60); }, 1 + pieces (6) },
        { "Preutterance +30 ms on note 4: it and note 3",    [&] { setParam (4, SingParam::preutter, 30); }, pieces (3) + 1 },
        { "Overlap +20 ms on note 8: it and note 7",         [&] { setParam (8, SingParam::overlap, 20); }, 2 },
        { "Consonant +50 on note 9: it and note 8",          [&] { setParam (9, SingParam::consonant, 50); }, pieces (8) + 1 },
        { "Consonant +50 on note 0 (starts the song)",       [&] { setParam (0, SingParam::consonant, 50); }, 1 },
        { "Velocity 80 on note 2",                           [&] { um.beginNewTransaction(); notes[2].setVelocity (80, &um); }, pieces (2) },
        { "Undo the velocity (its audio is kept)",           [&] { um.undo(); }, 0 },
        { "Redo it",                                         [&] { um.redo(); }, 0 },
        // Every note gliding in or out (a tail hands over to the next note's
        // glide), and every VC: at most, as two VCs sung in the same place
        // share a snippet.
        { "Voice Portamento knob 40 -> 80 ms",               [&] { generator.setVoiceStyleValue (model::ids::voicePortamento, 80.0, &um); }, numJoined + numVC, numVC > 0 },
        { "Voice Vibrato Rate knob, no note vibrates but 3", [&] { generator.setVoiceStyleValue (model::ids::voiceVibratoRate, 6.5, &um); }, pieces (3) },
        // At least the note itself. The note before only when the new recording's preutterance or
        // overlap differ from the old one's; the note after for its new
        // connected sound ("a ら" for "o ら").
        // The bump sits inside note 4 (and its VC, on a CVVC bank); note 5's
        // consonant may start under its end, nothing else sounds there.
        { "Pitch drawn in note 4 (beats 4.3-4.7)",             [&] { um.beginNewTransaction(); pitchStroke (4.3, 4.7, 1.0f); }, pieces (4) + 1, true },
        { "Undo it (the notes' audio is kept)",                [&] { um.undo(); }, 0 },
        { "Pitch drawn over notes 9-10 (beats 9.2-10.8)",      [&] { um.beginNewTransaction(); pitchStroke (9.2, 10.8, -2.0f); }, pieces (9) + pieces (10) + 1, true },
        { "Lyric of note 10: it, the next, perhaps the one before", [&] { um.beginNewTransaction(); notes[10].setLyric (juce::String::fromUTF8 ("た"), &um); }, pieces (9) + 1 + hasVC (10, "た") + 1, true },
    };

    std::printf ("%-52s %8s %8s %8s %9s\n", "Edit", "expected", "synth", "skipped", "CPU ms");

    for (const auto& e : edits)
    {
        const auto before = Counts::of (*singer);
        e.make();
        settle (*singer);
        const auto spent = Counts::of (*singer) - before;
        const bool ok = e.expected < 0 || (e.atMost ? spent.synthesised <= e.expected && spent.synthesised >= 1
                                                     : spent.synthesised == e.expected);

        if (! ok)
            ++failures;

        std::printf ("%-52s %8s %8d %8d %9.1f%s\n", e.title,
                     e.expected < 0 ? "-" : ((e.atMost ? "<=" : "") + juce::String (e.expected)).toRawUTF8(),
                     spent.synthesised, spent.skipped, spent.cpuSeconds * 1000.0, ok ? "" : "   <-- FAIL");
    }

    // A drag through a lane: every pointer move writes the value, and each
    // value is a resync. Played at 60 moves a second, as a hand would.
    auto drag = [&] (const char* title, std::vector<int> indices, SingParam param, int from, int to, int steps)
    {
        um.beginNewTransaction();
        const auto before = Counts::of (*singer);
        const auto start = juce::Time::getMillisecondCounterHiRes();

        for (int s = 0; s <= steps; ++s)
        {
            const auto value = from + (to - from) * s / steps;

            for (auto i : indices)
                notes[(size_t) i].setSingParam (param, value, &um);

            pump (16);
        }

        const auto dragSeconds = (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
        const auto wall = settle (*singer);
        const auto spent = Counts::of (*singer) - before;

        std::printf ("\n%s\n  %d moves in %.2f s: %d sent, %d synthesised, %d dropped unstarted, "
                     "%.0f ms worker CPU, last note ready %.2f s after the drag\n",
                     title, steps + 1, dragSeconds, spent.submitted, spent.synthesised, spent.skipped,
                     spent.cpuSeconds * 1000.0, wall);

        if (spent.synthesised + spent.skipped != spent.submitted)
        {
            std::printf ("  <-- FAIL: sent and done do not add up\n");
            ++failures;
        }
    };

    drag ("Drag: vibrato of note 4 from 0 to +80", { 4 }, SingParam::vibrato, 0, 80, 40);

    // The pen drawn through a pitch: each pointer move replaces the curve
    // under the last stretch of the stroke.
    {
        um.beginNewTransaction();
        const auto before = Counts::of (*singer);
        constexpr int moves = 40;
        const double from = 1.1, to = 3.9;

        for (int m = 0; m < moves; ++m)
        {
            const auto a = from + (to - from) * m / moves, b = from + (to - from) * (m + 1) / moves;
            std::vector<model::Pattern::ControllerPoint> points;

            for (auto beat = a; beat <= b + 1.0e-9; beat += (b - a) / 4.0)
                points.push_back ({ beat, 0.6f * (float) std::sin (beat * 6.0) });

            pattern.replaceControllerSpan (Controller::singPitch, a, b, points, &um);
            pump (16);
        }

        const auto wall = settle (*singer);
        const auto spent = Counts::of (*singer) - before;
        std::printf ("\nPen: pitch drawn through notes 1-3 in %d moves\n  %d sent, %d synthesised, %d dropped unstarted, "
                     "%.0f ms worker CPU, last note ready %.2f s after\n",
                     moves, spent.submitted, spent.synthesised, spent.skipped, spent.cpuSeconds * 1000.0, wall);

        if (spent.synthesised > 3 * 6)
        {
            std::printf ("  <-- FAIL: more than a few passes' worth of the 4 notes it reaches\n");
            ++failures;
        }
    }
    drag ("Drag: consonant of notes 1..5 together from 0 to -60", { 1, 2, 3, 4, 5 }, SingParam::consonant, 0, -60, 30);

    failures += checkLongPart (engine, voicebankFolder);

    std::printf ("\n%d unexpected\n", failures);
    return failures;
}

} // namespace carve::test
