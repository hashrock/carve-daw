#include "RenderJob.h"

#include "sync/CoreRender.h"

namespace carve::app
{

std::unique_ptr<RenderJob> RenderJob::create (const te::Renderer::Parameters& params, const model::Song& song,
                                              juce::String& error, const std::optional<sync::Audition>& audition)
{
    std::unique_ptr<RenderJob> job (new RenderJob());
    job->core = sync::CoreExport::prepare (sync::coreExportRequestOf (params), song, error, audition);
    if (job->core == nullptr)
        return nullptr;
    return job;
}

RenderJob::~RenderJob() = default;

std::unique_ptr<RenderThread> RenderJob::makeThread (std::function<juce::String (std::function<bool()>)> afterRender)
{
    return std::make_unique<RenderThread> ([this] { return core->renderNext(); },
                                           [this] { return core->getError(); }, std::move (afterRender));
}

float RenderJob::getProgress() const
{
    return core->getProgress();
}

juce::String RenderJob::getError() const
{
    return core->getError();
}

juce::StringArray RenderJob::getSkipped() const
{
    return core->getSkipped();
}

} // namespace carve::app
