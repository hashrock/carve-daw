#include "TransportBar.h"

#include <utility>

#include "AppSettings.h"
#include "FaderTaper.h"
#include "base/PerfProbe.h"
#include "Fonts.h"
#include "PhoneLayout.h"
#include "TouchUi.h"
#include "KeyNames.h"

namespace carve::app
{

namespace
{
    constexpr const char* followPlayheadKey = "followPlayhead";

    const juce::Colour barBackground (0xff26262c);
    const juce::Colour panelFill (0xff1e1e23);
    const juce::Colour panelEdge (0xff36363d);
    const juce::Colour captionColour (0xff8a8a94);
    // The numbers sit in a plain field a shade darker than the strip, in the
    // text's own colour: no glass, no blue. Editing one outlines it in the accent.
    const juce::Colour fieldFill (0xff141417);
    const juce::Colour fieldText (0xffe2e2e6);
    const juce::Colour divider (juce::Colours::white.withAlpha (0.08f));

    juce::Font lcdFont()
    {
        return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain));
    }

    // The master knob's travel, 0..1, against dB: 0 dB straight up, the
    // right half up to the fader's +6, the left half the fader's own curve
    // from silence. Turning tracktion's fader position straight into an
    // angle put 0 dB at two o'clock, where it read as a knob turned past it.
    constexpr float masterKnobMaxDb = 6.0f;

    float masterKnobToDb (double travel)
    {
        if (travel >= 0.5)
            return (float) ((travel - 0.5) * 2.0) * masterKnobMaxDb;

        return faderPositionToDb ((float) (travel * 2.0) * dbToFaderPosition (0.0f));
    }

    double dbToMasterKnob (float db)
    {
        if (db >= 0.0f)
            return 0.5 + 0.5 * juce::jmin (db, masterKnobMaxDb) / masterKnobMaxDb;

        return 0.5 * dbToFaderPosition (db) / dbToFaderPosition (0.0f);
    }

    juce::String padded (int value, int digits)
    {
        auto text = juce::String (std::abs (value)).paddedLeft ('0', digits);
        return value < 0 ? "-" + text : text;
    }
} // namespace

//==============================================================================
NumberDisplay::NumberDisplay (int digits)
{
    value.setFont (lcdFont());
    value.setColour (juce::Label::textColourId, fieldText);
    value.setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    value.setColour (juce::Label::textWhenEditingColourId, juce::Colours::white);
    value.setColour (juce::TextEditor::backgroundColourId, fieldFill);
    setAccentColour (value, juce::Label::outlineWhenEditingColourId, palette::strongAccent);
    setAccentColour (value, juce::TextEditor::highlightColourId, [] { return palette::strongAccent().withAlpha (0.5f); });
    value.setJustificationType (juce::Justification::centredRight);
    value.setEditable (false, true, false);
    value.setBorderSize ({ 0, 3, 0, 3 });
    value.onTextChange = [this]
    {
        if (onEdited)
            onEdited (value.getText().trim());
    };
    addAndMakeVisible (value);

    // The number is a label, and a press on it would otherwise stop there;
    // it is passed on so a vertical drag on the number can scrub it.
    value.addMouseListener (this, false);
    value.setMouseCursor (juce::MouseCursor::UpDownResizeCursor);

    setSize (digits * forTouch (9, 10) + 8 + arrowsWidth, preferredHeight);
}

void NumberDisplay::setText (const juce::String& text)
{
    if (! value.isBeingEdited())
        value.setText (text, juce::dontSendNotification);
}

void NumberDisplay::resized()
{
    auto area = getLocalBounds();
    auto arrows = area.removeFromRight (arrowsWidth);
    upArrow = arrows.removeFromTop (arrows.getHeight() / 2);
    downArrow = arrows;
    value.setBounds (area);
}

void NumberDisplay::paint (juce::Graphics& g)
{
    // The field the number sits in.
    g.setColour (fieldFill);
    g.fillRoundedRectangle (getLocalBounds().withTrimmedRight (arrowsWidth).toFloat(), 3.0f);

    // The step arrows.
    auto drawArrow = [&g] (juce::Rectangle<int> r, bool up)
    {
        const auto c = r.toFloat().getCentre();
        juce::Path p;
        if (up) p.addTriangle (c.x - 3.5f, c.y + 2.0f, c.x + 3.5f, c.y + 2.0f, c.x, c.y - 2.0f);
        else    p.addTriangle (c.x - 3.5f, c.y - 2.0f, c.x + 3.5f, c.y - 2.0f, c.x, c.y + 2.0f);
        g.fillPath (p);
    };

    // Disabled, there is nothing to step: no arrows (the number dims itself).
    if (! isEnabled())
        return;

    g.setColour (captionColour);
    drawArrow (upArrow, true);
    drawArrow (downArrow, false);
}

void NumberDisplay::mouseDown (const juce::MouseEvent& event)
{
    if (! onStep)
        return;

    // Presses on the number arrive through the label (see the constructor).
    const auto e = event.getEventRelativeTo (this);

    heldDirection = upArrow.contains (e.getPosition()) ? 1
                  : downArrow.contains (e.getPosition()) ? -1
                                                         : 0;
    scrubbing = heldDirection == 0 && ! value.isBeingEdited();
    scrubStepsDone = 0;

    if (heldDirection == 0)
        return;

    // The click lands now; the repeat only starts if the button is still down
    // when the delay is up.
    onStep (heldDirection);
    repeatCount = 0;
    startTimer (holdDelayMs);
}

void NumberDisplay::mouseUp (const juce::MouseEvent& e)
{
    // A tap on the number, not a scrub: the stepper, which has its own way
    // to type a value (a double tap would only reach the stepper's box).
    const bool tapped = isTouchUi && scrubbing && scrubStepsDone == 0 && e.mouseWasClicked()
                        && ! value.isBeingEdited() && onStep;

    heldDirection = 0;
    scrubbing = false;
    stopTimer();

    if (tapped)
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<NumberDisplay> (this)]
        {
            if (safe != nullptr && ! safe->isBeingEdited())
                safe->showStepper();
        });
}

