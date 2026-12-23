#include "MixerComponent.h"

#include "Fonts.h"
#include "IconButton.h"
#include "KeyNames.h"

namespace carve::app
{

using namespace mixerstrip;

//==============================================================================
// The master bus: the master fader, the level at the very end of the graph,
// and the master insert chain -- which is where a limiter across the mix
// goes.
//
// Like every other strip it edits the song model -- the MASTER node's level
// and its EFFECTS, the same EFFECT nodes a generator carries -- so master
// moves undo and save, and carve-core plays them from there.
class MixerComponent::MasterStrip : public MixerStrip,
                                    private juce::ValueTree::Listener
{
public:
    // The master's own chain belongs to no generator, so its owner id is
    // empty -- what the song's automation targets take to mean the master.
    MasterStrip (model::MasterBus busToShow, juce::UndoManager& um)
        : MixerStrip ({}, busToShow.getEffectChain(), um),
          bus (std::move (busToShow)),
          masterPluginsState (bus.state),
          masteringSlots (model::MasteringChain (bus.state).getEffectChain(), um)
    {
        masterPluginsState.addListener (this);

        // The mastering chain's header doubles as mastering mode's switch: the
        // chain is what the mode turns on, so the two are one control.
        masteringButton.setClickingTogglesState (false);   // the app owns the mode
        masteringButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2a2a30));
        setAccentColour (masteringButton, juce::TextButton::buttonOnColourId, palette::dimAccent);
        masteringButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xff8a8a94));
        setAccentColour (masteringButton, juce::TextButton::textColourOnId, palette::paleAccent);
        masteringButton.setTooltip (keynames::forPlatform (TRANS ("Mastering mode (<mastering>): hear the mastering chain. "
                                          "Off, it is bypassed -- no CPU, no latency -- "
                                          "but a mixdown export still goes through it")));
        masteringButton.onClick = [this]
        {
            if (onMasteringModeChanged != nullptr)
                onMasteringModeChanged (! masteringButton.getToggleState());
        };

        nameLabel.setJustificationType (juce::Justification::centred);
        nameLabel.setFont (uiFont (fonts::normal, juce::Font::bold));
        setAccentColour (nameLabel, juce::Label::textColourId, palette::accent);
        nameLabel.setText ("MASTER", juce::dontSendNotification);

        // Through the model, like every other fader, so it saves and undoes.
        setUpFader (FaderLookAndFeel::FaderKind::master, model::MasterBus::defaultVolumeDb,
                    [this] (float db) { bus.setVolumeDb (db, &undoManager); });

        showInViewport (masteringSlots, masteringViewport);

        for (auto* c : std::initializer_list<juce::Component*> {
                 &nameLabel, &effectViewport, &masteringButton, &masteringViewport,
                 &meter, &volumeSlider, &dbLabel })
            addAndMakeVisible (c);

        setMasteringMode (false);

        refresh();
    }

    ~MasterStrip() override
    {
        masterPluginsState.removeListener (this);
    }

    EffectSlotList& getMasteringSlots()  { return masteringSlots; }

    // The header was clicked: asks to switch mastering mode to this.
    std::function<void (bool)> onMasteringModeChanged;

    // What mastering mode is, which the header shows. The chain stays
    // editable either way -- set up while bypassed, heard once switched on --
    // and is dimmed while it is not heard.
    void setMasteringMode (bool on)
    {
        masteringButton.setToggleState (on, juce::dontSendNotification);
        masteringButton.setButtonText (on ? "MASTERING ON" : "MASTERING");
        masteringViewport.setAlpha (on ? 1.0f : 0.55f);
    }

    // Nothing tells us when the master volume moves -- there is no model
    // property to listen to -- so it is polled, and left alone while the user
    // is on it.
    void refresh()
    {
        const auto db = bus.getVolumeDb();
        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);

        if (! volumeSlider.isMouseButtonDown())
            volumeSlider.setValue (dbToFaderPosition (db), juce::dontSendNotification);

        showLevel (dbLabel, db);
    }

    // The level at the end of the graph.
    void updateMeter (const PeakSource& peaks)
    {
        meter.update (peaks, "master");
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff33333a));
        g.setColour (juce::Colour (0xff45454e));
        g.drawRect (getLocalBounds(), 1);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (4, 4);

        nameLabel.setBounds (area.removeFromTop (18));
        area.removeFromTop (2);

        // Where a channel strip has its pan slider. Kept as a gap of the same
        // height so the master fader lines up with the others.
        area.removeFromTop (4);

        // ...and the same again for the mute/solo row.
        area.removeFromBottom (keyRowHeight);

        dbLabel.setBounds (area.removeFromBottom (16));
        area.removeFromBottom (4);

        // Two chains above the fader now, the master's and then the mastering
        // one under its header. Each gets what it asks for while both fit;
        // past that they share what is left, half each at least, and scroll.
        constexpr int masteringHeaderHeight = forTouch (18, touchTarget::smallRow);
        const auto spare = juce::jmax (0, area.getHeight() - minFaderHeight - masteringHeaderHeight - 8);
        const auto wantedMaster = effectSlots.getPreferredHeight();
        const auto wantedMastering = masteringSlots.getPreferredHeight();

        auto masterHeight = wantedMaster, masteringHeight = wantedMastering;

        if (wantedMaster + wantedMastering > spare)
        {
            const auto half = spare / 2;
            masterHeight = wantedMaster <= half ? wantedMaster
                                                : juce::jmax (half, spare - wantedMastering);
            masteringHeight = spare - masterHeight;
        }

        placeSlots (area, effectViewport, effectSlots, masterHeight);
        area.removeFromTop (4);
        masteringButton.setBounds (area.removeFromTop (masteringHeaderHeight));
        placeSlots (area, masteringViewport, masteringSlots, masteringHeight);
        area.removeFromTop (4);

        meter.setBounds (area.removeFromLeft (12));
        area.removeFromLeft (4);
        volumeSlider.setBounds (area);
    }

