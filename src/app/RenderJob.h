#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

#include <tracktion_engine/tracktion_engine.h>

#include "RenderThread.h"
#include "model/SongModel.h"
#include "sync/EditSync.h"

namespace te = tracktion;

namespace carve::sync
{
class CoreExport;
}

namespace carve::app
{

// One file of an export or a bounce, rendered by carve-core
// (sync::CoreExport) into the early-started float WAV RenderPreroll.h trims;
// what follows -- the trim, normalising, the format -- is the caller's.
// te::Renderer::Parameters only carries the request (M3 stage 3 item 13d
// replaces it).
//
// Made and destroyed on the message thread; the thread it makes runs it.
class RenderJob
{
public:
    // `params` after applyPreroll. Nothing, and why, when it cannot be
    // rendered. `audition`: the pattern a bounce in Pattern mode plays.
    static std::unique_ptr<RenderJob> create (const te::Renderer::Parameters& params, const model::Song& song,
                                              juce::String& error,
                                              const std::optional<sync::Audition>& audition = std::nullopt);
    ~RenderJob();

    // The thread that runs it, not yet started; afterRender as RenderThread's.
    std::unique_ptr<RenderThread> makeThread (std::function<juce::String (std::function<bool()>)> afterRender);

    // 0..1 through the file.
    float getProgress() const;

    // Why the render failed, once its thread has finished; empty when it did not.
    juce::String getError() const;

    // Tracks carve-core does not carry yet, left out of the file, and why.
    juce::StringArray getSkipped() const;

private:
    RenderJob() = default;

    std::unique_ptr<sync::CoreExport> core;
};

} // namespace carve::app
