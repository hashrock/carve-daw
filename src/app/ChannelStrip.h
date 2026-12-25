#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "EffectSlotList.h"
#include "FaderLookAndFeel.h"
#include "FaderTaper.h"
#include "Fonts.h"
#include "LevelMeterView.h"
#include "TouchUi.h"
#include "TrackLabel.h"
#include "model/SongModel.h"

// One track's channel strip, and what the mixer's other strips share with it:
// the mixer lays them side by side, and the panel beside the playlist
// (TrackPanel.h) shows the selected track's.
namespace carve::app
{

namespace mixerstrip
{
// A strip's effect list scrolls under a dragging finger already, and the
// strip is narrow enough that the full touch width would take a fifth of
// it from the slot names. So on the iPad the bar is doubled, not more.
constexpr int mixerSlotScrollBarThickness = isTouchUi ? 12 : 6;

// A strip's rows, as tall as a finger needs on a touch screen: mute and
// solo, the group picker, a send's slider, the pan.
constexpr int keyRowHeight = forTouch (22, 36);
constexpr int groupRowHeight = forTouch (16, touchTarget::smallRow);
constexpr int sendRowHeight = forTouch (14, touchTarget::smallRow);
constexpr int panRowHeight = forTouch (18, touchTarget::smallRow);

// The name of the group a generator feeds, or nothing. One place, because
// three of them want it and a group renamed under a strip must not leave
// one of them showing the old name.
juce::String groupNameFor (const model::Song&, const model::Generator&);

// The bin on a bus strip: a key like the M and S beside it, its symbol
// in their grey.
void styleRemoveKey (juce::TextButton&);

// The dB readout under a fader, made a field the level can be typed into:
// a click opens it, Return sets the fader, Esc leaves it. Through the
// fader rather than the model, so each strip's own write -- and its undo
// -- is the one used, and the value is clamped to the fader's range.
void makeLevelTypeable (juce::Label&, juce::Slider& fader, juce::UndoManager&);

// The readout follows the level, except while it is being typed into.
void showLevel (juce::Label&, float db);

// The menu a strip's group button opens: none, the groups there are, or a
// new one. Making a group is what putting a track in one does -- there is
// no other way to make an empty one, because an empty one does nothing.
// A choice made after `owner` has gone, and its song perhaps with it, is
// dropped.
void showGroupMenu (juce::Component& owner, model::Song, juce::UndoManager&, const juce::String& generatorId,
                    juce::Rectangle<int> screenArea);
} // namespace mixerstrip

//==============================================================================
// A label that passes its double clicks on. juce::Label handles them itself --
// to start editing, which a non-editable one cannot do -- so they otherwise go
// nowhere.
class DoubleClickLabel : public juce::Label
{
public:
    std::function<void()> onDoubleClick;

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu() && onDoubleClick != nullptr)
        {
            onDoubleClick();
            return;
        }

        juce::Label::mouseDoubleClick (e);
    }
};

//==============================================================================
// What every strip has: an insert chain in a scrolling Viewport above a fader,
// the fader's typeable dB readout, and the undo and refresh rules its controls
// follow. Each control is wired here once -- the guard that keeps refresh()
// from writing back into the model, the undo step a drag or a click opens --
// so a strip only says which model setter a control feeds, and a fifth kind of
// strip gets the same rules without copying them.
//
// The controls are made and wired here but shown and placed by each strip:
// which of them a strip carries, their order (and so which paints on top) and
// their layout are its own.
class MixerStrip : public juce::Component
{
public:
    // ownerId is what the chain's EFFECTS node hangs off: a generator's,
    // group's or return's id, or nothing for the master.
    MixerStrip (juce::String ownerIdToUse, model::EffectChain chain, juce::UndoManager& um)
        : undoManager (um),
          effectSlots (std::move (chain), um),
          ownerId (std::move (ownerIdToUse))
    {
        dbLabel.setJustificationType (juce::Justification::centred);
        dbLabel.setFont (uiFont (fonts::small));
        dbLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        mixerstrip::makeLevelTypeable (dbLabel, volumeSlider, undoManager);

        showInViewport (effectSlots, effectViewport);
    }

    const juce::String& getOwnerId() const  { return ownerId; }

    EffectSlotList& getEffectSlots()  { return effectSlots; }

