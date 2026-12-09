// A MIDI file brought in as a song (model::midiio::readSong and addToSong):
// a generator per part on a fitting instrument, the parts cut into pieces and
// folded into their loops, and the song still playing exactly the file's
// notes afterwards.
//
// The files are written here with juce::MidiFile, so each case says in a few
// lines what the file holds.

#include <algorithm>
#include <set>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <rapidcheck.h>

#include "ModelAssertions.h"
#include "SoundedNotes.h"
#include "model/MidiSongImport.h"
#include "model/PatternSplit.h"

using namespace carve::model;
using Catch::Matchers::WithinAbs;
using carve::test::cellOf;
using carve::test::occupancy;
using carve::test::onsets;
using carve::test::soundedBy;

namespace
{

constexpr int tpq = 480;

struct FileNote
{
    double start, length;
    int pitch, velocity;
};

void addNotes (juce::MidiMessageSequence& track, int channel, const std::vector<FileNote>& notes)
{
    for (const auto& n : notes)
    {
        track.addEvent (juce::MidiMessage::noteOn (channel, n.pitch, (juce::uint8) n.velocity), n.start * tpq);
        track.addEvent (juce::MidiMessage::noteOff (channel, n.pitch), (n.start + n.length) * tpq);
    }

    track.updateMatchedPairs();
}

std::optional<midiio::ImportedSong> readBack (const std::vector<juce::MidiMessageSequence>& tracks)
{
    juce::MidiFile file;
    file.setTicksPerQuarterNote (tpq);

    for (const auto& track : tracks)
        file.addTrack (track);

    juce::MemoryOutputStream out;

    if (! file.writeTo (out, 1))
        return std::nullopt;

    juce::MemoryInputStream in (out.getData(), out.getDataSize(), false);
    return midiio::readSong (in, "Song");
}

std::vector<carve::test::Sounded> asSounded (const std::vector<FileNote>& notes)
{
    std::vector<carve::test::Sounded> out;

    for (const auto& n : notes)
        out.push_back ({ n.start, n.length, n.pitch, n.velocity });

    return out;
}

std::vector<carve::test::Sounded> soundedByAll (const Song& song, const std::vector<Generator>& generators)
{
    std::vector<carve::test::Sounded> out;

    for (const auto& generator : generators)
    {
        const auto some = soundedBy (song, generator);
        out.insert (out.end(), some.begin(), some.end());
    }

    return out;
}

} // namespace

