#pragma once

#include <atomic>
#include <functional>

#include <tracktion_engine/tracktion_engine.h>

namespace te = tracktion;

namespace carve::app
{

//==============================================================================
// A render on a thread of its own: a step renders one block per call and
// says when the file is complete -- tracktion's RenderTask::runJob, or
// carve-core's (sync::CoreExport::renderNext). The export and a bounce both
// run theirs here.
//
// Cancelling is safe even while the task is inside tracktion's callBlocking
// (which it is for the first block, building the playback graph): that wait
// polls juce::Thread::threadShouldExit(), so signalling this thread unblocks it
// within 50ms instead of deadlocking against a message thread that is waiting
// for us.
class RenderThread : public juce::Thread
{
public:
    // afterRender runs here, on this thread, once the task has finished
    // without an error or a cancel: the trim of the early start (see
    // RenderPreroll.h), which on a long render is too much copying for the
    // message thread. It is handed a "should I stop" to poll.
    RenderThread (te::Renderer::RenderTask& task,
                  std::function<juce::String (std::function<bool()>)> afterRenderToRun)
        : RenderThread ([&task] { return task.runJob() == juce::ThreadPoolJob::jobHasFinished; },
                        [&task] { return task.errorMessage; }, std::move (afterRenderToRun))
    {
    }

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
