#pragma once

#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "EditorHost.h"
#include "InstrumentEditorBase.h"
#include "RecentMediaList.h"
#include "TouchUi.h"
#include "plugins/BreakAnalysis.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

// The loop's waveform with its cuts over it, for the break slicer's Inst tab.
//
// The cuts are the model's: this view is handed them on every refresh and
// reports gestures, and the edit comes back round through the model and the
// sync. The one thing it holds of its own is a cut while it is being dragged,
// drawn where the mouse has it and handed over on release -- so a drag is one
// undo step, and the sync is not asked to re-cut the loop sixty times a
// second.
class BreakSliceView : public juce::Component,
                       private juce::ScrollBar::Listener
{
public:
    BreakSliceView();

    ~BreakSliceView() override;

    // The view: which stretch of the loop is on screen. Cmd (or Ctrl) and
    // the wheel, or a pinch, zoom about the pointer; the wheel alone scrolls;
    // the scrollbar under the waveform does both the usual way.
    void zoomBy (double factor)  { zoomAbout (factor, (float) getWidth() * 0.5f); }
    void zoomToFit()             { setView (0.0, getLengthSeconds()); }
    bool isZoomedIn() const      { return getLengthSeconds() > 0.0 && visibleLength() < getLengthSeconds() - 1.0e-9; }

    std::function<void (int index, double seconds)> onCutMoved;
    std::function<void (double seconds)> onCutAdded;
    std::function<void (int index)> onCutRemoved;
    std::function<void (int slice)> onSliceClicked;
    std::function<void()> onViewChanged;

    // The right-click on a slice: it, or every slice, onto a drum kit's
    // empty pads. kitId is one of getDrumKits' ids, or empty for a new kit.
    std::function<std::vector<std::pair<juce::String, juce::String>>()> getDrumKits;
    std::function<void (const std::vector<int>& slices, const juce::String& kitId)> onSendSlicesToKit;

    void setAudio (std::shared_ptr<const plugins::BreakTarget::Audio> newAudio);

    void setCuts (std::vector<double> newCuts);

    const std::vector<double>& getCuts() const  { return cuts; }

    void setPlaying (int slice, double seconds);

    double getLengthSeconds() const  { return audio != nullptr ? audio->getLengthSeconds() : 0.0; }

    void paint (juce::Graphics& g) override;

    void resized() override;

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

    void mouseMagnify (const juce::MouseEvent& e, float scale) override;

    void mouseMove (const juce::MouseEvent& e) override;

    void mouseExit (const juce::MouseEvent&) override;

    void mouseDown (const juce::MouseEvent& e) override;

    void mouseDrag (const juce::MouseEvent& e) override;

    void mouseUp (const juce::MouseEvent&) override;

    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    void showSliceMenu (int slice);

    static constexpr int numberRowHeight = 18;
    static constexpr int scrollBarHeight = scrollBarThickness (10);
    static constexpr double minGap = 0.005;   // Generator::minBreakSliceSeconds

    // As close as the view goes: a few hundred frames across, where single
    // cycles of a hat are wide enough to put a cut between.
    static constexpr double minVisibleSeconds = 0.01;

    juce::Rectangle<int> contentArea() const  { return getLocalBounds().withTrimmedBottom (scrollBarHeight); }

    double visibleLength() const  { return viewLength > 0.0 ? viewLength : getLengthSeconds(); }

    void setView (double start, double length);

    // Keeps the moment under the pointer under the pointer.
    void zoomAbout (double factor, float x);

    void updateScrollBar();

    void scrollBarMoved (juce::ScrollBar*, double newRangeStart) override;

    // The model's cuts, with the one being dragged where the mouse has it.
    std::vector<double> shownCuts() const;

    float xFor (double seconds) const;

    double secondsFor (float x) const;

    // To the nearest zero crossing, unless Alt is held.
    double snap (double seconds, const juce::ModifierKeys& mods) const;

    int cutAt (float x) const;

    int sliceAt (double seconds) const;

    void drawWaveform (juce::Graphics& g, juce::Rectangle<int> area);

    std::shared_ptr<const plugins::BreakTarget::Audio> audio;
    std::vector<double> cuts;
    std::vector<std::pair<float, float>> peaks;
    int peaksWidth = -1;
    double peaksStart = 0.0, peaksLength = 0.0;

    double viewStart = 0.0, viewLength = 0.0;
    juce::ScrollBar scrollBar { false };

    int hoverCut = -1, draggingCut = -1, selectedSlice = -1;
    double dragSeconds = 0.0;
    bool dragMoved = false;

    int playingSlice = -1;
    double playingSeconds = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BreakSliceView)
};