TEST_CASE ("A MIDI file comes in as a generator per part, folded into its loops", "[model][midi]")
{
    // 3/4 at 150, eight bars of it.
    juce::MidiMessageSequence conductor;
    conductor.addEvent (juce::MidiMessage::tempoMetaEvent (400000));
    conductor.addEvent (juce::MidiMessage::timeSignatureMetaEvent (3, 4));

    // A bass with one bar written out eight times.
    juce::MidiMessageSequence bass;
    bass.addEvent (juce::MidiMessage::textMetaEvent (3, "Bass"));
    bass.addEvent (juce::MidiMessage::programChange (2, 33));
    std::vector<FileNote> bassNotes;

    for (int bar = 0; bar < 8; ++bar)
        for (int beat = 0; beat < 3; ++beat)
            bassNotes.push_back ({ bar * 3.0 + beat, 1.0, 40 + beat, 100 });

    addNotes (bass, 2, bassNotes);

    // One track with two channels on it, as a format 0 file has: a piano
    // that plays only in the first bar, and drums whose second half adds a
    // snare.
    juce::MidiMessageSequence band;
    band.addEvent (juce::MidiMessage::textMetaEvent (3, "Band"));
    band.addEvent (juce::MidiMessage::programChange (1, 0));
    const std::vector<FileNote> pianoNotes { { 0.0, 3.0, 60, 90 }, { 0.0, 3.0, 64, 90 } };
    addNotes (band, 1, pianoNotes);
    std::vector<FileNote> drumNotes;

    for (int bar = 0; bar < 8; ++bar)
    {
        drumNotes.push_back ({ bar * 3.0, 0.5, 36, 110 });

        if (bar >= 4)
            drumNotes.push_back ({ bar * 3.0 + 1.0, 0.5, 38, 110 });
    }

    addNotes (band, 10, drumNotes);

    const auto imported = readBack ({ conductor, bass, band });
    REQUIRE (imported.has_value());
    REQUIRE (imported->parts.size() == 3);

    auto song = Song::create ("Import");
    juce::UndoManager um;
    um.beginNewTransaction();
    const auto result = midiio::addToSong (*imported, song, {}, &um);
    CHECK (carve::test::describeModelProblems (song) == "");

    CHECK_THAT (song.getTempo(), WithinAbs (150.0, 1.0e-6));
    CHECK (song.getTimeSigAt (0.0) == TimeSignature { 3, 4 });

    REQUIRE (result.generators.size() == 3);
    const auto& bassGen = result.generators[0];
    const auto& pianoGen = result.generators[1];
    const auto& drumGen = result.generators[2];

    CHECK (bassGen.getName() == "Bass");
    CHECK (bassGen.getType() == Generator::electricBassType);
    CHECK (pianoGen.getName() == juce::MidiMessage::getGMInstrumentName (0));
    CHECK (pianoGen.getType() == Generator::pianoType);
    CHECK (drumGen.getName() == "Drums");
    CHECK (drumGen.getType() == Generator::acousticDrumsType);

    // Four-bar pieces: the bass's two are the same, the piano's second is
    // silent and left off, the drums' differ.
    CHECK (bassGen.getNumPatterns() == 1);
    CHECK (bassGen.getPattern (0).getName() == "Ba1");
    CHECK (pianoGen.getNumPatterns() == 1);
    CHECK (drumGen.getNumPatterns() == 2);
    CHECK (result.numPatterns == 4);

    const auto count = [&song] (const Generator& g)
    {
        const auto clips = song.getPlaylist().getClips();
        return std::count_if (clips.begin(), clips.end(),
                              [&g] (const PlaylistClip& c) { return c.getGeneratorId() == g.getId(); });
    };

    CHECK (count (bassGen) == 2);
    CHECK (count (pianoGen) == 1);
    CHECK (count (drumGen) == 2);

    // No note crosses a four-bar line, so every note-on is where it was.
    CHECK (onsets (soundedBy (song, bassGen)) == onsets (asSounded (bassNotes)));
    CHECK (occupancy (soundedBy (song, bassGen)) == occupancy (asSounded (bassNotes)));
    CHECK (onsets (soundedBy (song, pianoGen)) == onsets (asSounded (pianoNotes)));
    CHECK (occupancy (soundedBy (song, drumGen)) == occupancy (asSounded (drumNotes)));

    // One undo takes the whole import back.
    um.undo();
    CHECK (song.getNumGenerators() == 0);
    CHECK (song.getPlaylist().getNumClips() == 0);
    CHECK_THAT (song.getTempo(), WithinAbs (Song::create ("Fresh").getTempo(), 1.0e-6));
}

TEST_CASE ("A song imported without its tempo keeps the song's", "[model][midi]")
{
    juce::MidiMessageSequence track;
    track.addEvent (juce::MidiMessage::tempoMetaEvent (400000));
    track.addEvent (juce::MidiMessage::timeSignatureMetaEvent (6, 8));
    addNotes (track, 1, { { 0.0, 1.0, 60, 100 } });

    const auto imported = readBack ({ track });
    REQUIRE (imported.has_value());

    auto song = Song::create ("Import");
    song.setTempo (97.0, nullptr);
    midiio::SongImportOptions options;
    options.takeTempoAndSignature = false;
    midiio::addToSong (*imported, song, options, nullptr);

    CHECK_THAT (song.getTempo(), WithinAbs (97.0, 1.0e-6));
    CHECK (song.getTimeSigChanges().empty());
}

