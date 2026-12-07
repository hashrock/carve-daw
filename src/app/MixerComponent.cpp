#include "MixerComponent.h"
#include "KeyNames.h"

#include <map>

#include "Fonts.h"
#include "IconButton.h"

#include "../sync/EffectChains.h"

#include "LevelMeterView.h"
#include "plugins/BackgroundLoad.h"
#include "plugins/EffectTypes.h"

#include "sync/EngineIds.h"

namespace carve::app
{

namespace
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

    // Stamped on to the tracktion plugin by EditSync, and the only way back
    // from a model Effect to the live plugin that plays it. EditSync keeps its
    // own copy of the name; there is no shared header to put it in yet.
    using sync::effectIdProperty;

    // The name of the group a generator feeds, or nothing. One place, because
    // three of them want it and a group renamed under a strip must not leave
    // one of them showing the old name.
    juce::String groupNameFor (const model::Song& song, const model::Generator& generator)
    {
        if (const auto group = song.findGroup (generator.getGroupId()))
            return group->getName();

        return {};
    }

    // The bin on a bus strip: a key like the M and S beside it, its symbol
    // in their grey.
    void styleRemoveKey (juce::TextButton& button)
    {
        FaderLookAndFeel::setKeyKind (button, FaderLookAndFeel::KeyKind::remove);
        button.setColour (juce::TextButton::textColourOffId, juce::Colour (0xff8a8a94));
    }

    juce::String formatDb (float db)
    {
        if (db <= -100.0f)
            return "-inf";
        return juce::String (db, 1);
    }

    // The dB readout under a fader, made a field the level can be typed into:
    // a click opens it, Return sets the fader, Esc leaves it. Through the
    // fader rather than the model, so each strip's own write -- and its undo
    // -- is the one used, and the value is clamped to the fader's range.
    void makeLevelTypeable (juce::Label& label, juce::Slider& fader, juce::UndoManager& undoManager)
    {
        label.setEditable (true, true, false);
        label.setTooltip (TRANS ("Click to type a level in dB"));

        label.onEditorShow = [&label]
        {
            if (auto* editor = label.getCurrentTextEditor())
            {
                editor->setJustification (juce::Justification::centred);
                editor->setText (label.getText().upToFirstOccurrenceOf (" dB", false, false), false);
                editor->selectAll();
            }
        };

        label.onTextChange = [&label, &fader, &undoManager]
        {
            const auto text = label.getText().trim();
            const bool silent = text.startsWithIgnoreCase ("-inf");

            if (silent || text.containsAnyOf ("0123456789"))
            {
                const auto db = silent ? -100.0f : text.retainCharacters ("0123456789.,-+").replaceCharacter (',', '.').getFloatValue();
                undoManager.beginNewTransaction();
                fader.setValue (te::decibelsToVolumeFaderPosition (db), juce::sendNotificationSync);
            }

            // Whatever was typed, the readout says what the fader is at now.
            label.setText (formatDb (te::volumeFaderPositionToDB ((float) fader.getValue())) + " dB",
                           juce::dontSendNotification);
        };
    }

    // The readout follows the level, except while it is being typed into.
    void showLevel (juce::Label& label, float db)
    {
        if (! label.isBeingEdited())
            label.setText (formatDb (db) + " dB", juce::dontSendNotification);
    }
} // namespace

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
// One generator's strip.
//
// The insert slots sit above the fader, in a Viewport: a long chain scrolls
// rather than squeezing the fader down to nothing.
class MixerComponent::ChannelStrip : public juce::Component
{
public:
    ChannelStrip (model::Generator generatorToShow, te::Engine& engine, juce::UndoManager& um,
                  const std::vector<model::Return>& returns)
        : generator (generatorToShow), undoManager (um),
          effectSlots (makeGeneratorEffectChain (generatorToShow, um), engine)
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

            auto& slider = row->slider;
            slider.setSliderStyle (juce::Slider::LinearHorizontal);
            // A fader is grabbed where it is and moved from there, as on a desk and
            // in every DAW: a click that jumped the level to the pointer was a
            // sudden +10 dB on the way to fine-tuning it. Every linear slider in the
            // mixer works this way.
            slider.setSliderSnapsToMousePosition (false);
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

        dbLabel.setJustificationType (juce::Justification::centred);
        dbLabel.setFont (uiFont (fonts::small));
        dbLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        makeLevelTypeable (dbLabel, volumeSlider, undoManager);

        loadLabel.setJustificationType (juce::Justification::centred);
        loadLabel.setFont (uiFont (fonts::small));
        loadLabel.setInterceptsMouseClicks (false, false);

        // The fader works in tracktion's fader-position space (0..1) so it gets
        // the engine's own taper; the model stores the resulting dB.
        volumeSlider.setSliderStyle (juce::Slider::LinearVertical);
        volumeSlider.setSliderSnapsToMousePosition (false);
        FaderLookAndFeel::setKind (volumeSlider, FaderLookAndFeel::FaderKind::track);
        volumeSlider.setRange (0.0, 1.0);
        volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        volumeSlider.setDoubleClickReturnValue (
            true, te::decibelsToVolumeFaderPosition (model::Generator::defaultVolumeDb));
        volumeSlider.onDragStart = [this] { undoManager.beginNewTransaction(); };
        volumeSlider.onValueChange = [this]
        {
            if (isRefreshing)
                return;
            generator.setVolumeDb (te::volumeFaderPositionToDB ((float) volumeSlider.getValue()),
                                   &undoManager);
        };

        panSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        panSlider.setSliderSnapsToMousePosition (false);
        panSlider.setRange (-1.0, 1.0);
        panSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        panSlider.setDoubleClickReturnValue (true, 0.0);
        panSlider.onDragStart = [this] { undoManager.beginNewTransaction(); };
        panSlider.onValueChange = [this]
        {
            if (isRefreshing)
                return;
            generator.setPan ((float) panSlider.getValue(), &undoManager);
        };

        muteButton.setClickingTogglesState (true);
        FaderLookAndFeel::setKeyKind (muteButton, FaderLookAndFeel::KeyKind::mute);
        muteButton.onClick = [this]
        {
            if (isRefreshing)
                return;
            undoManager.beginNewTransaction();
            generator.setMuted (muteButton.getToggleState(), &undoManager);
        };

        soloButton.setClickingTogglesState (true);
        FaderLookAndFeel::setKeyKind (soloButton, FaderLookAndFeel::KeyKind::solo);
        soloButton.onClick = [this]
        {
            if (isRefreshing)
                return;
            generator.setSoloed (soloButton.getToggleState());   // not an edit: see Generator::setSoloed
        };

        // The slot list is as tall as its chain; the viewport gives it whatever
        // the strip can spare.
        effectSlots.onPreferredHeightChanged = [this] { resized(); };
        effectViewport.setViewedComponent (&effectSlots, false);
        effectViewport.setScrollBarsShown (true, false);
        effectViewport.setScrollBarThickness (mixerSlotScrollBarThickness);

        groupButton.setButtonText (TRANS ("- group -"));
        groupButton.onClick = [this]
        {
            if (onChooseGroup != nullptr)
                onChooseGroup (groupButton.getScreenBounds());
        };
        groupButton.setTooltip (TRANS ("Which group bus this track plays through"));
        FaderLookAndFeel::setKeyKind (groupButton, FaderLookAndFeel::KeyKind::plain);

        for (auto* c : std::initializer_list<juce::Component*> {
                 &nameLabel, &loadLabel, &panSlider, &effectViewport, &meter, &volumeSlider, &dbLabel,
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
        groupButton.setButtonText (groupName.isNotEmpty() ? groupName : juce::String ("- group -"));
        groupButton.setColour (juce::TextButton::textColourOffId,
                               groupName.isNotEmpty() ? juce::Colour (0xffc9a76f)
                                                      : juce::Colour (0xff7a7a84));
    }

    // Pressed, with the button's place on screen for the menu to drop from.
    std::function<void (juce::Rectangle<int> screenArea)> onChooseGroup;

    EffectSlotList& getEffectSlots()  { return effectSlots; }

    // Only the chain: kept apart from refresh() because mixer moves arrive
    // continuously while a fader is dragged and must not touch the slots.
    void refreshEffects()  { effectSlots.refreshFromChain(); }

    // Pulls the model back into the controls. Never fires the callbacks above,
    // so a change made elsewhere (undo, another view) cannot bounce back into
    // the model.
    void refresh()
    {
        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);

        nameLabel.setText (generator.getName(), juce::dontSendNotification);
        volumeSlider.setValue (te::decibelsToVolumeFaderPosition (generator.getVolumeDb()),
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

        showLevel (dbLabel, generator.getVolumeDb());
    }

    // Called every tick with the track this strip currently maps to; the track
    // can be destroyed and recreated by EditSync, so re-resolve rather than
    // caching it.
    void updateMeter (te::AudioTrack* track)
    {
        auto* meterPlugin = track != nullptr ? track->getLevelMeterPlugin() : nullptr;
        meter.update (meterPlugin != nullptr ? &meterPlugin->measurer : nullptr);
        updateLoad (track);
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
        loadLabel.setBounds (area.removeFromTop (14));
        area.removeFromTop (2);
        panSlider.setBounds (area.removeFromTop (panRowHeight));
        area.removeFromTop (4);

        auto buttons = area.removeFromBottom (keyRowHeight);

        if (generator.isReference())
        {
            // Solo alone, the whole width: it is the A/B switch.
            soloButton.setBounds (buttons);
            area.removeFromBottom (3);
            dbLabel.setBounds (area.removeFromBottom (16));
            area.removeFromBottom (4);
            meter.setBounds (area.removeFromLeft (12));
            area.removeFromLeft (4);
            volumeSlider.setBounds (area);
            return;
        }

        muteButton.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2 - 2));
        buttons.removeFromLeft (4);
        soloButton.setBounds (buttons);

        area.removeFromBottom (3);
        groupButton.setBounds (area.removeFromBottom (groupRowHeight));
        area.removeFromBottom (3);

