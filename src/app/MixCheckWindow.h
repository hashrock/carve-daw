#pragma once

// Mix Check: the song rendered by carve-core in the background, after every
// edit, and what the mix needs looking at listed -- where each track (and the
// master) clips, with the notes that set it off, and which tracks fight over
// the same low band at once. The master's meters only hear the sum; this
// hears every track on its own (carve-core's analysis.rs).
//
// An experiment: only in a build that links carve-core (CARVE_RUST_WAVETABLE).

#ifdef CARVE_RUST_WAVETABLE

#include <functional>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>
#include <tracktion_engine/tracktion_engine.h>

#include "MixCheckView.h"

namespace te = tracktion;

namespace carve::app
{

class MixCheckComponent : public juce::Component,
                          private juce::Timer
{
public:
    // `snapshot` gives the song to analyse, with the live plugins' state in
    // it; `seekToBeat` moves the playhead to a row's place.
    MixCheckComponent (te::Engine&, std::function<juce::ValueTree()> snapshot, std::function<void (double)> seekToBeat);
    ~MixCheckComponent() override;

    // The song changed: analysed again once the edits settle.
    void songChanged();

    void resized() override  { view.setBounds (getLocalBounds()); }

private:
    // One analysis in flight: carve-core's prepared song, made and destroyed
    // here, rendered on a worker thread.
    struct Job;

    void timerCallback() override;
    void start();
    void finish();

    te::Engine& engine;
    std::function<juce::ValueTree()> snapshot;

    // The Edit every analysis plays, kept and synced to each snapshot as the
    // app's own is: made once, its plugins made once. Making them is most of
    // what an analysis would otherwise hold the message thread up for. Its
    // plugins are reset before every render (sync/CoreRender.cpp), so a kept
    // Edit measures a song as a new one would.
    std::unique_ptr<te::Edit> edit;

    std::unique_ptr<Job> job;
    bool changedSinceStart = true;     // the first analysis is due at once
    juce::uint32 changedAtMs = 0;

    MixCheckView view;
};

class MixCheckWindow : public juce::DocumentWindow
{
public:
    MixCheckWindow (te::Engine&, std::function<juce::ValueTree()> snapshot, std::function<void (double)> seekToBeat,
                    std::function<void()> onCloseCallback, std::function<bool (const juce::KeyPress&)> keyHandler);

    void songChanged()  { content.songChanged(); }

    void closeButtonPressed() override  { if (onClose) onClose(); }
    bool keyPressed (const juce::KeyPress& key) override  { return onKey != nullptr && onKey (key); }

    void moved() override    { juce::DocumentWindow::moved(); storeBounds(); }
    void resized() override  { juce::DocumentWindow::resized(); storeBounds(); }

private:
    static constexpr const char* boundsKey = "mixCheckWindowBounds";

    void storeBounds();

    std::function<void()> onClose;
    std::function<bool (const juce::KeyPress&)> onKey;
    std::unique_ptr<juce::PropertiesFile> settings;
    MixCheckComponent content;
    bool boundsAreLive = false;
};

} // namespace carve::app

#endif