void NumberDisplay::showStepper()
{
    constexpr int buttonWidth = 56;
    constexpr int gap = 6;

    // Steps of one and of ten either way, each held to repeat, and a way to
    // type the number outright.
    struct Stepper : juce::Component
    {
        explicit Stepper (NumberDisplay& d) : display (&d)
        {
            for (auto [text, step] : { std::pair { "-10", -10 }, { "-1", -1 }, { "+1", 1 }, { "+10", 10 } })
            {
                auto& b = steps.emplace_back (std::make_unique<juce::TextButton> (text));
                b->setRepeatSpeed (holdDelayMs, firstRepeatMs, fastestRepeatMs);
                b->onClick = [this, amount = step]
                {
                    if (display == nullptr || ! display->onStep)
                        return;

                    for (int i = 0; i < std::abs (amount); ++i)
                        display->onStep (amount > 0 ? 1 : -1);
                };
                addAndMakeVisible (*b);
            }

            typeButton.onClick = [this]
            {
                auto target = display;

                if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                    box->dismiss();

                if (target != nullptr)
                    target->value.showEditor();
            };
            addAndMakeVisible (typeButton);

            setSize (4 * buttonWidth + 3 * gap, 2 * touchTarget::minimum + gap);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            auto top = area.removeFromTop (touchTarget::minimum);

            for (auto& b : steps)
            {
                b->setBounds (top.removeFromLeft (buttonWidth));
                top.removeFromLeft (gap);
            }

            area.removeFromTop (gap);
            typeButton.setBounds (area);
        }

        juce::Component::SafePointer<NumberDisplay> display;
        std::vector<std::unique_ptr<juce::TextButton>> steps;
        juce::TextButton typeButton { TRANS ("Type a value") };
    };

    juce::CallOutBox::launchAsynchronously (std::make_unique<Stepper> (*this), getScreenBounds(), nullptr);
}

void NumberDisplay::mouseDrag (const juce::MouseEvent& event)
{
    const auto e = event.getEventRelativeTo (this);

    // Dragging up or down on the number steps it, a step every few pixels:
    // up is more. Counted from where the press landed rather than from the
    // last event, so the value follows the pointer back down exactly.
    if (scrubbing && onStep)
    {
        const auto steps = -e.getDistanceFromDragStartY() / pixelsPerScrubStep;

        for (; scrubStepsDone < steps; ++scrubStepsDone)
            onStep (1);

        for (; scrubStepsDone > steps; --scrubStepsDone)
            onStep (-1);

        return;
    }

    // Sliding off the arrow stops the repeat, the way a button cancels when
    // the pointer leaves it.
    if (heldDirection != 0 && ! getLocalBounds().contains (e.getPosition()))
    {
        heldDirection = 0;
        stopTimer();
    }
}

void NumberDisplay::timerCallback()
{
    if (heldDirection == 0 || ! onStep)
    {
        stopTimer();
        return;
    }

    onStep (heldDirection);

    // Accelerating, so a long hold covers a useful range without the first
    // few steps being uncatchable.
    const auto progress = juce::jmin (1.0f, (float) ++repeatCount / (float) repeatsToFullSpeed);
    startTimer (juce::roundToInt (firstRepeatMs + (fastestRepeatMs - firstRepeatMs) * progress));
}

//==============================================================================
PlayModeSwitch::PlayModeSwitch()
{
    // The two words do not explain themselves, and the difference is the
    // first thing that trips someone up: a song placed on the playlist that
    // will not play because the switch is on Pattern.
    setTooltip (TRANS ("Pattern: loop the patterns you are working on. Song: play the Playlist as arranged."));
}

void PlayModeSwitch::setPatternMode (bool shouldBePattern, juce::NotificationType notify)
{
    if (patternMode == shouldBePattern)
        return;

    patternMode = shouldBePattern;
    repaint();

    if (auto* handler = getAccessibilityHandler())
        handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);

    if (notify != juce::dontSendNotification && onChanged)
        onChanged (patternMode);
}

namespace
{
    juce::Font playModeFont()  { return juce::Font (uiFont (fonts::small, juce::Font::bold)); }
}

int PlayModeSwitch::getIdealWidth() const
{
    constexpr float padding = 10.0f;   // a side of each word
    const auto font = playModeFont();
    const auto widest = juce::jmax (juce::GlyphArrangement::getStringWidth (font, TRANS ("Pattern")),
                                    juce::GlyphArrangement::getStringWidth (font, TRANS ("Song")));
    constexpr int leastHalf = forTouch (0, 72);   // for a finger, however short the word
    return 2 * juce::jmax (leastHalf, (int) std::ceil (widest + 2.0f * padding));
}

void PlayModeSwitch::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced (0.5f);
    const auto half = area.getWidth() * 0.5f;

    g.setColour (panelFill);
    g.fillRoundedRectangle (area, 5.0f);

    // The lit half is a filled segment, as a tool that is chosen is.
    const auto lit = patternMode ? area.withWidth (half) : area.withTrimmedLeft (half);
    g.setColour (palette::strongAccent());
    g.fillRoundedRectangle (lit, 5.0f);

    g.setColour (panelEdge.brighter (0.2f));
    g.drawRoundedRectangle (area, 5.0f, 1.0f);

    auto drawHalf = [&] (juce::Rectangle<float> r, const juce::String& text, bool on)
    {
        g.setColour (on ? palette::onStrongAccent() : juce::Colour (0xffb8b8c0));
        g.setFont (playModeFont());
        g.drawText (text, r, juce::Justification::centred, false);
    };

    drawHalf (area.withWidth (half), TRANS ("Pattern"), patternMode);
    drawHalf (area.withTrimmedLeft (half), TRANS ("Song"), ! patternMode);
}

void PlayModeSwitch::mouseDown (const juce::MouseEvent& e)
{
    setPatternMode (e.getPosition().x < getWidth() / 2, juce::sendNotification);
}

std::unique_ptr<juce::AccessibilityHandler> PlayModeSwitch::createAccessibilityHandler()
{
    struct Handler : juce::AccessibilityHandler
    {
        explicit Handler (PlayModeSwitch& s)
            : juce::AccessibilityHandler (s, juce::AccessibilityRole::toggleButton,
                                          juce::AccessibilityActions()
                                              .addAction (juce::AccessibilityActionType::press,  [&s] { s.setPatternMode (! s.isPatternMode(), juce::sendNotification); })
                                              .addAction (juce::AccessibilityActionType::toggle, [&s] { s.setPatternMode (! s.isPatternMode(), juce::sendNotification); })),
              owner (s)
        {
        }

        juce::String getTitle() const override  { return TRANS ("Song mode"); }
        juce::String getHelp() const override   { return TRANS ("On: play the playlist. Off: loop the current patterns"); }

        juce::AccessibleState getCurrentState() const override
        {
            auto state = juce::AccessibilityHandler::getCurrentState().withCheckable();
            return owner.isPatternMode() ? state : state.withChecked();
        }

        PlayModeSwitch& owner;
    };

    return std::make_unique<Handler> (*this);
}

