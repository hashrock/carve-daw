#include "LayoutPage.h"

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
        g.setColour (bright ? juce::Colour (0xffe0a24f)
                            : highlighted ? juce::Colour (0xff4a4a54) : juce::Colour (0xff3a3a42));
        g.fillRoundedRectangle (area, 4.0f);

        const auto textColour = bright ? juce::Colour (0xff232327) : juce::Colour (0xffe8e8ec);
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

struct LayoutPage::Box
{
    int columns = 0;
    std::vector<std::unique_ptr<Pad>> pads;
    std::unique_ptr<KnobSection> section;
    juce::Rectangle<int> bounds;

    int getPreferredWidth() const
    {
        return columns > 0 ? getFixedWidth (columns) : section->getPreferredWidth();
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

int LayoutPage::getBoxHeight (const Box& box) const
{
    return (box.pads.empty() ? 0 : padHeight) + box.section->getPreferredHeight();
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

int LayoutPage::getPreferredHeight() const
{
    int height = margin;

    for (auto& band : bands)
    {
        int bandHeight = 0;

        for (auto& box : band)
            bandHeight = juce::jmax (bandHeight, getBoxHeight (*box));

        height += bandHeight + gap;
    }

    return height - gap + margin;
}

void LayoutPage::refresh()
{
    for (auto& band : bands)
        for (auto& box : band)
            box->section->refresh();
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
    auto area = getLocalBounds().reduced (margin);

    for (auto& band : bands)
    {
        if (band.empty())
            continue;

        int bandHeight = 0, preferred = 0, growing = 0;

        for (auto& box : band)
        {
            bandHeight = juce::jmax (bandHeight, getBoxHeight (*box));
            preferred += box->getPreferredWidth() + gap;

            if (box->columns == 0)
                ++growing;
        }

        auto bandArea = area.removeFromTop (bandHeight);
        area.removeFromTop (gap);

        const int extra = growing == 0 ? 0 : juce::jmax (0, bandArea.getWidth() - (preferred - gap)) / growing;

        for (auto& box : band)
        {
            box->bounds = bandArea.removeFromLeft (box->getPreferredWidth() + (box->columns == 0 ? extra : 0));
            bandArea.removeFromLeft (gap);

            auto inner = box->bounds;

            if (! box->pads.empty())
            {
                auto padRow = inner.removeFromTop (padHeight).reduced (4, 4);
                const int padWidth = padRow.getWidth() / (int) box->pads.size();

                for (auto& pad : box->pads)
                    pad->setBounds (padRow.removeFromLeft (padWidth).reduced (1, 0));
            }

            box->section->setBounds (inner.withHeight (box->section->getPreferredHeight()));
        }
    }
}

} // namespace carve::app