private:
    // The plugin list is a ValueTree like everything else, so the chain can be
    // watched rather than polled -- including changes made from somewhere other
    // than these slots.
    //
    // The mastering chain hangs off the same MASTER node, so one listener
    // hears both; re-reading both lists is cheaper than working out which.
    void refreshChains()
    {
        effectSlots.refreshFromChain();
        masteringSlots.refreshFromChain();
    }

    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override         { refreshChains(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override  { refreshChains(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override          { refreshChains(); }
    void valueTreeParentChanged (juce::ValueTree&) override                        {}

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier& property) override
    {
        // A plugin writes to its own state constantly while a knob is moved;
        // only the bypass flag changes what a slot row looks like.
        if (property == model::ids::enabled)
            refreshChains();
    }

    model::MasterBus bus;
    juce::ValueTree masterPluginsState;

    juce::Label nameLabel;
    shortcuts::WithKeyInTooltip<juce::TextButton> masteringButton { "MASTERING" };
    juce::Viewport masteringViewport;
    EffectSlotList masteringSlots;
    LevelMeterView meter;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MasterStrip)
};

//==============================================================================
// One return bus: its shared effects, its fader, and mute. Meterless -- the
// return's level is audible in the master meter, and a per-return meter would
// need a meter plugin on a track the model deliberately keeps minimal.
class MixerComponent::ReturnStrip : public MixerStrip
{
public:
    ReturnStrip (model::Return returnToShow, juce::UndoManager& um)
        : MixerStrip (returnToShow.getId(), returnToShow.getEffectChain(), um),
          ret (std::move (returnToShow))
    {
        nameLabel.setJustificationType (juce::Justification::centred);
        nameLabel.setFont (uiFont (fonts::normal, juce::Font::bold));
        nameLabel.setColour (juce::Label::textColourId, juce::Colour (0xff6fb7c9));
        nameLabel.setEditable (false, true, false);
        nameLabel.onTextChange = [this]
        {
            if (nameLabel.getText().isNotEmpty())
            {
                undoManager.beginNewTransaction();
                ret.setName (nameLabel.getText(), &undoManager);
            }
        };

        setUpFader (FaderLookAndFeel::FaderKind::bus, 0.0f,
                    [this] (float db) { ret.setVolumeDb (db, &undoManager); });
        setUpMute (muteButton, [this] (bool muted) { ret.setMuted (muted, &undoManager); });

        removeButton.onClick = [this] { if (onRemove) onRemove(); };
        removeButton.setTooltip (TRANS ("Delete this return: the sends to it go too"));
        styleRemoveKey (removeButton);

        for (auto* c : std::initializer_list<juce::Component*> {
                 &nameLabel, &effectViewport, &volumeSlider, &dbLabel,
                 &muteButton, &removeButton })
            addAndMakeVisible (c);

        refresh();
    }

    juce::String getReturnId() const  { return ret.getId(); }

    std::function<void()> onRemove;

    void refresh()
    {
        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);

        nameLabel.setText (ret.getName(), juce::dontSendNotification);

        if (! volumeSlider.isMouseButtonDown())
            volumeSlider.setValue (dbToFaderPosition (ret.getVolumeDb()),
                                   juce::dontSendNotification);

        showLevel (dbLabel, ret.getVolumeDb());
        muteButton.setToggleState (ret.isMuted(), juce::dontSendNotification);
        effectSlots.refreshFromChain();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff26262c));
        g.setColour (juce::Colour (0xff3a3a40));
        g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (4, 4);
        nameLabel.setBounds (area.removeFromTop (18));
        area.removeFromTop (2);

        auto buttons = area.removeFromBottom (keyRowHeight);
        muteButton.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2 - 2));
        buttons.removeFromLeft (4);
        removeButton.setBounds (buttons);

        dbLabel.setBounds (area.removeFromBottom (16));
        area.removeFromBottom (4);

        placeBusSlots (area);

        volumeSlider.setBounds (area);
    }

