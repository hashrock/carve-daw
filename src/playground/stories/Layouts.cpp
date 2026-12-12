// Editors built from a layout table (app/LayoutPage.h), over parameters of
// the playground's own: each value kept here, with the table's range and
// text. The web playground draws the same tables (carve-core/web/www/layout.js),
// so these are what its editor is compared against.

#include "app/LayoutPage.h"
#include "playground/Story.h"
#include "plugins/DrumSynthKernel.h"

using namespace carve;

namespace
{
    namespace layout = kernels::layout;

    // A table's parameters, with nothing behind them but their values.
    class TableParameters : public app::LayoutParameters
    {
    public:
        explicit TableParameters (std::span<const kernels::ParameterInfo> table) : infos (table)
        {
            for (const auto& p : infos)
                values.push_back (p.defaultValue);
        }

        bool isAvailable() const override  { return true; }

        std::shared_ptr<app::KnobParameter> getKnob (int index) override
        {
            return std::make_shared<Knob> (*this, (size_t) index);
        }

        float getValue (int index) const override         { return values[(size_t) index]; }
        void setValue (int index, float value) override   { values[(size_t) index] = value; }

    private:
        class Knob : public app::KnobParameter
        {
        public:
            Knob (TableParameters& ownerToUse, size_t indexToUse) : owner (ownerToUse), index (indexToUse) {}

            float getNormalisedValue() const override     { return range().convertTo0to1 (owner.values[index]); }
            void setNormalisedValue (float v) override    { owner.values[index] = range().convertFrom0to1 (v); }
            std::optional<float> getNormalisedDefault() const override  { return range().convertTo0to1 (info().defaultValue); }
            bool isBipolar() const override               { return info().start < 0.0f && info().end > 0.0f; }

            juce::String getValueText() const override
            {
                return info().toText != nullptr ? info().toText (owner.values[index]) : juce::String (owner.values[index]);
            }

        private:
            const kernels::ParameterInfo& info() const  { return owner.infos[index]; }

            juce::NormalisableRange<float> range() const
            {
                return { info().start, info().end, info().interval, info().skew };
            }

            TableParameters& owner;
            size_t index;
        };

        std::span<const kernels::ParameterInfo> infos;
        std::vector<float> values;
    };

    // The page on an editor's background, as InstrumentEditorBase paints it.
    class EditorBackground : public juce::Component
    {
    public:
        explicit EditorBackground (std::unique_ptr<app::LayoutPage> pageToShow) : page (std::move (pageToShow))
        {
            addAndMakeVisible (*page);
            setSize (page->getPreferredWidth(), page->getPreferredHeight());
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }
        void resized() override                 { page->setBounds (getLocalBounds()); }

    private:
        std::unique_ptr<app::LayoutPage> page;
    };

    playground::Factory editor (const layout::EditorLayout& editorLayout,
                                std::function<void (TableParameters&)> setUp = {})
    {
        return [&editorLayout, setUp]
        {
            auto parameters = std::make_shared<TableParameters> (editorLayout.parameters);

            if (setUp)
                setUp (*parameters);

            return std::unique_ptr<juce::Component> (
                std::make_unique<EditorBackground> (std::make_unique<app::LayoutPage> (editorLayout, parameters)));
        };
    }

    // Menus, a switch, titles and a second band: what the Drum Synth's table
    // does not use, over its parameters.
    using D = plugins::DrumSynthKernel;

    constexpr layout::Item headerItems[] {
        layout::section ("KICK"),
            layout::choice (D::kickTune, "Low|Mid|High", "35|50|80", "Tune"),
            layout::toggle (D::kickClick, "Click"),
            layout::knob (D::kickLevel, "Level", layout::Size::large),
            layout::knob (D::kickDecay, "Decay", layout::Size::medium),
            layout::knob (D::kickSweep, "Sweep", layout::Size::medium),
        layout::section ("OUT", 0, true),
            layout::knob (D::cowbellLevel, "Level", layout::Size::xlarge),
        layout::pageRow(),
        layout::section ("HATS"),
            layout::knob (D::closedHatDecay, "Closed", layout::Size::small),
            layout::knob (D::openHatDecay, "Open", layout::Size::small),
    };

    const layout::EditorLayout headerLayout { .pluginType = "", .parameters = D::parameters, .items = headerItems };
} // namespace

CARVE_STORY ("Generators", "LayoutPage")
{
    story.add ("Drum Synth", editor (D::editorLayout));

    story.add ("Drum Synth, turned", editor (D::editorLayout, [] (TableParameters& p)
    {
        p.setValue (D::kickLevel, 6.0f);
        p.setValue (D::kickDecay, 1.6f);
        p.setValue (D::snareSnappy, 0.1f);
        p.setValue (D::tomLevel, -24.0f);
    }));

    story.add ("Header controls and bands", editor (headerLayout));
}
