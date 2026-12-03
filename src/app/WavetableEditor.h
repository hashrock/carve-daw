#pragma once

#include <array>
#include <functional>
#include <memory>

#include "Fonts.h"
#include "KnobPanel.h"
#include "PresetManager.h"
#include "TouchUi.h"
#include "plugins/WavetableDsp.h"
#include "plugins/WavetablePlugin.h"

namespace carve::app
{

namespace wt = plugins::wt;

// The Wavetable synth's editor. Across the top, the two oscillators, each a
// picture of its table -- the frames stacked back to front, the one being
// played lit -- over its knobs; below them the sub and noise, the filter,
// envelopes, LFOs and the modulation matrix, as knob sections.
//
// A table is picked from a menu of the factory ones by category, or imported
// from an audio file (a Serum or WaveEdit table, an AKWF single cycle).
class WavetableEditor : public juce::Component,
                        private juce::Timer
{
public:
    // Plays a note through the generator's track. Wired by the generator window.
    std::function<void (int note, int velocity)> onPreviewNote;

    explicit WavetableEditor (plugins::WavetablePlugin& synthToEdit)
        : plugin (synthToEdit), presetBar (synthToEdit)
    {
        using P = plugins::WavetablePlugin;
        using S = KnobSize;
        auto isAlive = [this] { return plugin != nullptr; };
        auto state = synthToEdit.state;

        auto knob = [&synthToEdit, isAlive] (P::Param p, const juce::String& name, KnobSize size = KnobSize::small)
        {
            return std::make_unique<ParameterKnob> (synthToEdit.getParam (p), name, size, isAlive);
        };

        auto choice = [state, isAlive] (const juce::Identifier& id, const juce::StringArray& names, int defaultValue = 0)
        {
            return std::make_unique<PropertyChoiceBox> (state, id, names, isAlive, defaultValue);
        };

        auto toggle = [state, isAlive] (const juce::Identifier& id, const juce::String& text, bool defaultValue)
        {
            return std::make_unique<PropertyToggleButton> (state, id, text, isAlive, defaultValue);
        };

        //======================================================================
        for (int o = 0; o < 2; ++o)
        {
            auto& panel = *(oscPanels[(size_t) o] = std::make_unique<OscPanel> (*this, o));
            auto p = [o] (P::Param ofA) { return P::oscParam (o, ofA); };

            auto& s = panel.section;
            s.addHeaderControl (toggle (P::oscOn (o), "On", o == 0));
            s.addHeaderControl (choice (P::oscWarp (o), wt::getWarpNames()));
            s.addKnob (knob (p (P::aPosition), "Position", S::medium));
            s.addKnob (knob (p (P::aWarpAmount), "Warp", S::medium));
            s.addKnob (knob (p (P::aSemitones), "Semi"));
            s.addKnob (knob (p (P::aCents), "Fine"));
            s.addKnob (knob (p (P::aLevel), "Level", S::medium));
            s.addKnob (knob (p (P::aPan), "Pan"));
            s.newRow();
            s.addKnob (std::make_unique<PropertyKnob> (state, P::oscVoices (o), "Unison", S::small,
                                                       1.0, (double) wt::maxUnison, 1.0, "", isAlive, 1.0));
            s.addKnob (knob (p (P::aDetune), "Detune"));
            s.addKnob (knob (p (P::aBlend), "Blend"));
            s.addKnob (knob (p (P::aWidth), "Width"));
            s.addKnob (knob (p (P::aPhase), "Phase"));
            s.addKnob (knob (p (P::aRandomPhase), "Rand"));

            addAndMakeVisible (panel);
        }

        //======================================================================
        {
            auto& s = page.add (std::make_unique<KnobSection> ("Sub"));
            s.addHeaderControl (toggle ("subOn", "On", false));
            s.addHeaderControl (choice ("subShape", { "Sine", "Triangle", "Saw", "Square" }));
            s.addHeaderControl (std::make_unique<PropertyChoiceBox> (state, "subOctave", juce::StringArray { "-2 oct", "-1 oct", "0 oct" },
                                                                     juce::Array<int> { -2, -1, 0 }, isAlive, -1));
            s.addKnob (knob (P::subLevel, "Level", S::medium));
        }
        {
            auto& s = page.add (std::make_unique<KnobSection> ("Noise"));
            s.addHeaderControl (toggle ("noiseOn", "On", false));
            s.addKnob (knob (P::noiseLevel, "Level", S::medium));
            s.addKnob (knob (P::noiseColour, "Colour"));
        }
        {
            auto& s = page.add (std::make_unique<KnobSection> ("Filter"));
            s.addHeaderControl (choice ("filterType", wt::getFilterTypeNames()));
            s.addKnob (knob (P::cutoff, "Cutoff", S::large));
            s.addKnob (knob (P::resonance, "Res", S::medium));
            s.addKnob (knob (P::drive, "Drive"));
            s.addKnob (knob (P::keyTrack, "Key"));
            s.addKnob (knob (P::filterEnv, "Env 2"));
        }
        {
            auto& s = page.add (std::make_unique<KnobSection> ("Voice"));
            s.addHeaderControl (std::make_unique<PropertyChoiceBox> (state, "polyphony",
                                                                     juce::StringArray { "Mono", "2", "4", "6", "8", "12", "16" },
                                                                     juce::Array<int> { 1, 2, 4, 6, 8, 12, 16 }, isAlive, 8));
            s.addHeaderControl (toggle ("legato", "Legato", false));
            s.addKnob (knob (P::glide, "Glide"));
            s.addKnob (knob (P::velocity, "Velocity"));
            s.addKnob (knob (P::volume, "Volume", S::large));
        }

        page.newRow();

        auto envelope = [&] (const juce::String& title, P::Param attack)
        {
            auto& s = page.add (std::make_unique<KnobSection> (title));
            s.addKnob (knob (attack, "A"));
            s.addKnob (knob ((P::Param) (attack + 1), "D"));
            s.addKnob (knob ((P::Param) (attack + 2), "S"));
            s.addKnob (knob ((P::Param) (attack + 3), "R"));
        };

        envelope ("Amp", P::ampAttack);
        envelope ("Env 2", P::env2Attack);
        envelope ("Env 3", P::env3Attack);

        for (int i = 0; i < 2; ++i)
        {
            auto& s = page.add (std::make_unique<KnobSection> ("LFO " + juce::String (i + 1)));
            s.addHeaderControl (choice (P::lfoShape (i), wt::getLfoShapeNames()));
            s.addHeaderControl (choice (P::lfoSync (i), P::getLfoSyncNames()));
            s.addHeaderControl (toggle (P::lfoRetrigger (i), "Retrig", true));
            s.addKnob (knob (i == 0 ? P::lfo1Rate : P::lfo2Rate, "Rate", S::medium));
        }

        page.newRow();

        for (int i = 0; i < wt::numModSlots; ++i)
        {
            if (i == wt::numModSlots / 2)
                page.newRow();

            auto& s = page.add (std::make_unique<KnobSection> (juce::String (i + 1)));
            s.addHeaderControl (choice (P::modSource (i), wt::getModSourceNames()));
            s.addHeaderControl (choice (P::modDest (i), wt::getModDestNames()));
            s.addKnob (knob ((P::Param) (P::mod1Amount + i), "Amount"));
        }

        addAndMakeVisible (presetBar);
        addAndMakeVisible (page);

        const int oscWidth = juce::jmax (oscPanels[0]->getPreferredWidth(), oscPanels[1]->getPreferredWidth());
        const int width = juce::jmax (minWidth, page.getPreferredWidth(), 2 * oscWidth + 3 * margin);
        setSize (width, PresetBar::height + oscPanels[0]->getPreferredHeight() + margin + page.getPreferredHeight());

        startTimerHz (30);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff232327));
    }

    void resized() override
    {
        auto area = getLocalBounds();
        presetBar.setBounds (area.removeFromTop (PresetBar::height));

        auto top = area.removeFromTop (oscPanels[0]->getPreferredHeight() + margin).reduced (margin, 0).withTrimmedTop (margin);
        const int half = (top.getWidth() - margin) / 2;
        oscPanels[0]->setBounds (top.removeFromLeft (half));
        top.removeFromLeft (margin);
        oscPanels[1]->setBounds (top);

        page.setBounds (area);
    }