private:
    model::Return ret;

    juce::Label nameLabel;
    juce::TextButton muteButton { "M" };
    IconButton removeButton { {}, Icon::trash };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReturnStrip)
};

//==============================================================================
// One group bus's strip.
//
// A generator's strip without the parts that belong to a generator: no
// instrument to open, no sends (a group feeding a reverb is a thing, but a
// bus of a bus is where this stops), and a name that is editable in place
// because a group has no other window to be renamed from.
class MixerComponent::GroupStrip : public MixerStrip
{
public:
    GroupStrip (model::Group groupToShow, juce::UndoManager& um)
        : MixerStrip (groupToShow.getId(), groupToShow.getEffectChain(), um),
          group (std::move (groupToShow))
    {
        nameLabel.setJustificationType (juce::Justification::centred);
        nameLabel.setFont (uiFont (fonts::normal, juce::Font::bold));
        nameLabel.setColour (juce::Label::textColourId, juce::Colour (0xffc9a76f));
        nameLabel.setEditable (false, true, false);
        nameLabel.onTextChange = [this]
        {
            if (nameLabel.getText().isNotEmpty())
            {
                undoManager.beginNewTransaction();
                group.setName (nameLabel.getText(), &undoManager);
            }
        };

        setUpFader (FaderLookAndFeel::FaderKind::bus, 0.0f,
                    [this] (float db) { group.setVolumeDb (db, &undoManager); });
        setUpPan (panSlider, [this] (float pan) { group.setPan (pan, &undoManager); });
        setUpMute (muteButton, [this] (bool muted) { group.setMuted (muted, &undoManager); });
        setUpSolo (soloButton, [this] (bool soloed) { group.setSoloed (soloed); });

        removeButton.onClick = [this] { if (onRemove) onRemove(); };
        removeButton.setTooltip (TRANS ("Ungroup: the tracks go back to the master"));
        styleRemoveKey (removeButton);

        for (auto* c : std::initializer_list<juce::Component*> {
                 &nameLabel, &panSlider, &effectViewport, &meter, &volumeSlider, &dbLabel,
                 &muteButton, &soloButton, &removeButton })
            addAndMakeVisible (c);

        refresh();
    }

    juce::String getGroupId() const  { return group.getId(); }

    std::function<void()> onRemove;

    void updateMeter (const PeakSource& peaks)
    {
        meter.update (peaks, "group:" + group.getId());
    }

    void refresh()
    {
        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);

        nameLabel.setText (group.getName(), juce::dontSendNotification);

        if (! volumeSlider.isMouseButtonDown())
            volumeSlider.setValue (dbToFaderPosition (group.getVolumeDb()),
                                   juce::dontSendNotification);

