// A standard MIDI file, as GeneratorController::importMidiIntoPattern reads
// one: juce::MidiFile's parser, midiio's merge of every track into notes,
// then the notes written into a pattern, every one of which has to land
// inside the model's ranges.

#include <cmath>

#include "FuzzSupport.h"
#include "model/MidiPatternIO.h"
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

    return 0;
}