        for (auto it = sendRows.rbegin(); it != sendRows.rend(); ++it)
        {
            auto row = area.removeFromBottom (sendRowHeight);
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

        if (slotsHeight > 0)
        {
            effectViewport.setVisible (true);
            effectViewport.setBounds (area.removeFromTop (slotsHeight));
            effectSlots.setSize (effectViewport.getMaximumVisibleWidth(),
                                 effectSlots.getPreferredHeight());
            area.removeFromTop (4);
        }
        else
        {
            effectViewport.setVisible (false);
        }

        // meter on the left, fader on the right
        meter.setBounds (area.removeFromLeft (12));
        area.removeFromLeft (4);
        volumeSlider.setBounds (area);
    }

    // Set by the mixer, which is the one that knows what opening a generator
    // means; the strip only knows its name was double-clicked.
    std::function<void()> onOpenGenerator;

private:
    // Below this the fader stops being aimable, so the slots scroll instead.
    static constexpr int minFaderHeight = 110;

    // What this generator costs the audio thread: the instrument and its
    // insert effects, each as the share of one audio block tracktion timed it
    // taking in applyToBuffer, added up. 100% is a whole block's time on one
    // core -- the point at which this track alone would make playback glitch
    // (the engine spreads tracks over cores, so the strips can add up to more
    // than that between them). The level meter and the volume/pan plugin opt
    // out of being timed, so nothing is counted twice.
    //
    // Work a plugin does on a thread of its own -- Modelled Drums' stroke
    // renderer, the UTAU singer's synthesis, the Kick Designer's re-render --
    // is added in as well: each such plugin keeps a running total of the
    // seconds it has spent (plugins::BackgroundWorker), and the growth of that
    // total over the time since the last tick is the share of a core it took
    // meanwhile. That work does not hold up the audio thread, so a strip in
    // red while it renders means the machine is busy, not that playback is
    // about to break.
    void updateLoad (te::AudioTrack* track)
    {
        double load = 0.0;

        const auto now = juce::Time::getMillisecondCounterHiRes();
        const auto elapsed = (now - lastLoadTick) / 1000.0;
        lastLoadTick = now;

        std::map<te::EditItemID, double> seconds;

        if (track != nullptr)
            for (auto* plugin : track->pluginList)
            {
                load += plugin->getCpuUsage();

                if (auto* worker = dynamic_cast<plugins::BackgroundWorker*> (plugin))
                {
                    const auto total = worker->getBackgroundSeconds();
                    seconds[plugin->itemID] = total;

                    // Only a plugin seen at the last tick too: one just added
                    // (or the strip just given another track) brings a total
                    // that was built up before.
                    if (auto last = backgroundSeconds.find (plugin->itemID); last != backgroundSeconds.end() && elapsed > 0.0)
                        load += juce::jmax (0.0, total - last->second) / elapsed;
                }
            }

        backgroundSeconds = std::move (seconds);

        // tracktion already smooths each plugin over blocks; this steadies the
        // figure over UI ticks too, so it can be read rather than watched.
        smoothedLoad += (load - smoothedLoad) * 0.15;

        const auto percent = smoothedLoad * 100.0;
        const auto text = "CPU " + (percent < 10.0 ? juce::String (percent, 1)
                                                    : juce::String (juce::roundToInt (percent)))
                          + "%";

        if (text != loadLabel.getText())
            loadLabel.setText (text, juce::dontSendNotification);

        // Grey while it is nothing to worry about; amber from a quarter of
        // the block, red from half -- one track alone taking half the time
        // every track has to share.
        const auto colour = percent >= 50.0 ? juce::Colour (0xffe0605a)
                          : percent >= 25.0 ? juce::Colour (0xffd8a24a)
                                            : juce::Colour (0xff7a7a84);

        if (loadLabel.findColour (juce::Label::textColourId) != colour)
            loadLabel.setColour (juce::Label::textColourId, colour);
    }

    model::Generator generator;
    juce::UndoManager& undoManager;

    double smoothedLoad = 0.0;
    double lastLoadTick = juce::Time::getMillisecondCounterHiRes();
    std::map<te::EditItemID, double> backgroundSeconds;   // per plugin, at the last tick

    DoubleClickLabel nameLabel;
    juce::Label dbLabel, loadLabel;
    juce::Slider volumeSlider, panSlider;
    juce::TextButton muteButton { "M" }, soloButton { "S" }, groupButton { TRANS ("- group -") };

    static constexpr double sendOffDb = -60.0;

    struct SendRow
    {
        juce::String returnId;
        juce::Label label;
        juce::Slider slider;
    };

    std::vector<std::unique_ptr<SendRow>> sendRows;
    juce::Viewport effectViewport;
    EffectSlotList effectSlots;
    LevelMeterView meter;

    bool isRefreshing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChannelStrip)
};