//==============================================================================
TransportBar::TransportBar (model::Song songModel, juce::UndoManager& um)
    : song (std::move (songModel)), undoManager (um)
{
    logoButton.onClick = [this] { showFileMenu(); };

    // --- tempo
    bpmDisplay.onStep = [this] (int direction)
    {
        undoManager.beginNewTransaction();
        song.setTempo (std::round (song.getTempo()) + direction, &undoManager);
    };
    bpmDisplay.onEdited = [this] (const juce::String& text)
    {
        // Still checked here rather than left to setTempo's clamp: text that
        // parses to nothing reads as 0, and clamping that to the slowest
        // tempo the model allows is not what a typo means.
        const auto bpm = text.getDoubleValue();
        if (bpm >= model::TempoChange::minBpm && bpm <= model::TempoChange::maxBpm)
        {
            undoManager.beginNewTransaction();
            song.setTempo (bpm, &undoManager);
        }
    };

    // --- pattern / song
    playMode.onChanged = [this] (bool patternMode)
    {
        if (onPlayModeChanged)
            onPlayModeChanged (patternMode);

        // A switch mid-playback takes effect on the loop the transport is in.
        if (transport.isPlaying())
            togglePlay(), togglePlay();
    };

    // --- transport
    rewindButton.onClick = [this] { stepBar (-1); };
    forwardButton.onClick = [this] { stepBar (1); };
    playButton.onClick = [this] { togglePlay(); };
    recordButton.onClick = [this] { toggleRecord(); };
    captureButton.onClick = [this] { if (onCapture) onCapture(); };
    stopButton.onClick = [this]
    {
        transport.stop();
        transport.setPositionBeat (0.0);
    };

    browserButton.setClickingTogglesState (false);   // MainComponent sets the state
    browserButton.setTooltip (keynames::forPlatform (TRANS ("Sample browser (<browser>)")));
    browserButton.onClick = [this] { if (onToggleBrowser) onToggleBrowser(); };

    propertiesButton.setClickingTogglesState (false);   // MainComponent sets the state
    propertiesButton.setTooltip (TRANS ("The selected clip or track"));
    propertiesButton.setTitle (TRANS ("The selected clip or track"));
    propertiesButton.onClick = [this] { if (onToggleProperties) onToggleProperties(); };
    addAndMakeVisible (propertiesButton);

    keyboardButton.setClickingTogglesState (false);   // MainComponent sets the state
    keyboardButton.setTooltip (isTouchUi ? TRANS ("On-screen keyboard") : TRANS ("Play notes from the computer keyboard (<typingKeyboard>)"));
    keyboardButton.setTitle (isTouchUi ? TRANS ("On-screen keyboard") : TRANS ("Computer keyboard"));
    keyboardButton.onClick = [this] { if (onToggleKeyboard) onToggleKeyboard(); };
    addAndMakeVisible (keyboardButton);

    masteringButton.setClickingTogglesState (false);   // MainComponent sets the state
    masteringButton.setToggleState (true, juce::dontSendNotification);
    setAccentColour (masteringButton, juce::TextButton::buttonOnColourId, palette::accent);
    setAccentColour (masteringButton, juce::TextButton::textColourOnId, palette::onAccent);
    masteringButton.setTooltip (TRANS ("Mastering mode is on: you are hearing the mastering chain. Click to turn it off (<mastering>)"));
    masteringButton.onClick = [this] { if (onToggleMastering) onToggleMastering(); };
    addChildComponent (masteringButton);

    followButton.setClickingTogglesState (true);
    followButton.setToggleState (AppSettings::get().getBoolValue (followPlayheadKey, true), juce::dontSendNotification);
    followButton.setTooltip (TRANS ("Scroll along with the playhead while playing"));
    followButton.setTitle (TRANS ("Follow the playhead"));
    setAccentColour (followButton, juce::TextButton::textColourOnId, palette::strongAccent);
    followButton.onClick = [this] { AppSettings::get().setValue (followPlayheadKey, followButton.getToggleState()); };

    rewindButton.setTooltip (TRANS ("Back a bar"));
    forwardButton.setTooltip (TRANS ("Forward a bar"));
    playButton.setTooltip (TRANS ("Play / pause (Space)"));
    captureButton.setTooltip (keynames::forPlatform (TRANS ("Capture: make a pattern of what you just played, recording or not (<capture>)")));
    stopButton.setTooltip (TRANS ("Stop and return to the start"));

    // The top bar's buttons too: next to the document name and each other,
    // a box round every one was more frame than content.
    for (auto* b : { &rewindButton, &playButton, &stopButton, &recordButton, &captureButton, &forwardButton, &followButton,
                     &undoButton, &redoButton, &saveButton, &keyboardButton, &propertiesButton,
                     &browserButton, &mixerButton, &videoButton })
        b->setFlat (true);

    for (auto* b : { &keyboardButton, &propertiesButton, &browserButton })
        b->setFilledWhenOn (true);

    // The transport is what the hand goes to most: symbols to match, rather
    // than the toolbar size the button height would give them.
    for (auto* b : { &rewindButton, &playButton, &stopButton, &recordButton, &captureButton, &forwardButton, &followButton })
        b->setIconSize (13.5f);

    playButton.setIconSize (17.0f);

    captureButton.setEnabled (false);

    // Play is lit while the song runs, the way the pattern lamp is.
    setAccentColour (playButton, juce::TextButton::textColourOnId, palette::strongAccent);

    // Red rather than the app's accent: the one control whose colour is a
    // convention older than any of this.
    recordButton.setColour (juce::TextButton::textColourOnId, juce::Colour (0xffe0503c));

    // --- bar
    barDisplay.onStep = [this] (int direction) { stepBar (direction); };
    barDisplay.onEdited = [this] (const juce::String& text)
    {
        if (const int bar = text.getIntValue(); bar >= 1)
            seekToBar (bar);
    };

    // --- loop
    loopCheck.setToggleState (songLoopChecked, juce::dontSendNotification);
    loopCheck.setTooltip (TRANS ("Loop the range below, or the whole song"));
    loopCheck.onClick = [this]
    {
        if (! isPatternMode())
            songLoopChecked = loopCheck.getToggleState();

        syncLoopRange (false);
    };

    loopStartDisplay.onStep = [this] (int d) { setLoopBars (getLoopStartBar() + d, getLoopLengthBars()); };
    loopLengthDisplay.onStep = [this] (int d) { setLoopBars (getLoopStartBar(), getLoopLengthBars() + d); };
    loopStartDisplay.onEdited = [this] (const juce::String& t) { setLoopBars (t.getIntValue(), getLoopLengthBars()); };
    loopLengthDisplay.onEdited = [this] (const juce::String& t) { setLoopBars (getLoopStartBar(), t.getIntValue()); };

    // --- undo / redo
    undoButton.onClick = [this] { if (onUndo) onUndo(); else undoManager.undo(); };
    redoButton.onClick = [this] { if (onRedo) onRedo(); else undoManager.redo(); };
    undoButton.setTooltip (keynames::forPlatform (TRANS ("Undo (cmd-Z)")));
    redoButton.setTooltip (keynames::forPlatform (TRANS ("Redo (shift-cmd-Z)")));

    // --- mixer, master
    mixerButton.onClick = [this] { if (onOpenMixer) onOpenMixer(); };
    videoButton.onClick = [this] { if (onOpenVideo) onOpenVideo(); };
    addChildComponent (videoButton);
    addChildComponent (audioLoad);


    meterClick.onClick = [this] { if (onOpenAnalyzer) onOpenAnalyzer(); };
    masterMeter.setInterceptsMouseClicks (true, false);   // a meter ignores the mouse unless asked
    masterMeter.addMouseListener (&meterClick, false);
    masterMeter.setMouseCursor (juce::MouseCursor::PointingHandCursor);

    // Save, on the bar next to the document's name: Cmd-S is there too, but
    // the state it acts on is what the name shows, so the button sits by it.
    saveButton.onClick = [this] { if (onSave) onSave(); };

    backButton.setTitle (TRANS ("Back to the Playlist"));
    backButton.setFlat (true);
    backButton.onClick = [this] { if (onBack) onBack(); };
    addChildComponent (backButton);

    exportButton.setTitle (TRANS ("Export"));
    exportButton.setTooltip (TRANS ("Export"));
    exportButton.setFlat (true);
    exportButton.onClick = [this] { if (onExport) onExport(); };
    addChildComponent (exportButton);

    masterKnob.setRange (0.0, 1.0);
    masterKnob.setDoubleClickReturnValue (true, dbToMasterKnob (model::MasterBus::defaultVolumeDb));
    masterKnob.setTooltip (TRANS ("Master level"));
    masterKnob.onDragStart = [this] { undoManager.beginNewTransaction(); };
    masterKnob.onValueChange = [this] { setMasterVolumeFromKnob(); };

    documentLabel.setJustificationType (juce::Justification::centredLeft);
    documentLabel.setFont (uiFont (fonts::normal, juce::Font::bold));
    documentLabel.setMinimumHorizontalScale (1.0f);   // ellipsis, not squashed text
    documentLabel.setColour (juce::Label::textColourId, juce::Colour (0xfff0f0f4));

    for (auto* c : std::initializer_list<juce::Component*> {
             &logoButton, &undoButton, &redoButton, &browserButton, &mixerButton, &masterKnob, &masterMeter,
             &documentLabel, &saveButton })
        addAndMakeVisible (c);

    for (auto* c : std::initializer_list<juce::Component*> {
             &rewindButton, &playButton, &stopButton, &recordButton, &captureButton, &forwardButton, &followButton,
             &barDisplay, &bpmDisplay, &loopCheck, &loopStartDisplay, &loopLengthDisplay })
        strip.addAndMakeVisible (c);

    if (isTouchUi)
        playMode.setSize (playMode.getIdealWidth(), toolStrip::buttonHeight);
    else
        strip.addAndMakeVisible (playMode);

    startTimerHz (30);
}

