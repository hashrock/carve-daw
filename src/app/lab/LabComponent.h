#pragma once

// carve-lab's window: a playground for seeing what a mix knob does without
// listening. A song is rendered once in full, keeping every track's dry
// signal (before its effects); after that, turning any effect's knob
// re-renders from the dry signals only (effects, faders, the mix: tens of
// ms, sync::CoreAnalysis::Dry) and redraws, over what it was before the
// knob moved (pinned when a drag starts, or by the Pin button):
//
// - the low bands' levels over time (carve-core's spectrum.rs low_db): the
//   master's and those of the 2-3 tracks marked as low end, with, under
//   them, which of those leads the band at each moment and where two of them
//   are close enough to be fighting over it -- what to weigh when deciding
//   how the bass and the kick share the low end;
// - the picked track's dynamics: its level before its effects and after,
//   and the difference, which is what its compressor, transient shaper or
//   limiter did;
// - optionally (the Piano roll toggle; off, nothing of it is computed), a
//   piano roll of the picked track's notes over its spectrum, rows lined up
//   with pitch, each note carrying the track's level as a line (as a
//   singing synth draws pitch).
//
// All three share one time axis: the wheel zooms, a drag scrolls. An
// experiment, not part of the app: what earns its place moves there.

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"
#include "sync/CoreRender.h"

namespace te = tracktion;

namespace carve::lab
{

class LabComponent : public juce::Component
{
public:
    LabComponent (te::Engine&, const juce::File& songFile);
    ~LabComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scale) override;

    // For a scripted run (carve-lab --snapshot): called once every job has
    // finished and none is waiting; then cleared.
    std::function<void()> onIdle;
    void selectLine (int line)  { select (line); }
    // The lines (stems) compared in the low end panel; empty picks them.
    void setLowEnd (std::vector<int> lines);
    void showPianoRoll (bool on)  { setShowRoll (on); }
    // Calls onIdle (later, on the message thread) if nothing is running.
    void checkIdle();
    void pinBefore()            { pin(); }
    // The picked track's effects' parameters in sidebar order: set one to a
    // point of its range (0..1). False if there is no such parameter.
    bool turnKnob (int index, float proportion);
    void setView (double startSeconds, double endSeconds);
    // Appends an effect (a type of plugins/EffectTypes.h) to the picked
    // line's chain, in the song and so in the Edit, and re-renders: the
    // songs to try on rarely have the effect to try on the track to try it.
    void addEffect (const juce::String& type);

    // One render's signals and what was measured from them. Copies, so the
    // analysis that made them can go at once (it shares the Edit's plugins
    // with the next).
    struct Signal
    {
        std::vector<float> left, right;
    };
    struct Result
    {
        juce::StringArray ids, names;   // per stem
        std::vector<Signal> lines;      // the stems, then the mix
        // Per line, dB every curveHop seconds: its level, and (from the
        // report) its low bands' levels, [line][band][point].
        std::vector<std::vector<float>> level;
        std::vector<std::vector<std::vector<float>>> low;
        std::vector<double> barSecs;
        double prepareMs = 0.0, renderMs = 0.0, measureMs = 0.0, viewsMs = 0.0;
        bool fromDry = false;
        int redone = -1;                // tracks re-rendered, when from dry signals
        int tracks = 0;
    };
    struct Spectrogram
    {
        int line = -1;
        int frames = 0;
        double hop = 0.0;          // seconds a frame
        juce::Image image;         // frames wide, 128 rows (row 0 is key 127)
    };
    struct Note
    {
        double start, end;
        int key;
    };

private:
    // The worker: one job at a time, its result handed back on the message
    // thread. Plugins are prepared on the message thread only while it is
    // idle, since every analysis plays the same ones.
    void startFull();
    void requestRemix();
    void markChanged (int line);
    void requestSpectrogram();
    void launch (std::unique_ptr<sync::CoreAnalysis>, bool capture, double prepareMs, int redone = -1);
    void finished (std::shared_ptr<Result>, std::shared_ptr<sync::CoreAnalysis::Dry>, std::vector<std::vector<float>> dryLevels,
                   std::shared_ptr<Spectrogram>, sync::CoreAnalysis* done, juce::String error);
    void spectrogramFinished (std::shared_ptr<Spectrogram>);
    void afterJob();

    void select (int line);
    void pickLowEnd();
    void toggleLowEnd (int line);
    void setShowRoll (bool);
    void rebuildSidebar();
    void pin();

    int mixLine() const;
    juce::String lineName (int line) const;
    juce::Colour lineColour (int line) const;

    // Layout.
    juce::Rectangle<int> mainArea() const;
    juce::Rectangle<int> lowPanel() const;
    juce::Rectangle<int> dynamicsPanel() const;
    juce::Rectangle<int> rollPanel() const;
    std::vector<juce::Rectangle<int>> bandTabs() const;

    void paintLow (juce::Graphics&, juce::Rectangle<int>) const;
    void paintDynamics (juce::Graphics&, juce::Rectangle<int>) const;
    void paintRoll (juce::Graphics&, juce::Rectangle<int>) const;
    void paintBars (juce::Graphics&, juce::Rectangle<float> plot, bool numbers) const;
    float timeToX (double secs, juce::Rectangle<float> plot) const;
    double xToTime (float x) const;
    void zoomAround (float x, double factor);

    te::Engine& engine;
    juce::File file;
    std::unique_ptr<model::Song> song;
    std::unique_ptr<te::Edit> edit;

    // The dry signals, with each track's signal after its fader from the
    // last render: a remix re-renders only the tracks changed since.
    std::shared_ptr<sync::CoreAnalysis::Dry> dry;
    std::vector<bool> changed;   // per stem, since `dry`'s render was prepared
    std::vector<std::vector<float>> dryLevel;   // per stem, dB every curveHop
    std::shared_ptr<Result> current, before;
    std::shared_ptr<Spectrogram> spectrogram;
    std::vector<Note> notes;
    double fullRenderMs = 0.0;
    juce::String status;

    std::thread worker;
    std::atomic<bool> busy { false };
    bool remixWanted = false, spectrogramWanted = false;

    int selected = -1;      // a line: a stem, or mixLine() for the master
    int band = 0;           // the low band shown
    std::vector<int> lowEnd;    // stems compared in the low end panel
    bool showRoll = false;
    double viewStart = 0.0, viewEnd = 0.0;
    float dragFromX = 0.0f;
    double dragViewStart = 0.0;
    bool pinnedThisDrag = false;

    juce::TextButton pinButton { "Pin as before" };
    juce::ToggleButton rollToggle { "Piano roll" };
    juce::Viewport sidebarView;
    juce::Component sidebar;
    juce::OwnedArray<juce::Component> sidebarItems;
};

} // namespace carve::lab
