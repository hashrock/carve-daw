#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include "Knobs.h"
#include "kernels/plugin/EditorLayout.h"

namespace carve::app
{

// What a LayoutPage edits: a type's parameters by their index in its table.
// Knobs go through KnobParameter (the parameter owns its taper and its text);
// menus and switches read and write the plain value. The engine's version is
// in KnobPanel.h; the UI playground brings one of its own.
class LayoutParameters
{
public:
    virtual ~LayoutParameters() = default;

    // False once the plugin is gone (the sync can delete it under an open
    // window); nothing else is called after that.
    virtual bool isAvailable() const = 0;

    virtual std::shared_ptr<KnobParameter> getKnob (int index) = 0;

    virtual float getValue (int index) const = 0;
    virtual void setValue (int index, float value) = 0;

    // One of the type's graphs (EditorLayout's graph items) over `xs`, from
    // the parameters' values now: false where this one cannot be drawn, and
    // the page leaves its box out.
    virtual bool getGraph (const char* /*name*/, std::span<const float> /*xs*/, std::span<float> /*ys*/)
    {
        return false;
    }
};

// A knob-based editor built from its layout table (kernels/plugin/EditorLayout.h):
// a page of boxes in bands, each box an optional row of pads over a
// KnobSection. The web playground draws the same table with the same sizes
// (carve-core/web/www/layout.js), so a change to a layout is made once.
//
// Box sizes: a box with a column count is that many columns wide; any other
// is as wide as its contents, plus an equal share of what its band has spare.
// Every box in a band is as tall as the tallest.
class LayoutPage : public juce::Component
{
public:
    // What a pad shows: lit while its sound plays, and a flash for a hit
    // shorter than the poll that looks.
    struct PadActivity
    {
        std::uint32_t hits = 0;   // wraps; compared for change only
        bool sounding = false;
    };

    using ActivityOf = std::function<PadActivity (int padId)>;

    LayoutPage (const kernels::layout::EditorLayout&, std::shared_ptr<LayoutParameters>);
    ~LayoutPage() override;

    // A pad was pressed: play its note.
    std::function<void (int note)> onPadPressed;

    int getPreferredWidth() const;
    int getPreferredHeight() const  { return getHeightFor (getPreferredWidth()); }

    // Narrower than getPreferredWidth (a phone), a band breaks into lines of
    // boxes and a box's rows into lines of knobs, and the page is taller.
    int getHeightFor (int width) const;

    // Pulls every control back into line with its parameter.
    void refresh();

    // Lights the pads from what the instrument says it is playing. `now` is
    // juce::Time::getMillisecondCounterHiRes().
    void showPadActivity (const ActivityOf&, double now);

    // Takes the hit counts as they are, so hits from before the window
    // opened do not all flash at once.
    void resetPadActivity (const ActivityOf&);

    void paint (juce::Graphics&) override;
    void resized() override;

    // The sizes, shared with the web's layout.js.
    static constexpr int columnWidth = 62;
    static constexpr int gap = 6;
    static constexpr int margin = 6;
    static constexpr int padHeight = 48;
    static constexpr int graphHeight = 132;

private:
    class Pad;
    class Graph;
    struct Box;

    static int getFixedWidth (int columns);
    int getBoxHeight (const Box&, int width) const;

    // Hands each box its place in a page this wide, and returns the height
    // that takes: one walk for both, so the two cannot disagree.
    int arrange (int width, const std::function<void (Box&, juce::Rectangle<int>)>& place) const;

    std::shared_ptr<LayoutParameters> parameters;
    std::vector<std::vector<std::unique_ptr<Box>>> bands;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LayoutPage)
};

} // namespace carve::app
