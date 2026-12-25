#include "LayoutPage.h"

#include <array>
#include <cmath>

namespace carve::app
{

namespace
{
    namespace layout = kernels::layout;

    KnobSize knobSizeOf (layout::Size size)
    {
        switch (size)
        {
            case layout::Size::small:  return KnobSize::small;
            case layout::Size::medium: return KnobSize::medium;
            case layout::Size::large:  return KnobSize::large;
            case layout::Size::xlarge: return KnobSize::xlarge;
        }

        return KnobSize::medium;
    }

    juce::StringArray split (const char* text)
    {
        return juce::StringArray::fromTokens (juce::String::fromUTF8 (text), "|", {});
    }

    // A parameter as a menu: each entry stands for one of the parameter's
    // values, and the entry shown is the one nearest the value it has.
    class ChoiceBox : public juce::ComboBox,
                      public HeaderControl
    {
    public:
        ChoiceBox (std::shared_ptr<LayoutParameters> parametersToEdit, const layout::Item& item)
            : parameters (std::move (parametersToEdit)), index (item.parameter)
        {
            const auto names = split (item.options);
            const auto valueTexts = split (item.values);

            for (int i = 0; i < names.size(); ++i)
                values.add (valueTexts.isEmpty() ? (float) i : valueTexts[i].getFloatValue());

            addItemList (names, 1);
            setWantsKeyboardFocus (false);

            if (*item.text != 0)
                setTooltip (TRANS (juce::String::fromUTF8 (item.text)));

            for (const auto& name : names)
                width = juce::jmax (width, juce::GlyphArrangement::getStringWidthInt (
                                               juce::Font (uiFont (fonts::row)), name) + 46);

            onChange = [this]
            {
                if (isRefreshing || ! parameters->isAvailable())
                    return;

                if (const auto i = getSelectedItemIndex(); juce::isPositiveAndBelow (i, values.size()))
                    parameters->setValue (index, values[i]);
            };

            refresh();
        }

        juce::Component& getComponent() override  { return *this; }
        int getPreferredWidth() const override    { return width; }

        void refresh() override
        {
            if (! parameters->isAvailable() || isPopupActive())
                return;

            const auto value = parameters->getValue (index);
            int nearest = 0;

            for (int i = 1; i < values.size(); ++i)
                if (std::abs (values[i] - value) < std::abs (values[nearest] - value))
                    nearest = i;

            const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
            setSelectedItemIndex (nearest, juce::dontSendNotification);
        }

    private:
        std::shared_ptr<LayoutParameters> parameters;
        int index;
        juce::Array<float> values;
        int width = 60;
        bool isRefreshing = false;
    };

    // A parameter as a switch: on at a half and above.
    class Toggle : public juce::ToggleButton,
                   public HeaderControl
    {
    public:
        Toggle (std::shared_ptr<LayoutParameters> parametersToEdit, const layout::Item& item)
            : juce::ToggleButton (juce::String::fromUTF8 (item.text)),
              parameters (std::move (parametersToEdit)), index (item.parameter)
        {
            setWantsKeyboardFocus (false);
            width = juce::GlyphArrangement::getStringWidthInt (juce::Font (uiFont (fonts::row)), getButtonText()) + 30;

            onClick = [this]
            {
                if (! isRefreshing && parameters->isAvailable())
                    parameters->setValue (index, getToggleState() ? 1.0f : 0.0f);
            };

            refresh();
        }

        juce::Component& getComponent() override  { return *this; }
        int getPreferredWidth() const override    { return width; }

        void refresh() override
        {
            if (! parameters->isAvailable())
                return;

            const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
            setToggleState (parameters->getValue (index) >= 0.5f, juce::dontSendNotification);
        }

    private:
        std::shared_ptr<LayoutParameters> parameters;
        int index;
        int width = 40;
        bool isRefreshing = false;
    };
} // namespace

//==============================================================================
// A pad: its name over its note, at a size that fits a column one knob wide.
// A TextButton's font follows its height, and at pad height that wrapped
// "Snare" onto two lines.
class LayoutPage::Pad : public juce::Button
{
public:
    explicit Pad (const layout::Item& item)
        : juce::Button (juce::String::fromUTF8 (item.text)),
          id (item.id), note (item.note),
          name (juce::String::fromUTF8 (item.text)),
          noteName (juce::MidiMessage::getMidiNoteName (item.note, true, true, 3))
    {
        setTooltip (TRANS ("MIDI note <n>").replace ("<n>", juce::String (note)));
        setWantsKeyboardFocus (false);
    }

