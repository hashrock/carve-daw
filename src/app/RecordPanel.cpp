#include "RecordPanel.h"

#include <array>
#include <cmath>

#include "AccentColour.h"
#include "Fonts.h"

namespace carve::app
{

// Both channels' peaks, falling as the mixer's do. Red at the end once full
// scale was reached, until it is clicked or the input is opened again.
class RecordPanel::Meter final : public juce::Component,
                                 public juce::SettableTooltipClient
{
public:
    void push (int channel, float peak)
    {
        auto& shown = levels[(size_t) channel];
        const auto next = std::max (peak, shown * 0.85f);
        const auto now = next < 0.0005f ? 0.0f : next;
        const bool over = clipped || peak >= 0.9999f;
        if (juce::exactlyEqual (now, shown) && over == clipped)
            return;
        shown = now;
        clipped = over;
        repaint();
    }

    void reset()
    {
        levels = {};
        clipped = false;
        repaint();
    }

    void setChannels (int n)
    {
        if (std::exchange (channels, n) != n)
            repaint();
    }

    void mouseDown (const juce::MouseEvent&) override  { reset(); }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        const auto light = area.removeFromRight (8.0f);
        area.removeFromRight (2.0f);
        g.setColour (clipped ? juce::Colour (0xffe5484d) : juce::Colour (0xff1d1d21));
        g.fillRect (light);

        const auto height = (area.getHeight() - (float) (channels - 1)) / (float) channels;
        for (int ch = 0; ch < channels; ++ch)
        {
            auto bar = area.removeFromTop (height);
            area.removeFromTop (1.0f);
            g.setColour (juce::Colour (0xff1d1d21));
            g.fillRect (bar);
            const auto db = juce::Decibels::gainToDecibels (levels[(size_t) ch], -60.0f);
            g.setColour (db > -6.0f ? juce::Colour (0xffd9a53a) : juce::Colour (0xff62b866));
            g.fillRect (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f)));
        }
    }

private:
    std::array<float, 2> levels {};
    int channels = 1;
    bool clipped = false;
};

//==============================================================================
RecordPanel::RecordPanel() : meter (std::make_unique<Meter>())
{
    const auto label = [this] (juce::Label& l, juce::Colour colour, float size)
    {
        l.setFont (uiFont (size));
        l.setColour (juce::Label::textColourId, colour);
        l.setMinimumHorizontalScale (0.8f);
        addAndMakeVisible (l);
    };
    label (title, juce::Colour (0xffd8d8dc), fonts::small);
    label (input, juce::Colour (0xffa0a0a8), fonts::small);
    label (timing, juce::Colour (0xffa0a0a8), fonts::small);
    title.setText (TRANS ("Recording input"), juce::dontSendNotification);
    timing.setText (TRANS ("Shift"), juce::dontSendNotification);

    chooser.setTitle (TRANS ("Recording input"));
    chooser.onClick = [this] { showInputs(); };
    addAndMakeVisible (chooser);

    mono.setButtonText (TRANS ("Mono"));
    stereo.setButtonText (TRANS ("Stereo"));
    mono.setConnectedEdges (juce::Button::ConnectedOnRight);
    stereo.setConnectedEdges (juce::Button::ConnectedOnLeft);
    mono.onClick = [this] { source.setChannels (1); refresh(); };
    stereo.onClick = [this] { source.setChannels (2); refresh(); };
    addAndMakeVisible (mono);
    addAndMakeVisible (stereo);

    level.setButtonText (TRANS ("Level"));
    level.setTooltip (TRANS ("Listen to the input's level without recording"));
    level.onClick = [this]
    {
        meter->reset();
        source.setListening (! source.isListening());
        refresh();
    };
    addAndMakeVisible (level);

    meter->setTooltip (TRANS ("The input's level. The end stays red once it was too loud; click to clear"));
    addAndMakeVisible (*meter);

    countIn.setButtonText (TRANS ("Count-in"));
    countIn.setTooltip (TRANS ("One bar of clicks before a take begins. Only with the song stopped"));
    countIn.onClick = [this] { source.setCountIn (! source.countIn()); refresh(); };
    metronome.setButtonText (TRANS ("Metronome"));
    metronome.setTooltip (TRANS ("Clicks on the beat while recording. Never in what is recorded or exported, unless the microphone hears it"));
    metronome.onClick = [this] { source.setMetronome (! source.metronome()); refresh(); };
    addAndMakeVisible (countIn);
    addAndMakeVisible (metronome);

    offset.setSliderStyle (juce::Slider::IncDecButtons);
    offset.setIncDecButtonsMode (juce::Slider::incDecButtonsDraggable_Vertical);
    offset.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 72, forTouch (20, 36));
    offset.setRange (-500.0, 500.0, 1.0);
    offset.setTextValueSuffix (" ms");
    offset.setTitle (TRANS ("Shift"));
    offset.setTooltip (TRANS ("Moves what is recorded from now on: below 0 earlier, above 0 later. For a device that is always a little off"));
    offset.onValueChange = [this] { source.setOffsetMs (offset.getValue()); };
    addAndMakeVisible (offset);

    for (auto* b : { &mono, &stereo, &level, &countIn, &metronome })
        setAccentColour (*b, juce::TextButton::buttonOnColourId, palette::dimAccent);
}

