#include "MidiInputController.h"

#include "DrumPadGrid.h"
#include "sync/EngineIds.h"

namespace carve::app
{

namespace
{
    // Shorter than this is a mistake rather than a note: the same floor the
    // model puts under a drawn one.
    constexpr double minNoteLengthBeats = model::Note::minLengthBeats;

    // The physical MIDI inputs this app has already offered to switch on,
    // kept beside the rest of the app's settings (see EngineSetup.h). It is
    // what tells "a keyboard nobody has ever seen" from "a keyboard somebody
    // switched off".
    constexpr const char* seenMidiInputsKey = "midiInputsSeen";

    // Plenty for a phrase, and a bound on a session spent noodling.
    constexpr size_t maxPlayedNotes = 4096;

    // The take's transaction, by name: how writeNote tells whether it is
    // still the current one.
    constexpr const char* recordTransactionName = "Record MIDI";

    int toVelocity (float normalised)
    {
        return juce::jlimit (1, 127, juce::roundToInt (normalised * 127.0f));
    }
} // namespace

MidiInputController::MidiInputController (te::Engine& engineToUse, te::Edit& editToUse,
                                          model::Song songToUse, juce::UndoManager& um)
    : engine (engineToUse), edit (editToUse), song (std::move (songToUse)), undoManager (um)
{
    engine.getDeviceManager().addChangeListener (this);
    refreshDevices();
    typing.state.addListener (this);

    // Slow: this is here to notice the transport stopping under a recording,
    // not to follow the playhead.
    startTimer (200);
}

MidiInputController::~MidiInputController()
{
    stopTimer();
    cancelPendingUpdate();
    engine.getDeviceManager().removeChangeListener (this);
    stopListening();
    typing.state.removeListener (this);
}

void MidiInputController::setSong (model::Song newSong)
{
    // Nothing recorded into the old song's patterns from here on, and no
    // note left hanging on its way out -- the queued ones included, which
    // would otherwise start on the new song's generator and end nowhere.
    handlePendingEvents();
    finishHeldNotes (lastPlayheadBeat);
    setRecording (false);

    song = std::move (newSong);
}

void MidiInputController::setTarget (const juce::String& generatorId, const juce::String& patternId)
{
    handlePendingEvents();

    if (generatorId != targetGeneratorId)
    {
        // The A key on the kick for a drum generator, on middle C otherwise
        // (the type table says which).
        const auto generator = song.findGenerator (generatorId);
        typing.setHomeNote (generator ? generator->getTypeInfo().typingHomeNote : 60);
    }

    targetGeneratorId = generatorId;
    targetPatternId = patternId;
}

void MidiInputController::setPatternMode (bool shouldUsePatternMode)
{
    patternMode = shouldUsePatternMode;
}

void MidiInputController::setRecording (bool shouldRecord)
{
    if (recording == shouldRecord)
        return;

    recording = shouldRecord;

    if (recording)
    {
        // One transaction for the take, so undo takes the pass rather than
        // the last note of it (see writeNote for when it cannot be one).
        undoManager.beginNewTransaction (recordTransactionName);
    }
    else
    {
        finishHeldNotes (lastPlayheadBeat);
    }

    if (onRecordingChanged != nullptr)
        onRecordingChanged (recording);
}

//==============================================================================
// Devices

void MidiInputController::changeListenerCallback (juce::ChangeBroadcaster*)
{
    refreshDevices();
}

void MidiInputController::refreshDevices()
{
    auto wanted = engine.getDeviceManager().getMidiInDevices();

    // Physical devices only. A virtual one (tracktion's "all MIDI ins") never
    // sees the driver callback that feeds a keyboard state, so listening to
    // it would be listening to nothing -- and listening to both would record
    // every note twice.
    std::erase_if (wanted, [] (const std::shared_ptr<te::MidiInputDevice>& device)
    {
        return device == nullptr
                || device->getDeviceType() != te::InputDevice::physicalMidiDevice;
    });

    // A device the app has never seen is switched on, once. Opening a MIDI
    // input is not the audio input this app deliberately leaves shut (see
    // EngineSetup.h) -- a different driver and a different bug -- and a
    // keyboard just plugged in should play without a trip to the settings.
    // After that the setting is the user's: Settings > MIDI input turns them
    // off and on, and this follows.
    auto& properties = engine.getPropertyStorage().getPropertiesFile();
    auto seen = juce::StringArray::fromTokens (properties.getValue (seenMidiInputsKey), "\n", "");
    bool seenChanged = false;

    for (auto& device : wanted)
    {
        if (seen.contains (device->getDeviceID()))
            continue;

        seen.add (device->getDeviceID());
        seenChanged = true;

        if (! device->isEnabled())
            device->setEnabled (true);   // asks the engine for a rescan, asynchronously
    }

    if (seenChanged)
        properties.setValue (seenMidiInputsKey, seen.joinIntoString ("\n"));

    // Only the ones that are on: a device switched off in the settings is one
    // this must not be holding a listener on.
    std::erase_if (wanted, [] (const std::shared_ptr<te::MidiInputDevice>& device)
    {
        return ! device->isEnabled();
    });

    std::vector<const juce::MidiKeyboardState*> dropped;

    for (auto& device : listeningTo)
    {
        if (std::find (wanted.begin(), wanted.end(), device) == wanted.end())
        {
            device->keyboardState.removeListener (this);
            dropped.push_back (&device->keyboardState);
        }
    }

    for (auto& device : wanted)
        if (std::find (listeningTo.begin(), listeningTo.end(), device) == listeningTo.end())
            device->keyboardState.addListener (this);

    listeningTo = std::move (wanted);

    // A key still down on a device switched off or unplugged will never be
    // heard coming up, so its note is ended here or not at all.
    if (! dropped.empty())
        releaseHeldFrom (dropped);
}

void MidiInputController::stopListening()
{
    for (auto& device : listeningTo)
        device->keyboardState.removeListener (this);

    listeningTo.clear();
}

//==============================================================================
// The MIDI thread

void MidiInputController::handleNoteOn (juce::MidiKeyboardState* source, int midiChannel, int midiNoteNumber, float velocity)
{
    push ({ true, midiNoteNumber, toVelocity (velocity), juce::Time::getMillisecondCounterHiRes(), source, midiChannel });
}

void MidiInputController::handleNoteOff (juce::MidiKeyboardState* source, int midiChannel, int midiNoteNumber, float)
{
    push ({ false, midiNoteNumber, 0, juce::Time::getMillisecondCounterHiRes(), source, midiChannel });
}

void MidiInputController::push (Event event)
{
    {
        const juce::ScopedLock sl (eventLock);

        // A cap, because this queue is drained by the message thread and the
        // message thread can be busy: a stuck note is better than unbounded
        // growth behind a modal dialog.
        if (events.size() > 256)
            return;

        events.push_back (event);
    }

    triggerAsyncUpdate();
}

//==============================================================================
// The message thread

void MidiInputController::handleAsyncUpdate()
{
    std::vector<Event> pending;

    {
        const juce::ScopedLock sl (eventLock);
        pending.swap (events);
    }

    handleEvents (pending);
}

void MidiInputController::handleEvents (const std::vector<Event>& pending)
{
    if (pending.empty())
        return;

    const auto playhead = currentPlayheadSeconds();
    const auto nowMs = juce::Time::getMillisecondCounterHiRes();

    for (const auto& event : pending)
        handleEvent (event, nowMs, playhead);
}

double MidiInputController::currentPlayheadSeconds()
{
    if (otherEngine != nullptr)
        return otherEngine->getPlayheadSeconds();

    if (auto* context = edit.getCurrentPlaybackContext(); context != nullptr && edit.getTransport().isPlaying())
        return context->getPosition().inSeconds();

    return -1.0;
}

void MidiInputController::handleEvent (const Event& event, double nowMs, double playheadSeconds)
{
    const bool rolling = playheadSeconds >= 0.0;

    // Back to where it was played: the playhead as it is now, less however
    // long the event waited to be looked at.
    const auto seconds = playheadSeconds - (nowMs - event.wallClockMs) * 0.001;
    const auto beat = rolling
                          ? edit.tempoSequence.toBeats (te::TimePosition::fromSeconds (juce::jmax (0.0, seconds))).inBeats()
                          : lastPlayheadBeat;

    if (rolling)
        lastPlayheadBeat = beat;

    const auto captureBeat = captureClock (event.wallClockMs,
                                           edit.tempoSequence.getBpmAt (edit.tempoSequence.toTime (te::BeatPosition::fromBeats (beat))));

    // The press this ends: the same key of the same keyboard. A note-on can
    // end one too. A MidiKeyboardState reports every note-on, even for a key
    // it already has down -- two typed keys an octave apart reach the same
    // note, and the on-screen keyboard plays into the typing keyboard's state
    // -- but keeps one bit per key, so it reports only one release. The
    // second press ends the first, as far as the state is concerned, and so
    // here too: kept, the first would take the next release of its pitch,
    // and send that note-off to wherever it had gone.
    const auto press = std::find_if (held.begin(), held.end(), [&] (const Held& h)
    {
        return h.source == event.source && h.channel == event.channel && h.pitch == event.pitch;
    });

    if (press != held.end())
        release (press, beat, captureBeat);
    else if (! event.isNoteOn)
        sound (currentTarget(), event.pitch, 0, false);   // a press from before this listened

    if (event.isNoteOn)
    {
        sound (currentTarget(), event.pitch, event.velocity, true);
        held.push_back ({ event.source, event.channel, event.pitch, event.velocity, beat, recording && rolling,
                          captureBeat, rolling ? std::optional (song.toBarsAndBeats (beat).beat) : std::nullopt,
                          currentTarget() });
    }
}

void MidiInputController::release (std::vector<Held>::iterator press, double endBeat, double captureEndBeat)
{
    // A release goes where its press went.
    sound (press->target, press->pitch, 0, false);

    if (press->recorded)
        writeNote (*press, endBeat);

    // Dropped a quarter at a time, so a long session at the cap is not
    // shifting the whole buffer on every note.
    if (played.size() >= maxPlayedNotes)
        played.erase (played.begin(), played.begin() + (std::ptrdiff_t) (maxPlayedNotes / 4));

    // Releases come almost in order of the starts, so this lands at or near
    // the end.
    const model::capture::PlayedNote note { press->captureBeat, captureEndBeat, press->pitch, press->velocity, press->barPhase };
    played.insert (std::upper_bound (played.begin(), played.end(), note,
                                     [] (const auto& a, const auto& b) { return a.startBeat < b.startBeat; }),
                   note);

    held.erase (press);
}

void MidiInputController::releaseHeldFrom (const std::vector<const juce::MidiKeyboardState*>& sources)
{
    // What those keyboards sent before they went comes first, so a press
    // still in the queue is not left behind to be held for ever.
    handleAsyncUpdate();

    std::vector<Event> releases;
    const auto nowMs = juce::Time::getMillisecondCounterHiRes();

    for (const auto& h : held)
        if (std::find (sources.begin(), sources.end(), h.source) != sources.end())
            releases.push_back ({ false, h.pitch, 0, nowMs, h.source, h.channel });

    handleEvents (releases);
}

//==============================================================================
void MidiInputController::timerCallback()
{
    if (! recording)
        return;

    if (const auto seconds = currentPlayheadSeconds(); seconds >= 0.0)
    {
        lastPlayheadBeat = edit.tempoSequence.toBeats (te::TimePosition::fromSeconds (seconds)).inBeats();
        return;
    }

    // The transport stopped under the recording -- by the stop button, or by
    // running off the end of a song that is not looping.
    setRecording (false);
}

//==============================================================================
void MidiInputController::sound (const Target& target, int pitch, int velocity, bool noteOn)
{
    if (otherEngine != nullptr)
        return otherEngine->playLive (target.generatorId, pitch, noteOn ? velocity : 0);

    auto* track = sync::findGeneratorTrack (edit, target.generatorId);

    if (track == nullptr)
        return;

    // Live MIDI needs somewhere to go: there is no playback context until the
    // transport has been started once.
    edit.getTransport().ensureContextAllocated();

    // Not playGuideNote: that one keeps a list of what it started and can only
    // end the lot of them at once, which is no way to play a keyboard. This is
    // the path underneath it, one message per key, so notes end as they are
    // let go and holding one chord while playing another works.
    track->injectLiveMidiMessage (noteOn ? juce::MidiMessage::noteOn (1, pitch, (juce::uint8) velocity)
                                         : juce::MidiMessage::noteOff (1, pitch),
                                  {});
}

//==============================================================================
std::optional<MidiInputController::Destination> MidiInputController::destinationFor (const Target& target,
                                                                                    double editBeat) const
{
    const auto generator = song.findGenerator (target.generatorId);

    if (! generator)
        return {};

    if (target.patternMode)
    {
        const auto pattern = generator->findPattern (target.patternId);

        if (! pattern)
            return {};

        const auto length = pattern->getLengthBeats();

        if (length <= 0.0)
            return {};

        // Pattern mode starts every pattern at beat zero and repeats it to
        // fill the audition loop, so the pattern's own time is the transport's
        // wrapped into it.
        return Destination { *pattern, std::fmod (juce::jmax (0.0, editBeat), length), length, 0 };
    }

    for (const auto& clip : song.getPlaylist().getClips())
    {
        if (clip.getGeneratorId() != target.generatorId)
            continue;

        const auto pattern = generator->findPattern (clip.getPatternId());

        if (! pattern)
            continue;

        const auto patternLength = pattern->getLengthBeats();
        const auto start = clip.getStart();
        const auto end = start + clip.getLength (patternLength);

        if (editBeat < start || editBeat >= end || patternLength <= 0.0)
            continue;

        // A placement longer than its pattern repeats it, so the offset wraps
        // the same way pattern mode's does. The transpose comes back off: the
        // note is written as the pattern's, and the placement puts it back up
        // where it was played.
        return Destination { *pattern, std::fmod (editBeat - start, patternLength),
                             patternLength, clip.getTranspose() };
    }

    // Nothing of this generator's is playing here. Dropping the note is the
    // only honest answer: there is no pattern for it to be in.
    return {};
}

void MidiInputController::writeNote (const Held& note, double endBeat)
{
    auto destination = destinationFor (note.target, note.startBeat);

    if (! destination)
        return;

    auto length = endBeat - note.startBeat;

    // Held across the loop, so the end came back round before the start.
    if (length <= 0.0)
        length += destination->patternLength;

    length = juce::jlimit (minNoteLengthBeats, destination->patternLength, length);

    const auto pitch = juce::jlimit (0, 127, note.pitch - destination->transpose);

    // Into the take's transaction -- unless something else has opened one of
    // its own since (a fader moved mid-take, an undo). The note then starts
    // the take's next transaction rather than joining that one, where ⌘Z on
    // the fader would have taken it too. A take interrupted that way is more
    // than one ⌘Z; it cannot be one without writing the notes outside the
    // undo manager, which the history (it finds children by index) does not
    // survive.
    if (undoManager.getCurrentTransactionName() != recordTransactionName)
        undoManager.beginNewTransaction (recordTransactionName);

    destination->pattern.addNote (destination->beat, length, pitch, note.velocity, &undoManager);
}

void MidiInputController::finishHeldNotes (double endBeat)
{
    // The keys may well still be down, and a key still down is still a note
    // being played: what ends here is only the recording of it. The release
    // that follows still sounds, because sounding does not go through this
    // list at all.
    for (auto& note : held)
    {
        if (note.recorded)
            writeNote (note, endBeat);

        note.recorded = false;
    }
}

//==============================================================================
// Capture

double MidiInputController::captureClock (double wallClockMs, double bpm)
{
    if (captureWallClockMs >= 0.0)
        captureBeatNow += juce::jmax (0.0, wallClockMs - captureWallClockMs) / 60000.0 * bpm;

    captureWallClockMs = wallClockMs;
    return captureBeatNow;
}

} // namespace carve::app
