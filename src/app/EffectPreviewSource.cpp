#include "EffectPreviewSource.h"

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
}

struct EffectPreviewSource::Job
{
    struct Worker : juce::Thread
    {
        explicit Worker (sync::CorePreview& p) : juce::Thread ("Effect preview"), preview (p) {}

        void run() override
        {
            result = preview.run (error);
            done = true;
        }

        sync::CorePreview& preview;
        std::optional<sync::CorePreview::Signals> result;
        juce::String error;
        std::atomic<bool> done { false };
    };

    std::int64_t key = 0;
    std::unique_ptr<sync::CorePreview> preview;   // made and let go of on the message thread
    std::unique_ptr<Worker> worker;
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

    // The render cannot be stopped part way; its instruments go here.
    if (job != nullptr && job->worker != nullptr)
        job->worker->waitForThreadToExit (-1);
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
        return TRANS ("Rendering the preview...");

    if (error.isNotEmpty())
        return TRANS ("No preview: <error>").replace ("<error>", error);

    return {};
}

void EffectPreviewSource::changed()
{
    dirty = true;
    changedAtMs = juce::Time::getMillisecondCounter();
}

void EffectPreviewSource::timerCallback()
{
    if (job != nullptr)
    {
        if (job->worker->done)
            finish();
        return;
    }

    if (dirty && juce::Time::getMillisecondCounter() - changedAtMs >= settleMs)
        start();
}

void EffectPreviewSource::start()
{
    dirty = false;

    // Decided by comparing: an edit undone, or one the effect does not hear,
    // leaves the key as it was and the render stands.
    const auto snapshot = setup.songState.createCopy();
    const auto key = sync::effectPreviewKey (snapshot, setup.effectId, setup.overlayTrackId);
    if (renderedKey == key)
        return;

    auto next = std::make_unique<Job>();
    next->key = key;
    juce::String why;
    next->preview = sync::CorePreview::prepare (model::Song (snapshot), setup.effectId, setup.overlayTrackId, why);
    if (next->preview == nullptr)
    {
        renderedKey = key;
        error = why;
        signals.reset();
        ++generation;
        sendChangeMessage();
        return;
    }

    next->worker = std::make_unique<Job::Worker> (*next->preview);
    next->worker->startThread (juce::Thread::Priority::low);
    job = std::move (next);
    sendChangeMessage();
}

void EffectPreviewSource::finish()
{
    job->worker->waitForThreadToExit (-1);
    renderedKey = job->key;
    if (job->worker->result)
    {
        signals = std::make_shared<const plugins::PreviewSignals> (std::move (*job->worker->result));
        error.clear();
    }
    else
    {
        signals.reset();
        error = job->worker->error;
    }
    job.reset();
    ++generation;
    sendChangeMessage();
}

} // namespace carve::app