void TransportBar::setAudioLoadSource (AudioLoadSource source)
{
    audioLoadSource = std::move (source);

    if (const bool shown = audioLoadSource != nullptr; shown != audioLoad.isVisible())
    {
        audioLoad.setVisible (shown);
        resized();
    }
}

void TransportBar::setListeningToReference (bool listening)
{
    masterMeter.setTint (listening ? juce::Colour (0xff5fc4b8) : juce::Colour());
}

void TransportBar::showFileMenu()
{
    showMenuForThisPlatform (filemenu::build (filemenu::Where::logoMenu, getFileMenuContents ? getFileMenuContents() : filemenu::Contents()),
                             juce::PopupMenu::Options().withTargetComponent (logoButton),
                             [safe = juce::Component::SafePointer (this)] (int result)
    {
        if (safe != nullptr && safe->onFileMenuItem)
            safe->onFileMenuItem (result);
    });
}

void TransportBar::setVideoAvailable (bool available)
{
    if (std::exchange (videoAvailable, available) == available)
        return;

    showWhatFits();
    resized();
}

void TransportBar::setSong (model::Song newSong)
{
    song = std::move (newSong);
}

void TransportBar::setBrowserShown (bool shown)
{
    browserButton.setToggleState (shown, juce::dontSendNotification);
}

void TransportBar::setPropertiesShown (bool shown)
{
    propertiesButton.setToggleState (shown, juce::dontSendNotification);
}

void TransportBar::setKeyboardShown (bool shown)
{
    keyboardButton.setToggleState (shown, juce::dontSendNotification);
}

void TransportBar::setDocumentState (const juce::String& name, bool hasUnsavedChanges)
{
    // Same "edited" marker the window title carries.
    documentName = name;
    showDocumentName();
    documentLabel.setTooltip (hasUnsavedChanges ? TRANS ("<name> (unsaved changes)").replace ("<name>", documentName) : documentName);

    if (unsaved != hasUnsavedChanges)
    {
        unsaved = hasUnsavedChanges;
        repaint (documentPanel);
    }
}

double TransportBar::getSongLengthBeats() const
{
    // The model knows about audio placements too; measuring only pattern clips
    // here would cut an audio-only song short.
    return song.getLengthBeats();
}

