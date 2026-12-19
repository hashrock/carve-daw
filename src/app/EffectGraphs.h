#pragma once

#include <array>
#include <functional>
#include <memory>

#include "EffectPreviewGraphs.h"
#include "ParameterRows.h"
#include "../plugins/EffectTargets.h"

namespace carve::app
{

// The picture at the top of an effect's window, for the effects where a list
// of sliders is the wrong way to say what the effect is doing.
//
// A 4-band EQ is the obvious one: twelve numbers describing a shape nobody can
// read as a shape. The window keeps its sliders -- they are how a value gets
// typed exactly -- and puts the shape above them, where it can be dragged.
//
// Which effects get one, and what it draws, is createEffectGraph's business;
// the window only knows that some plugins come with a picture and how tall it
// is.
struct EffectGraph
{
    std::unique_ptr<juce::Component> component;
    int height = 0;

    // What the components read, where they do not own that themselves.
    std::shared_ptr<void> owned;

    // It shows what is ahead (Foresight): `component` itself, null for one
    // that does not. While that is on the window is made wide for it
    // (previewWindowWidth); turned over, `height` is its getWantedHeight.
    PreviewedGraph* previewed = nullptr;

    // A small picture to the left of the parameters, as tall as they are and
    // `besideWidth` wide: one to set a value on, where the picture above is
    // what the window is for. The Bus Compressor's transfer curve.
    std::unique_ptr<juce::Component> beside = nullptr;
    int besideWidth = 0;

    explicit operator bool() const  { return component != nullptr; }
};

// What a picture needs to know that its effect's tree and Shared do not say:
// whether the effect plays at all (a bypassed one is not run, so its meters
// would stick at their last reading), and for the Ducker the kick it follows
// and the tempo it is timed in at the playhead. Given by the window's owner,
// which knows the song and the transport. Each may be left empty: the effect
// then counts as playing, with no trigger, at 120 BPM.
struct EffectGraphContext
{
    std::function<bool()> isActive;
    std::function<juce::String()> triggerName;
    std::function<double()> secondsPerBeat;

    // The effect's preview of what is ahead, for a type that draws one
    // (plugins::EffectDescriptor::preview). Null: no preview.
    std::shared_ptr<EffectPreviewFeed> preview;

    // Whether that starts on, and where the user's turning it over is kept.
    bool foresight = true;
    std::function<void (bool)> keepForesight {};
};

// The picture for the effect `ref` names, or none.
EffectGraph createEffectGraph (const plugins::PluginRef& ref, EffectGraphContext context = {});

// A target a picture owns, null once its effect has left the song: as a
// pointer, so a picture tests and reaches it as it did the plugin.
template <typename TargetT>
class HeldTarget
{
public:
    explicit HeldTarget (plugins::PluginRef ref) : target (std::make_unique<TargetT> (std::move (ref))) {}

    TargetT* get() const  { return target->isInSong() ? target.get() : nullptr; }
    TargetT* operator->() const  { return target.get(); }
    bool operator== (std::nullptr_t) const  { return get() == nullptr; }

private:
    std::unique_ptr<TargetT> target;
};

//==============================================================================
// Overtop's three bands: what each one is hearing, and what the threshold is
// doing to it.
//
// A threshold is the one control on a compressor that cannot be set from a
// number: -30dB means nothing until you can see where the signal sits against
// it. So each band gets a column -- its level as a bar, the gain it is being
// given as a mark beside it -- and the threshold is a line across all three
// that can be dragged, since it is one setting shared by the bands.
//
// Above the line the band is being pushed down, below it pushed up, and the
// column is drawn in the colour of whichever is happening: that is the whole
// idea of the effect, and it is not visible anywhere else.
class OvertopGraph : public juce::Component,
                     private juce::Timer
{
public:
    OvertopGraph (plugins::PluginRef, std::function<bool()> isActive);

    static constexpr int preferredHeight = 172;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    void timerCallback() override;

    float levelToY (float db) const;
    float yToLevel (float y) const;
    juce::Rectangle<float> plotArea() const;
    juce::Rectangle<float> columnFor (int band) const;

    HeldTarget<plugins::OvertopTarget> plugin;
    std::function<bool()> isActive;

    // Peak-holding what the meter shows, so a transient is readable rather
    // than a flicker between two repaints.
    std::array<float, 3> shownLevelDb { -100.0f, -100.0f, -100.0f };
    std::array<float, 3> shownGainDb { 0.0f, 0.0f, 0.0f };

    bool draggingThreshold = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OvertopGraph)
};

} // namespace carve::app
