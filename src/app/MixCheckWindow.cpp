#include "MixCheckWindow.h"
#include "AudioDevices.h"
#include "AppSettings.h"

#ifdef CARVE_RUST_WAVETABLE

#include <atomic>

#include "TouchUi.h"
#include "sync/CoreRender.h"
#include "sync/EditSync.h"
#include "sync/EffectChains.h"

namespace carve::app
{

namespace
{
    // How long the song has to be left alone before it is analysed again: a
    // fader drag is one change, not a render per mouse move.
    constexpr juce::uint32 settleMs = 600;
}

//==============================================================================
struct MixCheckComponent::Job
{
    // The worker: renders and measures, nothing else. What it touches, the
    // prepared analysis, is not touched here until it has finished.
    struct Worker : juce::Thread
    {
        explicit Worker (sync::CoreAnalysis& a) : juce::Thread ("Mix Check"), analysis (a) {}

        void run() override
        {
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            report = analysis.run (error);
            renderMs = juce::Time::getMillisecondCounterHiRes() - t0;
            done = true;
        }

        sync::CoreAnalysis& analysis;
        std::optional<juce::String> report;
        juce::String error;
        double renderMs = 0.0;
        std::atomic<bool> done { false };
    };

    // Destroyed in this order: the worker (long finished), then carve-core's
    // song and its instruments. The Edit whose plugins they played outlives
    // the job.
    std::unique_ptr<sync::CoreAnalysis> analysis;
    std::unique_ptr<Worker> worker;
    double prepareMs = 0.0;

    ~Job()
    {
        if (worker != nullptr)
            worker->waitForThreadToExit (-1);   // a render cannot be stopped part way
        worker.reset();
        analysis.reset();
    }
};

//==============================================================================
MixCheckComponent::MixCheckComponent (te::Engine& e, std::function<juce::ValueTree()> snapshotToTake,
                                      std::function<void (double)> seek)
    : engine (e), snapshot (std::move (snapshotToTake))
{
    view.onSeek = std::move (seek);
    addAndMakeVisible (view);

    setSize (680, 880);
    startTimerHz (10);
}

MixCheckComponent::~MixCheckComponent()
{
    stopTimer();
    job.reset();
    edit.reset();
}

void MixCheckComponent::songChanged()
{
    changedSinceStart = true;
    changedAtMs = juce::Time::getMillisecondCounter();
}

void MixCheckComponent::timerCallback()
{
    if (job != nullptr)
    {
        if (job->worker->done)
            finish();
        return;
    }

    if (changedSinceStart && juce::Time::getMillisecondCounter() - changedAtMs >= settleMs)
        start();
}

void MixCheckComponent::start()
{
    changedSinceStart = false;

    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    const model::Song song (snapshot());

    // The rate the device plays at, so what is measured is what is heard.
    const auto rate = AudioDevices::currentSampleRate();

    // An Edit of its own, never played: the song's instruments set up as for
    // playback (and an export: through the mastering chain), then handed to
    // carve-core, which calls them itself.
    if (edit == nullptr)
    {
        edit = te::Edit::createSingleTrackEdit (engine, te::Edit::forRendering);
        sync::setMasteringActive (*edit, true);
    }
    sync::syncSongToEdit (song, *edit);
    sync::flushSamplerLoads (*edit, song);

    auto next = std::make_unique<Job>();

    juce::String error;
    next->analysis = sync::CoreAnalysis::prepare (song, rate, error, sync::isMasteringActive (*edit));
    if (next->analysis == nullptr)
    {
        view.setStatus (TRANS ("Could not analyse the song: <error>").replace ("<error>", error), true);
        return;
    }
    next->prepareMs = juce::Time::getMillisecondCounterHiRes() - t0;

    next->worker = std::make_unique<Job::Worker> (*next->analysis);
    next->worker->startThread (juce::Thread::Priority::low);
    job = std::move (next);

    view.setStatus (TRANS ("Analysing..."), false);
}

void MixCheckComponent::finish()
{
    auto& worker = *job->worker;
    worker.waitForThreadToExit (-1);

    if (! worker.report)
    {
        view.setStatus (TRANS ("Could not analyse the song: <error>").replace ("<error>", worker.error), true);
    }
    else
    {
        view.show (juce::JSON::parse (*worker.report), job->analysis->getSkipped());
        view.setStatus (TRANS ("Analysed in <seconds> s (prepared in <prepare> s)")
                            .replace ("<seconds>", juce::String (worker.renderMs / 1000.0, 2))
                            .replace ("<prepare>", juce::String (job->prepareMs / 1000.0, 2)),
                        false);
    }

    job.reset();
}

//==============================================================================
MixCheckWindow::MixCheckWindow (te::Engine& engine, std::function<juce::ValueTree()> snapshot,
                                std::function<void (double)> seekToBeat, std::function<void()> onCloseCallback,
                                std::function<bool (const juce::KeyPress&)> keyHandler)
    : juce::DocumentWindow (TRANS ("Mix Check"), juce::Colour (0xff232327), juce::DocumentWindow::closeButton),
      onClose (std::move (onCloseCallback)), onKey (std::move (keyHandler)),
      content (engine, std::move (snapshot), std::move (seekToBeat))
{
    juce::PropertiesFile::Options options;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    options.millisecondsBeforeSaving = 500;
    settings = std::make_unique<juce::PropertiesFile> (
        AppSettings::getFolder().getChildFile ("windows.settings"), options);

    setContentNonOwned (&content, true);
    useSystemTitleBar (*this);
    setResizable (true, false);
    setResizeLimits (420, 300, 3000, 2000);

    if (const auto saved = juce::Rectangle<int>::fromString (settings->getValue (boundsKey)); ! saved.isEmpty())
        setBounds (saved);
    else
        centreWithSize (getWidth(), getHeight());

    boundsAreLive = true;
    setVisible (true);
    toFront (true);
}

void MixCheckWindow::storeBounds()
{
    if (boundsAreLive && settings != nullptr)
        settings->setValue (boundsKey, getBounds().toString());
}

} // namespace carve::app

#endif