//==============================================================================
int TransportBar::getCurrentBar() const
{
    return song.toBarsAndBeats (std::max (0.0, transport.getPositionBeat())).bar + 1;
}

void TransportBar::seekToBar (int bar)
{
    transport.setPositionBeat (song.beatOfBar (std::max (0, bar - 1)));
}

void TransportBar::stepBar (int direction)
{
    seekToBar (getCurrentBar() + direction);
}

int TransportBar::getLoopStartBar() const
{
    return song.toBarsAndBeats (wantedLoopRange().getStart()).bar + 1;
}

int TransportBar::getLoopLengthBars() const
{
    // The bar the end falls in, counted from the start bar; a hair before the
    // end so a range ending exactly on a bar line does not count the next one.
    const auto end = wantedLoopRange().getEnd();
    const int endBar = song.toBarsAndBeats (std::max (0.0, end - 1.0e-6)).bar + 1;
    return std::max (1, endBar - getLoopStartBar() + 1);
}

juce::Range<double> TransportBar::wantedLoopRange() const
{
    if (isPatternMode())
        return patternLoopRange();

    if (song.hasLoopRange())
        return { song.getLoopStart(), song.getLoopEnd() };

    return { 0.0, std::max (4.0, getSongLengthBeats()) };
}

void TransportBar::syncLoopRange (bool wrapPlayhead)
{
    // Pattern mode always loops; Song mode as the LOOP box says.
    const bool shouldLoop = ! straightOn && (songLoopChecked || isPatternMode());

    if (transport.isLooping() != shouldLoop)
        transport.setLooping (shouldLoop);

    const auto wanted = wantedLoopRange();
    const auto current = transport.getLoopRange();

    if (std::abs (current.getStart() - wanted.getStart()) < 1.0e-6
         && std::abs (current.getEnd() - wanted.getEnd()) < 1.0e-6)
        return;

    transport.setLoopRange (wanted);

    // A loop that just moved can leave the playhead past its end; wrap it
    // back the way the loop would have, rather than letting it run on.
    if (! wrapPlayhead || ! shouldLoop || ! transport.isPlaying())
        return;

    if (transport.getPositionBeat() >= wanted.getEnd())
        transport.setPositionBeat (wanted.getStart());
}

void TransportBar::followLoopRange()
{
    // A range drawn on the ruler, typed into the fields or brought in with a
    // song is a loop asked for; one taken away is a loop no longer wanted.
    // Only on the change, so the box can still be ticked by hand to loop the
    // whole song, or unticked to play through a range.
    const bool hasRange = song.hasLoopRange();

    if (hasRange != hadLoopRange)
        songLoopChecked = hasRange;

    hadLoopRange = hasRange;
}

void TransportBar::setLoopBars (int startBar, int lengthBars)
{
    if (isPatternMode())
        return;   // the fields show the patterns' loop, which is not the song's to set

    startBar = std::max (1, startBar);
    lengthBars = std::max (1, lengthBars);

    undoManager.beginNewTransaction();
    song.setLoopRange (song.beatOfBar (startBar - 1), song.beatOfBar (startBar - 1 + lengthBars), &undoManager);

    // Now rather than on the next tick, so a running loop picks it up
    // rather than finishing the old one first.
    syncLoopRange (true);
}

void TransportBar::setMasterVolumeFromKnob()
{
    // The model is the source of truth: the undo manager sees it, the mixer's
    // master strip reads it back, and carve-core plays it from the song.
    song.getMasterBus().setVolumeDb (masterKnobToDb (masterKnob.getValue()),
                                     &undoManager);
}

//==============================================================================
void TransportBar::togglePlay()
{
    if (transport.isPlaying())
    {
        transport.stop();
        return;
    }

    if (onAboutToPlay && ! onAboutToPlay())
        return;

    // Pattern mode loops the patterns alone, from beat zero, and always
    // loops -- a one-shot of a bar is not what the mode is for.
    if (isPatternMode())
        transport.setPositionBeat (0.0);

    // The song may be one the timer has not seen yet: whether it loops too.
    followLoopRange();
    syncLoopRange (false);
    transport.play();
}

void TransportBar::toggleRecord()
{
    if (! recordButton.isEnabled())
        return;

    if (records == Records::audio)
    {
        if (onRecordAudio != nullptr)
            onRecordAudio();
        return;
    }

    const bool wanted = ! recording;

    // Recording needs the transport moving, so pressing record starts it --
    // the way it does on anything with a record button on it.
    if (wanted && ! transport.isPlaying())
        togglePlay();

    if (onRecordToggled != nullptr)
        onRecordToggled (wanted);
}

void TransportBar::setRecording (bool isRecording)
{
    recording = isRecording;
    recordButton.setToggleState (recording, juce::dontSendNotification);
    showWhatFits();
}

void TransportBar::setRecords (Records what)
{
    if (std::exchange (records, what) == what && ! recordButton.getTooltip().isEmpty())
        return;

    recordButton.setEnabled (what != Records::nothing);

    // A disabled button's tooltip still shows: the one place to say why it
    // is grey and what would light it.
    recordButton.setTooltip (keynames::forPlatform (what == Records::midi    ? TRANS ("Record MIDI into the playing pattern (<record>)")
                                                    : what == Records::audio ? TRANS ("Record the microphone, or what is plugged in, onto this track (<record>)")
                                                                             : TRANS ("Connect a MIDI keyboard, or play the computer keyboard (<typingKeyboard>), to record")));
    showWhatFits();
}

void TransportBar::setStraightOn (bool on)
{
    if (std::exchange (straightOn, on) == on)
        return;
    if (on && isPatternMode())
        setPatternMode (false);
    syncLoopRange (false);
}

void TransportBar::setMasteringMode (bool on)
{
    if (std::exchange (mastering, on) == on)
        return;

    showWhatFits();
    resized();
}

void TransportBar::setCaptureAvailable (bool available)
{
    captureButton.setEnabled (available);
}

juce::Range<double> TransportBar::patternLoopRange() const
{
    // Never shorter than a beat: a song with nothing to audition still needs
    // a range for the transport to loop over.
    const auto length = getAuditionLengthBeats ? getAuditionLengthBeats() : 0.0;
    return { 0.0, std::max (1.0, length) };
}