    const int id, note;

    // Lit while the sound plays, from the instrument's own voices -- the same
    // light a drum kit's pads give, and the same accent colour. A moved hit
    // count lights the pad for a minimum flash whatever the voice says by the
    // time it is looked at: a hit shorter than the poll would be missed.
    void showActivity (const PadActivity& activity, double now)
    {
        if (activity.hits != seenHits)
        {
            seenHits = activity.hits;
            lastHitMs = now;
        }

        const bool flashing = lastHitMs > 0.0 && now - lastHitMs < minimumFlashSeconds * 1000.0;
        setLit (flashing || activity.sounding);
    }

    void resetActivity (std::uint32_t hits)
    {
        seenHits = hits;
        lastHitMs = 0.0;
        setLit (false);
    }

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        auto area = getLocalBounds().toFloat();
        const bool bright = down || lit;
        g.setColour (bright ? palette::accent()
                            : highlighted ? juce::Colour (0xff4a4a54) : juce::Colour (0xff3a3a42));
        g.fillRoundedRectangle (area, 4.0f);

        const auto textColour = bright ? palette::inkOn (palette::accent(), juce::Colour (0xff232327)) : juce::Colour (0xffe8e8ec);
        auto bounds = getLocalBounds();
        g.setColour (textColour);
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        g.drawText (name, bounds.removeFromTop (bounds.getHeight() / 2 + 2), juce::Justification::centredBottom);
        g.setColour (textColour.withAlpha (0.7f));
        g.setFont (uiFont (fonts::small));
        g.drawText (noteName, bounds, juce::Justification::centredTop);
    }

private:
    // The drum kit's grid flashes for as long, so a hat roll flickers per
    // hit on both.
    static constexpr double minimumFlashSeconds = 0.1;

    void setLit (bool shouldBeLit)
    {
        if (lit == shouldBeLit)
            return;

        lit = shouldBeLit;
        repaint();
    }

    juce::String name, noteName;
    std::uint32_t seenHits = 0;
    double lastHitMs = 0.0;   // 0 = never, on the hi-res clock
    bool lit = false;
};

//==============================================================================
// A graph item: the curve its type's carve-core port draws for the
// parameters now, over a grid. Only the polyline is ours; every point of it
// comes from LayoutParameters::getGraph, the same code the sound runs.
//
// The grid and the points across follow the item's axes (GraphAxes); the web
// page draws the same (carve-core/web/www/layout.js, drawGraph).
class LayoutPage::Graph : public juce::Component
{
public:
    Graph (std::shared_ptr<LayoutParameters> parametersToRead, const layout::Item& item)
        : parameters (std::move (parametersToRead)), name (item.text), axes (item.axes), low (item.low), high (item.high),
          span (item.span)
    {
        setInterceptsMouseClicks (false, false);

        for (size_t i = 0; i < xs.size(); ++i)
        {
            const auto t = (float) i / (float) (xs.size() - 1);

            switch (axes)
            {
                // Log-spaced across 20Hz-20kHz: an octave takes the same
                // width wherever it is, as hearing has it.
                case layout::GraphAxes::frequency: xs[i] = minHz * std::pow (maxHz / minHz, t); break;
                // Evenly across the input's range, on the same scale as the
                // output's: a waveshaper's amplitudes, a compressor's levels.
                case layout::GraphAxes::amplitude:
                case layout::GraphAxes::level:     xs[i] = low + (high - low) * t; break;
                case layout::GraphAxes::time:      xs[i] = span * t; break;
            }
        }
    }

    // Whether this build can draw it at all (and the page keeps its box).
    bool isDrawable()
    {
        return update();
    }

    // Asks for the curve again; repaints when it moved.
    void refresh()
    {
        const auto before = ys;
        if (update() && before != ys)
            repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced (8.0f, 6.0f);

        // A waveshaper's curve has a square picture of its own.
        if (axes == layout::GraphAxes::amplitude)
        {
            paintTransfer (g, area);
            return;
        }

        g.setFont (uiFont (fonts::small));

        switch (axes)
        {
            case layout::GraphAxes::frequency: paintFrequencyGrid (g, area); break;
            case layout::GraphAxes::level:     paintLevelGrid (g, area); break;
            case layout::GraphAxes::time:      paintTimeGrid (g, area); break;
            case layout::GraphAxes::amplitude: break;
        }

        juce::Path curve;

        for (size_t i = 0; i < ys.size(); ++i)
        {
            const auto point = juce::Point<float> (area.getX() + area.getWidth() * (float) i / (float) (ys.size() - 1),
                                                   yFor (ys[i], area));
            if (i == 0)
                curve.startNewSubPath (point);
            else
                curve.lineTo (point);
        }

        juce::Path fill (curve);
        fill.lineTo (area.getBottomRight());
        fill.lineTo (area.getBottomLeft());
        fill.closeSubPath();

        g.setColour (palette::accent().withAlpha ((juce::uint8) 0x22));
        g.fillPath (fill);
        g.setColour (palette::accent());
        g.strokePath (curve, juce::PathStrokeType (1.6f));
    }

private:
    static constexpr float minHz = 20.0f, maxHz = 20000.0f;

