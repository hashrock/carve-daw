#pragma once

#include <functional>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "TextFit.h"

namespace carve::app
{

// Off unless the user turns it on in Settings > Audio output.
inline constexpr const char* showAudioLoadSettingKey = "showAudioLoad";

// What the device manager measures around its callbacks anyway: nothing is
// added to the audio thread to show it, and reading it takes no lock.
struct AudioLoad
{
    double proportion = 0.0;   // of the time a block lasts, spent making it
    int overruns = 0;          // since the device opened
};

using AudioLoadSource = std::function<AudioLoad()>;

inline AudioLoad audioLoadOf (const juce::AudioDeviceManager& devices)
{
    return { devices.getCpuUsage(), devices.getXRunCount() };
}

// Many readings in, a few figures a second out: the highest load since the
// last figure, as an average would hide the moment that nearly broke up, and
// how many times the sound has broken up.
class AudioLoadReadout
{
public:
    // Of the transport bar's 30 a second.
    static constexpr int readingsPerFigure = 10;

    // True when there is a new figure to show.
    bool take (const AudioLoad& now)
    {
        highest = juce::jmax (highest, now.proportion);

        // The count is the device's, so it starts again with another device,
        // and what it had before this looked is not news. One late block can
        // be counted twice, by the driver and by JUCE, and several come in a
        // row: together they are one break in the sound.
        brokeUp = brokeUp || (lastOverruns >= 0 && now.overruns > lastOverruns);
        lastOverruns = now.overruns;

        if (++readings < readingsPerFigure && percent >= 0)
            return false;

        percent = juce::roundToInt (highest * 100.0);
        dropouts += brokeUp ? 1 : 0;
        highest = 0.0;
        readings = 0;
        brokeUp = false;
        return true;
    }

    int getPercent() const   { return juce::jmax (0, percent); }
    int getDropouts() const  { return dropouts; }
    void clearDropouts()     { dropouts = 0; }

private:
    double highest = 0.0;
    int percent = -1, dropouts = 0, readings = 0, lastOverruns = -1;
    bool brokeUp = false;
};

// "CPU 23%", and once the sound has broken up, how many times. A label, so
// that it is painted only when what it says changes, and VoiceOver reads it.
class AudioLoadView : public juce::Label
{
public:
    static constexpr int preferredHeight = 16;
    static constexpr int highPercent = 80;   // little left for one more track

    AudioLoadView()
    {
        setFont (uiFont (fonts::small));
        setBorderSize ({});
        setTooltip (TRANS ("How much of the time there is goes into making the sound: at 100% it breaks up. Click to count dropouts from zero"));
        show();
    }

    void update (const AudioLoad& now)
    {
        if (readout.take (now))
            show();
    }

    // Room for whatever it may come to say, so it never moves its neighbours.
    int getIdealWidth() const
    {
        return juce::GlyphArrangement::getStringWidthInt (getFont(), textFor (100, 99)) + 4;
    }

    void resized() override
    {
        juce::Label::resized();
        show();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! e.mouseWasClicked())
            return;

        readout.clearDropouts();
        show();
    }

private:
    static juce::String dropoutsText (int dropouts)
    {
        return TRANS ("Dropouts <n>").replace ("<n>", dropouts > 99 ? "99+" : juce::String (dropouts));
    }

    static juce::String textFor (int percent, int dropouts)
    {
        const auto load = "CPU " + juce::String (percent) + "%";
        return dropouts == 0 ? load : load + "  " + dropoutsText (dropouts);
    }

    bool fits (const juce::String& text) const
    {
        return textFit::widthFor (text, getFont(), getWidth(), 0) == getWidth();
    }

    void show()
    {
        const auto percent = readout.getPercent();
        auto text = textFor (percent, readout.getDropouts());

        // No room for both: that it broke up says more than how near it is to.
        if (readout.getDropouts() > 0 && ! fits (text))
            text = dropoutsText (readout.getDropouts());

        setText (text, juce::dontSendNotification);
        setColour (textColourId, juce::Colour (readout.getDropouts() > 0 ? 0xffff7a5c
                                               : percent >= highPercent  ? 0xffe0a24f
                                                                         : 0xff9a9aa4));
    }

    AudioLoadReadout readout;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioLoadView)
};

} // namespace carve::app