        if (! panSlider.isMouseButtonDown())
            panSlider.setValue (group.getPan(), juce::dontSendNotification);

        showLevel (dbLabel, group.getVolumeDb());
        muteButton.setToggleState (group.isMuted(), juce::dontSendNotification);
        soloButton.setToggleState (group.isSoloed(), juce::dontSendNotification);
        effectSlots.refreshFromChain();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff2a2721));
        g.setColour (juce::Colour (0xff3a3a40));
        g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (4, 4);

        nameLabel.setBounds (area.removeFromTop (18));
        area.removeFromTop (2);
        panSlider.setBounds (area.removeFromTop (panRowHeight));
        area.removeFromTop (4);

        auto buttons = area.removeFromBottom (keyRowHeight);
        const auto third = buttons.getWidth() / 3;
        muteButton.setBounds (buttons.removeFromLeft (third - 2));
        buttons.removeFromLeft (3);
        soloButton.setBounds (buttons.removeFromLeft (third - 2));
        buttons.removeFromLeft (3);
        removeButton.setBounds (buttons);

        dbLabel.setBounds (area.removeFromBottom (16));
        area.removeFromBottom (4);

        placeBusSlots (area);

        meter.setBounds (area.removeFromLeft (12));
        area.removeFromLeft (4);
        volumeSlider.setBounds (area);
    }

private:
    model::Group group;

    juce::Label nameLabel;
    juce::Slider panSlider;
    juce::TextButton muteButton { "M" }, soloButton { "S" };
    IconButton removeButton { {}, Icon::trash };
    LevelMeterView meter;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupStrip)
};

//==============================================================================
MixerComponent::MixerComponent (juce::UndoManager& um, EffectWindows& windows)
    : undoManager (um), effectWindows (windows)
{
    // The strips inherit it, so every fader, pan and send is a hardware one.
    setLookAndFeel (&faderLookAndFeel);

    addReturnButton.onClick = [this]
    {
        undoManager.beginNewTransaction();
        song.addReturn ("Return " + juce::String ((int) song.getReturns().size() + 1),
                        &undoManager);
    };
    FaderLookAndFeel::setKeyKind (addReturnButton, FaderLookAndFeel::KeyKind::plain);
    addReturnButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xffb8b8c0));
    addAndMakeVisible (addReturnButton);

    song.state.addListener (this);
    rebuildStrips();
    startTimerHz (30);
}

MixerComponent::~MixerComponent()
{
    song.state.removeListener (this);
    setLookAndFeel (nullptr);
}

void MixerComponent::setSong (model::Song newSong)
{
    song.state.removeListener (this);
    song = std::move (newSong);
    song.state.addListener (this);
    rebuildStrips();
}

void MixerComponent::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree.hasType (model::ids::EFFECT))
    {
        effectListChanged (tree.getParent());
        return;
    }

    // A send level or return property arrives continuously while dragged;
    // update the affected strips in place, never rebuild mid-drag.
    if (tree.hasType (model::ids::SEND))
    {
        const auto generatorId = tree.getParent().getParent()[model::ids::id].toString();

        for (auto& strip : strips)
            if (strip->getGeneratorId() == generatorId)
                strip->refresh();

        return;
    }

    if (tree.hasType (model::ids::RETURN))
    {
        const auto returnId = tree[model::ids::id].toString();

        for (auto& strip : returnStrips)
            if (strip->getReturnId() == returnId)
                strip->refresh();

        // The send rows carry the return's name, and it is baked in at strip
        // construction. A rename is a discrete edit, never a drag, so a
        // rebuild is safe here.
        if (property == model::ids::name)
            triggerAsyncUpdate();

        return;
    }

    if (tree.hasType (model::ids::GROUP))
    {
        const auto groupId = tree[model::ids::id].toString();

        for (auto& strip : groupStrips)
            if (strip->getGroupId() == groupId)
                strip->refresh();

        // A renamed group is named on every strip that feeds it, too.
        if (property == model::ids::name)
            for (auto& strip : strips)
                if (auto generator = song.findGenerator (strip->getGeneratorId()))
                    strip->setGroupLabel (groupNameFor (song, *generator));

        return;
    }

    if (! tree.hasType (model::ids::GENERATOR))
        return;

    // Joining or leaving a group is not a fader move, but it is not worth a
    // rebuild either: one button's text changes.
    if (property == model::ids::groupId)
    {
        const auto generatorId = tree[model::ids::id].toString();

        for (auto& strip : strips)
            if (strip->getGeneratorId() == generatorId)
                if (auto generator = song.findGenerator (generatorId))
                    strip->setGroupLabel (groupNameFor (song, *generator));

        return;
    }

    if (! model::Generator::isMixerProperty (property) && property != model::ids::name)
        return;

    // Update in place: rebuilding here would destroy the fader mid-drag.
    const juce::String generatorId = tree[model::ids::id];

    for (auto& strip : strips)
        if (strip->getGeneratorId() == generatorId)
            strip->refresh();
}