TEST_CASE ("Whatever a file holds, the imported song plays its notes", "[model][midi]")
{
    REQUIRE (rc::check ("addToSong keeps every note in place", [] {
        // Notes on a sixteenth grid, never two of a pitch on a channel at
        // once -- which a MIDI file cannot say unambiguously anyway.
        const auto numNotes = *rc::gen::inRange (1, 25);
        std::vector<std::pair<int, FileNote>> notes;   // channel, note

        for (int i = 0; i < numNotes; ++i)
        {
            const auto channel = *rc::gen::element (1, 2, 10);
            const FileNote note { *rc::gen::inRange (0, 160) * 0.25, *rc::gen::inRange (1, 33) * 0.25,
                                  *rc::gen::inRange (36, 40), *rc::gen::element (64, 100) };

            const auto clashes = std::any_of (notes.begin(), notes.end(), [&] (const auto& other)
            {
                return other.first == channel && other.second.pitch == note.pitch
                    && other.second.start < note.start + note.length + 0.25
                    && note.start < other.second.start + other.second.length + 0.25;
            });

            if (! clashes)
                notes.push_back ({ channel, note });
        }

        juce::MidiMessageSequence track;
        std::vector<FileNote> all;

        for (const auto& [channel, note] : notes)
        {
            track.addEvent (juce::MidiMessage::noteOn (channel, note.pitch, (juce::uint8) note.velocity), note.start * tpq);
            track.addEvent (juce::MidiMessage::noteOff (channel, note.pitch), (note.start + note.length) * tpq);
            all.push_back (note);
        }

        track.sort();
        track.updateMatchedPairs();

        const auto imported = readBack ({ track });
        RC_ASSERT (imported.has_value());

        std::set<int> channels;

        for (const auto& [channel, note] : notes)
            channels.insert (channel);

        RC_ASSERT (imported->parts.size() == channels.size());

        auto song = Song::create ("Import");
        juce::UndoManager um;
        midiio::SongImportOptions options;
        options.barsPerPiece = *rc::gen::element (0, 1, 2, 4);

        um.beginNewTransaction();
        const auto result = midiio::addToSong (*imported, song, options, &um);
        carve::test::requireNoModelProblems (song);

        const auto expected = asSounded (all);
        const auto actual = soundedByAll (song, result.generators);
        RC_ASSERT (occupancy (actual) == occupancy (expected));

        // Struck again only where a piece starts.
        std::set<long long> cutCells;

        if (options.barsPerPiece > 0)
            for (int bar = options.barsPerPiece; bar < 1000; bar += options.barsPerPiece)
                cutCells.insert (cellOf (song.beatOfBar (bar)));

        const auto before = onsets (expected), after = onsets (actual);

        for (const auto& [key, n] : after)
        {
            const auto was = before.count (key) > 0 ? before.at (key) : 0;
            const auto holds = cutCells.count (std::get<2> (key)) > 0 ? n >= was : n == was;
            RC_ASSERT (holds);
        }

        for (const auto& [key, n] : before)
            RC_ASSERT (after.count (key) > 0);

        // No pattern was left that plays nothing, and none is repeated.
        for (const auto& generator : result.generators)
        {
            const auto patterns = generator.getPatterns();

            for (size_t i = 0; i < patterns.size(); ++i)
            {
                RC_ASSERT (! patterns[i].isEmpty());

                for (size_t j = 0; j < i; ++j)
                    RC_ASSERT (! patternsplit::haveSameContent (patterns[i], patterns[j]));
            }
        }
    }));
}

TEST_CASE ("An imported song plays at the file's tempo on every beat", "[model][midi]")
{
    // The same rules as spec/midiimport.qnt's tempoImport, on the real code.
    const auto importInto = [] (Song& song, const std::vector<std::pair<double, int>>& tempos,
                                const std::vector<int>& trackOfTempo)
    {
        std::vector<juce::MidiMessageSequence> tracks (2);

        for (size_t i = 0; i < tempos.size(); ++i)
            tracks[(size_t) trackOfTempo[i]].addEvent (
                juce::MidiMessage::tempoMetaEvent ((int) std::llround (60.0e6 / tempos[i].second)),
                tempos[i].first * tpq);

        addNotes (tracks[1], 1, { { 0.0, 1.0, 60, 100 } });
        const auto imported = readBack (tracks);
        REQUIRE (imported.has_value());
        midiio::addToSong (*imported, song, {}, nullptr);
    };

    SECTION ("a file with no tempo until later plays at 120 until then")
    {
        auto song = Song::create ("Import");
        song.setTempo (150.0, nullptr);
        importInto (song, { { 8.0, 140 } }, { 0 });

        CHECK_THAT (song.getTempoAt (0.0), WithinAbs (120.0, 0.01));
        CHECK_THAT (song.getTempoAt (7.0), WithinAbs (120.0, 0.01));
        CHECK_THAT (song.getTempoAt (8.0), WithinAbs (140.0, 0.01));
    }

    SECTION ("of two tempos on the first beat, the later in the file wins")
    {
        auto song = Song::create ("Import");
        importInto (song, { { 0.0, 120 }, { 0.0, 90 } }, { 0, 1 });

        CHECK_THAT (song.getTempoAt (0.0), WithinAbs (90.0, 0.01));
        CHECK (song.getTempoChanges().empty());
    }

    SECTION ("the song's own tempo map goes")
    {
        auto song = Song::create ("Import");
        song.setTempo (150.0, nullptr);
        song.addTempoChange (8.0, 80.0, nullptr);
        song.addTimeSigChange (0.0, { 3, 4 }, nullptr);
        importInto (song, {}, {});

        CHECK_THAT (song.getTempoAt (0.0), WithinAbs (120.0, 0.01));
        CHECK_THAT (song.getTempoAt (12.0), WithinAbs (120.0, 0.01));
        CHECK (song.getTempoChanges().empty());
        CHECK (song.getTimeSigChanges().empty());
        CHECK (song.getTimeSigAt (0.0) == TimeSignature {});
    }
}