    // Only the chain: kept apart from refresh() because mixer moves arrive
    // continuously while a fader is dragged and must not touch the slots.
    void refreshEffects()  { effectSlots.refreshFromChain(); }

protected:
    // Below this the fader stops being aimable, so the slots scroll instead.
    static constexpr int minFaderHeight = 110;

    // The slot list is as tall as its chain; the viewport gives it whatever
    // the strip can spare, and a new row re-runs the strip's layout.
    void showInViewport (EffectSlotList& slots, juce::Viewport& viewport)
    {
        slots.onPreferredHeightChanged = [this] { resized(); };
        viewport.setViewedComponent (&slots, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (mixerstrip::mixerSlotScrollBarThickness);
    }

    // A chain taken off the top of area, given height -- or hidden when it
    // gets none.
    static void placeSlots (juce::Rectangle<int>& area, juce::Viewport& viewport,
                            EffectSlotList& slots, int height)
    {
        if (height > 0)
        {
            viewport.setVisible (true);
            viewport.setBounds (area.removeFromTop (height));
            slots.setSize (viewport.getMaximumVisibleWidth(), slots.getPreferredHeight());
        }
        else
        {
            viewport.setVisible (false);
        }
    }

    // The return and group strips' chain, over the fader. Unlike
    // placeSlots it leaves the viewport as it was when there is no room,
    // and allows a fixed 6 px for the scroll bar rather than asking the
    // viewport; kept as it was, so those strips look as they did.
    void placeBusSlots (juce::Rectangle<int>& area)
    {
        const auto slotHeight = juce::jmin (area.getHeight() - minFaderHeight,
                                            effectSlots.getPreferredHeight());
        if (slotHeight > 0)
        {
            auto slotArea = area.removeFromTop (slotHeight);
            effectViewport.setBounds (slotArea);
            effectSlots.setSize (slotArea.getWidth() - (effectSlots.getPreferredHeight() > slotHeight ? 6 : 0),
                                 effectSlots.getPreferredHeight());
            area.removeFromTop (4);
        }
    }

    // The fader works in tracktion's fader-position space (0..1) so it gets
    // the engine's own taper; the model stores the resulting dB, which
    // write is handed.
    void setUpFader (FaderLookAndFeel::FaderKind kind, float defaultDb, std::function<void (float db)> write)
    {
        volumeSlider.setSliderStyle (juce::Slider::LinearVertical);
        volumeSlider.setSliderSnapsToMousePosition (false);   // see ChannelStrip's sends
        volumeSlider.setViewportIgnoreDragFlag (true);        // the same
        FaderLookAndFeel::setKind (volumeSlider, kind);
        volumeSlider.setRange (0.0, 1.0);
        volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        volumeSlider.setDoubleClickReturnValue (true, dbToFaderPosition (defaultDb));
        volumeSlider.onDragStart = [this] { undoManager.beginNewTransaction(); };
        volumeSlider.onValueChange = [this, write]
        {
            if (! isRefreshing)
                write (faderPositionToDb ((float) volumeSlider.getValue()));
        };
    }

    void setUpPan (juce::Slider& pan, std::function<void (float)> write)
    {
        pan.setSliderStyle (juce::Slider::LinearHorizontal);
        pan.setSliderSnapsToMousePosition (false);   // see ChannelStrip's sends
        pan.setViewportIgnoreDragFlag (true);        // the same
        pan.setRange (-1.0, 1.0);
        pan.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        pan.setDoubleClickReturnValue (true, 0.0);
        pan.onDragStart = [this] { undoManager.beginNewTransaction(); };
        pan.onValueChange = [this, &pan, write]
        {
            if (! isRefreshing)
                write ((float) pan.getValue());
        };
    }

    // A mute is an edit: one click, one undo step.
    void setUpMute (juce::Button& mute, std::function<void (bool)> write)
    {
        mute.setClickingTogglesState (true);
        FaderLookAndFeel::setKeyKind (mute, FaderLookAndFeel::KeyKind::mute);
        mute.onClick = [this, &mute, write]
        {
            if (isRefreshing)
                return;

            undoManager.beginNewTransaction();
            write (mute.getToggleState());
        };
    }

    // A solo is not an edit (see Generator::setSoloed), so it opens no
    // undo step.
    void setUpSolo (juce::Button& solo, std::function<void (bool)> write)
    {
        solo.setClickingTogglesState (true);
        FaderLookAndFeel::setKeyKind (solo, FaderLookAndFeel::KeyKind::solo);
        solo.onClick = [this, &solo, write]
        {
            if (! isRefreshing)
                write (solo.getToggleState());
        };
    }

    juce::UndoManager& undoManager;

    juce::Label dbLabel;
    juce::Slider volumeSlider;
    juce::Viewport effectViewport;
    EffectSlotList effectSlots;

    // Set while refresh() pulls the model into the controls, so none of
    // their callbacks writes it straight back.
    bool isRefreshing = false;

private:
    juce::String ownerId;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixerStrip)
};

