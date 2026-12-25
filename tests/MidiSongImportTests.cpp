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

    // Anything the type table gives no range to starts on the synth.
    CHECK (juce::String (generatorTypeForGeneralMidi (80, false)) == Generator::synthType);
    CHECK (juce::String (generatorTypeForGeneralMidi (-1, false)) == Generator::synthType);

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

TEST_CASE ("A track name comes in whatever its encoding", "[model][midi]")
{
    const auto nameFrom = [] (const std::string& bytes)
    {
        // As the bytes lie in the file: textMetaEvent would write UTF-8.
        std::string raw { '\xff', '\x03', (char) bytes.size() };
        raw += bytes;

        juce::MidiMessageSequence track;
        track.addEvent (juce::MidiMessage (raw.data(), (int) raw.size()));
        addNotes (track, 1, { { 0.0, 1.0, 60, 100 } });

        const auto imported = readBack ({ track });
        REQUIRE (imported.has_value());
        REQUIRE (imported->parts.size() == 1);
        return imported->parts.front().name;
    };

    CHECK (nameFrom (" Bass ") == "Bass");
    CHECK (nameFrom ("\xe3\x83\x94\xe3\x82\xa2\xe3\x83\x8e") == juce::String::fromUTF8 ("\xe3\x83\x94\xe3\x82\xa2\xe3\x83\x8e"));
    // The same word in Shift_JIS.
    CHECK (nameFrom ("\x83\x73\x83\x41\x83\x6d") == juce::String::fromUTF8 ("\xe3\x83\x94\xe3\x82\xa2\xe3\x83\x8e"));
    // Whitespace, then bytes that are neither: juce::String::trim read
    // before the start of such a text (fuzz/corpus/midi/track-name-not-utf8.mid).
    CHECK_NOTHROW (nameFrom ("\x0c\x9a\x9a\x94"));
}

TEST_CASE ("Preparing an import says after each part how many are built", "[model][midi]")
{
    std::vector<juce::MidiMessageSequence> tracks (3);

    for (int i = 0; i < 3; ++i)
        addNotes (tracks[(size_t) i], i + 1, { { 0.0, 1.0, 60 + i, 100 } });

    const auto imported = readBack (tracks);
    REQUIRE (imported.has_value());
    REQUIRE (imported->parts.size() == 3);

    auto song = Song::create ("Import");
    std::vector<std::pair<int, int>> heard;
    midiio::prepare (*imported, midiio::makeScratchFor (song), {}, {},
                     [&] (int done, int numParts) { heard.emplace_back (done, numParts); });

    CHECK (heard == std::vector<std::pair<int, int>> { { 1, 3 }, { 2, 3 }, { 3, 3 } });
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

        // And struck exactly as often as the file strikes it: no bar line a
        // note is held across is cut at, so nothing is played again there.
        RC_ASSERT (onsets (actual) == onsets (expected));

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

TEST_CASE ("A note held across a bar line keeps that line uncut", "[model][midi]")
{
    // A pad held from bar 3 into bar 6 (4/4): cut at bar 5 it would be struck
    // again there, so the first piece runs on to bar 9 instead.
    juce::MidiMessageSequence track;
    addNotes (track, 1, { { 0.0, 1.0, 60, 100 }, { 8.0, 12.0, 64, 100 }, { 31.0, 1.0, 67, 100 },
                          { 40.0, 1.0, 60, 100 } });
    track.sort();
    track.updateMatchedPairs();

    const auto imported = readBack ({ track });
    REQUIRE (imported.has_value());

    auto song = Song::create ("Import");
    juce::UndoManager um;
    const auto result = midiio::addToSong (*imported, song, {}, &um);
    REQUIRE (result.generators.size() == 1);

    std::vector<double> starts;

    for (const auto& clip : song.getPlaylist().getClips())
        starts.push_back (clip.getStart());

    std::sort (starts.begin(), starts.end());
    CHECK (starts == std::vector<double> { 0.0, 32.0 });
    CHECK (onsets (soundedBy (song, result.generators.front()))
           == onsets (asSounded ({ { 0.0, 1.0, 60, 100 }, { 8.0, 12.0, 64, 100 }, { 31.0, 1.0, 67, 100 },
                                   { 40.0, 1.0, 60, 100 } })));
}
