#include "TrackPanel.h"

#include "Fonts.h"

namespace carve::app
{

TrackPanel::TrackPanel (juce::UndoManager& um) : undoManager (um)
{
    setLookAndFeel (&faderLookAndFeel);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    title.setFont (uiFont (fonts::normal));
    title.setJustificationType (juce::Justification::centred);
    title.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8dc));
    note.setFont (uiFont (fonts::small));
    note.setJustificationType (juce::Justification::centredTop);
    note.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    note.setText (TRANS ("The frame of the whole video: every video track, the preview and the export"), juce::dontSendNotification);
    shapeSwitch.onChoose = [this] (model::Song::VideoShape shape) { chooseVideoShape (song, shape, &undoManager); };
    addChildComponent (title);
    addChildComponent (shapeSwitch);
    addChildComponent (note);

    song.state.addListener (this);
}

TrackPanel::~TrackPanel()
{
    song.state.removeListener (this);
    setLookAndFeel (nullptr);
}

void TrackPanel::setSong (model::Song newSong)
{
    song.state.removeListener (this);
    song = std::move (newSong);
    song.state.addListener (this);
    rebuild();
}

void TrackPanel::setGenerator (const juce::String& generatorId)
{
    if (generatorId == shownId)
        return;

    shownId = generatorId;
    rebuild();
}

void TrackPanel::rebuild()
{
    cancelPendingUpdate();
    viewport.setViewedComponent (nullptr, false);
    strip.reset();
    peakIsOld = true;

    const auto generator = song.findGenerator (shownId);
    const bool silent = generator && ! generator->makesSound();
    title.setVisible (silent);
    note.setVisible (silent);
    shapeSwitch.setVisible (silent);
    shapeSwitch.setShape (song.getVideoShape());

    recordPanel.setVisible (canRecord && generator && generator->isAudio());

    if (silent)
        title.setText (generator->getName(), juce::dontSendNotification);

    if (generator && ! silent)
    {
        strip = std::make_unique<ChannelStrip> (*generator, undoManager, song.getReturns(), ChannelStrip::Layout::wide);

        if (onWireEffects != nullptr)
            onWireEffects (strip->getEffectSlots(), strip->getOwnerId());

        strip->onOpenGenerator = [this]
        {
            if (onOpenGenerator != nullptr)
                onOpenGenerator (shownId);
        };
        strip->onChooseGroup = [this] (juce::Rectangle<int> screenArea)
        {
            mixerstrip::showGroupMenu (*this, song, undoManager, shownId, screenArea);
        };
        showGroup();
        viewport.setViewedComponent (strip.get(), false);
    }

    resized();
}

void TrackPanel::setRecordSource (RecordPanel::Source source)
{
    canRecord = true;
    recordPanel.setSource (std::move (source));
    addChildComponent (recordPanel);
    rebuild();
}

bool TrackPanel::isShowingRecordPanel() const
{
    const auto* pane = getParentComponent();
    return recordPanel.isVisible() && isVisible() && (pane == nullptr || pane->isVisible());
}

void TrackPanel::showGroup()
{
    if (const auto generator = song.findGenerator (shownId); generator && strip != nullptr)
        strip->setGroupLabel (mixerstrip::groupNameFor (song, *generator));
}

bool TrackPanel::isOwn (const juce::ValueTree& tree) const
{
    return tree[model::ids::id].toString() == shownId;
}

void TrackPanel::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree == song.state && property == model::ids::videoShape)
        shapeSwitch.setShape (song.getVideoShape());

    // The send rows carry the returns' names from when they were made. A
    // rename is one edit, never a drag.
    if (tree.hasType (model::ids::RETURN) && property == model::ids::name)
        triggerAsyncUpdate();
    else if (tree.hasType (model::ids::GROUP) && property == model::ids::name)
        showGroup();
    else if (tree.hasType (model::ids::GENERATOR) && isOwn (tree))
    {
        if (property == model::ids::groupId)
            showGroup();
        else if (property == model::ids::name && strip == nullptr)
            title.setText (tree[property].toString(), juce::dontSendNotification);
        else if (strip != nullptr && (property == model::ids::name || model::Generator::isMixerProperty (property)))
            strip->refresh();
    }
    else if (strip != nullptr && tree.hasType (model::ids::SEND) && isOwn (tree.getParent().getParent()))
        strip->refresh();
    else if (tree.hasType (model::ids::EFFECT))
        childListChanged (tree.getParent());
}

void TrackPanel::childListChanged (const juce::ValueTree& parent)
{
    if (parent.hasType (model::ids::GENERATORS) || parent.hasType (model::ids::RETURNS))
        triggerAsyncUpdate();
    else if (parent.hasType (model::ids::GROUPS))
        showGroup();
    else if (strip != nullptr && parent.hasType (model::ids::EFFECTS) && isOwn (parent.getParent()))
        strip->refreshEffects();
    else if (strip != nullptr && parent.hasType (model::ids::SENDS) && isOwn (parent.getParent()))
        strip->refresh();
}

void TrackPanel::updateMeter (const PeakSource& source)
{
    if (isShowingRecordPanel())
        recordPanel.tick();

    // Out of sight with the pane it is in, too.
    if (const auto* pane = getParentComponent(); strip == nullptr || ! isVisible() || (pane != nullptr && ! pane->isVisible()))
    {
        peakIsOld = true;
        return;
    }

    if (std::exchange (peakIsOld, false) && source)
        source (shownId, this);

    // Asked as this panel, not as the meter: a strip is made for each track
    // shown, and each new asker is remembered by the playback.
    strip->updateMeter (source ? PeakSource ([this, &source] (const juce::String& id, const void*) { return source (id, this); })
                               : PeakSource());
}

void TrackPanel::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff2b2b30));
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawVerticalLine (0, 0.0f, (float) getHeight());
}

void TrackPanel::resized()
{
    auto area = getLocalBounds().withTrimmedLeft (1);
    if (recordPanel.isVisible())
        recordPanel.setBounds (area.removeFromTop (RecordPanel::preferredHeight));
    viewport.setBounds (area);

    if (strip != nullptr)
    {
        // Shorter than its controls need -- an iPad with the keyboard up --
        // it scrolls.
        const auto height = juce::jmax (strip->getMinimumWideHeight(), area.getHeight());
        const auto bar = height > area.getHeight() ? viewport.getScrollBarThickness() : 0;
        strip->setSize (area.getWidth() - bar, height);
    }

    area.reduce (8, 8);
    title.setBounds (area.removeFromTop (20));
    area.removeFromTop (8);
    shapeSwitch.setBounds (area.removeFromTop (VideoShapeSwitch::preferredHeight)
                               .withSizeKeepingCentre (juce::jmin (VideoShapeSwitch::preferredWidth, area.getWidth()), VideoShapeSwitch::preferredHeight));
    area.removeFromTop (8);
    note.setBounds (area.removeFromTop (60));
}

} // namespace carve::app
