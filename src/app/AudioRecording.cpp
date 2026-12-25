#include "AudioRecording.h"

#include "sync/TempoMap.h"

namespace carve::app
{

namespace
{
    // The song further on than the time gone by by this much has been sent
    // there. More than any device's block or a window dragged about.
    constexpr double jumpSeconds = 0.5;
}

AudioRecording::AudioRecording (RecordingInput& i, sync::AudioRecorder& r, juce::PropertiesFile& p, juce::UndoManager& um,
                                model::Song s, Host h)
    : input (i), recorder (r), settings (p), undoManager (um), song (std::move (s)), host (std::move (h))
{
    input.onLost = [this] { inputLost(); };
}

AudioRecording::~AudioRecording()
{
    onChanged = nullptr;
    finish();
    input.onLost = nullptr;
}

void AudioRecording::setSong (model::Song newSong)
{
    finish();
    song = std::move (newSong);
}

std::optional<double> AudioRecording::getStartBeat() const
{
    return state == State::recording ? std::optional (startBeat) : std::nullopt;
}

double AudioRecording::secondsAt (double beat) const  { return sync::TempoMap (song).secondsAt (beat); }

int AudioRecording::getChannels() const              { return juce::jlimit (1, 2, settings.getIntValue (channelsKey, 1)); }
void AudioRecording::setChannels (int channels)      { settings.setValue (channelsKey, juce::jlimit (1, 2, channels)); }
double AudioRecording::getOffsetMs() const           { return juce::jlimit (-500.0, 500.0, settings.getDoubleValue (offsetKey, 0.0)); }
void AudioRecording::setOffsetMs (double ms)         { settings.setValue (offsetKey, juce::jlimit (-500.0, 500.0, ms)); }

std::optional<juce::File> AudioRecording::takeLeftBehind (juce::PropertiesFile& settings)
{
    const auto path = settings.getValue (runningKey);
    if (path.isEmpty())
        return {};
    settings.removeValue (runningKey);
    settings.saveIfNeeded();
    const juce::File file (path);
    return file.existsAsFile() ? std::optional (file) : std::nullopt;
}

void AudioRecording::setMetronome (bool on)
{
    settings.setValue (metronomeKey, on);
    if (state == State::recording)
        host.setMetronome (on);
}

AudioRecording::Ran AudioRecording::lookAtSong()
{
    if (ran == Ran::no)
    {
        const auto moved = secondsAt (host.getPositionBeat()) - secondsAt (startBeat);
        const auto passed = (juce::Time::getMillisecondCounterHiRes() - startMs) * 0.001;
        if (std::abs (moved) > 1.0e-6)
            ran = moved > 0.0 && moved < passed + jumpSeconds ? Ran::yes : Ran::sentElsewhere;
    }
    return ran;
}

void AudioRecording::setState (State next)
{
    if (std::exchange (state, next) != next && onChanged != nullptr)
        onChanged();
}

//==============================================================================
void AudioRecording::start (const juce::String& id)
{
    if (isActive())
        return;
    const auto track = song.findGenerator (id);
    if (! track || ! track->isAudio())
        return;

    trackId = id;
    ++turn;
    setState (State::asking);
    withPermission ([this, asked = turn]
    {
        if (state == State::asking && asked == turn)
            prepare();
    });
}

void AudioRecording::withPermission (std::function<void()> allowed)
{
    const auto refused = [this]
    {
        listening = false;
        if (state == State::asking)
            setState (State::idle);
        else if (onChanged != nullptr)
            onChanged();
        host.tell (TRANS ("Carve cannot use the microphone"),
                   TRANS ("Allow Carve DAW to use the microphone in the system's settings, under Privacy, to record audio."));
    };

    switch (input.getPermission())
    {
        case RecordingInput::Permission::allowed:   allowed(); return;
        case RecordingInput::Permission::denied:    refused(); return;
        case RecordingInput::Permission::undecided: break;
    }

    input.askPermission ([safe = juce::WeakReference (this), then = std::move (allowed), refused] (bool yes)
    {
        if (safe == nullptr)
            return;
        if (yes)
            then();
        else
            refused();
    });
}

bool AudioRecording::openInput()
{
    if (input.isOpen())
        return true;
    if (host.isPlaying() && input.interruptsPlayback())
        host.stop();
    const auto opened = input.open();
    if (opened.failed())
        host.tell (TRANS ("The audio input did not open"), opened.getErrorMessage());
    return opened.wasOk();
}

void AudioRecording::prepare()
{
    if (! openInput())
    {
        setState (State::idle);
        return;
    }

    setState (State::opening);
    // A device that came back at another rate has playback made again for it
    // on the message loop (CorePlayback::handleAsyncUpdate): after that.
    juce::MessageManager::callAsync ([safe = juce::WeakReference (this), asked = turn]
    {
        if (safe != nullptr && safe->state == State::opening && safe->turn == asked)
            safe->run();
    });
}

void AudioRecording::run()
{
    const auto track = song.findGenerator (trackId);
    if (! track || ! input.isOpen())
    {
        finish();
        return;
    }

    sync::AudioRecorder::Setup setup;
    setup.file = host.newFile (track->getName());
    setup.rate = input.getRate();
    setup.numChannels = std::min (getChannels(), std::max (1, input.getNumChannels()));
    setup.alignment = input.getAlignment();
    setup.latencySeconds = input.getLatencySeconds();

    if (const auto started = recorder.start (setup); started.failed())
    {
        finish();
        host.tell (TRANS ("The recording could not be saved"), started.getErrorMessage());
        return;
    }
    settings.setValue (runningKey, setup.file.getFullPathName());
    settings.saveIfNeeded();

    host.setStraightOn (true);
    host.setMetronome (hasMetronome());
    ran = Ran::no;
    if (! host.isPlaying())
        host.play (isCountedIn() ? 1 : 0);
    // Refused, as by a song that did not load, which has said so.
    if (! host.isPlaying())
    {
        finish();
        return;
    }

    startBeat = host.getPositionBeat();
    lastSeconds = secondsAt (startBeat);
    lastMs = startMs = juce::Time::getMillisecondCounterHiRes();
    setState (State::recording);
    startTimerHz (20);
}

//==============================================================================
void AudioRecording::tick()
{
    if (state == State::recording)
    {
        const auto seconds = secondsAt (host.getPositionBeat());
        const auto ms = juce::Time::getMillisecondCounterHiRes();
        const auto moved = seconds - lastSeconds, passed = (ms - lastMs) * 0.001;
        lastSeconds = seconds;
        lastMs = ms;

        const bool wasRunning = ran == Ran::yes;
        const auto now = lookAtSong();
        if (! host.isPlaying())
            finish();
        else if (recorder.hasFailed())
        {
            finish();
            host.tell (TRANS ("The recording stopped"),
                       TRANS ("There may be no room left on the disk. What was recorded until then is on the track."));
        }
        else if (recorder.getSeconds() >= longestSeconds)
        {
            finish();
            host.tell (TRANS ("The recording stopped"),
                       TRANS ("One take is 10 minutes at most. What was recorded until then is on the track."));
        }
        // The song was sent elsewhere: what is played now is not what this
        // take belongs beside.
        else if (now == Ran::sentElsewhere || (wasRunning && std::abs (moved - passed) > jumpSeconds))
            finish();
    }
    else if (state == State::idle)
        letGoOfInput();
}

void AudioRecording::finish()
{
    if (! isActive())
        return;

    ++turn;
    // Ended while it was counted in, there is nothing: the song never ran.
    const bool hasRun = state == State::recording && lookAtSong() == Ran::yes;
    const auto take = recorder.finish();
    settings.removeValue (runningKey);
    if (take)
    {
        host.setStraightOn (false);
        host.setMetronome (false);
    }
    if (take)
    {
        if (hasRun)
            place (*take);
        else
            take->file.deleteFile();   // only what came in before a song that never ran
    }

    setState (State::idle);
    letGoOfInput();
}

void AudioRecording::place (const sync::AudioRecorder::Take& take)
{
    const auto startSeconds = secondsAt (startBeat);
    auto where = sync::placeTake (take, startSeconds, getOffsetMs() * 0.001);
    // Nothing to place it by, from a device that does not say. It is still
    // what was played along with the song: where that began, for the player
    // to move.
    if (! where && ! take.songAtStart
        && secondsAt (host.getPositionBeat()) - startSeconds >= model::AudioClip::minLengthSeconds - 1.0e-6)
        where = sync::TakePlacement { startSeconds, 0.0, take.seconds };
    if (! where)
        return;

    undoManager.beginNewTransaction (TRANS ("Record audio"));
    const sync::TempoMap tempo (song);
    const auto start = tempo.beatAt (where->startSeconds), end = tempo.beatAt (where->startSeconds + where->lengthSeconds);

    // Never over what the track already holds, and never lost for want of a
    // place: a track of its own then.
    auto track = song.findGenerator (trackId);
    auto playlist = song.getPlaylist();
    bool isFree = track.has_value();
    if (track)
        for (const auto& clip : playlist.getAudioClips())
        {
            if (clip.getGeneratorId() != trackId)
                continue;
            const auto from = tempo.secondsAt (clip.getStart());
            isFree = isFree && (tempo.beatAt (from + clip.getLengthSeconds()) <= start + 1.0e-6 || clip.getStart() >= end - 1.0e-6);
        }
    if (! isFree)
        track = song.addGenerator (track ? track->getName() : TRANS ("Recording"), model::Generator::audioType, &undoManager);

    auto clip = playlist.addAudioClip (*track, take.file, start, where->lengthSeconds, &undoManager);
    clip.setOffsetSeconds (where->offsetSeconds, &undoManager);
    undoManager.beginNewTransaction();

    if (take.lostSeconds > 0.0)
        host.tell (TRANS ("Some of the recording is missing"),
                   TRANS ("The disk was too slow for a moment. There is silence in its place, and the rest is where it was played."));
}

//==============================================================================
void AudioRecording::setListening (bool shouldListen)
{
    if (std::exchange (listening, shouldListen) == shouldListen)
        return;

    if (! shouldListen)
    {
        letGoOfInput();
        return;
    }

    withPermission ([this]
    {
        if (! listening)
            return;
        listening = openInput();
        if (onChanged != nullptr)
            onChanged();
    });
}

void AudioRecording::inputLost()
{
    const bool wasTaking = isActive();
    listening = false;
    finish();
    letGoOfInput();
    if (wasTaking)
        host.tell (TRANS ("The recording stopped"),
                   TRANS ("The audio input or output changed. What was recorded until then is on the track."));
}

void AudioRecording::letGoOfInput()
{
    if (listening || isActive() || ! input.isOpen())
    {
        if (! isActive())
            stopTimer();
        return;
    }
    // Closed when the song stops: tick() asks again.
    if (input.interruptsPlayback() && host.isPlaying())
    {
        startTimerHz (20);
        return;
    }
    stopTimer();
    input.close();
    if (onChanged != nullptr)
        onChanged();
}

} // namespace carve::app