//==============================================================================
// One generator's strip.
//
// The insert slots sit above the fader, in a Viewport: a long chain scrolls
// rather than squeezing the fader down to nothing.
//
// Narrow, everything is stacked, as the mixer has room for; wide, the fader
// stands beside the effects and sends, as the panel beside the playlist has.
class ChannelStrip : public MixerStrip
{
public:
    enum class Layout { narrow, wide };

    ChannelStrip (model::Generator generatorToShow, juce::UndoManager& um,
                  const std::vector<model::Return>& returns, Layout layoutToUse = Layout::narrow)
        : MixerStrip (generatorToShow.getId(), generatorToShow.getEffectChain(), um),
          generator (generatorToShow), layout (layoutToUse)
    {
        // One small send knob per return bus. All the way down reads as "off"
        // and removes the SEND node, so an untouched send stays out of the
        // file.
        for (const auto& ret : returns)
        {
            auto row = std::make_unique<SendRow>();
            row->returnId = ret.getId();

            row->label.setText (ret.getName(), juce::dontSendNotification);
            row->label.setFont (uiFont (fonts::small));
            row->label.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
            row->label.setInterceptsMouseClicks (false, false);

            if (layout == Layout::wide)
                row->label.setBorderSize ({ 0, 4, 0, 0 });

            auto& slider = row->slider;
            slider.setSliderStyle (juce::Slider::LinearHorizontal);
            // A fader is grabbed where it is and moved from there, as on a desk and
            // in every DAW: a click that jumped the level to the pointer was a
            // sudden +10 dB on the way to fine-tuning it. Every linear slider in the
            // mixer works this way.
            slider.setSliderSnapsToMousePosition (false);

            // Nor does the finger moving one scroll the mixer, or the track's
            // panel, under it.
            slider.setViewportIgnoreDragFlag (true);
            slider.setRange (sendOffDb, 6.0);
            slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            slider.setDoubleClickReturnValue (true, sendOffDb);

            const auto returnId = ret.getId();
            slider.onDragStart = [this] { undoManager.beginNewTransaction(); };
            slider.onValueChange = [this, returnId, sliderPtr = &slider]
            {
                if (isRefreshing)
                    return;

                const auto db = (float) sliderPtr->getValue();

                if (db <= sendOffDb + 0.5)
                    generator.removeSend (returnId, &undoManager);
                else
                    generator.setSendGain (returnId, db, &undoManager);
            };

            addAndMakeVisible (row->label);
            addAndMakeVisible (slider);
            sendRows.push_back (std::move (row));
        }

        nameLabel.setJustificationType (juce::Justification::centred);
        nameLabel.setFont (uiFont (fonts::normal));
        nameLabel.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8dc));

        // Nothing on the strip says the name is a door, so the cursor does --
        // there is no tooltip window over the mixer, and the window's help bar
        // names the gesture instead.
        nameLabel.setMouseCursor (juce::MouseCursor::PointingHandCursor);
        nameLabel.onDoubleClick = [this]
        {
            if (onOpenGenerator)
                onOpenGenerator();
        };

        setUpFader (FaderLookAndFeel::FaderKind::track, model::Generator::defaultVolumeDb,
                    [this] (float db) { generator.setVolumeDb (db, &undoManager); });
        setUpPan (panSlider, [this] (float pan) { generator.setPan (pan, &undoManager); });
        setUpMute (muteButton, [this] (bool muted) { generator.setMuted (muted, &undoManager); });
        setUpSolo (soloButton, [this] (bool soloed) { generator.setSoloed (soloed); });

        groupButton.setButtonText (TRANS ("- group -"));
        groupButton.onClick = [this]
        {
            if (onChooseGroup != nullptr)
                onChooseGroup (groupButton.getScreenBounds());
        };
        groupButton.setTooltip (TRANS ("Which group bus this track plays through"));
        FaderLookAndFeel::setKeyKind (groupButton, FaderLookAndFeel::KeyKind::plain);

        for (auto* c : std::initializer_list<juce::Component*> {
                 &nameLabel, &panSlider, &effectViewport, &meter, &volumeSlider, &dbLabel,
                 &groupButton, &muteButton, &soloButton })
            addAndMakeVisible (c);

        // A reference track is never in the mix: no effects, sends, group,
        // pan or mute. Its solo is what plays it, and its fader is a trim on
        // it (on top of the loudness match).
        if (generator.isReference())
        {
            for (auto* c : std::initializer_list<juce::Component*> { &panSlider, &effectViewport, &groupButton, &muteButton })
                c->setVisible (false);

            for (auto& row : sendRows)
            {
                row->label.setVisible (false);
                row->slider.setVisible (false);
            }

            soloButton.setTooltip (TRANS ("Hear this reference instead of the mix (backslash)"));
            volumeSlider.setTooltip (TRANS ("Trim on the reference, on top of the loudness match"));
        }

        refresh();
    }

    juce::String getGeneratorId() const  { return generator.getId(); }

    // The group this track feeds, as the button shows it. The strip has the
    // generator but not the song, so the name comes from the mixer.
    void setGroupLabel (const juce::String& groupName)
    {
        if (layout == Layout::wide)
            groupButton.setButtonText (TRANS ("Output: <name>").replace ("<name>", groupName.isNotEmpty() ? groupName : juce::String ("Master")));
        else
            groupButton.setButtonText (groupName.isNotEmpty() ? groupName : juce::String ("- group -"));

        groupButton.setColour (juce::TextButton::textColourOffId,
                               groupName.isNotEmpty() ? juce::Colour (0xffc9a76f)
                                                      : juce::Colour (0xff7a7a84));
    }

    // Pressed, with the button's place on screen for the menu to drop from.
    std::function<void (juce::Rectangle<int> screenArea)> onChooseGroup;

    // Pulls the model back into the controls. Never fires the callbacks above,
    // so a change made elsewhere (undo, another view) cannot bounce back into
    // the model.
    void refresh()
    {
        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);

        nameLabel.setText (trackLabel (generator.getName()), juce::dontSendNotification);
        volumeSlider.setValue (dbToFaderPosition (generator.getVolumeDb()),
                               juce::dontSendNotification);
        panSlider.setValue (generator.getPan(), juce::dontSendNotification);
        muteButton.setToggleState (generator.isMuted(), juce::dontSendNotification);
        soloButton.setToggleState (generator.isSoloed(), juce::dontSendNotification);

        for (auto& row : sendRows)
        {
            const auto send = generator.findSend (row->returnId);

            if (! row->slider.isMouseButtonDown())
                row->slider.setValue (send ? send->getGainDb() : sendOffDb,
                                      juce::dontSendNotification);
        }

        mixerstrip::showLevel (dbLabel, generator.getVolumeDb());
    }

    // Called every tick: the track's level after its fader, as carve-core
    // played it.
    void updateMeter (const PeakSource& peaks)
    {
        meter.update (peaks, generator.getId());
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff2b2b30));
        g.setColour (juce::Colour (0xff3a3a40));
        g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (4, 4);

        nameLabel.setBounds (area.removeFromTop (18));
        area.removeFromTop (2);
        panSlider.setBounds (area.removeFromTop (mixerstrip::panRowHeight));
        area.removeFromTop (4);

        auto buttons = area.removeFromBottom (mixerstrip::keyRowHeight);

        if (generator.isReference())
        {
            // Solo alone, the whole width: it is the A/B switch.
            soloButton.setBounds (buttons);
            area.removeFromBottom (3);
            dbLabel.setBounds (area.removeFromBottom (16));
            area.removeFromBottom (4);

            if (layout == Layout::wide)
                area = area.withSizeKeepingCentre (wideFaderWidth, area.getHeight());

            meter.setBounds (area.removeFromLeft (12));
            area.removeFromLeft (4);
            volumeSlider.setBounds (area);
            return;
        }

        if (layout == Layout::wide)
        {
            layOutWide (area, buttons);
            return;
        }

        muteButton.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2 - 2));
        buttons.removeFromLeft (4);
        soloButton.setBounds (buttons);

        area.removeFromBottom (3);
        groupButton.setBounds (area.removeFromBottom (mixerstrip::groupRowHeight));
        area.removeFromBottom (3);

        for (auto it = sendRows.rbegin(); it != sendRows.rend(); ++it)
        {
            auto row = area.removeFromBottom (mixerstrip::sendRowHeight);
            (*it)->label.setBounds (row.removeFromLeft (30));
            (*it)->slider.setBounds (row);
        }

        dbLabel.setBounds (area.removeFromBottom (16));
        area.removeFromBottom (4);

        // The chain gets the height it asks for, but never at the price of a
        // fader too short to aim at: past that the slot list scrolls.
        const auto slotsHeight = juce::jlimit (0,
                                               juce::jmax (0, area.getHeight() - minFaderHeight),
                                               effectSlots.getPreferredHeight());
        placeSlots (area, effectViewport, effectSlots, slotsHeight);

        if (slotsHeight > 0)
            area.removeFromTop (4);

        // meter on the left, fader on the right
        meter.setBounds (area.removeFromLeft (12));
        area.removeFromLeft (4);
        volumeSlider.setBounds (area);
    }

    // Set by the mixer, which is the one that knows what opening a generator
    // means; the strip only knows its name was double-clicked.
    std::function<void()> onOpenGenerator;

    // Wide, the height under which something in it gets too small to use: the
    // fader, or the effects over the sends.
    int getMinimumWideHeight() const
    {
        const auto beside = wideOutputHeight + (int) sendRows.size() * wideSendHeight + EffectSlotList::rowHeight * 4 + 12;
        return juce::jmax (300, 60 + mixerstrip::panRowHeight + mixerstrip::keyRowHeight + beside);
    }

