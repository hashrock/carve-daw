// Editors built from a layout table (app/LayoutPage.h), over parameters of
// the playground's own: each value kept here, with the table's range and
// text. The web playground draws the same tables (carve-core/web/www/layout.js),
// so these are what its editor is compared against.

#include "app/LayoutPage.h"
#include "kernels/bitcrusher/Bitcrusher.h"
#include "kernels/delay/Delay.h"
#include "kernels/effects/Chorus.h"
#include "kernels/effects/Filter.h"
// Tone.
#include "kernels/distortion/Distortion.h"
#include "kernels/overtop/Overtop.h"
#include "kernels/saturation/Saturation.h"
#include "kernels/stereoimager/StereoImager.h"
#include "kernels/effects/Phaser.h"
#include "kernels/effects/Reverb.h"
#include "kernels/pitchshifter/PitchShifter.h"
// Dynamics and EQ.
#include "kernels/buscompressor/BusCompressor.h"
#include "kernels/compressor/Compressor.h"
#include "kernels/multiband/MultibandCompressor.h"
#include "kernels/multiband/MultibandLimiter.h"
#include "kernels/ducker/Ducker.h"
#include "kernels/effects/Equaliser.h"
#include "kernels/limiter/Limiter.h"
#include "kernels/plugin/RustPort.h"
#include "kernels/slate/Slate.h"
#include "playground/Story.h"
#include "plugins/BassModelKernel.h"
#include "plugins/DrumSynthKernel.h"
#include "plugins/AcousticDrumsKernel.h"
#include "plugins/ElectricBassKernel.h"
#include "plugins/PianoKernel.h"
#include "kernels/sampler/Sampler.h"
#include "plugins/VocalModelKernel.h"

using namespace carve;

namespace
{
    namespace layout = kernels::layout;

    // A table's parameters, with nothing behind them but their values.
    class TableParameters : public app::LayoutParameters
    {
    public:
        TableParameters (std::span<const kernels::ParameterInfo> table, const char* pluginTypeForGraphs)
            : infos (table), pluginType (pluginTypeForGraphs)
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

        // From the type's carve-core port, as the app draws them, at 48kHz.
        bool getGraph (const char* name, std::span<const float> xs, std::span<float> ys) override
        {
            return kernels::portGraph (pluginType, name, values, 48000.0, xs, ys);
        }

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
                return kernels::knobRangeOf (info());
            }

            TableParameters& owner;
            size_t index;
        };

        std::span<const kernels::ParameterInfo> infos;
        const char* pluginType;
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
            auto parameters = std::make_shared<TableParameters> (editorLayout.parameters, editorLayout.pluginType);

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

    // Slate at a new synth's start (sync::writeNewSynthState: a square
    // through a wide-open low pass), and at a supersaw.
    using S = kernels::slate::Slate;
    story.add ("Slate", editor (S::editorLayout, [] (TableParameters& p)
    {
        p.setValue (S::oscillator (0, S::waveShape), (float) S::waveSquare);
        p.setValue (S::filterType, (float) S::lowPass);
        p.setValue (S::filterFreq, S::parameters[S::filterFreq].end);
    }));
    story.add ("Slate, supersaw", editor (S::editorLayout, [] (TableParameters& p)
    {
        p.setValue (S::oscillator (0, S::waveShape), (float) S::waveSaw);
        p.setValue (S::oscillator (0, S::unison), 7.0f);
        p.setValue (S::oscillator (0, S::detune), 0.25f);
        p.setValue (S::oscillator (0, S::spread), 80.0f);
        p.setValue (S::filterType, (float) S::lowPass);
        p.setValue (S::filterSlope, 24.0f);
        p.setValue (S::filterFreq, 90.0f);
        p.setValue (S::lfoSync, 1.0f);
        p.setValue (S::lfoDestination, (float) S::toFilter);
    }));

    // The Electric Bass's table, as the web playground draws it (the app
    // draws its own editor, of drawings with handles): at its defaults.
    story.add ("Electric Bass", editor (plugins::ElectricBassKernel::editorLayout));
    story.add ("Acoustic Drums", editor (plugins::AcousticDrumsKernel::editorLayout));

    // The Modelled Piano's table: the panel the app's editor puts over its
    // keyboard, and the web playground's.
    story.add ("Modelled Piano", editor (plugins::PianoKernel::editorLayout));

    // The Modelled Bass's table: the panel the app's editor puts over its
    // neck, and the web playground's.
    story.add ("Modelled Bass", editor (plugins::BassModelKernel::editorLayout));

    // The Sampler's table: its level, all the web playground has beside the
    // sample it plays (the app's sampler view is its own).
    story.add ("Sampler", editor (kernels::sampler::Sampler::editorLayout));

    // The Modelled Voice's knobs: the panel the app's editor puts under its
    // character menu and live lyric.
    story.add ("Modelled Voice", editor (plugins::VocalModelKernel::editorLayout));
}

