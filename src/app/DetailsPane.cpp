#include "DetailsPane.h"

#include "Fonts.h"

namespace carve::app
{

DetailsPane::DetailsPane (juce::Component& clipPanel, juce::Component& trackPanel) : clip (clipPanel), track (trackPanel)
{
    // The word on the transport bar's button, which brings it back.
    title.setText (TRANS ("Details"), juce::dontSendNotification);
    title.setFont (uiFont (fonts::small));
    title.setColour (juce::Label::textColourId, juce::Colour (0xffa0a0a8));
    title.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (title);

    putAwayButton.setFlat (true);
    putAwayButton.setTooltip (TRANS ("Put the details away"));
    putAwayButton.setTitle (TRANS ("Put the details away"));
    putAwayButton.onClick = [this] { if (onPutAway) onPutAway(); };
    addAndMakeVisible (putAwayButton);

    addChildComponent (clip);
    addChildComponent (track);
    show (Shows::clip);
}

void DetailsPane::show (Shows what)
{
    clip.setVisible (what == Shows::clip);
    track.setVisible (what == Shows::track);
}

void DetailsPane::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff2b2b30));
    g.setColour (juce::Colour (0xff232327));
    g.fillRect (getLocalBounds().removeFromTop (headerHeight));
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawVerticalLine (0, 0.0f, (float) headerHeight);
}

void DetailsPane::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop (headerHeight).withTrimmedLeft (1).reduced (4, 2);
    putAwayButton.setBounds (header.removeFromRight (forTouch (24, 44)));
    title.setBounds (header.withTrimmedLeft (4));

    clip.setBounds (area);
    track.setBounds (area);
}

} // namespace carve::app
