#include "EffectPreviewSource.h"

#include <algorithm>
#include <limits>
#include <optional>

#include <juce_core/juce_core.h>

#include "EffectPreviewGraphs.h"
#include "sync/SongPlugins.h"

namespace carve::app
{

namespace
{
    // How long the song has to stay still before a render: a drag or a run
    // of typing is one edit to the preview, not dozens.
    constexpr std::uint32_t settleMs = 800;

    // A dynamics graph reads its half bar (plugins::dynamicsWindowAt) and
    // the detector's warm-up before it. A render starts this much earlier
    // still, for the instruments to settle (a note struck before the render
    // starts is not heard), and runs on this far past the window, so
    // playback crosses a few half bars before it has to render again. It
    // renders again while the window still has this much rendered ahead,
    // so the next one is usually ready when the window jumps.
    constexpr double settleSeconds = 1.0;
    constexpr double renderedAhead = 3.0;
    constexpr double neededAhead = 1.0;

    // What the EQ's picture reads: the spectrogram's bar (SpectrogramPreview),
    // with the EQ's own warm-up before it. A render runs on this far past the bar, so
    // playback crosses a few bars before it has to render again, and renders
    // again while the bar still has neededAhead rendered after it.
    constexpr double spectrumRenderedAhead = 6.0;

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

void EffectPreviewSource::setWanted (bool wanted)
{
    if (wanted == isTimerRunning())
        return;

    if (wanted)
    {
        // What changed meanwhile was noted (changed()); the playhead and the
        // audition are looked at on the first tick.
        startTimer (100);
        return;
    }

    stopTimer();
    if (job != nullptr)
    {
        job->cancel = 1;
        job.reset();
        dirty = true;
        changedAtMs = 0;
    }
    sendChangeMessage();
}

void EffectPreviewSource::changed()
{
    tempoMap.reset();
    dirty = true;
    changedAtMs = juce::Time::getMillisecondCounter();
}

const sync::TempoMap& EffectPreviewSource::tempo() const
{
    if (tempoMap == nullptr)
        tempoMap = std::make_unique<const sync::TempoMap> (model::Song (setup.songState));
    return *tempoMap;
}

double EffectPreviewSource::beatAt (double seconds) const
{
    return tempo().beatAt (seconds);
}

double EffectPreviewSource::secondsAt (double beat) const
{
    return tempo().secondsAt (beat);
}

plugins::BeatGrid::Bar EffectPreviewSource::barAt (double beat) const
{
    const model::Song song (setup.songState);
    const auto at = song.toBarsAndBeats (beat);
    const auto start = beat - at.beat;
    return { at.bar, start, song.getTimeSigAt (start).getBeatsPerBar() };
}

EffectPreviewSource::Span EffectPreviewSource::neededHere (double playhead) const
{
    if (setup.kind == plugins::EffectPreviewKind::dynamics)
    {
        const auto window = plugins::dynamicsWindowAt (*this, playhead);
        return { std::max (0.0, window.fromSeconds - plugins::dynamicsWarmUpSeconds), window.toSeconds + neededAhead };
    }
    const auto bar = plugins::beatWindowAt (*this, playhead, 1);
    const auto warmUp = getSidechainSource().isEmpty() ? SpectrogramPreview::warmUpSeconds : SpectrogramPreview::sidechainWarmUpSeconds;
    return { std::max (0.0, bar.fromSeconds - warmUp), bar.toSeconds + neededAhead };
}

EffectPreviewSource::Span EffectPreviewSource::renderedHere (double playhead) const
{
    if (setup.kind == plugins::EffectPreviewKind::dynamics)
    {
        const auto window = plugins::dynamicsWindowAt (*this, playhead);
        return { std::max (0.0, window.fromSeconds - plugins::dynamicsWarmUpSeconds - settleSeconds),
                 window.toSeconds + renderedAhead };
    }
    const auto span = neededHere (playhead);
    return { std::max (0.0, span.from - settleSeconds), span.to - neededAhead + spectrumRenderedAhead };
}

EffectPreviewSource::Span EffectPreviewSource::loop() const
{
    if (setup.loopSeconds == nullptr)
        return {};
    const auto range = setup.loopSeconds();
    return { range.getStart(), range.getEnd() };
}

std::optional<sync::Audition> EffectPreviewSource::audition() const
{
    return setup.audition != nullptr ? setup.audition() : std::nullopt;
}

EffectPreviewSource::Span EffectPreviewSource::needed (double playhead) const
{
    return plugins::previewSpanLooping ([this] (double at) { return neededHere (at); }, playhead, loop());
}

EffectPreviewSource::Span EffectPreviewSource::rendered (double playhead) const
{
    return plugins::previewSpanLooping ([this] (double at) { return renderedHere (at); }, playhead, loop());
}

bool EffectPreviewSource::covers (double playhead) const
{
    return signals != nullptr && needed (playhead).within ({ renderedFrom, renderedTo });
}

void EffectPreviewSource::timerCallback()
{
    // Pattern mode switched, or another pattern picked: what is heard has
    // changed though the song has not. At once, as a click is one edit.
    if (auto now = audition(); now != listenedTo)
    {
        listenedTo = std::move (now);
        dirty = true;
        changedAtMs = 0;
    }

    // The playhead has left what was rendered, and what is rendering: render
    // around it again.
    const auto playhead = getPlayheadSeconds();
    const auto rendering = job != nullptr && needed (playhead).within ({ job->from, job->to });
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
    const auto key = sync::effectPreviewKey (snapshot, setup.effectId, setup.overlayTrackId, listenedTo);
    const auto playhead = getPlayheadSeconds();
    if (renderedKey == key && (covers (playhead) || signals == nullptr))
        return;

    auto next = std::make_shared<Job>();
    next->key = key;
    const auto span = rendered (playhead);
    next->from = span.from;
    next->to = span.to;
    next->request = sync::CorePreview::request (model::Song (snapshot), setup.effectId, setup.overlayTrackId, listenedTo);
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