//==============================================================================
// The master bus: the Edit's master fader, the level at the very end of the
// graph, and the master insert chain -- which is where a limiter across the
// mix goes.
//
// Unlike every other strip this one edits the tracktion Edit directly, because
// the song model has nowhere to put it. That means master moves are not
// undoable and, more importantly, are NOT saved in the .carve: the Edit is
// rebuilt from the model on load, so anything only the Edit knows is gone.
//
// Fixing that is a model change plus an EditSync change, neither of which this
// round owns:
//   - SONG gains a MASTER child holding a volumeDb property and an EFFECTS list
//     of the same EFFECT nodes a generator already uses;
//   - EditSync reconciles edit.getMasterPluginList() against MASTER/EFFECTS
//     exactly as syncEffects() does for a track, and pushes volumeDb into
//     edit.getMasterVolumePlugin().
// Once that exists this strip only has to swap makeMasterEffectChain() for
// makeGeneratorEffectChain()'s model-backed equivalent.
class MixerComponent::MasterStrip : public juce::Component,
                                    private juce::ValueTree::Listener
{
public:
    MasterStrip (te::Edit& editToShow, model::MasterBus busToShow, juce::UndoManager& um)
        : edit (editToShow),
          bus (std::move (busToShow)),
          undoManager (um),
          masterPluginsState (bus.state),
          effectSlots (makeMasterEffectChain (bus, um), editToShow.engine),
          masteringSlots (makeMasteringEffectChain (model::MasteringChain (bus.state), um),
                          editToShow.engine)
    {
        masterPluginsState.addListener (this);

        // The mastering chain's header doubles as mastering mode's switch: the
        // chain is what the mode turns on, so the two are one control.
        masteringButton.setClickingTogglesState (false);   // the app owns the mode
        masteringButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2a2a30));
        masteringButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff8a5a1f));
        masteringButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xff8a8a94));
        masteringButton.setColour (juce::TextButton::textColourOnId, juce::Colour (0xfff2d2a0));
        masteringButton.setTooltip (keynames::forPlatform (TRANS ("Mastering mode (shift-cmd-M): hear the mastering chain. "
                                          "Off, it is bypassed -- no CPU, no latency -- "
                                          "but a mixdown export still goes through it")));
        masteringButton.onClick = [this]
        {
            if (onMasteringModeChanged != nullptr)
                onMasteringModeChanged (! masteringButton.getToggleState());
        };

        nameLabel.setJustificationType (juce::Justification::centred);
        nameLabel.setFont (uiFont (fonts::normal, juce::Font::bold));
        nameLabel.setColour (juce::Label::textColourId, juce::Colour (0xffe0a24f));
        nameLabel.setText ("MASTER", juce::dontSendNotification);

        dbLabel.setJustificationType (juce::Justification::centred);
        dbLabel.setFont (uiFont (fonts::small));
        dbLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        makeLevelTypeable (dbLabel, volumeSlider, undoManager);

        volumeSlider.setSliderStyle (juce::Slider::LinearVertical);
        volumeSlider.setSliderSnapsToMousePosition (false);
        FaderLookAndFeel::setKind (volumeSlider, FaderLookAndFeel::FaderKind::master);
        volumeSlider.setRange (0.0, 1.0);
        volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        volumeSlider.setDoubleClickReturnValue (
            true, te::decibelsToVolumeFaderPosition (model::MasterBus::defaultVolumeDb));
        volumeSlider.onDragStart = [this] { undoManager.beginNewTransaction(); };
        volumeSlider.onValueChange = [this]
        {
            if (isRefreshing)
                return;

            // Through the model, like every other fader, so it saves and
            // undoes; EditSync pushes it into the Edit's master volume.
            bus.setVolumeDb (te::volumeFaderPositionToDB ((float) volumeSlider.getValue()),
                             &undoManager);
        };

        effectSlots.onPreferredHeightChanged = [this] { resized(); };
        effectViewport.setViewedComponent (&effectSlots, false);
        effectViewport.setScrollBarsShown (true, false);
        effectViewport.setScrollBarThickness (mixerSlotScrollBarThickness);

        masteringSlots.onPreferredHeightChanged = [this] { resized(); };
        masteringViewport.setViewedComponent (&masteringSlots, false);
        masteringViewport.setScrollBarsShown (true, false);
        masteringViewport.setScrollBarThickness (mixerSlotScrollBarThickness);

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

    EffectSlotList& getEffectSlots()  { return effectSlots; }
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
            volumeSlider.setValue (te::decibelsToVolumeFaderPosition (db), juce::dontSendNotification);

        showLevel (dbLabel, db);
    }

    // The level at the end of the graph, which only exists while there is a
    // playback context to render it.
    void updateMeter()
    {
        auto* context = edit.getCurrentPlaybackContext();
        meter.update (context != nullptr ? &context->masterLevels : nullptr);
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

        auto placeSlots = [&area] (juce::Viewport& viewport, EffectSlotList& slots, int height)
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
        };

        placeSlots (effectViewport, effectSlots, masterHeight);
        area.removeFromTop (4);
        masteringButton.setBounds (area.removeFromTop (masteringHeaderHeight));
        placeSlots (masteringViewport, masteringSlots, masteringHeight);
        area.removeFromTop (4);

        meter.setBounds (area.removeFromLeft (12));
        area.removeFromLeft (4);
        volumeSlider.setBounds (area);
    }

private:
    static constexpr int minFaderHeight = 110;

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
        if (property == te::IDs::enabled)
            refreshChains();
    }

    te::Edit& edit;
    model::MasterBus bus;
    juce::UndoManager& undoManager;
    juce::ValueTree masterPluginsState;

    juce::Label nameLabel, dbLabel;
    juce::Slider volumeSlider;
    juce::Viewport effectViewport;
    EffectSlotList effectSlots;
    juce::TextButton masteringButton { "MASTERING" };
    juce::Viewport masteringViewport;
    EffectSlotList masteringSlots;
    LevelMeterView meter;

    bool isRefreshing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MasterStrip)
};

