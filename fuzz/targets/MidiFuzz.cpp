// A standard MIDI file, as GeneratorController::importMidiIntoPattern reads
// one: juce::MidiFile's parser, midiio's merge of every track into notes,
// then the notes written into a pattern, every one of which has to land
// inside the model's ranges. Then the same bytes as MainComponent's Import
// MIDI as Song reads them: a part per channel of each track, each cut into
// pieces and folded (midiio::addToSong), leaving a song with nothing wrong
// in it.

#include <cmath>

#include "FuzzSupport.h"
#include "model/MidiPatternIO.h"
#include "model/MidiSongImport.h"
#include "model/ModelProblems.h"
#include "model/SongModel.h"

using namespace carve;
using namespace carve::model;

namespace
{

void checkNotesInRange (const Pattern& pattern)
{
    for (const auto& note : pattern.getNotes())
    {
        CARVE_FUZZ_CHECK (std::isfinite (note.getStart()) && note.getStart() >= 0.0);
        CARVE_FUZZ_CHECK (std::isfinite (note.getLength()) && note.getLength() >= Note::minLengthBeats);
        CARVE_FUZZ_CHECK (note.getPitch() >= Note::lowestMidiNote && note.getPitch() <= Note::highestMidiNote);
        CARVE_FUZZ_CHECK (note.getVelocity() >= Note::quietestVelocity && note.getVelocity() <= Note::loudestVelocity);
    }
}

void importAsSong (const std::uint8_t* data, size_t size)
{
    juce::MemoryInputStream stream (data, size, false);
    const auto imported = midiio::readSong (stream, "Fuzz");

    if (! imported)
        return;

    size_t numNotes = 0;

    for (const auto& part : imported->parts)
    {
        CARVE_FUZZ_CHECK (part.channel >= 1 && part.channel <= 16);
        CARVE_FUZZ_CHECK (! part.notes.empty());
        numNotes += part.notes.size();

        for (const auto& note : part.notes)
            CARVE_FUZZ_CHECK (imported->lengthBeats + 1.0e-9 >= note.start + note.length);
    }

    // The same limit as above, for the same reason; and a file that changes
    // tempo or signature on every tick is the song's lists' speed too.
    if (numNotes > 20000 || imported->tempos.size() > 2000 || imported->signatures.size() > 2000)
        return;

    auto song = Song::create ("Fuzz");
    juce::UndoManager um;
    um.beginNewTransaction();
    const auto result = midiio::addToSong (*imported, song, {}, &um);

    CARVE_FUZZ_CHECK (result.generators.size() == imported->parts.size());
    CARVE_FUZZ_CHECK (findModelProblems (song).empty());

    for (const auto& generator : result.generators)
        for (const auto& pattern : generator.getPatterns())
        {
            CARVE_FUZZ_CHECK (std::isfinite (pattern.getLengthBeats()));
            checkNotesInRange (pattern);
        }

    um.undo();
    CARVE_FUZZ_CHECK (song.getNumGenerators() == 0);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    if (size > 256 * 1024)
        return 0;

    juce::MemoryInputStream stream (data, size, false);
    const auto imported = midiio::read (stream, "Fuzz");

    if (! imported)
        return 0;

    CARVE_FUZZ_CHECK (imported->numTracks > 0);
    CARVE_FUZZ_CHECK (! std::isnan (imported->lengthBeats));

    for (const auto& note : imported->notes)
    {
        CARVE_FUZZ_CHECK (note.start >= 0.0 && note.length > 0.0);
        CARVE_FUZZ_CHECK (imported->lengthBeats + 1.0e-9 >= note.start + note.length);
    }

    // A pattern would take a long time to fill with a hundred thousand
    // notes, and that is the UndoManager's speed, not the import's.
    if (imported->notes.size() > 20000)
        return 0;

    auto song = Song::create ("Fuzz");
    juce::UndoManager um;
    auto generator = song.addGenerator ("Keys", Generator::samplerType, &um);
    auto pattern = generator.createPattern (&um, 4.0);

    midiio::applyToPattern (*imported, pattern, 4.0, &um);

    CARVE_FUZZ_CHECK (pattern.getNumNotes() == (int) imported->notes.size());
    CARVE_FUZZ_CHECK (std::isfinite (pattern.getLengthBeats()));
    checkNotesInRange (pattern);

    importAsSong (data, size);
    return 0;
}
