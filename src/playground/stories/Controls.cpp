// The small parts: knobs, knob panels, icon buttons.

#include "app/IconButton.h"
#include "app/Knobs.h"
#include "playground/Story.h"

using namespace carve::app;
using carve::playground::Gallery;

namespace
{
    std::unique_ptr<ValueKnob> valueKnob (const juce::String& name, KnobSize size, double min, double max,
                                          double value, bool bipolar = false)
    {
        auto knob = std::make_unique<ValueKnob> (name, size, min, max, 0.01, bipolar ? 0.0 : min, bipolar);
        knob->setValue (value);
        knob->setSize (knob->getPreferredWidth(), knob->getPreferredHeight());
        return knob;
    }

    // A section of a synth's knobs, the way the 4OSC editor builds one.
    std::unique_ptr<KnobSection> filterSection()
    {
        auto section = std::make_unique<KnobSection> ("Filter");
        section->addKnob (valueKnob ("Cutoff", KnobSize::large, 20.0, 20000.0, 2400.0));
        section->addKnob (valueKnob ("Resonance", KnobSize::medium, 0.0, 1.0, 0.35));
        section->addKnob (valueKnob ("Env", KnobSize::medium, -1.0, 1.0, 0.4, true));
        section->newRow();
        section->addKnob (valueKnob ("Attack", KnobSize::small, 0.0, 1.0, 0.05));
        section->addKnob (valueKnob ("Decay", KnobSize::small, 0.0, 1.0, 0.4));
        section->addKnob (valueKnob ("Sustain", KnobSize::small, 0.0, 1.0, 0.7));
        section->addKnob (valueKnob ("Release", KnobSize::small, 0.0, 1.0, 0.3));
        return section;
    }

    // Icon's enumerators, in order, for the gallery's captions.
    const char* const iconNames[] = {
        "play", "pause", "stop", "record", "loop", "rewind", "fastForward",
        "mixer", "exportFile", "undo", "redo", "save", "open",
        "instrument", "pianoRoll",
        "plus", "clone", "menu",
        "pencil", "select",
        "zoomIn", "zoomOut", "rowsTaller", "rowsShorter",
        "folder", "audioFile", "star", "arrowUp", "speaker",
        "capture", "keyboard",
        "trash", "magnet",
        "pitchCurve",
        "video",
        "eraser", "fill", "onionSkin", "eye", "eyeClosed",
        "fullScreen", "sidePanel",
        "paste", "settings",
        "selectRectangle", "lasso",
        "followPlayhead",
        "minus", "cut", "check", "close",
        "move", "stretch", "duplicate", "openWindow",
        "putAwayLeft", "putAwayRight",
        "back", "noteLane"
    };

    // A new Icon has to be named above, or the captions slide off by one.
    static_assert (std::size (iconNames) == (size_t) Icon::noteLane + 1);
}

CARVE_STORY ("Controls", "Knob")
{
    story.add ("Sizes", []
    {
        auto gallery = std::make_unique<Gallery>();
        gallery->add (valueKnob ("Small", KnobSize::small, 0.0, 1.0, 0.3), "small");
        gallery->add (valueKnob ("Medium", KnobSize::medium, 0.0, 1.0, 0.5), "medium");
        gallery->add (valueKnob ("Large", KnobSize::large, 0.0, 1.0, 0.7), "large");
        gallery->add (valueKnob ("XLarge", KnobSize::xlarge, 0.0, 1.0, 0.9), "xlarge");
        return gallery;
    });

    story.add ("Values", []
    {
        auto gallery = std::make_unique<Gallery>();
        gallery->add (valueKnob ("Min", KnobSize::large, 0.0, 1.0, 0.0), "min");
        gallery->add (valueKnob ("Mid", KnobSize::large, 0.0, 1.0, 0.5), "half");
        gallery->add (valueKnob ("Max", KnobSize::large, 0.0, 1.0, 1.0), "max");
        gallery->add (valueKnob ("Pan", KnobSize::large, -1.0, 1.0, 0.0, true), "bipolar 0");
        gallery->add (valueKnob ("Pan", KnobSize::large, -1.0, 1.0, -0.6, true), "bipolar -");
        gallery->add (valueKnob ("Pan", KnobSize::large, -1.0, 1.0, 0.8, true), "bipolar +");
        return gallery;
    });

    story.add ("Long name", []
    {
        auto gallery = std::make_unique<Gallery>();
        gallery->add (valueKnob ("Sub Oscillator Level", KnobSize::small, 0.0, 1.0, 0.4));
        gallery->add (valueKnob ("Glide", KnobSize::small, 0.0, 1.0, 0.4));
        return gallery;
    });

    story.add ("Japanese names", []
    {
        auto gallery = std::make_unique<Gallery>();
        gallery->add (valueKnob (juce::String::fromUTF8 ("音量"), KnobSize::small, 0.0, 1.0, 0.4));
        gallery->add (valueKnob (juce::String::fromUTF8 ("カットオフ周波数"), KnobSize::medium, 20.0, 20000.0, 2400.0));
        gallery->add (valueKnob (juce::String::fromUTF8 ("サブオシレーターの音量"), KnobSize::small, 0.0, 1.0, 0.4));
        return gallery;
    });
}