//==============================================================================
// One return bus: its shared effects, its fader, and mute. Meterless -- the
// return's level is audible in the master meter, and a per-return meter would
// need a meter plugin on a track the model deliberately keeps minimal.
class MixerComponent::ReturnStrip : public juce::Component
{
public:
    ReturnStrip (te::Engine& engine, model::Return returnToShow, juce::UndoManager& um)
        : ret (std::move (returnToShow)),
          undoManager (um),
          effectSlots (makeReturnEffectChain (ret, um), engine)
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

        dbLabel.setJustificationType (juce::Justification::centred);
        dbLabel.setFont (uiFont (fonts::small));
        dbLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        makeLevelTypeable (dbLabel, volumeSlider, undoManager);

        volumeSlider.setSliderStyle (juce::Slider::LinearVertical);
        volumeSlider.setSliderSnapsToMousePosition (false);
        volumeSlider.setRange (0.0, 1.0);
        volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        volumeSlider.setDoubleClickReturnValue (true, te::decibelsToVolumeFaderPosition (0.0f));
        volumeSlider.onDragStart = [this] { undoManager.beginNewTransaction(); };
        volumeSlider.onValueChange = [this]
        {
            if (isRefreshing)
                return;

            ret.setVolumeDb (te::volumeFaderPositionToDB ((float) volumeSlider.getValue()),
                             &undoManager);
        };

        muteButton.setClickingTogglesState (true);
        FaderLookAndFeel::setKeyKind (muteButton, FaderLookAndFeel::KeyKind::mute);
        muteButton.onClick = [this]
        {
            if (isRefreshing)
                return;

            undoManager.beginNewTransaction();
            ret.setMuted (muteButton.getToggleState(), &undoManager);
        };

        removeButton.onClick = [this] { if (onRemove) onRemove(); };
        removeButton.setTooltip (TRANS ("Delete this return: the sends to it go too"));
        styleRemoveKey (removeButton);

        effectSlots.onPreferredHeightChanged = [this] { resized(); };
        effectViewport.setViewedComponent (&effectSlots, false);
        effectViewport.setScrollBarsShown (true, false);
        effectViewport.setScrollBarThickness (mixerSlotScrollBarThickness);

        for (auto* c : std::initializer_list<juce::Component*> {
                 &nameLabel, &effectViewport, &volumeSlider, &dbLabel,
                 &muteButton, &removeButton })
            addAndMakeVisible (c);

        refresh();
    }

    juce::String getReturnId() const  { return ret.getId(); }
    EffectSlotList& getEffectSlots()  { return effectSlots; }
    void refreshEffects()  { effectSlots.refreshFromChain(); }

    std::function<void()> onRemove;

    void refresh()
    {
        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);

        nameLabel.setText (ret.getName(), juce::dontSendNotification);

        if (! volumeSlider.isMouseButtonDown())
            volumeSlider.setValue (te::decibelsToVolumeFaderPosition (ret.getVolumeDb()),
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

        const auto slotHeight = juce::jmin (area.getHeight() - 110,
                                            effectSlots.getPreferredHeight());
        if (slotHeight > 0)
        {
            auto slotArea = area.removeFromTop (slotHeight);
            effectViewport.setBounds (slotArea);
            effectSlots.setSize (slotArea.getWidth() - (effectSlots.getPreferredHeight() > slotHeight ? 6 : 0),
                                 effectSlots.getPreferredHeight());
            area.removeFromTop (4);
        }

        volumeSlider.setBounds (area);
    }

private:
    model::Return ret;
    juce::UndoManager& undoManager;

    juce::Label nameLabel, dbLabel;
    juce::Slider volumeSlider;
    juce::TextButton muteButton { "M" };
    IconButton removeButton { {}, Icon::trash };
    juce::Viewport effectViewport;
    EffectSlotList effectSlots;
    bool isRefreshing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReturnStrip)
};

//==============================================================================
// One group bus's strip.
//
// A generator's strip without the parts that belong to a generator: no
// instrument to open, no sends (a group feeding a reverb is a thing, but a
// bus of a bus is where this stops), and a name that is editable in place
// because a group has no other window to be renamed from.
class MixerComponent::GroupStrip : public juce::Component
{
public:
    GroupStrip (te::Engine& engine, model::Group groupToShow, juce::UndoManager& um)
        : group (std::move (groupToShow)),
          undoManager (um),
          effectSlots (makeGroupEffectChain (group, um), engine)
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