// The effects with a layout table: what their window shows above its preset
// bar (app/EffectParameterWindow.h). The Filter's graph is its carve-core
// port's response.
CARVE_STORY ("Effects", "LayoutEffects")
{
    using B = kernels::bitcrusher::Bitcrusher;
    using F = kernels::effects::Filter;

    story.add ("Bitcrusher", editor (B::editorLayout));
    story.add ("Bitcrusher, crushed", editor (B::editorLayout, [] (TableParameters& p)
    {
        p.setValue (B::bits, 3.0f);
        p.setValue (B::rateHz, 2000.0f);
        p.setValue (B::mix, 0.6f);
    }));
    story.add ("Filter", editor (F::editorLayout));
    story.add ("Filter, high pass at 200 Hz", editor (F::editorLayout, [] (TableParameters& p)
    {
        p.setValue (F::frequency, 200.0f);
        p.setValue (F::highPass, 1.0f);
    }));

    // Tone.
    using Dist = kernels::distortion::Distortion;
    using Sat = kernels::saturation::Saturation;
    story.add ("Distortion", editor (Dist::editorLayout));
    story.add ("Distortion, driven hard", editor (Dist::editorLayout, [] (TableParameters& p)
    {
        p.setValue (Dist::driveDb, 36.0f);
        p.setValue (Dist::tone, 0.3f);
    }));
    story.add ("Saturation", editor (Sat::editorLayout));
    story.add ("Saturation, driven hard", editor (Sat::editorLayout, [] (TableParameters& p)
    {
        p.setValue (Sat::driveDb, 30.0f);
    }));
    story.add ("Overtop", editor (kernels::overtop::Overtop::editorLayout));
    story.add ("Stereo Imager", editor (kernels::stereoimager::StereoImager::editorLayout));
    // Time and modulation.
    story.add ("Delay", editor (kernels::delay::Delay::editorLayout));
    story.add ("Delay, ping-pong in sync", editor (kernels::delay::Delay::editorLayout, [] (TableParameters& p)
    {
        using Delay = kernels::delay::Delay;
        p.setValue (Delay::sync, 5.0f);
        p.setValue (Delay::pingPong, 100.0f);
        p.setValue (Delay::feedback, 60.0f);
    }));
    story.add ("Chorus", editor (kernels::effects::Chorus::editorLayout));
    story.add ("Phaser", editor (kernels::effects::Phaser::editorLayout));
    story.add ("Reverb", editor (kernels::effects::Reverb::editorLayout));
    story.add ("Reverb, frozen", editor (kernels::effects::Reverb::editorLayout, [] (TableParameters& p)
    {
        p.setValue (kernels::effects::Reverb::freeze, 1.0f);
        p.setValue (kernels::effects::Reverb::roomSize, 0.9f);
    }));
    story.add ("Pitch Shifter", editor (kernels::pitchshifter::PitchShifter::editorLayout));
    story.add ("Pitch Shifter, up a fifth", editor (kernels::pitchshifter::PitchShifter::editorLayout, [] (TableParameters& p)
    {
        p.setValue (kernels::pitchshifter::PitchShifter::semitones, 7.0f);
    }));
    // Dynamics and EQ. In the app the EQ, the Bus Compressor and the Ducker
    // show their own pictures above and leave these graphs out; the web page
    // draws them.
    using C = kernels::compressor::Compressor;
    using BC = kernels::buscompressor::BusCompressor;
    using L = kernels::limiter::Limiter;
    using E = kernels::effects::Equaliser;
    using DK = kernels::ducker::Ducker;

    story.add ("Compressor", editor (C::editorLayout));
    story.add ("Compressor, 8:1 at -24 dB", editor (C::editorLayout, [] (TableParameters& p)
    {
        p.setValue (C::threshold, 0.063f);
        p.setValue (C::ratio, 0.125f);   // the parameter is 1 / ratio
        p.setValue (C::outputGain, 6.0f);
    }));
    story.add ("Bus Compressor", editor (BC::editorLayout));
    story.add ("Multiband Compressor", editor (kernels::multiband::MultibandCompressor::editorLayout));
    story.add ("Multiband Limiter", editor (kernels::multiband::MultibandLimiter::editorLayout));
    story.add ("Limiter", editor (L::editorLayout));
    story.add ("Limiter, pushed 9 dB", editor (L::editorLayout, [] (TableParameters& p)
    {
        p.setValue (L::inputDb, 9.0f);
        p.setValue (L::ceilingDb, -1.0f);
    }));
    story.add ("EQ", editor (E::editorLayout));
    story.add ("EQ, low cut and a presence lift", editor (E::editorLayout, [] (TableParameters& p)
    {
        p.setValue (E::lowGain, -12.0f);
        p.setValue (E::midFreq2, 3000.0f);
        p.setValue (E::midGain2, 6.0f);
    }));
    story.add ("Ducker", editor (DK::editorLayout));
}