private:
    static constexpr int minWidth = 720;
    static constexpr int margin = 6;

    plugins::WavetablePlugin* getSynth() const  { return dynamic_cast<plugins::WavetablePlugin*> (plugin.get()); }

    //==========================================================================
    // A table, drawn as its frames receding back and up to the right, with
    // the frame the oscillator is at lit. Clicking the name picks another.
    class WaveView : public juce::Component
    {
    public:
        WaveView (WavetableEditor& e, int oscIndex) : editor (e), osc (oscIndex)
        {
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        void update (std::shared_ptr<const wt::Table> newTable, float knobPosition, float livePosition, bool enabled)
        {
            const bool changed = newTable != table;

            if (! changed && std::abs (knobPosition - position) < 1.0e-4f && std::abs (livePosition - live) < 1.0e-4f && enabled == on)
                return;

            table = std::move (newTable);
            position = knobPosition;
            live = livePosition;
            on = enabled;

            if (changed)
                rebuildFrames();

            repaint();
        }

        void resized() override  { rebuildFrames(); }

        void paint (juce::Graphics& g) override
        {
            auto bounds = getLocalBounds().toFloat();
            g.setColour (juce::Colour (0xff1b1b20));
            g.fillRoundedRectangle (bounds, 3.0f);

            auto label = getLocalBounds().removeFromTop (labelHeight).reduced (6, 0);
            g.setFont (uiFont (fonts::normal, juce::Font::bold));
            g.setColour (juce::Colour (0xffe0a24f));
            const juce::String title = osc == 0 ? "OSC A" : "OSC B";
            g.drawText (title, label, juce::Justification::centredLeft);

            const int titleWidth = juce::GlyphArrangement::getStringWidthInt (juce::Font (uiFont (fonts::normal, juce::Font::bold)), title) + 10;
            auto name = label.withTrimmedLeft (titleWidth);
            g.setFont (uiFont (fonts::normal));
            g.setColour (juce::Colour (0xffd8d8e0));
            nameArea = name.withWidth (juce::jmin (name.getWidth(), 260));
            g.drawText ((table != nullptr ? table->name : juce::String ("-")) + juce::String::fromUTF8 (" \xe2\x96\xbe"),
                        nameArea, juce::Justification::centredLeft);

            if (table != nullptr)
            {
                g.setFont (uiFont (fonts::small));
                g.setColour (juce::Colour (0xff8a8a94));
                g.drawText (juce::String (table->numFrames) + (table->numFrames == 1 ? " frame" : " frames"),
                            label, juce::Justification::centredRight);
            }

            if (message.isNotEmpty())
            {
                g.setColour (juce::Colour (0xffe06a5a));
                g.setFont (uiFont (fonts::small));
                g.drawText (message, getLocalBounds().removeFromBottom (18).reduced (6, 0), juce::Justification::centredLeft);
            }

            if (table == nullptr || framePaths.empty())
                return;

            const float alpha = on ? 1.0f : 0.35f;

            for (size_t i = framePaths.size(); i-- > 0;)
            {
                g.setColour (juce::Colour (0xff6c7a8c).withAlpha (0.35f * alpha));
                g.strokePath (framePaths[i], juce::PathStrokeType (1.0f));
            }

            auto drawAt = [&] (float pos, juce::Colour colour, float thickness)
            {
                const auto path = framePath (pos);
                g.setColour (colour.withMultipliedAlpha (alpha));
                g.strokePath (path, juce::PathStrokeType (thickness, juce::PathStrokeType::curved));
            };

            drawAt (position, juce::Colour (0xff6fc3ef), 2.0f);

            if (live >= 0.0f && std::abs (live - position) > 0.002f)
                drawAt (live, juce::Colour (0xffe0a24f), 1.5f);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.y < labelHeight + 4)
                showTableMenu();
        }

        void setMessage (const juce::String& text)  { message = text; repaint(); }

    private:
        static constexpr int labelHeight = 22;
        static constexpr int pointsPerFrame = 160;
        static constexpr int maxDrawnFrames = 20;

        juce::Rectangle<float> plotArea() const
        {
            return getLocalBounds().toFloat().withTrimmedTop ((float) labelHeight).reduced (8.0f, 6.0f);
        }

        // Where frame f (0..1 through the table) sits: further back is higher and to the right.
        juce::Rectangle<float> frameArea (float depth) const
        {
            auto area = plotArea();
            const float shiftX = area.getWidth() * 0.18f, shiftY = area.getHeight() * 0.42f;
            const auto box = area.withWidth (area.getWidth() - shiftX).withHeight (area.getHeight() - shiftY);
            return box.translated (shiftX * depth, shiftY * (1.0f - depth));
        }

        juce::Path framePath (float pos) const
        {
            juce::Path path;

            if (table == nullptr || table->numFrames == 0)
                return path;

            const float x = pos * (float) (table->numFrames - 1);
            const int f0 = juce::jlimit (0, table->numFrames - 1, (int) x);
            const int f1 = juce::jmin (f0 + 1, table->numFrames - 1);
            const float t = x - (float) f0;
            const auto area = frameArea (pos);
            const float* a = table->raw.data() + (size_t) f0 * wt::frameSize;
            const float* b = table->raw.data() + (size_t) f1 * wt::frameSize;

            for (int i = 0; i <= pointsPerFrame; ++i)
            {
                const int index = juce::jmin (wt::frameSize - 1, i * wt::frameSize / pointsPerFrame);
                const float v = a[index] + (b[index] - a[index]) * t;
                const juce::Point<float> p (area.getX() + area.getWidth() * (float) i / pointsPerFrame,
                                            area.getCentreY() - v * area.getHeight() * 0.45f);

                if (i == 0)
                    path.startNewSubPath (p);
                else
                    path.lineTo (p);
            }

            return path;
        }

        void rebuildFrames()
        {
            framePaths.clear();

            if (table == nullptr)
                return;

            const int drawn = juce::jmin (table->numFrames, maxDrawnFrames);

            for (int i = 0; i < drawn; ++i)
                framePaths.push_back (framePath (drawn > 1 ? (float) i / (float) (drawn - 1) : 0.0f));
        }

        void showTableMenu()
        {
            auto* synth = editor.getSynth();

            if (synth == nullptr)
                return;

            const int current = synth->hasImportedTable (osc) ? -1 : synth->tableValue[osc].get();
            juce::PopupMenu menu;
            juce::StringArray categories;

            for (int i = 0; i < wt::getNumFactoryTables(); ++i)
                categories.addIfNotAlreadyThere (wt::getFactoryTableCategory (i));

            for (const auto& category : categories)
            {
                juce::PopupMenu sub;
                bool holdsCurrent = false;

                for (int i = 0; i < wt::getNumFactoryTables(); ++i)
                {
                    if (wt::getFactoryTableCategory (i) != category)
                        continue;

                    sub.addItem (1 + i, wt::getFactoryTableName (i), true, i == current);
                    holdsCurrent = holdsCurrent || i == current;
                }

                menu.addSubMenu (category, sub, true, nullptr, holdsCurrent);
            }

            menu.addSeparator();
            menu.addItem (importId, TRANS ("Import from audio file..."));

            forThisPlatform (menu).showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (nameArea)),
                                                  [safe = juce::Component::SafePointer<WaveView> (this)] (int result)
            {
                if (safe == nullptr || result == 0)
                    return;

                auto* s = safe->editor.getSynth();

                if (s == nullptr)
                    return;

                if (result == importId)
                    safe->chooseFile();
                else
                {
                    s->selectFactoryTable (safe->osc, result - 1);
                    safe->setMessage ({});
                }
            });
        }

        void chooseFile()
        {
            chooser = std::make_unique<juce::FileChooser> (TRANS ("Import a wavetable"),
                                                           juce::File::getSpecialLocation (juce::File::userHomeDirectory),
                                                           "*.wav;*.aif;*.aiff;*.flac");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<WaveView> (this)] (const juce::FileChooser& fc)
            {
                if (safe == nullptr || fc.getResult() == juce::File())
                    return;

                if (auto* s = safe->editor.getSynth())
                    safe->setMessage (s->importTable (safe->osc, fc.getResult()));
            });
        }

        static constexpr int importId = 10000;

        WavetableEditor& editor;
        const int osc;
        std::shared_ptr<const wt::Table> table;
        std::vector<juce::Path> framePaths;
        float position = -1.0f, live = -1.0f;
        bool on = true;
        juce::String message;
        juce::Rectangle<int> nameArea;
        std::unique_ptr<juce::FileChooser> chooser;
    };

    //==========================================================================
    class OscPanel : public juce::Component
    {
    public:
        OscPanel (WavetableEditor& e, int oscIndex) : view (e, oscIndex), section ({})
        {
            addAndMakeVisible (view);
            addAndMakeVisible (section);
        }

        int getPreferredWidth() const   { return section.getPreferredWidth(); }
        int getPreferredHeight() const  { return viewHeight + 4 + section.getPreferredHeight(); }

        void resized() override
        {
            auto area = getLocalBounds();
            view.setBounds (area.removeFromTop (viewHeight));
            area.removeFromTop (4);
            section.setBounds (area);
        }

        static constexpr int viewHeight = 150;

        WaveView view;
        KnobSection section;
    };

    void timerCallback() override
    {
        auto* synth = getSynth();

        if (synth == nullptr)
        {
            // EditSync deleted the plugin under us; the window is about to close.
            setEnabled (false);
            stopTimer();
            return;
        }

        page.refresh();

        for (int o = 0; o < 2; ++o)
        {
            auto& panel = *oscPanels[(size_t) o];
            panel.section.refresh();
            panel.view.update (synth->getTable (o),
                               synth->getParam (plugins::WavetablePlugin::oscParam (o, plugins::WavetablePlugin::aPosition)).getCurrentValue(),
                               synth->getLivePosition (o), synth->oscOnValue[o].get());
        }
    }

    te::SafeSelectable<te::Plugin> plugin;
    PresetBar presetBar;
    std::array<std::unique_ptr<OscPanel>, 2> oscPanels;
    KnobPage page;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WavetableEditor)
};

} // namespace carve::app