        dbLabel.setJustificationType (juce::Justification::centred);
        dbLabel.setFont (uiFont (fonts::small));
        dbLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8b8c0));
        makeLevelTypeable (dbLabel, volumeSlider, undoManager);

        volumeSlider.setSliderStyle (juce::Slider::LinearVertical);
        volumeSlider.setSliderSnapsToMousePosition (false);
        volumeSlider.setRange (0.0, 1.0);
        volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        volumeSlider.setDoubleClickReturnValue (true, te::decibelsToVolumeFaderPosition (0.0f));
        volumeSlider.onDragStart = [this] { undoManager.beginNewTransaction(); };
        volumeSlider.onValueChange = [this]
        {
            if (isRefreshing)
                return;

            group.setVolumeDb (te::volumeFaderPositionToDB ((float) volumeSlider.getValue()),
                               &undoManager);
        };

        panSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        panSlider.setSliderSnapsToMousePosition (false);
        panSlider.setRange (-1.0, 1.0);
        panSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        panSlider.setDoubleClickReturnValue (true, 0.0);
        panSlider.onDragStart = [this] { undoManager.beginNewTransaction(); };
        panSlider.onValueChange = [this]
        {
            if (isRefreshing)
                return;

            group.setPan ((float) panSlider.getValue(), &undoManager);
        };

        muteButton.setClickingTogglesState (true);
        FaderLookAndFeel::setKeyKind (muteButton, FaderLookAndFeel::KeyKind::mute);
        muteButton.onClick = [this]
        {
            if (isRefreshing)
                return;

            undoManager.beginNewTransaction();
            group.setMuted (muteButton.getToggleState(), &undoManager);
        };

        soloButton.setClickingTogglesState (true);
        FaderLookAndFeel::setKeyKind (soloButton, FaderLookAndFeel::KeyKind::solo);
        soloButton.onClick = [this]
        {
            if (isRefreshing)
                return;

            group.setSoloed (soloButton.getToggleState());   // not an edit: see Generator::setSoloed
        };

        removeButton.onClick = [this] { if (onRemove) onRemove(); };
        removeButton.setTooltip (TRANS ("Ungroup: the tracks go back to the master"));
        styleRemoveKey (removeButton);

        effectSlots.onPreferredHeightChanged = [this] { resized(); };
        effectViewport.setViewedComponent (&effectSlots, false);
        effectViewport.setScrollBarsShown (true, false);
        effectViewport.setScrollBarThickness (mixerSlotScrollBarThickness);

        for (auto* c : std::initializer_list<juce::Component*> {
                 &nameLabel, &panSlider, &effectViewport, &meter, &volumeSlider, &dbLabel,
                 &muteButton, &soloButton, &removeButton })
            addAndMakeVisible (c);

        refresh();
    }

    juce::String getGroupId() const  { return group.getId(); }
    EffectSlotList& getEffectSlots()  { return effectSlots; }
    void refreshEffects()  { effectSlots.refreshFromChain(); }

    std::function<void()> onRemove;

    void updateMeter (te::AudioTrack* track)
    {
        auto* meterPlugin = track != nullptr ? track->getLevelMeterPlugin() : nullptr;
        meter.update (meterPlugin != nullptr ? &meterPlugin->measurer : nullptr);
    }

    void refresh()
    {
        const juce::ScopedValueSetter<bool> svs (isRefreshing, true);

        nameLabel.setText (group.getName(), juce::dontSendNotification);

        if (! volumeSlider.isMouseButtonDown())
            volumeSlider.setValue (te::decibelsToVolumeFaderPosition (group.getVolumeDb()),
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

        const auto slotHeight = juce::jmin (area.getHeight() - 110,
                                            effectSlots.getPreferredHeight());
        if (slotHeight > 0)
        {
            auto slotArea = area.removeFromTop (slotHeight);
            effectViewport.setBounds (slotArea);
            effectSlots.setSize (slotArea.getWidth() - (effectSlots.getPreferredHeight() > slotHeight ? 6 : 0),
                                 effectSlots.getPreferredHeight());
            area.removeFromTop (4);
        }

        meter.setBounds (area.removeFromLeft (12));
        area.removeFromLeft (4);
        volumeSlider.setBounds (area);
    }

private:
    model::Group group;
    juce::UndoManager& undoManager;

    juce::Label nameLabel, dbLabel;
    juce::Slider volumeSlider, panSlider;
    juce::TextButton muteButton { "M" }, soloButton { "S" };
    IconButton removeButton { {}, Icon::trash };
    juce::Viewport effectViewport;
    EffectSlotList effectSlots;
    LevelMeterView meter;
    bool isRefreshing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupStrip)
};

//==============================================================================
MixerComponent::MixerComponent (te::Edit& editToShow, juce::UndoManager& um)
    : edit (editToShow), undoManager (um)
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
    // The plugins these were editing belong to the song being replaced.
    effectWindows.clear();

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

    for (auto& strip : strips)
        if (strip->getGeneratorId() == ownerId)
            strip->refreshEffects();

    for (auto& strip : groupStrips)
        if (strip->getGroupId() == ownerId)
            strip->refreshEffects();

    for (auto& strip : returnStrips)
        if (strip->getReturnId() == ownerId)
            strip->refreshEffects();
}