    static inline const juce::Colour line { 0xff3a3a42 }, lineZero { 0xff4a4a54 }, lineFaint { 0xff34343c },
                                     label { 0xff7a7a84 };

    // An amplitude graph: square, centred, with the axes through zero and
    // the straight line a clean signal would follow, so a bend reads as one.
    void paintTransfer (juce::Graphics& g, juce::Rectangle<float> bounds) const
    {
        const auto side = juce::jmin (bounds.getWidth(), bounds.getHeight());
        const auto area = bounds.withSizeKeepingCentre (side, side);
        const auto xFor = [&] (float v) { return area.getX() + area.getWidth() * (juce::jlimit (low, high, v) - low) / (high - low); };

        g.setColour (juce::Colour (0xff34343c));
        g.drawRect (area);
        g.setColour (juce::Colour (0xff4a4a54));
        g.drawVerticalLine (juce::roundToInt (xFor (0.0f)), area.getY(), area.getBottom());
        g.drawHorizontalLine (juce::roundToInt (yFor (0.0f, area)), area.getX(), area.getRight());
        g.setColour (juce::Colour (0xff3a3a42));
        g.drawLine (xFor (low), yFor (low, area), xFor (high), yFor (high, area), 1.0f);

        juce::Path curve;

        for (size_t i = 0; i < ys.size(); ++i)
        {
            const juce::Point<float> point (xFor (xs[i]), yFor (ys[i], area));
            if (i == 0)
                curve.startNewSubPath (point);
            else
                curve.lineTo (point);
        }

        g.setColour (palette::accent());
        g.strokePath (curve, juce::PathStrokeType (1.6f));
    }

    static float proportionOf (float hz)
    {
        return std::log (hz / minHz) / std::log (maxHz / minHz);
    }

    float yFor (float v, juce::Rectangle<float> area) const
    {
        const auto clamped = juce::jlimit (low, high, v);
        return area.getBottom() - area.getHeight() * (clamped - low) / (high - low);
    }

    // A vertical line at `x`, labelled along the bottom.
    static void verticalLine (juce::Graphics& g, juce::Rectangle<float> area, float x, const juce::String& text)
    {
        g.setColour (line);
        g.drawVerticalLine (juce::roundToInt (x), area.getY(), area.getBottom());
        g.setColour (label);
        g.drawText (text, juce::Rectangle<float> (x + 2.0f, area.getBottom() - 12.0f, 56.0f, 12.0f),
                    juce::Justification::centredLeft);
    }

    // Horizontal lines every `step` up from `low`, labelled under each but
    // the bottom one (the vertical lines' labels are there).
    void horizontalLines (juce::Graphics& g, juce::Rectangle<float> area, float step, float zero,
                          const std::function<juce::String (float)>& text) const
    {
        for (auto v = std::ceil (low / step) * step; v <= high + step * 0.001f; v += step)
        {
            const auto y = yFor (v, area);
            g.setColour (std::abs (v - zero) < step * 0.001f ? lineZero : lineFaint);
            g.drawHorizontalLine (juce::roundToInt (y), area.getX(), area.getRight());

            if (y + 12.0f > area.getBottom())
                continue;

            g.setColour (label);
            g.drawText (text (v), juce::Rectangle<float> (area.getX() + 2.0f, y + 1.0f, 50.0f, 12.0f),
                        juce::Justification::centredLeft);
        }
    }

    static juce::String dbText (float db)
    {
        return juce::String (juce::roundToInt (db)) + " dB";
    }

    void paintFrequencyGrid (juce::Graphics& g, juce::Rectangle<float> area) const
    {
        for (const auto hz : { 100.0f, 1000.0f, 10000.0f })
            verticalLine (g, area, area.getX() + area.getWidth() * proportionOf (hz),
                          hz >= 1000.0f ? juce::String (juce::roundToInt (hz / 1000.0f)) + "k" : juce::String (juce::roundToInt (hz)));

        horizontalLines (g, area, 12.0f, 0.0f, dbText);
    }