CARVE_STORY ("Controls", "KnobPage")
{
    story.add ("One section", []
    {
        auto section = filterSection();
        section->setSize (section->getPreferredWidth(), section->getPreferredHeight());
        return std::unique_ptr<juce::Component> (std::move (section));
    });

    story.add ("Page", []
    {
        auto page = std::make_unique<KnobPage>();
        page->add (filterSection());

        auto amp = std::make_unique<KnobSection> ("Amp");
        amp->addKnob (valueKnob ("Level", KnobSize::xlarge, 0.0, 1.0, 0.8));
        amp->addKnob (valueKnob ("Pan", KnobSize::medium, -1.0, 1.0, -0.2, true));
        page->add (std::move (amp));

        page->newRow();

        auto lfo = std::make_unique<KnobSection> ("LFO");
        lfo->addKnob (valueKnob ("Rate", KnobSize::medium, 0.0, 1.0, 0.3));
        lfo->addKnob (valueKnob ("Depth", KnobSize::medium, 0.0, 1.0, 0.6));
        page->add (std::move (lfo));

        auto drum = std::make_unique<KnobSection> ("Kick");
        drum->setCentred (true);
        drum->addKnob (valueKnob ("Tune", KnobSize::medium, -12.0, 12.0, 3.0, true));
        drum->newRow();
        drum->addKnob (valueKnob ("Decay", KnobSize::small, 0.0, 1.0, 0.5));
        drum->addKnob (valueKnob ("Click", KnobSize::small, 0.0, 1.0, 0.2));
        page->add (std::move (drum));

        page->setSize (juce::jmax (560, page->getPreferredWidth()), page->getPreferredHeight());
        return std::unique_ptr<juce::Component> (std::move (page));
    });

    // Many sections on one row: the page is as wide as they make it.
    story.add ("Many sections", []
    {
        auto page = std::make_unique<KnobPage>();
        const char* const names[] = { "Osc 1", "Osc 2", "Osc 3", "Filter", "Env", "LFO", "Delay", "Reverb" };

        for (auto* name : names)
        {
            auto section = std::make_unique<KnobSection> (name);
            section->addKnob (valueKnob ("Level", KnobSize::medium, 0.0, 1.0, 0.6));
            section->addKnob (valueKnob ("Tone", KnobSize::small, 0.0, 1.0, 0.3));
            page->add (std::move (section));
        }

        page->setSize (page->getPreferredWidth(), page->getPreferredHeight());
        return std::unique_ptr<juce::Component> (std::move (page));
    });
}