void TransportBar::refreshPatternLoop()
{
    // Reached on every model change while the mode is on -- each note drawn
    // -- and cheap: an unchanged range is left alone.
    syncLoopRange (true);
}

void TransportBar::update()
{
    carve::perf::Scope perfProbe ("transport.timer");
    const bool playing = transport.isPlaying();

    playButton.setIcon (playing ? Icon::pause : Icon::play);
    playButton.setToggleState (playing, juce::dontSendNotification);

    bpmDisplay.setText (juce::String (song.getTempo(), 1));
    barDisplay.setText (padded (getCurrentBar(), 3));
    // The transport first, so what the fields say is what it is looping.
    followLoopRange();
    syncLoopRange (true);
    loopStartDisplay.setText (padded (getLoopStartBar(), 3));
    loopLengthDisplay.setText (padded (getLoopLengthBars(), 3));

    // Pattern mode's loop is the patterns' length, always on: shown, not set.
    const bool songLoop = ! isPatternMode();
    loopStartDisplay.setEnabled (songLoop);
    loopLengthDisplay.setEnabled (songLoop);
    loopCheck.setEnabled (songLoop);
    loopCheck.setToggleState (songLoop ? songLoopChecked : true, juce::dontSendNotification);

    undoButton.setEnabled (undoManager.canUndo());
    redoButton.setEnabled (undoManager.canRedo());

    // Nothing tells us when the master volume moves -- there is no model
    // listener here -- so it is read back every tick, unless the knob is
    // the thing moving it.
    if (! masterKnob.isMouseButtonDown())
        masterKnob.setValue (dbToMasterKnob (song.getMasterBus().getVolumeDb()),
                             juce::dontSendNotification);

    // The level at the end of the graph, from carve-core's playback.
    masterMeter.update (peakSource, "master");

    if (audioLoadSource != nullptr)
        audioLoad.update (audioLoadSource());
}

//==============================================================================
namespace
{
    // The strip's groups -- the bar counter, the tempo, the loop -- are set
    // apart by a faint rule before each rather than a box round each: the
    // numbers have fields of their own, and a box round a box was noise.
    void paintPanels (juce::Graphics& g, const std::vector<juce::Rectangle<int>>& panels,
                      const std::vector<std::pair<juce::Rectangle<int>, juce::String>>& captions)
    {
        g.setColour (divider);

        for (const auto& panel : panels)
            if (panel.getX() > 12)   // a rule only between things, not at a folded row's start
                g.fillRect (panel.getX() - 3, panel.getY() + 3, 1, panel.getHeight() - 6);

        g.setFont (uiFont (fonts::small, juce::Font::bold));

        for (const auto& [area, text] : captions)
        {
            g.setColour (captionColour);
            g.drawText (text, area, juce::Justification::centredLeft);
        }
    }

    // The strip's measurements: the playlist toolbar's height, with the same
    // padding as its buttons.
    constexpr int stripHeight = toolStrip::height;
    constexpr int stripButtonHeight = toolStrip::buttonHeight;
    constexpr int transportButtonWidth = forTouch (38, touchTarget::minimum);   // room for a finger: a stop pressed for a record is a lost take
    constexpr int numTransportButtons = 7;
    constexpr int stripGap = 10;
    constexpr int captionWidth = 34;    // "BPM", "BAR"
    constexpr int loopCheckWidth = 64;   // at the least: see loopCheckWidthFor

    // LOOP's box and word: LookAndFeel_V4::drawToggleButton's tick (1.1 of
    // its font, at most 15 high) and the 10 after it, then the word, measured.
    int loopCheckWidthFor (const juce::ToggleButton& check, int height)
    {
        const auto fontSize = juce::jmin (15.0f, (float) height * 0.75f);
        const auto textWidth = juce::GlyphArrangement::getStringWidth (juce::Font (juce::FontOptions (fontSize)),
                                                                       check.getButtonText());
        return juce::jmax (loopCheckWidth, (int) std::ceil (fontSize * 1.1f + 10.0f + textWidth) + 6);
    }

    // "for", between the loop's start and length: measured, since the
    // touch build's fonts are larger than the desktop's.
    int forWidth()
    {
        return juce::GlyphArrangement::getStringWidthInt (uiFont (fonts::small, juce::Font::bold), TRANS ("for")) + 10;
    }
}

void TransportBar::paint (juce::Graphics& g)
{
    g.fillAll (barBackground);

    // The document: its name in a panel of its own, with a lamp lit while
    // there are unsaved changes, and Save beside it.
    if (! documentPanel.isEmpty())
    {
        // No box round it: the name, its lamp and Save read as one by
        // sitting together, and the bar has edges enough.
        const auto lamp = juce::Rectangle<float> (8.0f, 8.0f)
                              .withCentre ({ (float) documentPanel.getX() + 12.0f, (float) documentPanel.getCentreY() });
        g.setColour (unsaved ? palette::strongAccent() : juce::Colour (0xff3a3a40));
        g.fillEllipse (lamp);
    }

    g.setColour (juce::Colour (0xff17171a));
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
}

void TransportBar::Strip::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff1b1b1f));   // the playlist toolbar's
    paintPanels (g, panels, captions);
}

void TransportBar::setPhoneLayout (bool shouldBePhone)
{
    if (std::exchange (phone, shouldBePhone) == shouldBePhone)
        return;

    playButton.setIconSize (phone ? 26.0f : 17.0f);

    for (auto* b : { &undoButton, &redoButton, &propertiesButton, &exportButton })
        b->setIconSize (phone ? 22.0f : 0.0f);

    showDocumentName();
    logoButton.setShowsWord (LogoButton::showsWordByDefault && ! phone);   // the song's name needs the room
    showWhatFits();
    resized();
    layOutStrip();
}

void TransportBar::setPhoneRollTitle (const juce::String& title)
{
    if (std::exchange (phoneRollTitle, title) == title)
        return;

    showDocumentName();
    showWhatFits();
    resized();
}

void TransportBar::showDocumentName()
{
    documentLabel.setText (phone && phoneRollTitle.isNotEmpty() ? phoneRollTitle : documentName, juce::dontSendNotification);
}