void MixerComponent::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&)
{
    generatorListChanged (parent);
    effectListChanged (parent);
}

void MixerComponent::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int)
{
    generatorListChanged (parent);
    effectListChanged (parent);
}

void MixerComponent::valueTreeChildOrderChanged (juce::ValueTree& parent, int, int)
{
    generatorListChanged (parent);
    effectListChanged (parent);
}

void MixerComponent::generatorListChanged (const juce::ValueTree& parent)
{
    // The listener sees the whole song tree, so ignore the note and clip
    // traffic that pattern editing generates. RETURNS changes rebuild too:
    // every generator strip carries one send row per return.
    if (parent.hasType (model::ids::GENERATORS) || parent.hasType (model::ids::RETURNS)
         || parent.hasType (model::ids::GROUPS))
        triggerAsyncUpdate();
}

void MixerComponent::effectListChanged (const juce::ValueTree& parent)
{
    // A send coming or going -- by an undo, or from the track panel -- is a
    // child added rather than a level changed.
    if (parent.hasType (model::ids::SENDS))
        for (auto& strip : strips)
            if (strip->getGeneratorId() == parent.getParent()[model::ids::id].toString())
                strip->refresh();

    if (! parent.hasType (model::ids::EFFECTS))
        return;

    // Updated in place, not rebuilt: the slot list paints its rows instead of
    // owning components, so it can be re-read from inside this callback.
    //
    // Whoever owns the chain: this walked the generator strips alone (and later
    // missed the group strips), so an effect added to a return bus was audible immediately and invisible until
    // something else rebuilt the mixer. (The master strip listens to its own
    // corner of the tree, which is why it was never caught by this.)
    const juce::String ownerId = parent.getParent()[model::ids::id];

    for (auto* strip : getChainStrips())
        if (strip->getOwnerId() == ownerId)
            strip->refreshEffects();
}

std::vector<MixerStrip*> MixerComponent::getChainStrips() const
{
    std::vector<MixerStrip*> all;

    for (auto& strip : strips)
        all.push_back (strip.get());

    for (auto& strip : groupStrips)
        all.push_back (strip.get());

    for (auto& strip : returnStrips)
        all.push_back (strip.get());

    return all;
}