    // dB in across, dB out up, on one scale; the diagonal is "unchanged".
    void paintLevelGrid (juce::Graphics& g, juce::Rectangle<float> area) const
    {
        for (auto db = std::ceil (low / 12.0f) * 12.0f; db < high; db += 12.0f)
            // Not at the left edge, where the output's levels are written.
            verticalLine (g, area, area.getX() + area.getWidth() * (db - low) / (high - low),
                          db > low + 0.01f ? juce::String (juce::roundToInt (db)) : juce::String());

        horizontalLines (g, area, 12.0f, 0.0f, dbText);

        g.setColour (lineZero);
        g.drawLine ({ area.getBottomLeft(), { area.getRight(), yFor (high, area) } }, 1.0f);
    }

    // Seconds across, in milliseconds; a gain up, as a percentage.
    void paintTimeGrid (juce::Graphics& g, juce::Rectangle<float> area) const
    {
        const auto step = span <= 0.6f ? 0.1f : span <= 1.5f ? 0.25f : 0.5f;

        for (auto t = step; t < span - step * 0.001f; t += step)
            verticalLine (g, area, area.getX() + area.getWidth() * t / span, juce::String (juce::roundToInt (t * 1000.0f)) + " ms");

        horizontalLines (g, area, 0.25f, 1.0f, [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; });
    }

    bool update()
    {
        return parameters->isAvailable() && parameters->getGraph (name, xs, ys);
    }

    std::shared_ptr<LayoutParameters> parameters;
    const char* name;
    layout::GraphAxes axes;
    float low, high, span;

    // A point per two pixels of the widest effect window, about.
    std::array<float, 192> xs {}, ys {};
};

struct LayoutPage::Box
{
    int columns = 0;
    std::vector<std::unique_ptr<Pad>> pads;
    std::unique_ptr<KnobSection> section;
    std::unique_ptr<Graph> graph;
    juce::Rectangle<int> bounds;

    int getPreferredWidth() const
    {
        if (columns > 0)
            return getFixedWidth (columns);

        return section != nullptr ? section->getPreferredWidth() : getFixedWidth (4);
    }
};

//==============================================================================
LayoutPage::LayoutPage (const layout::EditorLayout& editorLayout, std::shared_ptr<LayoutParameters> parametersToEdit)
    : parameters (std::move (parametersToEdit))
{
    Box* box = nullptr;
    bands.emplace_back();

    for (const auto& item : editorLayout.items)
    {
        switch (item.kind)
        {
            case layout::Kind::pageRow:
                bands.emplace_back();
                box = nullptr;
                break;

            case layout::Kind::section:
            {
                auto added = std::make_unique<Box>();
                added->columns = item.columns;
                added->section = std::make_unique<KnobSection> (juce::String::fromUTF8 (item.text));
                added->section->setCentred (item.centred);

                // The page paints the box, round pads and knobs together.
                added->section->setDrawsBackground (false);
                addAndMakeVisible (*added->section);
                box = added.get();
                bands.back().push_back (std::move (added));
                break;
            }

            case layout::Kind::graph:
            {
                // A box of its own, and none of the controls after it go in
                // it: they need a section.
                auto shown = std::make_unique<Graph> (parameters, item);
                box = nullptr;

                if (! shown->isDrawable())
                    break;

                auto added = std::make_unique<Box>();
                added->columns = item.columns;
                addAndMakeVisible (*shown);
                added->graph = std::move (shown);
                bands.back().push_back (std::move (added));
                break;
            }

            case layout::Kind::row:
                if (box != nullptr)
                    box->section->newRow();
                break;

            case layout::Kind::knob:
                if (box != nullptr)
                    box->section->addKnob (std::make_unique<NormalisedKnob> (parameters->getKnob (item.parameter),
                                                                             juce::String::fromUTF8 (item.text),
                                                                             knobSizeOf (item.size)));
                break;

            case layout::Kind::choice:
                if (box != nullptr)
                    box->section->addHeaderControl (std::make_unique<ChoiceBox> (parameters, item));
                break;

            case layout::Kind::toggle:
                if (box != nullptr)
                    box->section->addHeaderControl (std::make_unique<Toggle> (parameters, item));
                break;

            case layout::Kind::pad:
                if (box != nullptr)
                {
                    auto pad = std::make_unique<Pad> (item);
                    pad->onClick = [this, note = item.note]
                    {
                        if (onPadPressed)
                            onPadPressed (note);
                    };
                    addAndMakeVisible (*pad);
                    box->pads.push_back (std::move (pad));
                }
                break;
        }
    }
}