void MixerComponent::rebuildStrips()
{
    cancelPendingUpdate();

    // The master strip binds to the song's master bus at construction the way
    // a channel strip binds to its generator, so a new song -- and setSong
    // always follows construction -- needs a new strip. Building it against
    // the placeholder song left the fader writing into a tree EditSync never
    // saw, which is why it used to do nothing.
    masterStrip = std::make_unique<MasterStrip> (edit, song.getMasterBus(), undoManager);

    // The slot list knows nothing about where its plugins live, so the mixer
    // hands it the things that need to know.
    auto& masterSlots = masterStrip->getEffectSlots();
    masterSlots.onOpenEffectEditor = [this] (const juce::String& effectId)
    {
        openEffectEditor ({}, effectId);
    };
    masterSlots.onEffectAboutToBeRemoved = [this] (const juce::String& effectId)
    {
        closeEffectWindow (effectId);
    };

    auto& masteringSlots = masterStrip->getMasteringSlots();
    masteringSlots.onOpenEffectEditor = [this] (const juce::String& effectId)
    {
        openEffectEditor (model::MasteringChain::ownerId, effectId);
    };
    masteringSlots.onEffectAboutToBeRemoved = [this] (const juce::String& effectId)
    {
        closeEffectWindow (effectId);
    };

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
        auto strip = std::make_unique<ChannelStrip> (generator, edit.engine, undoManager,
                                                     song.getReturns());

        // The slot list knows nothing about tracks, so the mixer -- which
        // does -- hands it the things that need one.
        const auto generatorId = generator.getId();
        auto& slots = strip->getEffectSlots();

        slots.onOpenEffectEditor = [this, generatorId] (const juce::String& effectId)
        {
            openEffectEditor (generatorId, effectId);
        };
        slots.onEffectAboutToBeRemoved = [this] (const juce::String& effectId)
        {
            closeEffectWindow (effectId);
        };

        strip->onOpenGenerator = [this, generatorId]
        {
            if (onOpenGenerator)
                onOpenGenerator (generatorId);
        };

        strip->onChooseGroup = [this, generatorId] (juce::Rectangle<int> screenArea)
        {
            showGroupMenu (generatorId, screenArea);
        };

        strip->setGroupLabel (groupNameFor (song, generator));

        addAndMakeVisible (*strip);
        strips.push_back (std::move (strip));
    }

    groupStrips.clear();

    for (const auto& group : song.getGroups())
    {
        auto strip = std::make_unique<GroupStrip> (edit.engine, group, undoManager);
        const auto groupId = group.getId();

        auto& slots = strip->getEffectSlots();
        slots.onOpenEffectEditor = [this, groupId] (const juce::String& effectId)
        {
            openEffectEditor (groupId, effectId);
        };
        slots.onEffectAboutToBeRemoved = [this] (const juce::String& effectId)
        {
            closeEffectWindow (effectId);
        };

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
        auto strip = std::make_unique<ReturnStrip> (edit.engine, ret, undoManager);
        const auto returnId = ret.getId();

        auto& slots = strip->getEffectSlots();
        slots.onOpenEffectEditor = [this, returnId] (const juce::String& effectId)
        {
            openEffectEditor (returnId, effectId);
        };
        slots.onEffectAboutToBeRemoved = [this] (const juce::String& effectId)
        {
            closeEffectWindow (effectId);
        };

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



void MixerComponent::showGroupMenu (const juce::String& generatorId, juce::Rectangle<int> screenArea)
{
    const auto generator = song.findGenerator (generatorId);

    if (! generator)
        return;

    const auto groups = song.getGroups();
    const auto current = generator->getGroupId();

    enum { noneId = 1, newGroupId = 2, firstGroupId = 100 };

    juce::PopupMenu menu;
    menu.addItem (noneId, TRANS ("No group (straight to the master)"), true, current.isEmpty());
    menu.addSeparator();

    for (int i = 0; i < (int) groups.size(); ++i)
        menu.addItem (firstGroupId + i, groups[(size_t) i].getName(), true,
                      groups[(size_t) i].getId() == current);

    menu.addSeparator();
    menu.addItem (newGroupId, TRANS ("New Group..."));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                        [safe = juce::Component::SafePointer (this), generatorId, groups] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        if (result == noneId)
        {
            safe->assignToGroup (generatorId, {});
            return;
        }

        if (result == newGroupId)
        {
            safe->undoManager.beginNewTransaction();

            // Made and joined in one transaction: a group is what putting a
            // track in one produces, so undo has to take both back.
            auto group = safe->song.addGroup ("Group " + juce::String ((int) safe->song.getGroups().size() + 1),
                                              &safe->undoManager);

            if (auto joining = safe->song.findGenerator (generatorId))
                joining->setGroupId (group.getId(), &safe->undoManager);

            return;
        }

        const auto index = (size_t) (result - firstGroupId);

        if (index < groups.size())
            safe->assignToGroup (generatorId, groups[index].getId());
    });
}

void MixerComponent::assignToGroup (const juce::String& generatorId, const juce::String& groupId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator || generator->getGroupId() == groupId)
        return;

    undoManager.beginNewTransaction();
    generator->setGroupId (groupId, &undoManager);
}

void MixerComponent::setMasteringMode (bool on)
{
    masteringMode = on;

    if (masterStrip != nullptr)
        masterStrip->setMasteringMode (on);
}

