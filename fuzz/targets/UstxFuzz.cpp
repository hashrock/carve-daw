// An OpenUtau project (.ustx), as Open UST reads one: a YAML reader of our own
// over a file whose lists can nest as deep as its bytes allow, then every
// track of it made a singer in a new song (model::ustsong).
//
// The song that comes out is held to what any song must be, the problems
// findModelProblems knows, and one undo takes it all back.

#include <cmath>

#include "FuzzSupport.h"
#include "model/ModelProblems.h"
#include "model/UstSongImport.h"
#include "voice/Voicebank.h"

using namespace carve;

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    if (size > 64 * 1024)
        return 0;

    const auto project = voice::ust::parseProject (voice::decodeVoicebankText (juce::MemoryBlock (data, size)));

    if (! project)
        return 0;

    CARVE_FUZZ_CHECK (! project->tracks.empty());

    for (const auto& track : project->tracks)
    {
        CARVE_FUZZ_CHECK (! track.notes.empty() && ! track.tempos.empty());

        for (const auto& note : track.notes)
        {
            CARVE_FUZZ_CHECK (note.pitch >= 0 && note.pitch <= 127);
            CARVE_FUZZ_CHECK (std::isfinite (note.start) && note.start >= 0.0);
            CARVE_FUZZ_CHECK (std::isfinite (note.length) && note.length > 0.0);
        }
    }

    model::ustsong::Reading reading;
    reading.parts = project->tracks;

    for (const auto& [beat, bpm] : project->tracks.front().tempos)
        reading.tempos.push_back ({ beat, bpm });

    for (const auto& s : project->signatures)
        reading.signatures.push_back ({ s.beat, s.numerator, s.denominator });

    auto song = model::Song::create ("Fuzz");
    juce::UndoManager um;
    um.beginNewTransaction();
    const auto prepared = model::ustsong::prepare (reading, model::Song::create ("Fuzz"), {}, {});
    model::ustsong::commit (prepared, song, {}, "Backing", &um);

    CARVE_FUZZ_CHECK (song.getNumGenerators() == (int) project->tracks.size() + 1);
    CARVE_FUZZ_CHECK (model::findModelProblems (song).empty());

    um.undo();
    CARVE_FUZZ_CHECK (song.getNumGenerators() == 0);
    return 0;
}
