// A UTAU sequence (.ust), as GeneratorController::importUstIntoPattern reads
// one: the bytes decoded the way voicebank text is (Shift_JIS or UTF-8),
// parsed, then written into a UTAU singer's pattern -- notes, lyrics, timing
// offsets against an oto.ini, and the Mode2 pitch and vibrato drawn as the
// singer's pitch curve.
//
// What comes out is held to the model's ranges: every note inside them, the
// drawn pitch finite and in beat order, the pattern long enough to hold what
// was imported. And to the import's own report: as many notes as it says.

#include <cmath>

#include "FuzzSupport.h"
#include "model/Singing.h"
#include "model/SongModel.h"
#include "model/UstImport.h"
#include "voice/Voicebank.h"

using namespace carve;

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    if (size > 256 * 1024)
        return 0;

    juce::MemoryBlock bytes (data, size);
    const auto ust = voice::ust::parse (voice::decodeVoicebankText (bytes));

    if (! ust)
        return 0;

    CARVE_FUZZ_CHECK (! ust->notes.empty());
    CARVE_FUZZ_CHECK (! ust->tempos.empty() && ust->getTempo() > 0.0);

    for (const auto& note : ust->notes)
    {
        CARVE_FUZZ_CHECK (note.pitch >= 0 && note.pitch <= 127);
        CARVE_FUZZ_CHECK (note.length > 0.0);

        const auto startMs = ust->msAt (note.start);
        const auto lengthMs = ust->msAt (note.start + note.length) - startMs;
        (void) ust->beatAt (startMs);

        for (auto ms : { 0.0, lengthMs * 0.5, lengthMs })
        {
            (void) voice::ust::pitchOffsetAt (note, ms);
            (void) voice::ust::vibratoAt (note, lengthMs, ms);
        }
    }

    // Into a singer's pattern, as the import does: with the song's tempo and
    // an oto.ini to read the UST's timing against (here, one that has every
    // lyric, at made-up but plausible values).
    auto song = model::Song::create ("Fuzz");
    juce::UndoManager um;
    auto singer = song.addGenerator ("Singer", model::Generator::utauType, &um);
    auto pattern = singer.createPattern (&um, 4.0);

    voice::ust::ApplyOptions options;
    const auto style = singer.getVoiceStyle();
    options.voice = { style.vibrato, style.vibratoRate, style.portamento };
    options.songMsPerBeat = 60000.0 / song.getTempoAt (0.0);
    options.beatsPerBar = 4.0;
    options.otoTiming = [] (const juce::String& lyric, const juce::String& previous, int pitch)
        -> std::optional<std::pair<double, double>>
    {
        if (lyric.length() > 3)
            return std::nullopt;

        return std::pair { 40.0 + previous.length() * 10.0 + pitch % 7, 20.0 };
    };

    const auto result = voice::ust::applyToPattern (*ust, pattern, options, &um);

    CARVE_FUZZ_CHECK (result.numNotes == (int) ust->notes.size());
    CARVE_FUZZ_CHECK (pattern.getNumNotes() == result.numNotes);
    CARVE_FUZZ_CHECK (std::isfinite (pattern.getLengthBeats()));
    CARVE_FUZZ_CHECK (pattern.getLengthBeats() + 1.0e-6 >= ust->lengthBeats);

    for (const auto& note : pattern.getNotes())
    {
        CARVE_FUZZ_CHECK (std::isfinite (note.getStart()) && note.getStart() >= 0.0);
        CARVE_FUZZ_CHECK (std::isfinite (note.getLength()) && note.getLength() >= model::Note::minLengthBeats);
        CARVE_FUZZ_CHECK (note.getPitch() >= 0 && note.getPitch() <= 127);
        CARVE_FUZZ_CHECK (note.getVelocity() >= 1 && note.getVelocity() <= 127);

        for (int i = 0; i < model::Note::numSingParams; ++i)
        {
            const auto param = (model::Note::SingParam) i;
            const auto value = note.getSingParam (param);
            CARVE_FUZZ_CHECK (value >= model::Note::minSingParam (param) && value <= model::Note::maxSingParam (param));
        }
    }

    for (const auto controller : { model::Pattern::Controller::singPitch, model::Pattern::Controller::singDynamics })
    {
        const auto points = pattern.getControllerPoints (controller);

        for (size_t i = 0; i < points.size(); ++i)
        {
            CARVE_FUZZ_CHECK (std::isfinite (points[i].beat) && std::isfinite (points[i].value));

            if (i > 0)
                CARVE_FUZZ_CHECK (points[i].beat >= points[i - 1].beat);
        }
    }

    // And undone, as the import's one transaction would be: back to empty.
    while (um.canUndo())
        um.undo();

    return 0;
}
