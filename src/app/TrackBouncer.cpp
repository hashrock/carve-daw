#include "TrackBouncer.h"
#include "AudioDevices.h"

#include "sync/CoreRender.h"
#include "sync/SongPlugins.h"

namespace carve::app
{

TrackBouncer::~TrackBouncer()
{
    onRenderingChanged = nullptr;   // the owner may be going away too
    cancel();
}

juce::String TrackBouncer::start (const model::Generator& generator, juce::Range<double> range, const juce::File& file,
                                  const model::Song& song, std::function<void (const juce::String&)> whenDone)
{
    if (isBouncing())
        return "A bounce is already running";

    if (range.getLength() <= 0.0)
        return "Nothing to bounce - the range is empty";

    if (song.findGroup (generator.getGroupId()))
        return "A track inside a group can't be bounced on its own - bounce the group's members out of it first";

    // A reference track is never in the mix (it is muted whatever its switch).
    if (generator.isMuted() || ! generator.heardInMix())
        return "The track is muted";

    if (formats->getWavFormat() == nullptr)
        return "No audio format available to write with";

    if (! file.getParentDirectory().createDirectory())
        return "Could not create " + file.getParentDirectory().getFullPathName();

    rendering = true;

    if (onRenderingChanged)
        onRenderingChanged (true);

    // A singer's notes are synthesised on worker threads; a render started
    // before they are in has holes where they go.
    sync::waitForVoiceRenders (song, 300000);

    destination = file;
    destination.deleteFile();
    onDone = std::move (whenDone);

    // The track and the return busses (sync::stemTrackIds), none of the
    // master's plugins.
    sync::CoreExportRequest request;
    request.destFile = destination;
    request.sampleRate = AudioDevices::currentSampleRate();
    request.blockSize = AudioDevices::currentBlockSize();
    request.time = range;
    request.tracks = sync::stemTrackIds (song, generator.getId());
    request.useMasterPlugins = false;
    request.checkNodesForAudio = true;   // a silent bounce is a mistake, not a loop
    request.mastering = mastering;

    preroll = sync::applyPreroll (request.destFile, request.time, request.blockSize, request.sampleRate);
    juce::String why;
    renderJob = RenderJob::create (request, song, why, audition);

    if (renderJob == nullptr)
    {
        stop (true);
        return why.isNotEmpty() ? why : juce::String ("Could not build a render graph for the track");
    }

    sync::RenderOutput output;
    output.bitDepth = 24;

    renderThread = renderJob->makeThread (
        [render = preroll, output] (std::function<bool()> shouldStop)
        {
            return sync::finishPreroll (render, output, std::move (shouldStop));
        });
    renderThread->startThread (juce::Thread::Priority::normal);

    startTimerHz (20);
    return {};
}

void TrackBouncer::cancel()
{
    if (isBouncing() || rendering)
        stop (true);
}

void TrackBouncer::stop (bool deleteFile)
{
    stopTimer();

    // The thread first (it is what runs the task), then the task.
    renderThread.reset();
    renderJob.reset();
    rendering = false;

    if (deleteFile)
        destination.deleteFile();

    sync::discardPreroll (preroll);

    if (onRenderingChanged)
        onRenderingChanged (false);
}

void TrackBouncer::timerCallback()
{
    if (renderThread == nullptr || ! renderThread->hasFinished())
        return;

    auto error = renderJob != nullptr ? renderJob->getError() : juce::String();

    if (error.isEmpty())
        error = renderThread->getAfterRenderError();

    if (error.isEmpty() && ! destination.existsAsFile())
        error = "The render produced no file";

    stop (error.isNotEmpty());

    if (auto done = std::exchange (onDone, nullptr))
        done (error);
}

} // namespace carve::app