void TransportBar::showWhatFits()
{
    videoButton.setVisible (videoAvailable && ! phone);
    masteringButton.setVisible (mastering && ! phone);
    const bool roll = phone && phoneRollTitle.isNotEmpty();
    logoButton.setVisible (! roll);
    backButton.setVisible (roll);
    exportButton.setVisible (phone && ! roll);   // the song's, so on its own view

    for (auto* c : std::initializer_list<juce::Component*> {
             &browserButton, &mixerButton, &keyboardButton, &masterKnob, &masterMeter, &saveButton,
             &stopButton, &captureButton, &forwardButton, &followButton,
             &bpmDisplay, &loopStartDisplay, &loopLengthDisplay })
        c->setVisible (! phone);
    recordButton.setVisible (! phone || recording || records == Records::audio);
}

void TransportBar::layOutDocumentLabel (juce::Rectangle<int> area, bool withLoad)
{
    if (withLoad)
        audioLoad.setBounds (area.removeFromBottom (AudioLoadView::preferredHeight).withTrimmedLeft (documentLabel.getBorderSize().getLeft()));

    documentLabel.setBounds (area);
}

void TransportBar::layOutForPhone()
{
    // One width for all of them, each symbol the same size in the middle, so
    // they stand evenly apart; and what is drawn, not the button's box, lines
    // up with the margin of everything below (PhoneLayout::margin).
    constexpr int size = 38;
    constexpr int logoPadding = 5;   // around LogoButton's mark
    auto area = getLocalBounds().reduced (0, 4);
    const auto logoWidth = logoButton.getIdealWidth (forTouch (52, 60));

    if (backButton.isVisible())
        backButton.setBounds (area.removeFromLeft (backButton.getWidthForText (area.getHeight(), 4)));   // its arrow has room of its own
    else
        logoButton.setBounds (area.withTrimmedLeft (PhoneLayout::margin - logoPadding).withWidth (logoWidth));

    if (logoButton.isVisible())
        area.setLeft (logoButton.getRight());

    for (auto* b : { &exportButton, &propertiesButton, &redoButton, &undoButton })
        if (b->isVisible())
            b->setBounds (area.removeFromRight (size));

    propertiesButton.setButtonText ({});
    documentPanel = area;
    layOutDocumentLabel (documentPanel.withTrimmedLeft (20), audioLoad.isVisible());   // after the unsaved lamp
    repaint();
}

void TransportBar::layOutStripForPhone()
{
    strip.panels.clear();
    strip.captions.clear();

    // Play in the middle, where either thumb reaches it, and the same room
    // either side of it.
    auto area = strip.getLocalBounds().reduced (PhoneLayout::margin, 0);
    constexpr int playWidth = 64;
    const auto middle = area.withSizeKeepingCentre (playWidth, touchTarget::minimum);
    playButton.setBounds (middle);
    rewindButton.setBounds (middle.withWidth (touchTarget::minimum).withRightX (middle.getX()));

    recordButton.setBounds (middle.withWidth (touchTarget::minimum).withX (middle.getRight()));

    auto left = area.withRight (rewindButton.getX());
    strip.captions.emplace_back (left.removeFromLeft (captionWidth), TRANS ("BAR"));
    barDisplay.setBounds (left.withWidth (barDisplay.getWidth()).withSizeKeepingCentre (barDisplay.getWidth(), barDisplay.getHeight()));

    const auto checkWidth = loopCheckWidthFor (loopCheck, stripHeight);
    loopCheck.setBounds (area.removeFromRight (checkWidth).withSizeKeepingCentre (checkWidth, touchTarget::minimum));
    strip.repaint();
}

void TransportBar::resized()
{
    if (phone)
    {
        layOutForPhone();
        return;
    }

    constexpr int saveWidth = forTouch (70, 80);

    // A finger's targets on a touch screen; a pointer's on the desktop.
    constexpr int buttonHeight = forTouch (28, touchTarget::button);
    constexpr int undoSize = forTouch (28, touchTarget::button);
    constexpr int knobSize = forTouch (34, touchTarget::button);
    // Too narrow for the words -- an iPad held upright -- the switches on
    // the right keep only their icons, so the document and undo keep room.
    const bool compact = isTouchUi && getWidth() < 1000;
    const int mixerWidth = compact ? undoSize : forTouch (76, 88);
    const int browserWidth = compact ? undoSize : forTouch (90, 104);

    for (auto [button, text] : { std::pair { &mixerButton, NEEDS_TRANS ("Mixer") }, std::pair { &videoButton, NEEDS_TRANS ("Video") },
                                 std::pair { &browserButton, NEEDS_TRANS ("Browser") }, std::pair { &propertiesButton, NEEDS_TRANS ("Details") } })
        button->setButtonText (compact ? juce::String() : TRANS (text));

    // At least the usual width, and as wide as the symbol and word need with
    // 10 either side: a translation may not fit the width the English does.
    const auto widthOf = [&] (IconButton& b, int usual) { return compact ? usual : juce::jmax (usual, b.getWidthForText (buttonHeight, 10)); };

    auto area = getLocalBounds().reduced (6, forTouch (5, 4));
    const int h = area.getHeight();

    const auto logoWidth = logoButton.getIdealWidth (forTouch (52, 60));
    logoButton.setBounds (area.removeFromLeft (logoWidth).withSizeKeepingCentre (logoWidth, h));
    area.removeFromLeft (10);

    // The right-hand group first, so whatever is left is the document's.
    masterMeter.setVisible (area.getWidth() > 600);

    if (masterMeter.isVisible())
    {
        constexpr int usual = 96, meterHeight = 14;
        const int meterWidth = audioLoad.isVisible() && ! compact ? juce::jmax (usual, audioLoad.getIdealWidth()) : usual;
        auto column = area.removeFromRight (meterWidth);

        if (audioLoad.isVisible())
        {
            column = column.withSizeKeepingCentre (meterWidth, meterHeight + 2 + AudioLoadView::preferredHeight);
            audioLoad.setBounds (column.removeFromBottom (AudioLoadView::preferredHeight));
            masterMeter.setBounds (column.removeFromTop (meterHeight));
        }
        else
        {
            masterMeter.setBounds (column.withSizeKeepingCentre (meterWidth, meterHeight));
        }
        area.removeFromRight (6);
    }

    masterKnob.setBounds (area.removeFromRight (knobSize).withSizeKeepingCentre (knobSize, knobSize));
    area.removeFromRight (12);

    // By the master it is about, and only while it is on.
    if (masteringButton.isVisible())
    {
        const auto w = masteringButton.getBestWidthForHeight (buttonHeight - 6) + 8;
        masteringButton.setBounds (area.removeFromRight (w).withSizeKeepingCentre (w, buttonHeight - 6));
        area.removeFromRight (8);
    }

    if (videoButton.isVisible())
    {
        const auto w = widthOf (videoButton, mixerWidth);
        videoButton.setBounds (area.removeFromRight (w).withSizeKeepingCentre (w, buttonHeight));
        area.removeFromRight (6);
    }

    {
        const auto w = widthOf (mixerButton, mixerWidth);
        mixerButton.setBounds (area.removeFromRight (w).withSizeKeepingCentre (w, buttonHeight));
    }
    area.removeFromRight (6);

    // The details pane's switch: what brings it back once put away. The pane
    // comes in from the right and the browser from the left, so their
    // switches sit the same way round.
    {
        const auto w = widthOf (propertiesButton, mixerWidth);
        propertiesButton.setBounds (area.removeFromRight (w).withSizeKeepingCentre (w, buttonHeight));
        area.removeFromRight (6);
    }

    {
        const auto w = widthOf (browserButton, browserWidth);
        browserButton.setBounds (area.removeFromRight (w).withSizeKeepingCentre (w, buttonHeight));
    }
    area.removeFromRight (forTouch (16, 10));

    if (keyboardButton.isVisible())
    {
        keyboardButton.setBounds (area.removeFromRight (undoSize).withSizeKeepingCentre (undoSize, buttonHeight));
        area.removeFromRight (forTouch (16, 10));
    }

    // Undo and redo stay by the document they undo.
    auto left = area;
    const int docWidth = juce::jlimit (160, 460, left.getWidth() - 2 * undoSize - 12);
    documentPanel = left.removeFromLeft (docWidth).withSizeKeepingCentre (docWidth, forTouch (32, touchTarget::button));
    left.removeFromLeft (8);
    undoButton.setBounds (left.removeFromLeft (undoSize).withSizeKeepingCentre (undoSize, undoSize));
    left.removeFromLeft (forTouch (2, 4));
    redoButton.setBounds (left.removeFromLeft (undoSize).withSizeKeepingCentre (undoSize, undoSize));

    auto doc = documentPanel.reduced (4, 2);
    doc.removeFromLeft (16);   // the unsaved lamp
    saveButton.setBounds (doc.removeFromRight (saveWidth).withSizeKeepingCentre (saveWidth, forTouch (26, 32)));
    doc.removeFromRight (6);
    layOutDocumentLabel (doc, audioLoad.isVisible() && ! masterMeter.isVisible());

    repaint();
}

