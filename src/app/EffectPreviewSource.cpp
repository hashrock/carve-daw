#include "EffectPreviewSource.h"

#include <algorithm>
#include <limits>
#include <optional>

#include <juce_core/juce_core.h>

#include "sync/SongPlugins.h"

namespace carve::app
{

namespace
{
    // How long the song has to stay still before a render: a drag or a run
    // of typing is one edit to the preview, not dozens.
    constexpr std::uint32_t settleMs = 800;

    // What the pictures look at around the playhead (the dynamics graph's
    // second before it plus its detector's warm-up, and its seven seconds
    // after), and the wider stretch rendered for it: the instruments start
    // a few seconds early to settle, and playback runs on a while before
    // the stretch has to be rendered again.
    constexpr double neededBefore = 3.5, neededAfter = 8.5;
    constexpr double renderedBefore = 6.0, renderedAfter = 16.0;

    // One worker for every effect window's previews, at low priority: a
    // preview is made, rendered and let go of there, so the message thread
    // never waits for one. Lives as long as the process.
    juce::ThreadPool& previewThreads()
    {
        static juce::ThreadPool pool (juce::ThreadPoolOptions {}
                                          .withThreadName ("Effect preview")
                                          .withNumberOfThreads (1)
                                          .withDesiredThreadPriority (juce::Thread::Priority::low));
        return pool;
    }
}

// One render, shared by the source and the worker: the source can let go
// of it (a window closed mid-render) and the worker finishes on its own.
struct EffectPreviewSource::Job
{
    std::int64_t key = 0;
    double from = 0.0, to = 0.0;   // seconds asked for
    sync::CorePreview::Request request;

    std::atomic<std::int32_t> cancel { 0 };
    std::atomic<bool> waitingForSingers { false };
    std::atomic<bool> done { false };
    std::optional<sync::CorePreview::Signals> result;   // read once done
    juce::String error;

    void run()
    {
        if (request.hasSingers)
        {
            waitingForSingers = true;
            while (! sync::CorePreview::singersReady (request, 200))
                if (cancel.load() != 0)
                    return finished();
            waitingForSingers = false;
        }

        if (cancel.load() == 0)
            if (auto preview = sync::CorePreview::prepare (request, error))
            {
                if (cancel.load() == 0)
                    result = preview->run (error, from, to, &cancel);
                // Its instruments go here, on this thread, with it.
            }
        finished();
    }

    void finished()  { done = true; }
};

EffectPreviewSource::EffectPreviewSource (Setup s) : setup (std::move (s))
{
    setup.songState.addListener (this);
    startTimer (100);
}

EffectPreviewSource::~EffectPreviewSource()
{
    setup.songState.removeListener (this);
    stopTimer();

    // Never waited for: told to stop, the worker drops it when it does.
    if (job != nullptr)
        job->cancel = 1;
}

std::vector<std::pair<juce::String, juce::String>> EffectPreviewSource::getTracks() const
{
    std::vector<std::pair<juce::String, juce::String>> tracks;
    for (const auto& generator : model::Song (setup.songState).getGenerators())
        tracks.emplace_back (generator.getId(), generator.getName());
    return tracks;
}

void EffectPreviewSource::setOverlay (const juce::String& generatorId)
{
    if (generatorId == setup.overlayTrackId)
        return;

    setup.overlayTrackId = generatorId;
    dirty = true;
    changedAtMs = 0;   // at once: nothing to wait out
    sendChangeMessage();
}

juce::String EffectPreviewSource::getSidechainSource() const
{
    juce::String source;
    sync::forEachEffect (model::Song (setup.songState), [this, &source] (model::Effect effect)
    {
        if (effect.getId() == setup.effectId)
            source = effect.getSidechainSourceId();
    });
    return source;
}

juce::String EffectPreviewSource::getStatus() const
{
    if (job != nullptr)
        return job->waitingForSingers ? TRANS ("Waiting for the singers...") : TRANS ("Rendering the preview...");

    if (error.isNotEmpty())
        return TRANS ("No preview: <error>").replace ("<error>", error);

    return {};
}

void EffectPreviewSource::changed()
{
    dirty = true;
    changedAtMs = juce::Time::getMillisecondCounter();
}

bool EffectPreviewSource::covers (double playhead) const
{
    return signals != nullptr && renderedFrom <= std::max (0.0, playhead - neededBefore)
        && playhead + neededAfter <= renderedTo;
}

void EffectPreviewSource::timerCallback()
{
    // The playhead has left what was rendered, and what is rendering: render
    // around it again.
    const auto playhead = getPlayheadSeconds();
    const auto rendering = job != nullptr && job->from <= std::max (0.0, playhead - neededBefore)
                        && playhead + neededAfter <= job->to;
    if (! dirty && signals != nullptr && ! covers (playhead) && ! rendering)
    {
        dirty = true;
        changedAtMs = 0;
    }

    const auto settled = dirty && juce::Time::getMillisecondCounter() - changedAtMs >= settleMs;
    if (job != nullptr)
    {
        // A render the song has moved on from is stopped, not waited out.
        if (settled)
            job->cancel = 1;
        if (job->done)
            finish();
        return;
    }

    if (settled)
        start();
}

void EffectPreviewSource::start()
{
    dirty = false;

    // Decided by comparing: an edit undone, or one the effect does not hear,
    // leaves the key as it was and the render stands.
    const auto snapshot = setup.songState.createCopy();
    const auto key = sync::effectPreviewKey (snapshot, setup.effectId, setup.overlayTrackId);
    const auto playhead = getPlayheadSeconds();
    if (renderedKey == key && (covers (playhead) || signals == nullptr))
        return;

    auto next = std::make_shared<Job>();
    next->key = key;
    next->from = std::max (0.0, playhead - renderedBefore);
    next->to = playhead + renderedAfter;
    next->request = sync::CorePreview::request (model::Song (snapshot), setup.effectId, setup.overlayTrackId);
    previewThreads().addJob ([next] { next->run(); });
    job = std::move (next);
    sendChangeMessage();
}

void EffectPreviewSource::finish()
{
    const auto finished = std::move (job);
    if (finished->cancel.load() != 0)
    {
        // Stopped for a newer one: the next tick starts it.
        sendChangeMessage();
        return;
    }

    renderedKey = finished->key;
    if (finished->result)
    {
        auto rendered = std::make_shared<plugins::PreviewSignals> (std::move (*finished->result));
        renderedFrom = (double) rendered->start / rendered->sampleRate;
        const auto end = renderedFrom + (double) rendered->input.size() / rendered->sampleRate;
        // Shorter than asked for: the song ends there, so nothing past it
        // needs rendering.
        renderedTo = end < finished->to - 0.01 ? std::numeric_limits<double>::infinity() : end;
        signals = std::move (rendered);
        error.clear();
    }
    else
    {
        signals.reset();
        error = finished->error;
    }
    ++generation;
    sendChangeMessage();
}

} // namespace carve::app