//==============================================================================
// The break slicer's Inst tab: which loop, how many bars it is, whether it
// follows the tempo, and where it is cut.
//
// Like the SoundFont editor, it reports gestures and reads the plugin's state
// from a timer: the plugin is what has the loop's audio and knows which slice
// is sounding. The cuts it draws are the model's, handed in by setModel.
class BreakEditor : public InstrumentEditorBase<plugins::BreakTarget>,
                    public juce::FileDragAndDropTarget
{
public:
    std::function<void()> onLoadBreak;
    std::function<void (const juce::File&)> onBreakDropped;
    std::function<void (const juce::File&)> onRecentChosen;
    std::function<bool (const juce::StringArray&)> isInterestedInAudioFiles;

    // Every cut at once: an even division or what Detect found.
    std::function<void (const std::vector<double>&)> onCutsReplaced;
    std::function<void (int index, double seconds)> onCutMoved;
    std::function<void (double seconds)> onCutAdded;
    std::function<void (int index)> onCutRemoved;
    std::function<void (int bars)> onBarsChanged;
    std::function<void (bool)> onRepitchChanged;
    std::function<std::vector<std::pair<juce::String, juce::String>>()> getDrumKits;
    std::function<void (const std::vector<int>& slices, const juce::String& kitId)> onSendSlicesToKit;

    void setRecentItems (std::vector<RecentMediaList::Item> items)  { recent.setItems (std::move (items)); }

    explicit BreakEditor (plugins::PluginRef);

    // The model's half: where it is cut, how many bars, repitched or not, and
    // the bar length to turn bars into a tempo with.
    void setModel (const std::vector<double>& cuts, int bars, bool repitch, double beatsPerBar);

    // The same, from the generator, on every refresh of the window.
    void refreshFromModel (const model::Generator* generator, const juce::String& selectedPatternId,
                           const EditorHost& host) override;

    void showRecentMedia (const EditorHost& host) override  { setRecentItems (host.getRecentMedia (MediaKind::breakLoop)); }

    void paint (juce::Graphics& g) override;

    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;

    void fileDragEnter (const juce::StringArray&, int, int) override  { setDragOver (true); }
    void fileDragExit (const juce::StringArray&) override             { setDragOver (false); }

    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    int getFoldedHeight (int width) const override;

    void refreshFromPlugin (plugins::BreakTarget&) override;

    void updateLabels();

    void divideEvenly (int count);

    void detect();

    void setDragOver (bool over);

    bool shownOnce = false;
    std::shared_ptr<const plugins::BreakTarget::Audio> shownAudio;
    juce::String shownError;
    int shownBars = 4;
    double shownBeatsPerBar = 4.0;
    bool dragOver = false;

    juce::TextButton loadButton { TRANS ("Load Loop...") };
    // The slicer's page in the interactive help (HelpLink.h).
    juce::TextButton helpButton { "?" };
    juce::Label fileLabel, barsLabel, bpmLabel, slicesLabel, countLabel, hint, dropHint;
    juce::ComboBox barsBox;
    juce::ToggleButton repitchToggle { "Repitch" };
    std::array<juce::TextButton, 4> divideButtons;
    juce::TextButton detectButton { TRANS ("Detect") };
    juce::TextButton zoomOutButton { "-" }, zoomInButton { "+" }, fitButton { "Fit" };
    juce::Slider sensitivity;
    BreakSliceView slices;
    RecentMediaList recent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BreakEditor)
};

} // namespace carve::app
