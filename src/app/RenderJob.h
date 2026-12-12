#pragma once

#include <atomic>
#include <functional>
#include <memory>

#include <tracktion_engine/tracktion_engine.h>

#include "RenderThread.h"
#include "model/SongModel.h"

namespace te = tracktion;

namespace carve::sync
{
class CoreExport;
}

namespace carve::app
{

// One file of an export or a bounce, rendered by whichever engine plays the
// song: carve-core's when it does (sync::CoreExport), else tracktion's
// Renderer. Both write the same early-started float WAV (RenderPreroll.h),
// so what follows -- the trim, normalising, the format -- is one path.
//
// Made and destroyed on the message thread; the thread it makes runs it.
class RenderJob
{
public:
    // `params` after applyPreroll. With carve-core when `withCore` and it
    // carries the song (a song it does not falls back to tracktion, said in
    // the log). Nothing, and why, when neither engine can render it.
    static std::unique_ptr<RenderJob> create (const te::Renderer::Parameters& params, const model::Song& song,
                                              bool withCore, const juce::String& description, juce::String& error);
    ~RenderJob();

    // The thread that runs it, not yet started; afterRender as RenderThread's.
    std::unique_ptr<RenderThread> makeThread (std::function<juce::String (std::function<bool()>)> afterRender);

    // 0..1 through the file.
    float getProgress() const;

    // Why the render failed, once its thread has finished; empty when it did not.
    juce::String getError() const;

    bool isCarveCore() const
    {
       #ifdef CARVE_RUST_WAVETABLE
        return core != nullptr;
       #else
        return false;
       #endif
    }

private:
    RenderJob() = default;

    std::atomic<float> progress { 0.0f };
    std::unique_ptr<te::Renderer::RenderTask> task;
   #ifdef CARVE_RUST_WAVETABLE
    // Only in a build with carve-core, which defines it (sync/CoreRender.cpp).
    std::unique_ptr<sync::CoreExport> core;
   #endif
};

} // namespace carve::app