LayoutPage::~LayoutPage() = default;

int LayoutPage::getFixedWidth (int columns)
{
    return columns * columnWidth + (columns - 1) * gap;
}

int LayoutPage::getBoxHeight (const Box& box, int width) const
{
    if (box.graph != nullptr)
        return graphHeight;

    return (box.pads.empty() ? 0 : padHeight) + box.section->getHeightFor (width);
}

int LayoutPage::getPreferredWidth() const
{
    int width = 0;

    for (auto& band : bands)
    {
        int bandWidth = 0;

        for (auto& box : band)
            bandWidth += box->getPreferredWidth() + gap;

        width = juce::jmax (width, bandWidth - gap);
    }

    return width + margin * 2;
}

int LayoutPage::getHeightFor (int width) const
{
    return arrange (width, [] (Box&, juce::Rectangle<int>) {});
}

int LayoutPage::arrange (int width, const std::function<void (Box&, juce::Rectangle<int>)>& place) const
{
    const int inner = juce::jmax (0, width - margin * 2);
    int y = margin, emptyBands = 0;

    for (auto& band : bands)
    {
        if (band.empty())   // of graphs alone, where the page leaves those out
        {
            emptyBands += gap;
            continue;
        }

        std::vector<int> widths;

        for (auto& box : band)
            widths.push_back (juce::jmin (inner, box->getPreferredWidth()));

        const auto lines = breakIntoLines (widths, gap, inner);
        size_t next = 0;

        for (const auto count : lines)
        {
            const auto end = next + (size_t) count;

            // Broken into lines, a band's fixed columns line up with nothing
            // any more: every box takes its share, so the lines are full.
            const auto grows = [&] (size_t i) { return band[i]->columns == 0 || lines.size() > 1; };
            int used = -gap, growing = 0, height = 0;

            for (size_t i = next; i < end; ++i)
            {
                used += widths[i] + gap;
                growing += grows (i) ? 1 : 0;
            }

            const int extra = growing == 0 ? 0 : juce::jmax (0, inner - used) / growing;

            for (size_t i = next; i < end; ++i)
            {
                widths[i] += grows (i) ? extra : 0;
                height = juce::jmax (height, getBoxHeight (*band[i], widths[i]));
            }

            for (int x = margin; next < end; ++next)
            {
                place (*band[next], { x, y, widths[next], height });
                x += widths[next] + gap;
            }

            y += height + gap;
        }
    }

    return y - gap + margin + emptyBands;
}

void LayoutPage::refresh()
{
    for (auto& band : bands)
        for (auto& box : band)
        {
            if (box->section != nullptr)
                box->section->refresh();

            if (box->graph != nullptr)
                box->graph->refresh();
        }
}

void LayoutPage::showPadActivity (const ActivityOf& activityOf, double now)
{
    for (auto& band : bands)
        for (auto& box : band)
            for (auto& pad : box->pads)
                pad->showActivity (activityOf (pad->id), now);
}

void LayoutPage::resetPadActivity (const ActivityOf& activityOf)
{
    for (auto& band : bands)
        for (auto& box : band)
            for (auto& pad : box->pads)
                pad->resetActivity (activityOf (pad->id).hits);
}

void LayoutPage::paint (juce::Graphics& g)
{
    g.setColour (juce::Colour (0xff2a2a31));

    for (auto& band : bands)
        for (auto& box : band)
            g.fillRoundedRectangle (box->bounds.toFloat(), 3.0f);
}

void LayoutPage::resized()
{
    arrange (getWidth(), [] (Box& box, juce::Rectangle<int> bounds)
    {
        box.bounds = bounds;

        if (box.graph != nullptr)
        {
            box.graph->setBounds (bounds);
            return;
        }

        if (! box.pads.empty())
        {
            auto padRow = bounds.removeFromTop (padHeight).reduced (4, 4);
            const int padWidth = padRow.getWidth() / (int) box.pads.size();

            for (auto& pad : box.pads)
                pad->setBounds (padRow.removeFromLeft (padWidth).reduced (1, 0));
        }

        box.section->setBounds (bounds.withHeight (box.section->getHeightFor (bounds.getWidth())));
    });
}

} // namespace carve::app
