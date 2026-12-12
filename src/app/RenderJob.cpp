#include "RenderJob.h"

#ifdef CARVE_RUST_WAVETABLE
 #include "sync/CoreRender.h"
#endif

namespace carve::app
{

std::unique_ptr<RenderJob> RenderJob::create (const te::Renderer::Parameters& params, [[maybe_unused]] const model::Song& song,
                                              [[maybe_unused]] bool withCore, const juce::String& description,
                                              juce::String& error)
{
    std::unique_ptr<RenderJob> job (new RenderJob());

   #ifdef CARVE_RUST_WAVETABLE
    if (withCore)
    {
        juce::String why;
        job->core = sync::CoreExport::prepare (params, song, why);
        if (job->core != nullptr)
            return job;
        juce::Logger::writeToLog ("Rendering with tracktion, not carve-core: " + why);
    }
   #endif

    // Builds the playback graph, on this (the message) thread.
    job->task = te::render_utils::createRenderTask (params, description, &job->progress, nullptr);
    if (job->task == nullptr)
    {
        error = "no render graph";
        return nullptr;
    }
    return job;
}

RenderJob::~RenderJob() = default;

std::unique_ptr<RenderThread> RenderJob::makeThread (std::function<juce::String (std::function<bool()>)> afterRender)
{
   #ifdef CARVE_RUST_WAVETABLE
    if (core != nullptr)
        return std::make_unique<RenderThread> ([this] { return core->renderNext(); },
                                               [this] { return core->getError(); }, std::move (afterRender));
   #endif
    return std::make_unique<RenderThread> (*task, std::move (afterRender));
}

float RenderJob::getProgress() const
{
   #ifdef CARVE_RUST_WAVETABLE
    if (core != nullptr)
        return core->getProgress();
   #endif
    return progress.load();
}

juce::String RenderJob::getError() const
{
   #ifdef CARVE_RUST_WAVETABLE
    if (core != nullptr)
        return core->getError();
   #endif
    return task != nullptr ? task->errorMessage : juce::String();
}

} // namespace carve::app
