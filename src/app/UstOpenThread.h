#pragma once

#include <algorithm>
#include <functional>
#include <optional>
#include <vector>

#include <juce_events/juce_events.h>

#include "AppFiles.h"
#include "Localisation.h"
#include "model/UstSongImport.h"
#include "voice/SingerMatch.h"

namespace carve::app
{

//==============================================================================
// Reads a UST and what came with it, unpacks the backing and builds the
// singers (model::ustsong), each with the voicebank it names if that is here, on a thread of its own, as MidiImportThread does
// for a MIDI file: a backing is tens of megabytes, and the voicebank the notes
// are timed against can take seconds to read. onDone, on the message thread,
// gets what there is to put in a song.
class UstOpenThread : private juce::Thread
{
public:
    // Where a part's singer is looked for, the first place first, and what
    // sings when it is not there.
    struct Voicebanks
    {
        juce::Array<juce::File> places;
        juce::File otherwise;
    };

    struct Outcome
    {
        juce::Array<juce::File> files;
        model::ustsong::Reading reading;
        std::optional<model::ustsong::Prepared> prepared;   // only with parts to place
        juce::File backing;                                 // none came along, or none could be unpacked
        std::vector<model::ustsong::Voice> voices;          // a part's each
    };

    UstOpenThread (juce::Array<juce::File> filesToRead, Voicebanks voicebanksToUse, std::function<void (Outcome)> onDoneToCall)
        : juce::Thread ("Carve UST"),
          files (std::move (filesToRead)),
          voicebanks (std::move (voicebanksToUse)),
          onDone (std::move (onDoneToCall))
    {
        startThread();
    }

    // Stops between its steps, each short next to the whole.
    ~UstOpenThread() override  { stopThread (-1); }

    const juce::File& getFile() const  { return files.getReference (0); }

private:
    void run() override
    {
        Outcome outcome;
        outcome.files = files;
        outcome.reading = model::ustsong::read (files);

        if (! outcome.reading.parts.empty() && ! threadShouldExit())
        {
            if (! outcome.reading.backings.empty())
                outcome.backing = model::ustsong::unpack (outcome.reading.backings.front(), appfiles::unpackedBackings())
                                      .value_or (juce::File());

            if (threadShouldExit())
                return;

            const auto& parts = outcome.reading.parts;
            const bool anySinger = std::any_of (parts.begin(), parts.end(), [] (const auto& part) { return part.singer.isNotEmpty(); });
            const auto here = anySinger ? voice::singers::findVoicebanks (voicebanks.places, [this] { return threadShouldExit(); })
                                        : std::vector<juce::File>();

            if (threadShouldExit())
                return;

            outcome.voices = model::ustsong::chooseVoices (outcome.reading, here, voicebanks.otherwise);
            outcome.prepared = model::ustsong::prepare (outcome.reading, model::Song::create ("Untitled"), outcome.voices);
        }

        if (threadShouldExit())
            return;

        // onDone may destroy this, which waits for run() to return -- which
        // it has, by then.
        juce::MessageManager::callAsync ([done = onDone, result = std::move (outcome)]() mutable { done (std::move (result)); });
    }

    const juce::Array<juce::File> files;
    const Voicebanks voicebanks;
    const std::function<void (Outcome)> onDone;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UstOpenThread)
};

} // namespace carve::app
