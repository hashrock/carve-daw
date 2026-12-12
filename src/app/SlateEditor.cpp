#include "SlateEditor.h"

namespace carve::app
{

namespace
{
    using S = kernels::slate::Slate;
    using Size = KnobSize;

    const juce::StringArray oscWaveShapes { "Off", "Sine", "Square", "Saw", "Triangle", "Noise" };
    const juce::StringArray lfoWaveShapes { "Off", "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Random" };
    const juce::StringArray lfoTargets { "Off", "Pitch", "Filter", "Width" };
    const juce::StringArray filterTypes { "Off", "Low Pass", "High Pass", "Band Pass", "Notch" };
    const juce::StringArray filterSlopes { "12 dB", "24 dB" };
    const juce::StringArray voiceModes { "Mono", "Legato", "Poly" };

    // A choice parameter as a menu in a section's title band. Through the
    // parameter, not the tree: a property written behind a parameter's back
    // moves the tree but not the value the synth reads.
    class ParameterChoiceBox : public juce::ComboBox,
                               public HeaderControl
    {
    public:
        // `values` are the parameter values behind the entries, in order.
        ParameterChoiceBox (plugins::Parameter& parameterToEdit, const juce::StringArray& names,
                            juce::Array<float> choiceValues, const juce::String& tip,
                            std::function<bool()> isAliveCheck)
            : parameter (parameterToEdit), values (std::move (choiceValues)), isAlive (std::move (isAliveCheck))
        {
            addItemList (names, 1);
            setWantsKeyboardFocus (false);
            setTooltip (tip);

            for (const auto& name : names)
                width = juce::jmax (width, juce::GlyphArrangement::getStringWidthInt (
                                               juce::Font (uiFont (fonts::row)), name) + 46);

            onChange = [this]
            {
                if (isRefreshing || ! isAlive())
                    return;

                if (const auto index = getSelectedItemIndex(); juce::isPositiveAndBelow (index, values.size()))
                    parameter.setParameter (values[index], juce::sendNotification);
            };

            refresh();
        }

        juce::Component& getComponent() override  { return *this; }
        int getPreferredWidth() const override    { return width; }

        void refresh() override
        {
            if (! isAlive() || isPopupActive())
                return;

            const auto value = parameter.getCurrentBaseValue();
            int nearest = 0;
            for (int i = 1; i < values.size(); ++i)
                if (std::abs (values[i] - value) < std::abs (values[nearest] - value))
                    nearest = i;

            const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
            setSelectedItemIndex (nearest, juce::dontSendNotification);
        }

    private:
        plugins::Parameter& parameter;
        juce::Array<float> values;
        std::function<bool()> isAlive;
        int width = 60;
        bool isRefreshing = false;
    };

    juce::Array<float> indices (int count)
    {
        juce::Array<float> result;
        for (int i = 0; i < count; ++i)
            result.add ((float) i);
        return result;
    }

