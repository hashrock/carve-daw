#pragma once

#include <atomic>
#include <functional>

#include <juce_core/juce_core.h>

namespace carve::app
{

//==============================================================================
// A render on a thread of its own: a step renders one block per call and
// says when the file is complete (sync::CoreExport::renderNext). The export
// and a bounce both run theirs here.
class RenderThread : public juce::Thread
{
public:
    // afterRender runs here, on this thread, once the render has finished
    // without an error or a cancel: writing the destination from the
    // render file (see RenderFile.h), which on a long render is too much
    // copying for the message thread. It is handed a "should I stop" to poll.
    // `step` renders a block, true once done; `renderError` is then read.
    RenderThread (std::function<bool()> stepToRun, std::function<juce::String()> renderErrorToRead,
                  std::function<juce::String (std::function<bool()>)> afterRenderToRun)
        : juce::Thread ("Carve Render"), step (std::move (stepToRun)), renderError (std::move (renderErrorToRead)),
          afterRender (std::move (afterRenderToRun))
    {
    }

    ~RenderThread() override
    {
        stopThread (5000);
    }

    bool hasFinished() const  { return finished.load(); }

    // What afterRender reported. Only read once hasFinished() is true.
    juce::String getAfterRenderError() const  { return afterRenderError; }

    void run() override
    {
        bool rendered = false;

        while (! threadShouldExit())
            if (step())
            {
                rendered = true;
                break;
            }

        if (rendered && renderError().isEmpty() && afterRender)
            afterRenderError = afterRender ([this] { return threadShouldExit(); });

        finished = true;
    }

private:
    std::function<bool()> step;
    std::function<juce::String()> renderError;
    std::function<juce::String (std::function<bool()>)> afterRender;
    juce::String afterRenderError;
    std::atomic<bool> finished { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RenderThread)
};

} // namespace carve::app