void MixerComponent::rebuildStrips()
{
    cancelPendingUpdate();

    // The master strip binds to the song's master bus at construction the way
    // a channel strip binds to its generator, so a new song -- and setSong
    // always follows construction -- needs a new strip. Building it against
    // the placeholder song left the fader writing into a tree no engine ever
    // saw, which is why it used to do nothing.
    masterStrip = std::make_unique<MasterStrip> (song.getMasterBus(), undoManager);

    effectWindows.wire (masterStrip->getEffectSlots(), masterStrip->getOwnerId());
    effectWindows.wire (masterStrip->getMasteringSlots(), model::MasteringChain::ownerId);

    masterStrip->setMasteringMode (masteringMode);
    masterStrip->onMasteringModeChanged = [this] (bool on)
    {
        if (onMasteringModeChanged != nullptr)
            onMasteringModeChanged (on);
    };

    addAndMakeVisible (*masterStrip);

    strips.clear();

    // A strip per generator that makes sound: a visual sampler has nothing
    // to mix.
    for (const auto& generator : song.getSoundingGenerators())
    {
        auto strip = std::make_unique<ChannelStrip> (generator, undoManager,
                                                     song.getReturns());
        const auto generatorId = generator.getId();
        effectWindows.wire (strip->getEffectSlots(), strip->getOwnerId());

        strip->onOpenGenerator = [this, generatorId]
        {
            if (onOpenGenerator)
                onOpenGenerator (generatorId);
        };

        strip->onChooseGroup = [this, generatorId] (juce::Rectangle<int> screenArea)
        {
            showGroupMenu (*this, song, undoManager, generatorId, screenArea);
        };

        strip->setGroupLabel (groupNameFor (song, generator));

        addAndMakeVisible (*strip);
        strips.push_back (std::move (strip));
    }

    groupStrips.clear();

    for (const auto& group : song.getGroups())
    {
        auto strip = std::make_unique<GroupStrip> (group, undoManager);
        const auto groupId = group.getId();
        effectWindows.wire (strip->getEffectSlots(), strip->getOwnerId());

        strip->onRemove = [this, groupId]
        {
            if (auto found = song.findGroup (groupId))
            {
                undoManager.beginNewTransaction();
                song.removeGroup (*found, &undoManager);
            }
        };

        addAndMakeVisible (*strip);
        groupStrips.push_back (std::move (strip));
    }

    returnStrips.clear();

    for (const auto& ret : song.getReturns())
    {
        auto strip = std::make_unique<ReturnStrip> (ret, undoManager);
        const auto returnId = ret.getId();
        effectWindows.wire (strip->getEffectSlots(), strip->getOwnerId());

        strip->onRemove = [this, returnId]
        {
            if (auto ret2 = song.findReturn (returnId))
            {
                undoManager.beginNewTransaction();
                song.removeReturn (*ret2, &undoManager);
            }
        };

        addAndMakeVisible (*strip);
        returnStrips.push_back (std::move (strip));
    }

    const auto previousWidth = getWidth();

    // Generator strips, then group strips, then return strips, then the add
    // button's column, then the master -- always last.
    setSize (((int) strips.size() + (int) groupStrips.size() + (int) returnStrips.size()) * stripWidth
                 + masterGap + stripWidth,
             juce::jmax (minHeight, getHeight()));
    resized();

    if (getWidth() != previousWidth && onContentWidthChanged != nullptr)
        onContentWidthChanged();
}

void MixerComponent::setMasteringMode (bool on)
{
    masteringMode = on;

    if (masterStrip != nullptr)
        masterStrip->setMasteringMode (on);
}

void MixerComponent::timerCallback()
{
    for (auto& strip : strips)
        strip->updateMeter (peakSource);

    for (auto& strip : groupStrips)
        strip->updateMeter (peakSource);

    masterStrip->updateMeter (peakSource);
    masterStrip->refresh();
}

void MixerComponent::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));

    if (strips.empty())
    {
        g.setColour (juce::Colour (0xff707078));
        g.setFont (uiFont (fonts::normal));
        g.drawText (TRANS ("No generators"),
                    getLocalBounds().withWidth (juce::jmax (stripWidth, getWidth() - stripWidth)),
                    juce::Justification::centred);
    }
}

void MixerComponent::resized()
{
    for (size_t i = 0; i < strips.size(); ++i)
        strips[i]->setBounds ((int) i * stripWidth, 0, stripWidth, getHeight());

    const auto groupsLeft = (int) strips.size() * stripWidth;

    for (size_t i = 0; i < groupStrips.size(); ++i)
        groupStrips[i]->setBounds (groupsLeft + (int) i * stripWidth, 0, stripWidth, getHeight());

    const auto returnsLeft = groupsLeft + (int) groupStrips.size() * stripWidth;

    for (size_t i = 0; i < returnStrips.size(); ++i)
        returnStrips[i]->setBounds (returnsLeft + (int) i * stripWidth, 0, stripWidth, getHeight());

    // The add button lives in the gap that already separates the busses from
    // the master.
    addReturnButton.setBounds (returnsLeft + (int) returnStrips.size() * stripWidth + 2, 4,
                               masterGap - 6, keyRowHeight);

    masterStrip->setBounds (getWidth() - stripWidth, 0, stripWidth, getHeight());
}

} // namespace carve::app