int TransportBar::getTransportStripHeight (int width) const
{
    return width >= getTransportStripWidth() ? stripHeight : 2 * stripHeight;
}

int TransportBar::getTransportStripWidth() const
{
    return 6 + (isTouchUi ? 0 : playMode.getIdealWidth() + stripGap)
           + numTransportButtons * transportButtonWidth + stripGap
           + (6 + captionWidth + barDisplay.getWidth() + 6) + 6
           + (6 + captionWidth + bpmDisplay.getWidth() + 6) + 6
           + (6 + loopCheckWidthFor (loopCheck, stripHeight) + loopStartDisplay.getWidth() + forWidth() + loopLengthDisplay.getWidth() + 6)
           + 6;
}

void TransportBar::layOutStrip()
{
    if (phone)
    {
        layOutStripForPhone();
        return;
    }

    auto& panels = strip.panels;
    auto& captions = strip.captions;
    panels.clear();
    captions.clear();

    const bool folded = strip.getWidth() < getTransportStripWidth();
    auto area = strip.getLocalBounds().withHeight (stripHeight).withTrimmedLeft (6);
    const auto row = [&area] (int width) { return area.removeFromLeft (width); };
    const auto centred = [] (juce::Rectangle<int> r, int w, int h) { return r.withSizeKeepingCentre (w, h); };

    if (! isTouchUi)   // there it is in the playlist's toolbar
    {
        const auto playModeWidth = playMode.getIdealWidth();
        playMode.setBounds (centred (row (playModeWidth), playModeWidth, stripButtonHeight));
        area.removeFromLeft (stripGap);
    }

    for (auto* b : { &rewindButton, &playButton, &stopButton, &recordButton, &captureButton, &forwardButton, &followButton })
        b->setBounds (centred (row (transportButtonWidth), transportButtonWidth, stripButtonHeight + 2));

    if (folded)
        area = strip.getLocalBounds().withTrimmedTop (stripHeight).withHeight (stripHeight).withTrimmedLeft (6);
    else
        area.removeFromLeft (stripGap);

    auto panel = [&] (int width)
    {
        auto r = row (width);
        panels.push_back (centred (r, width, stripButtonHeight + 2));
        area.removeFromLeft (6);
        return r.reduced (6, 0);
    };

    {
        auto p = panel (6 + captionWidth + barDisplay.getWidth() + 6);
        captions.emplace_back (p.removeFromLeft (captionWidth), TRANS ("BAR"));
        barDisplay.setBounds (centred (p, barDisplay.getWidth(), barDisplay.getHeight()));
    }

    {
        auto p = panel (6 + captionWidth + bpmDisplay.getWidth() + 6);
        captions.emplace_back (p.removeFromLeft (captionWidth), "BPM");
        bpmDisplay.setBounds (centred (p, bpmDisplay.getWidth(), bpmDisplay.getHeight()));
    }

    // LOOP 001 for 002: from bar 1, two bars long.
    {
        const auto checkWidth = loopCheckWidthFor (loopCheck, stripHeight);
        auto p = panel (6 + checkWidth + loopStartDisplay.getWidth() + forWidth() + loopLengthDisplay.getWidth() + 6);
        loopCheck.setBounds (p.removeFromLeft (checkWidth));
        loopStartDisplay.setBounds (centred (p.removeFromLeft (loopStartDisplay.getWidth()), loopStartDisplay.getWidth(), loopStartDisplay.getHeight()));
        captions.emplace_back (p.removeFromLeft (forWidth()).withTrimmedLeft (4), TRANS ("for"));
        loopLengthDisplay.setBounds (centred (p.removeFromLeft (loopLengthDisplay.getWidth()), loopLengthDisplay.getWidth(), loopLengthDisplay.getHeight()));
    }

    strip.repaint();
}

} // namespace carve::app