CARVE_STORY ("Controls", "IconButton")
{
    // Every icon the app draws, in each of the three looks.
    const auto everyIcon = [] (bool flat, bool on)
    {
        return [flat, on]
        {
            auto gallery = std::make_unique<Gallery> (10, 8);

            for (int i = 0; i <= (int) Icon::putAwayRight; ++i)
            {
                // No text, as the app's toolbars have them: the word would sit beside the symbol.
                auto button = std::make_unique<IconButton> ("", (Icon) i);
                button->setFlat (flat);
                button->setFilledWhenOn (flat && on);
                button->setClickingTogglesState (true);
                button->setToggleState (on, juce::dontSendNotification);
                button->setSize (36, 30);
                gallery->add (std::move (button), iconNames[i]);
            }

            return gallery;
        };
    };

    story.add ("Bordered", everyIcon (false, false));
    story.add ("Bordered on", everyIcon (false, true));
    story.add ("Flat", everyIcon (true, false));
    story.add ("Flat filled when on", everyIcon (true, true));

    story.add ("With a word", []
    {
        auto gallery = std::make_unique<Gallery>();

        for (auto [word, icon] : { std::pair { "Play", Icon::play }, { "Mixer", Icon::mixer },
                                   { "Export", Icon::exportFile }, { "Capture", Icon::capture } })
        {
            auto button = std::make_unique<IconButton> (word, icon);
            button->setSize (96, 30);
            gallery->add (std::move (button));
        }

        return gallery;
    });

    story.add ("Disabled", []
    {
        auto gallery = std::make_unique<Gallery>();

        for (auto icon : { Icon::play, Icon::record, Icon::undo, Icon::redo, Icon::trash })
        {
            auto button = std::make_unique<IconButton> ("", icon);
            button->setEnabled (false);
            button->setSize (36, 30);
            gallery->add (std::move (button));
        }

        return gallery;
    });
}

// The shared rules for buttons (app/Palette.h): the three kinds, a switch on
// and off, and each disabled; check boxes, a slider and a stepper beside them.
CARVE_STORY ("Controls", "Buttons")
{
    const auto states = [] (bool enabled)
    {
        return [enabled]
        {
            auto gallery = std::make_unique<Gallery> (4);

            const auto add = [&] (std::unique_ptr<juce::Component> c, const juce::String& caption)
            {
                c->setEnabled (enabled);
                gallery->add (std::move (c), caption);
            };

            for (auto [caption, role] : { std::pair { "normal", ButtonRole::normal },
                                          { "primary", ButtonRole::primary },
                                          { "destructive", ButtonRole::destructive } })
            {
                auto b = std::make_unique<juce::TextButton> (juce::String (caption).substring (0, 1).toUpperCase()
                                                             + juce::String (caption).substring (1));
                setButtonRole (*b, role);
                b->setSize (110, 26);
                add (std::move (b), caption);
            }

            {
                auto off = std::make_unique<juce::TextButton> ("On");
                off->setClickingTogglesState (true);
                off->setSize (56, 22);
                add (std::move (off), "switch off");
            }

            {
                auto on = std::make_unique<juce::TextButton> ("On");
                on->setClickingTogglesState (true);
                on->setToggleState (true, juce::dontSendNotification);
                on->setSize (56, 22);
                add (std::move (on), "switch on");
            }

            for (bool ticked : { false, true })
            {
                auto t = std::make_unique<juce::ToggleButton> ("LOOP");
                t->setToggleState (ticked, juce::dontSendNotification);
                t->setSize (90, 24);
                add (std::move (t), ticked ? "ticked" : "unticked");
            }

            {
                auto icon = std::make_unique<IconButton> ("", Icon::magnet);
                icon->setClickingTogglesState (true);
                icon->setToggleState (true, juce::dontSendNotification);
                icon->setSize (36, 30);
                add (std::move (icon), "icon on");
            }

            {
                auto slider = std::make_unique<juce::Slider> (juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
                slider->setRange (0.0, 1.0);
                slider->setValue (0.6, juce::dontSendNotification);
                slider->setSize (160, 24);
                add (std::move (slider), "slider");
            }

            {
                auto stepper = std::make_unique<juce::Slider> (juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft);
                stepper->setRange (-12.0, 12.0, 1.0);
                stepper->setTextBoxStyle (juce::Slider::TextBoxLeft, false, 48, 22);
                stepper->setSize (130, 24);
                add (std::move (stepper), "stepper");
            }

            {
                auto combo = std::make_unique<juce::ComboBox>();
                combo->addItem ("1/16", 1);
                combo->setSelectedId (1, juce::dontSendNotification);
                combo->setSize (90, 24);
                add (std::move (combo), "combo box");
            }

            return gallery;
        };
    };

    story.add ("Enabled", states (true));
    story.add ("Disabled", states (false));
}