void MixerComponent::openEffectEditor (const juce::String& generatorId, const juce::String& effectId)
{
    if (auto existing = effectWindows.find (effectId); existing != effectWindows.end())
    {
        existing->second.window->toFront (true);
        return;
    }

    // "generatorId" may name a return bus instead; both resolve to a track.
    auto* plugin = sync::findEffectPlugin (song, edit, generatorId, effectId);

    if (plugin == nullptr)
        return;   // EditSync has not built this one yet

    // destruction is deferred: the close callback runs inside the window's own
    // member function
    auto onClose = [safe = juce::Component::SafePointer (this), effectId]
    {
        juce::MessageManager::callAsync ([safe, effectId]
        {
            if (safe != nullptr)
                safe->effectWindows.erase (effectId);
        });
    };

    std::unique_ptr<juce::DocumentWindow> window;

    // An external effect brings its own UI; an internal one gets the generic
    // parameter list, which is all a tracktion plugin can offer.
    if (auto* external = dynamic_cast<te::ExternalPlugin*> (plugin))
    {
        if (external->getAudioPluginInstance() != nullptr)
            window = std::make_unique<PluginEditorWindow> (*external, std::move (onClose));
    }
    else
    {
        // The compressor has a sidechain input; the picker lets the user feed
        // another generator into it. The choice is written to the model, so it
        // saves and undoes like everything else; EditSync routes the audio.
        std::optional<SidechainPicker> picker;
        const auto* row = plugins::findEffectDescriptor (*plugin);
        const auto sidechain = row != nullptr ? row->sidechain : plugins::EffectSidechain::none;

        if (sidechain == plugins::EffectSidechain::audio)
        {
            if (auto generator = song.findGenerator (generatorId))
            {
                if (auto effect = generator->findEffect (effectId))
                {
                    SidechainPicker built;
                    built.currentSourceId = effect->getSidechainSourceId();

                    // Every generator but the one this compressor sits on: a
                    // track feeding its own compressor's trigger is just
                    // ordinary compression with extra steps.
                    for (const auto& source : song.getSoundingGenerators())
                        if (source.getId() != generatorId)
                            built.sources.push_back ({ source.getId(), source.getName() });

                    built.onSourceChanged = [this, generatorId, effectId] (const juce::String& sourceId)
                    {
                        if (auto g = song.findGenerator (generatorId))
                        {
                            if (auto e = g->findEffect (effectId))
                            {
                                undoManager.beginNewTransaction();
                                e->setSidechainSourceId (sourceId, &undoManager);
                            }
                        }
                    };

                    picker = std::move (built);
                }
            }
        }

        if (sidechain == plugins::EffectSidechain::kickTrigger)
            picker = makeDuckerTriggerPicker (generatorId, effectId);

        window = std::make_unique<EffectParameterWindow> (*plugin, std::move (onClose), std::move (picker));
    }

    if (window != nullptr)
        effectWindows[effectId] = { generatorId, te::Plugin::Ptr (plugin), std::move (window) };
}

// The Ducker's trigger: only Kick Designers, and only the ones the model
// allows for this chain (see Song::getDuckerTriggerCandidates). Any chain can
// carry one -- a generator, a group, a return -- so the effect is found
// through the chain site rather than as a generator's.
SidechainPicker MixerComponent::makeDuckerTriggerPicker (const juce::String& ownerId, const juce::String& effectId)
{
    SidechainPicker built;
    built.prefix = TRANS ("Trigger: ");
    built.noneText = TRANS ("Trigger: none (no ducking)");

    auto findEffect = [this, ownerId, effectId]() -> std::optional<model::Effect>
    {
        if (auto site = sync::findEffectChainSite (song, edit, ownerId))
            for (const auto& effect : site->effects)
                if (effect.getId() == effectId)
                    return effect;

        return std::nullopt;
    };

    if (auto effect = findEffect())
        if (auto kick = song.findDuckerTrigger (*effect))
            built.currentSourceId = kick->getId();

    for (const auto& kick : song.getDuckerTriggerCandidates (ownerId))
        built.sources.push_back ({ kick.getId(), kick.getName() });

    built.onSourceChanged = [this, findEffect] (const juce::String& kickId)
    {
        if (auto effect = findEffect())
        {
            undoManager.beginNewTransaction();
            song.setDuckerTrigger (*effect, kickId, &undoManager);
        }
    };

    return built;
}

void MixerComponent::closeEffectWindow (const juce::String& effectId)
{
    effectWindows.erase (effectId);
}

void MixerComponent::closeStaleEffectWindows()
{
    if (effectWindows.empty())
        return;

    juce::StringArray stale;

    for (const auto& [effectId, open] : effectWindows)
        if (sync::findEffectPlugin (song, edit, open.generatorId, effectId) != open.plugin.get())
            stale.add (effectId);

    // Erasing inside the loop above would invalidate it.
    for (const auto& effectId : stale)
        effectWindows.erase (effectId);
}

void MixerComponent::timerCallback()
{
    closeStaleEffectWindows();

    // Sounding-generator order == generator-track order (EditSync
    // invariant), the order the strips are in; the bus tracks are appended
    // after them and are found by their stamp.
    juce::Array<te::AudioTrack*> generatorTracks;

    for (auto track : te::getAudioTracks (edit))
        if (! sync::isBusTrack (*track))
            generatorTracks.add (track);

    for (size_t i = 0; i < strips.size(); ++i)
        strips[i]->updateMeter (i < (size_t) generatorTracks.size() ? generatorTracks[(int) i] : nullptr);

    for (auto& strip : groupStrips)
    {
        te::AudioTrack* groupTrack = nullptr;

        for (auto track : te::getAudioTracks (edit))
            if (sync::getGroupTrackId (*track) == strip->getGroupId())
                groupTrack = track;

        strip->updateMeter (groupTrack);
    }

    masterStrip->updateMeter();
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