RecordPanel::~RecordPanel() = default;

void RecordPanel::setSource (Source s)
{
    source = std::move (s);
    refresh();
}

void RecordPanel::refresh()
{
    // Not before it is looked at: the inputs are asked of the system.
    if (source.channels == nullptr || ! isVisible())
        return;

    const auto names = source.inputNames();
    const auto name = source.inputName();
    const auto chosen = source.chosenInput();
    chooser.setVisible (! names.isEmpty());
    input.setVisible (names.isEmpty());
    chooser.setButtonText (chosen.isNotEmpty() ? chosen : TRANS ("System's input"));
    // Known only while it is open, on a phone: which microphone it is.
    input.setText (name.isNotEmpty() ? name : TRANS ("This device's microphone, or the one plugged in"), juce::dontSendNotification);

    mono.setToggleState (source.channels() == 1, juce::dontSendNotification);
    stereo.setToggleState (source.channels() == 2, juce::dontSendNotification);
    meter->setChannels (source.channels());
    level.setToggleState (source.isListening(), juce::dontSendNotification);
    countIn.setToggleState (source.countIn(), juce::dontSendNotification);
    metronome.setToggleState (source.metronome(), juce::dontSendNotification);
    offset.setValue (source.offsetMs(), juce::dontSendNotification);
}

void RecordPanel::tick()
{
    if (source.takePeak == nullptr)
        return;
    const bool open = source.isInputOpen();
    for (int ch = 0; ch < 2; ++ch)
    {
        const auto peak = source.takePeak (ch);
        meter->push (ch, open ? peak : 0.0f);
    }
}

void RecordPanel::showInputs()
{
    juce::PopupMenu menu;
    const auto names = source.inputNames();
    const auto chosen = source.chosenInput();
    menu.addItem (1, TRANS ("System's input"), true, chosen.isEmpty());
    menu.addSeparator();
    for (int i = 0; i < names.size(); ++i)
        menu.addItem (i + 2, names[i], true, names[i] == chosen);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (chooser),
                        [safe = juce::Component::SafePointer (this), names] (int result)
                        {
                            if (safe == nullptr || result == 0)
                                return;
                            safe->source.chooseInput (result == 1 ? juce::String() : names[result - 2]);
                            safe->refresh();
                        });
}

void RecordPanel::paint (juce::Graphics& g)
{
    g.setColour (juce::Colour (0xff3a3a40));
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
}

void RecordPanel::resized()
{
    constexpr int row = forTouch (24, 44), gap = forTouch (6, 8);
    auto area = getLocalBounds().reduced (8, 6);
    title.setBounds (area.removeFromTop (18));
    area.removeFromTop (2);

    const auto first = area.removeFromTop (row);
    chooser.setBounds (first);
    input.setBounds (first);
    area.removeFromTop (gap);

    auto second = area.removeFromTop (row);
    mono.setBounds (second.removeFromLeft (second.getWidth() / 2));
    stereo.setBounds (second);
    area.removeFromTop (gap);

    auto third = area.removeFromTop (row);
    level.setBounds (third.removeFromLeft (forTouch (64, 84)));
    third.removeFromLeft (8);
    meter->setBounds (third.withSizeKeepingCentre (third.getWidth(), 14));
    area.removeFromTop (gap);

    auto fourth = area.removeFromTop (row);
    countIn.setBounds (fourth.removeFromLeft (fourth.getWidth() / 2 - gap / 2));
    metronome.setBounds (fourth.withTrimmedLeft (gap));
    area.removeFromTop (gap);

    auto fifth = area.removeFromTop (row);
    timing.setBounds (fifth.removeFromLeft (forTouch (72, 96)));
    offset.setBounds (fifth);
}

} // namespace carve::app