private:
    static constexpr int wideFaderWidth = forTouch (88, 104);   // the fader's scale is cut short under 72
    static constexpr int wideSendNameHeight = 14;
    static constexpr int wideSendHeight = wideSendNameHeight + forTouch (16, touchTarget::smallRow);
    static constexpr int wideOutputHeight = forTouch (20, touchTarget::smallRow);

    // What is between the pan and the keys: the meter and fader on the left,
    // with the readout under them; the effects on the right, over the sends
    // and the output.
    void layOutWide (juce::Rectangle<int> area, juce::Rectangle<int> buttons)
    {
        muteButton.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2 - 2));
        buttons.removeFromLeft (4);
        soloButton.setBounds (buttons);
        area.removeFromBottom (6);

        auto left = area.removeFromLeft (wideFaderWidth);
        area.removeFromLeft (8);
        dbLabel.setBounds (left.removeFromBottom (16));
        left.removeFromBottom (4);
        meter.setBounds (left.removeFromLeft (12));
        left.removeFromLeft (4);
        volumeSlider.setBounds (left);

        groupButton.setBounds (area.removeFromBottom (wideOutputHeight));
        area.removeFromBottom (4);

        for (auto it = sendRows.rbegin(); it != sendRows.rend(); ++it)
        {
            // The name over its level: beside it there is room for five
            // letters.
            auto row = area.removeFromBottom (wideSendHeight);
            (*it)->label.setBounds (row.removeFromTop (wideSendNameHeight));
            (*it)->slider.setBounds (row);
        }

        area.removeFromBottom (4);
        placeSlots (area, effectViewport, effectSlots, juce::jmin (area.getHeight(), effectSlots.getPreferredHeight()));
    }

    model::Generator generator;
    const Layout layout;

    DoubleClickLabel nameLabel;
    juce::Slider panSlider;
    juce::TextButton muteButton { "M" }, soloButton { "S" }, groupButton { TRANS ("- group -") };

    static constexpr double sendOffDb = -60.0;

    struct SendRow
    {
        juce::String returnId;
        juce::Label label;
        juce::Slider slider;
    };

    std::vector<std::unique_ptr<SendRow>> sendRows;
    LevelMeterView meter;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChannelStrip)
};

} // namespace carve::app
