#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

#include "RenderJob.h"
#include "model/AudioFormats.h"
#include "RenderThread.h"
#include "sync/RenderPreroll.h"

namespace carve::app
{

// One generator's track rendered to a file, in the background: the bounce
// that turns a part into a loop to chop up again.
//
// The same render an export's stem is -- the track through its own effects,
// with the return busses so its sends come back with it, and none of the
// master's plugins -- run the same way (see ExportComponent for why it is a
// thread of its own, and RenderPreroll.h for why it starts early). It renders
// the song it is handed, or `audition` in its place; onRenderingChanged
// brackets the render, for the owner to hold playback off meanwhile.
//
// A track inside a group cannot be rendered alone: its audio leaves through
// the bus, and a bus pulls in everything that feeds it. start() refuses one.
class TrackBouncer : private juce::Timer
{
public:
    TrackBouncer() = default;
    ~TrackBouncer() override;

    bool isBouncing() const  { return renderThread != nullptr; }

    // Renders `generator`'s track of `song` over `range` (seconds) into
    // `destination` (a WAV, replaced if it is there). Returns an error, or
    // empty when the render has started -- then onDone hears how it ended,
    // on the message thread: empty for a file written, otherwise why not.
    juce::String start (const model::Generator& generator, juce::Range<double> range, const juce::File& destination,
                        const model::Song& song, std::function<void (const juce::String& error)> onDone);

    // Stops a running bounce and throws its file away. onDone is not called.
    void cancel();

    // True just before the render takes the transport, false once it has
    // handed it back, whichever way it ended.
    std::function<void (bool rendering)> onRenderingChanged;

    // 0..1 through the render, for whatever shows it.
    float getProgress() const  { return renderJob != nullptr ? renderJob->getProgress() : 0.0f; }

    // The pattern the next bounce plays in Pattern mode; none: the song.
    std::optional<sync::Audition> audition;
    // Whether the next bounce hears the mastering chain (as playback does).
    bool mastering = true;

private:
    void timerCallback() override;
    void stop (bool deleteFile);

    juce::SharedResourcePointer<model::AudioFormats> formats;
    juce::File destination;
    std::function<void (const juce::String&)> onDone;

    bool rendering = false;   // onRenderingChanged was told true
    std::unique_ptr<RenderJob> renderJob;
    std::unique_ptr<RenderThread> renderThread;
    sync::PrerollRender preroll;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackBouncer)
};

} // namespace carve::app
