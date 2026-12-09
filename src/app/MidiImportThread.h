#pragma once

#include <atomic>
#include <functional>
#include <optional>

#include <juce_events/juce_events.h>

#include "model/MidiSongImport.h"

namespace carve::app
{

//==============================================================================
// Reads a MIDI file and builds it as a song (model::midiio::prepare) on a
// thread of its own, so a big file does not stop the app while it is cut up
// and folded. The work happens in a song nothing else holds; onDone, on the
// message thread, gets what was built for the caller to commit -- or nothing
// read, if the file could not be.
class MidiImportThread : private juce::Thread
{
public:
    struct Outcome
    {
        juce::File file;
        std::optional<model::midiio::ImportedSong> imported;    // nullopt: not a MIDI file
        std::optional<model::midiio::PreparedImport> prepared;  // only with parts to place
    };

    MidiImportThread (juce::File fileToRead, model::Song scratchToBuildIn, model::midiio::SongImportOptions optionsToUse,
                      std::function<void (Outcome)> onDoneToCall)
        : juce::Thread ("Carve MIDI Import"),
          file (std::move (fileToRead)),
          scratch (std::move (scratchToBuildIn)),
          options (optionsToUse),
          onDone (std::move (onDoneToCall))
    {
        startThread();
    }

    // Stops between parts; prepare's parts are short next to the whole file,
    // so this is not a long wait even on quitting mid-import.
    ~MidiImportThread() override
    {
        stopThread (-1);
    }

    bool isRunning() const  { return isThreadRunning(); }

    // The file being read, and how much of it is built: 0 while it is read,
    // then the share of its parts done. From any thread.
    const juce::File& getFile() const  { return file; }
    float getProgress() const          { return progress.load(); }

private:
    void run() override
    {
        Outcome outcome;
        outcome.file = file;
        outcome.imported = model::midiio::readSongFile (file);

        if (outcome.imported && ! outcome.imported->parts.empty() && ! threadShouldExit())
            outcome.prepared = model::midiio::prepare (*outcome.imported, scratch, options,
                                                       [this] { return threadShouldExit(); },
                                                       [this] (int done, int numParts)
                                                       {
                                                           progress = (float) done / (float) juce::jmax (1, numParts);
                                                       });

        if (threadShouldExit())
            return;

        // onDone is called on the message thread; it may destroy this, which
        // waits for run() to return -- which it has, by then.
        juce::MessageManager::callAsync ([done = onDone, result = std::move (outcome)]() mutable
        {
            done (std::move (result));
        });
    }

    const juce::File file;
    model::Song scratch;
    const model::midiio::SongImportOptions options;
    const std::function<void (Outcome)> onDone;
    std::atomic<float> progress { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiImportThread)
};

} // namespace carve::app