    class ParameterToggle : public juce::ToggleButton,
                            public HeaderControl
    {
    public:
        // "label", not "text": GCC counts Button's member of that name as shadowed.
        ParameterToggle (plugins::Parameter& parameterToEdit, const juce::String& label,
                         std::function<bool()> isAliveCheck)
            : juce::ToggleButton (label), parameter (parameterToEdit), isAlive (std::move (isAliveCheck))
        {
            setWantsKeyboardFocus (false);
            width = juce::GlyphArrangement::getStringWidthInt (juce::Font (uiFont (fonts::row)), label) + 30;

            onClick = [this]
            {
                if (! isRefreshing && isAlive())
                    parameter.setParameter (getToggleState() ? 1.0f : 0.0f, juce::sendNotification);
            };

            refresh();
        }

        juce::Component& getComponent() override  { return *this; }
        int getPreferredWidth() const override    { return width; }

        void refresh() override
        {
            if (! isAlive())
                return;

            const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
            setToggleState (parameter.getCurrentBaseValue() >= 0.5f, juce::dontSendNotification);
        }

    private:
        plugins::Parameter& parameter;
        std::function<bool()> isAlive;
        int width = 40;
        bool isRefreshing = false;
    };
} // namespace

//==============================================================================
SlateEditor::SlateEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::bar)
{
    auto& synth = edited();
    // The plugin can be deleted under an open window -- EditSync rebuilds the
    // track when a generator changes, and the window is only closed afterwards.
    auto isAlive = [this] { return isPluginAlive(); };

    auto param = [&synth] (int index) -> plugins::Parameter& { return synth.getParameter ((size_t) index); };

    // Names inside a titled box do not repeat what the box says: "Tune", not
    // "Tune 1", inside a section already called "OSC 1".
    auto knob = [&] (int index, const juce::String& name, Size size)
    {
        return std::make_unique<ParameterKnob> (param (index), name, size, isAlive);
    };

    // The signal path.
    for (int i = 0; i < 2; ++i)
    {
        auto section = std::make_unique<KnobSection> ("OSC " + juce::String (i + 1));
        section->addHeaderControl (std::make_unique<ParameterChoiceBox> (param (S::oscillator (i, S::waveShape)),
                                                                         oscWaveShapes, indices (oscWaveShapes.size()),
                                                                         TRANS ("Wave"), isAlive));
        // Level first: the mix between the two oscillators is the sound.
        section->addKnob (knob (S::oscillator (i, S::level), "Level", Size::large));
        section->addKnob (knob (S::oscillator (i, S::tune), "Tune", Size::medium));
        section->addKnob (knob (S::oscillator (i, S::fineTune), "Fine", Size::medium));
        section->newRow();
        section->addKnob (knob (S::oscillator (i, S::unison), "Unison", Size::small));
        section->addKnob (knob (S::oscillator (i, S::detune), "Detune", Size::small));
        section->addKnob (knob (S::oscillator (i, S::spread), "Spread", Size::small));
        section->newRow();
        section->addKnob (knob (S::oscillator (i, S::pulseWidth), "Pulse W", Size::small));
        section->addKnob (knob (S::oscillator (i, S::pan), "Pan", Size::small));
        page.add (std::move (section));
    }

    {
        auto filter = std::make_unique<KnobSection> ("FILTER");
        filter->addHeaderControl (std::make_unique<ParameterChoiceBox> (param (S::filterType), filterTypes,
                                                                        indices (filterTypes.size()), TRANS ("Filter type"),
                                                                        isAlive));
        filter->addHeaderControl (std::make_unique<ParameterChoiceBox> (param (S::filterSlope), filterSlopes,
                                                                        juce::Array<float> { 12.0f, 24.0f },
                                                                        TRANS ("Filter slope"), isAlive));
        filter->addKnob (knob (S::filterFreq, "Cutoff", Size::large));
        filter->addKnob (knob (S::filterResonance, "Reso", Size::medium));
        filter->addKnob (knob (S::filterAmount, "Env Amt", Size::medium));
        filter->newRow();
        filter->addKnob (knob (S::filterKey, "Key Trk", Size::small));
        filter->addKnob (knob (S::filterVelocity, "Velocity", Size::small));
        filter->newRow();
        // The filter's own envelope, small: it only does anything through
        // Env Amt, which is the knob to reach for first.
        filter->addKnob (knob (S::filterAttack, "Env A", Size::small));
        filter->addKnob (knob (S::filterDecay, "Env D", Size::small));
        filter->addKnob (knob (S::filterSustain, "Env S", Size::small));
        filter->addKnob (knob (S::filterRelease, "Env R", Size::small));
        page.add (std::move (filter));

        auto amp = std::make_unique<KnobSection> ("AMP");
        amp->addHeaderControl (std::make_unique<ParameterToggle> (param (S::ampAnalog), "Analog", isAlive));
        amp->addKnob (knob (S::ampAttack, "Attack", Size::medium));
        amp->addKnob (knob (S::ampDecay, "Decay", Size::medium));
        amp->addKnob (knob (S::ampSustain, "Sustain", Size::medium));
        amp->addKnob (knob (S::ampRelease, "Release", Size::medium));
        amp->newRow();
        amp->addKnob (knob (S::ampVelocity, "Velocity", Size::small));
        page.add (std::move (amp));

        // The master level, on its own and the biggest knob on the panel.
        auto out = std::make_unique<KnobSection> ("OUT");
        out->setCentred (true);
        out->addKnob (knob (S::masterLevel, "Level", Size::xlarge));
        page.add (std::move (out));
    }

    // How voices are handled, and the one modulator: things done *to* a sound
    // that already works.
    page.newRow();
    {
        auto voice = std::make_unique<KnobSection> ("VOICE");
        voice->addHeaderControl (std::make_unique<ParameterChoiceBox> (param (S::voiceMode), voiceModes,
                                                                       indices (voiceModes.size()), TRANS ("Voice mode"),
                                                                       isAlive));
        voice->addKnob (knob (S::polyVoices, "Poly", Size::small));
        voice->addKnob (knob (S::glide, "Glide", Size::small));
        page.add (std::move (voice));

        auto lfo = std::make_unique<KnobSection> ("LFO");
        lfo->addHeaderControl (std::make_unique<ParameterChoiceBox> (param (S::lfoWaveShape), lfoWaveShapes,
                                                                     indices (lfoWaveShapes.size()), TRANS ("LFO wave"),
                                                                     isAlive));
        // Where it goes, without which none of the rest of this section does
        // anything at all.
        lfo->addHeaderControl (std::make_unique<ParameterChoiceBox> (param (S::lfoDestination), lfoTargets,
                                                                     indices (lfoTargets.size()),
                                                                     TRANS ("What LFO 1 moves"), isAlive));
        lfo->addHeaderControl (std::make_unique<ParameterToggle> (param (S::lfoSync), "Sync", isAlive));
        lfo->addKnob (knob (S::lfoRate, "Rate", Size::medium));
        lfo->addKnob (knob (S::lfoDepth, "Depth", Size::medium));
        // Only used while Sync is on, where the rate comes from the tempo.
        lfo->addKnob (knob (S::lfoBeat, "Beats", Size::small));
        page.add (std::move (lfo));
    }

    addAndMakeVisible (page);

    setSize (page.getPreferredWidth(), PresetBar::height + page.getPreferredHeight());
    startPolling (15);
}

void SlateEditor::resized()
{
    auto area = getLocalBounds();
    layOutPresetBar (area);
    page.setBounds (area);
}

void SlateEditor::refreshFromPlugin (plugins::SlateTarget&)
{
    page.refresh();
}

} // namespace carve::app
