#pragma once

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ColourPicker.h"
#include "FontList.h"
#include "Fonts.h"
#include "KnobPanel.h"
#include "PortraitChooser.h"
#include "VisualPlaceHandle.h"
#include "model/VisualSampler.h"
#include "visual/TextFonts.h"
#include "visual/VisualRenderer.h"

namespace carve::app
{

// How the selected clips of a visual row look, in the clip properties panel:
// the first one playing its effect, then its settings -- for a picture how it
// is run, for a clip drawn from the song (a piano roll, a spectrum, text) what
// it shows and where. It edits
// nothing itself -- every change goes out through onEdit as a function to
// run on a clip's look, which the owner runs on every selected clip against
// the live song, starting a new undo transaction when asked to: once per
// pick from a list, once per knob drag.
class VisualClipPanel final : public juce::Component,
                             private juce::Timer
{
public:
    using Edit = std::function<void (model::VisualLook&, juce::UndoManager*)>;
    std::function<void (Edit, bool newTransaction)> onEdit;

    explicit VisualClipPanel (visual::MediaCache& cacheToUse) : cache (cacheToUse)
    {
        setUpCombo (effect, TRANS ("Effect"), model::VisualLook::getEffectNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setEffect ((model::VisualLook::Effect) index, um);
        });
        setUpCombo (interval, TRANS ("Interval"), model::VisualLook::getIntervalNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setInterval ((model::VisualLook::Interval) index, um);
        });
        setUpCombo (loop, TRANS ("Loop"), model::VisualLook::getPlayModeNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setPlayMode ((model::VisualLook::PlayMode) index, um);
        });
        setUpCombo (speed, TRANS ("Speed"), model::VisualLook::getRateNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setRate ((model::VisualLook::Rate) index, um);
        });

        setUpCombo (part, TRANS ("Part"), {}, [this] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setSourceId (partIds[index], um);
        });
        setUpCombo (beats, TRANS ("Beats"), {}, [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setBeats (beatChoices[index], um);
        });
        setUpCombo (style, TRANS ("Style"), model::VisualLook::getStyleNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setStyle ((model::VisualLook::Style) index, um);
        });
        setUpCombo (align, TRANS ("Align"), model::VisualLook::getAlignNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setAlign ((model::VisualLook::Align) index, um);
        });
        setUpCombo (colour, TRANS ("Colour"), model::VisualLook::getTintNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setTint ((model::VisualLook::Tint) index, um);
        });

        setUpCombo (lyrics, TRANS ("Lyrics"), { "Show", "Hide" }, [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setShowsLyrics (index == 0, um);
        });
        setUpCombo (fit, TRANS ("Fit"), model::VisualLook::getFitNames(), [] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setFit ((model::VisualLook::Fit) index, um);
        });

        swatch.setTitle (TRANS ("Colour"));
        swatch.onClick = [this] { showColourPicker(); };
        addChildComponent (swatch);

        setUpCombo (weight, TRANS ("Weight"), {}, [this] (model::VisualLook& target, int index, juce::UndoManager* um)
        {
            target.setWeight (weights[(size_t) index].weight, um);
        });
        setUpKnob (outline, TRANS ("Outline"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setOutline (value, um); });
        outline.dial.setDoubleClickReturnValue (true, model::VisualLook::defaultOutline * 100.0);
        setUpKnob (shadow, TRANS ("Shadow"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setShadow (value, um); });
        shadow.dial.setDoubleClickReturnValue (true, model::VisualLook::defaultShadow * 100.0);

        styleLabel (fontLabel, TRANS ("Font"), juce::Justification::centredLeft);
        fontButton.onClick = [this] { showFontList(); };
        fontNote.setFont (uiFont (fonts::small));
        fontNote.setColour (juce::Label::textColourId, missingColour);
        fontNote.setJustificationType (juce::Justification::topLeft);
        fontNote.setMinimumHorizontalScale (1.0f);
        addChildComponent (fontButton);
        addChildComponent (fontNote);

        portraitButton.onClick = [this] { portraitPressed(); };
        facesButton.onClick = [this] { facesPressed(); };
        portraitNote.setFont (uiFont (fonts::small));
        portraitNote.setColour (juce::Label::textColourId, missingColour);
        portraitNote.setMinimumHorizontalScale (0.7f);
        addChildComponent (portraitButton);
        addChildComponent (facesButton);
        addChildComponent (portraitNote);

        for (int i = 0; i < (int) std::size (beatChoices); ++i)
            beats.box.addItem (beatChoices[i] == 0 ? TRANS ("Auto") : juce::String (beatChoices[i]), i + 1);

        words.setMultiLine (true);
        words.setReturnKeyStartsNewLine (true);
        words.setFont (uiFont (fonts::normal));
        words.setTitle (TRANS ("Text"));
        words.onFocusLost = [this] { typing = false; };
        words.onTextChange = [this]
        {
            // One undo step for what is typed in one go.
            if (onEdit && look)
                onEdit ([typed = words.getText()] (model::VisualLook& target, juce::UndoManager* um) { target.setText (typed, um); },
                        ! std::exchange (typing, true));
        };
        addAndMakeVisible (words);

        setUpKnob (position, TRANS ("Position"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setPosition (value, um); });
        setUpKnob (size, TRANS ("Size"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setSize (value, um); });
        size.dial.setRange (100.0 * model::VisualLook::minSize, 100.0, 1.0);
        setUpKnob (across, "X", [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setAcross (value, um); });
        across.dial.setDoubleClickReturnValue (true, 50.0);
        setUpKnob (down, "Y", [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setDown (value, um); });
        down.dial.setDoubleClickReturnValue (true, 50.0);
        setUpKnob (figure, TRANS ("Size"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setPortraitSize (value, um); });
        figure.dial.setRange (100.0 * model::VisualLook::smallestPortrait, 100.0 * model::VisualLook::largestPortrait, 1.0);
        figure.dial.setDoubleClickReturnValue (true, 100.0 * model::VisualLook::defaultPortraitSize);

        for (auto* k : { &across, &down, &figure })
            k->dial.onDragEnd = [this] { keepPortraitPlace(); };

        placeHandle.onMove = [this] (juce::Point<float> place, bool first)
        {
            if (! look || onEdit == nullptr)
                return;

            if (first)
                moving = look->state;

            // Another clip was selected under the drag.
            if (moving != look->state)
                return;

            onEdit ([place, isText = content == model::VisualContent::text] (model::VisualLook& target, juce::UndoManager* um)
            {
                target.setAcross (place.x, um);

                if (isText)
                    target.setPosition (place.y, um);
                else
                    target.setDown (place.y, um);
            }, first);
            showPlace();
        };
        placeHandle.onDragDone = [this] { keepPortraitPlace(); };
        addChildComponent (placeHandle);

        setUpKnob (amount, TRANS ("Amount"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setAmount (value, um); });
        setUpKnob (opacity, TRANS ("Opacity"), [] (model::VisualLook& target, float value, juce::UndoManager* um) { target.setOpacity (value, um); });
        amount.dial.setDoubleClickReturnValue (true, model::VisualLook::defaultAmount * 100.0);
        opacity.dial.setDoubleClickReturnValue (true, 100.0);

        setLook (std::nullopt);
        startTimerHz (visual::videoFps);
    }

    // The clip on show, or nothing (the controls grey out). `newContent` is
    // what its row shows; the song and the clip's place in it are what a clip
    // drawn from the song is previewed with.
    void setLook (const std::optional<model::VisualLook>& newLook,
                  model::VisualContent newContent = model::VisualContent::pictures,
                  const std::optional<model::Song>& song = std::nullopt, juce::Range<double> clipBeats = {})
    {
        // Another clip's text is another undo step, whether or not the
        // editor lost the keyboard in between.
        if (! look || ! newLook || look->state != newLook->state)
            typing = false;

        look = newLook;
        content = newContent;
        liveSong = song;
        buildOverlayPreview (song, clipBeats);
        showControls();

        const bool has = look.has_value();

        for (auto* c : { &effect, &interval, &loop, &speed, &fit })
            c->box.setEnabled (has);

        for (auto* k : { &amount, &opacity, &position, &size, &across, &down, &figure, &outline, &shadow })
            k->dial.setEnabled (has);

        if (! has)
            return;

        effect.box.setSelectedItemIndex ((int) look->getEffect(), juce::dontSendNotification);
        interval.box.setSelectedItemIndex ((int) look->getInterval(), juce::dontSendNotification);
        interval.box.setEnabled (look->getEffect() != model::VisualLook::Effect::none);
        loop.box.setSelectedItemIndex ((int) look->getPlayMode(), juce::dontSendNotification);
        speed.box.setSelectedItemIndex ((int) look->getRate(), juce::dontSendNotification);
        amount.setValue (look->getAmount() * 100.0);
        opacity.setValue (look->getOpacity() * 100.0);

        if (content == model::VisualContent::portrait)
        {
            across.setValue (look->getAcross() * 100.0);
            down.setValue (look->getDown() * 100.0);
            figure.setValue (look->getPortraitSize() * 100.0);
            refreshPortrait();
            return;
        }

        if (isOverlay())
        {
            const auto shape = overlayScene.getShape();
            const auto place = look->getPlace (content, shape), usual = model::VisualLook::defaultPlaceOf (content, shape);
            across.setValue (look->getAcross() * 100.0);
            position.setValue (place.position * 100.0);
            position.dial.setDoubleClickReturnValue (true, usual.position * 100.0);
            size.setValue (place.size * 100.0);
            size.dial.setDoubleClickReturnValue (true, usual.size * 100.0);
            style.box.setSelectedItemIndex ((int) look->getStyle(), juce::dontSendNotification);
            align.box.setSelectedItemIndex ((int) look->getAlign(), juce::dontSendNotification);
            lyrics.box.setSelectedItemIndex (look->showsLyrics() ? 0 : 1, juce::dontSendNotification);
            swatch.show (juce::Colour (look->getColour()));
            outline.setValue (look->getOutline() * 100.0);
            shadow.setValue (look->getShadow() * 100.0);

            // One part's alone are written.
            lyrics.box.setEnabled (part.box.getSelectedItemIndex() > 0);
            colour.box.setSelectedItemIndex ((int) look->getTint(), juce::dontSendNotification);

            const auto* choice = std::find (std::begin (beatChoices), std::end (beatChoices), look->getBeats());
            beats.box.setSelectedItemIndex ((int) std::distance (std::begin (beatChoices), choice), juce::dontSendNotification);

            if (words.getText() != look->getText())
                words.setText (look->getText(), false);

            return;
        }

        fit.box.setSelectedItemIndex ((int) look->getFit(), juce::dontSendNotification);

        // Loop and Speed only mean something to an animation.
        const auto media = cache.get (look->getFile());
        const bool animated = media != nullptr && media->isAnimated();
        loop.box.setEnabled (animated);
        speed.box.setEnabled (animated);

        // A GIF's own timing is only there in a GIF.
        speed.box.setItemEnabled ((int) model::VisualLook::Rate::source + 1, look->getFile().hasFileExtension ("gif"));
    }

    void paint (juce::Graphics& g) override
    {
        // The picture, put up over and over: a bar at 120, so every interval
        // comes round as it does on a song's beat.
        if (look && isOverlay())
        {
            // From the clip's start, four seconds over and over.
            const auto elapsed = std::fmod (juce::Time::getMillisecondCounterHiRes() / 1000.0, juce::jlimit (0.1, 4.0, overlaySeconds.getLength()));
            const auto spectrum = standInSpectrum (elapsed);
            visual::renderFrame (g, previewBounds.toFloat(), overlayScene, overlaySeconds.getStart() + elapsed, cache, &spectrum);
        }
        else if (look)
        {
            visual::VisualScene scene;
            scene.songCopy = previewSong.state;
            scene.layers.push_back ({ {}, { { *look, 0.0, 1.0e9 } }, true, model::VisualContent::pictures });

            const auto seconds = std::fmod (juce::Time::getMillisecondCounterHiRes() / 1000.0, 2.0);
            visual::renderFrame (g, previewBounds.toFloat(), scene, seconds, cache);
        }
        else
        {
            g.setColour (juce::Colours::black);
            g.fillRect (previewBounds);
            g.setColour (juce::Colour (0xff5e5e68));
            g.setFont (uiFont (fonts::small));
            g.drawText (TRANS ("No picture"), previewBounds, juce::Justification::centred);
        }

        g.setColour (juce::Colour (0xff3a3a42));
        g.drawRect (previewBounds);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        previewBounds = area.removeFromTop (previewHeight (area.getWidth()));
        placeHandle.setBounds (previewBounds);
        showPlace();
        area.removeFromTop (10);

        auto comboRow = [&] (Combo& c)
        {
            auto row = area.removeFromTop (26);
            c.label.setBounds (row.removeFromLeft (56));
            c.box.setBounds (row);
            area.removeFromTop (6);
        };

        auto placeKnob = [] (Knob& k, juce::Rectangle<int> column)
        {
            k.label.setBounds (column.removeFromTop (16));
            k.value.setBounds (column.removeFromBottom (18));
            k.dial.setBounds (column.withSizeKeepingCentre (48, 48));
        };
        auto knobRow = [&] (const std::vector<Knob*>& row)
        {
            auto knobs = area.removeFromTop (84);

            for (size_t i = 0; i < row.size(); ++i)
                placeKnob (*row[i], knobs.removeFromLeft (knobs.getWidth() / (int) (row.size() - i)));

            area.removeFromTop (6);
        };

        if (content == model::VisualContent::text)
        {
            words.setBounds (area.removeFromTop (wordsHeight));
            area.removeFromTop (6);

            auto row = area.removeFromTop (fontRowHeight);
            fontLabel.setBounds (row.removeFromLeft (56));
            fontButton.setBounds (row);
            area.removeFromTop (6);

            if (isFontMissing())
            {
                fontNote.setBounds (area.removeFromTop (fontNoteHeight));
                area.removeFromTop (6);
            }
        }

        for (auto* combo : combosAbove())
            comboRow (*combo);

        if (content == model::VisualContent::colour)
        {
            swatch.setBounds (area.removeFromTop (swatchHeight));
            area.removeFromTop (6);
        }

        if (content == model::VisualContent::portrait)
        {
            portraitNote.setBounds (area.removeFromTop (portraitNoteHeight));
            auto row = area.removeFromTop (swatchHeight);
            facesButton.setBounds (row.removeFromRight (row.getWidth() * 2 / 5));
            row.removeFromRight (6);
            portraitButton.setBounds (row);
            area.removeFromTop (6);
        }

        if (hasPlace())
            knobRow (placeKnobs());

        if (content == model::VisualContent::text)
            knobRow ({ &outline, &shadow });

        comboRow (effect);
        comboRow (interval);
        knobRow ({ &amount, &opacity });

        for (auto* combo : combosBelow())
            comboRow (*combo);
    }

    // Tall enough for the preview at `width` and every control under it.
    int getPreferredHeight (int width) const
    {
        const auto combos = 2 + (int) combosAbove().size() + (int) combosBelow().size();
        return previewHeight (width) + 10 + combos * (26 + 6) + (84 + 6) * (content == model::VisualContent::text ? 3 : hasPlace() ? 2 : 1)
                 + (content == model::VisualContent::text ? wordsHeight + 6 + fontRowHeight + 6 : 0)
                 + (isFontMissing() ? fontNoteHeight + 6 : 0)
                 + (content == model::VisualContent::colour ? swatchHeight + 6 : 0)
                 + (content == model::VisualContent::portrait ? portraitNoteHeight + swatchHeight + 6 : 0);
    }

private:
    struct Combo
    {
        juce::Label label;
        juce::ComboBox box;
    };

    struct Knob
    {
        juce::Label label, value;
        RotaryDial dial;
        bool gestureStarted = false;

        void setValue (double percent)
        {
            dial.setValue (percent, juce::dontSendNotification);
            value.setText (juce::String (juce::roundToInt (percent)) + " %", juce::dontSendNotification);
        }
    };

    // Where it is put goes for the character's next song too.
    void keepPortraitPlace()
    {
        if (const auto* kept = look && content == model::VisualContent::portrait ? portraits->find (look->getPortrait()) : nullptr)
            portraits->setPlace (juce::String (kept->id), look->getPortraitSize(), look->getAcross(), look->getDown());
    }

    // Has the handle over what the preview shows. The scene's clip is the
    // song's own, so this keeps up with a drag.
    void showPlace()
    {
        const bool isText = content == model::VisualContent::text;
        placeHandle.setVisible (look && (isText || content == model::VisualContent::portrait));

        if (! placeHandle.isVisible())
            return;

        placeHandle.setThing (visual::getPlacedBounds (overlayScene, content, *look), overlayScene.size,
                              { look->getAcross(), isText ? look->getPlace (content, overlayScene.getShape()).position : look->getDown() });
    }

    void showColourPicker()
    {
        if (! look)
            return;

        auto picker = std::make_unique<ColourPicker> (juce::Colour (look->getColour()), juce::Colour (look->getColour()));

        // One undo step for the whole picking.
        picker->onChange = [safe = juce::Component::SafePointer (this), first = true] (juce::Colour chosen) mutable
        {
            if (safe != nullptr && safe->onEdit && safe->look)
                safe->onEdit ([chosen] (model::VisualLook& target, juce::UndoManager* um) { target.setColour (chosen.getARGB(), um); }, std::exchange (first, false));
        };
        juce::CallOutBox::launchAsynchronously (std::move (picker), swatch.getScreenBounds(), nullptr);
    }

    bool isFontMissing() const
    {
        return look && content == model::VisualContent::text && look->getFont().isNotEmpty() && ! visual::hasTextFont (look->getFont());
    }

    void showFont()
    {
        const bool isText = content == model::VisualContent::text, missing = isFontMissing();
        const auto name = look ? look->getFont() : juce::String();
        fontLabel.setVisible (isText);
        fontButton.setVisible (isText);
        fontButton.setEnabled (look.has_value());
        fontButton.setButtonText (name.isNotEmpty() ? name : TRANS ("Default"));
        fontButton.setTitle (TRANS ("Font") + ": " + fontButton.getButtonText());

        for (const auto id : { juce::TextButton::textColourOffId, juce::TextButton::textColourOnId })
            if (missing)
                fontButton.setColour (id, missingColour);
            else
                fontButton.removeColour (id);

        showWeights();
        fontNote.setVisible (missing);
        fontNote.setText (missing ? TRANS ("Not on this device: shown in the default font") : juce::String(), juce::dontSendNotification);
    }

    // The weights there are to choose from: those of the font it is drawn in.
    void showWeights()
    {
        const bool isText = look && content == model::VisualContent::text;

        if (auto found = isText ? visual::getTextStyles (look->getFont()) : std::vector<visual::TextStyle>(); found != weights)
        {
            weights = std::move (found);
            weight.box.clear (juce::dontSendNotification);

            for (size_t i = 0; i < weights.size(); ++i)
                weight.box.addItem (nameOf (weights[i]), (int) i + 1);
        }

        weight.box.setEnabled (weights.size() > 1);
        weight.box.setSelectedItemIndex (isText ? visual::findTextStyle (look->getFont(), look->getWeight()) : -1, juce::dontSendNotification);
    }

    static juce::String nameOf (const visual::TextStyle& style)
    {
        // Hiragino's own, which say more to who knows them than a word would.
        if (style.name.startsWithChar ('W') && style.name.substring (1).containsOnly ("0123456789"))
            return style.name;

        switch (style.weight)
        {
            case 100:  return TRANS ("Ultra Light");
            case 150:  return TRANS ("Thin");
            case 200:  return TRANS ("Extra Light");
            case 300:  return TRANS ("Light");
            case 400:  return TRANS ("Regular");
            case 500:  return TRANS ("Medium");
            case 600:  return TRANS ("Semi Bold");
            case 700:  return TRANS ("Bold");
            case 800:  return TRANS ("Extra Bold");
            case 850:  return TRANS ("Heavy");
            default:   return TRANS ("Extra Heavy");
        }
    }

    void showFontList()
    {
        if (! look)
            return;

        auto fontList = std::make_unique<FontList> (look->getFont(), look->getText(), look->getWeight());

        // One undo step for all that are tried.
        fontList->onPick = [safe = juce::Component::SafePointer (this), state = look->state, first = true] (const juce::String& name) mutable
        {
            if (safe != nullptr && safe->onEdit && safe->look && safe->look->state == state)
                safe->onEdit ([name] (model::VisualLook& target, juce::UndoManager* um) { target.setFont (name, um); }, std::exchange (first, false));
        };
        juce::CallOutBox::launchAsynchronously (std::move (fontList), fontButton.getScreenBounds(), nullptr);
    }

    // The character of the clip on show, and what there is to say of it.
    void refreshPortrait()
    {
        const auto wanted = look->getPortrait();
        const auto* kept = portraits->find (wanted);
        juce::String note;

        if (! wanted.isEmpty() && kept == nullptr)
            note = TRANS ("<name> (missing)").replace ("<name>", wanted.fileName);
        else if (kept != nullptr)
            note = portraits->getProblem (kept->id);

        const bool isReading = kept != nullptr && note.isEmpty() && portraits->getOpened (kept->id) == nullptr;
        portraitNote.setText (isReading ? TRANS ("Reading the character...") : note, juce::dontSendNotification);
        portraitNote.setTooltip (note);

        const bool missing = ! wanted.isEmpty() && kept == nullptr;
        portraitButton.setButtonText (missing ? TRANS ("Locate...") : kept != nullptr ? kept->name : TRANS ("Choose a Character..."));
        facesButton.setButtonText (missing ? TRANS ("Another...") : TRANS ("Faces..."));
        facesButton.setEnabled (missing || kept != nullptr);
    }

    void portraitPressed()
    {
        if (! look)
            return;

        const auto wanted = look->getPortrait();

        if (! wanted.isEmpty() && portraits->find (wanted) == nullptr && liveSong)
            portraitChooser.locate (portraitButton, *liveSong, wanted);
        else
            showPortraitMenu (portraitButton);
    }

    void facesPressed()
    {
        if (! look)
            return;

        if (const auto* kept = portraits->find (look->getPortrait()))
            portraitChooser.showSettings (kept->id);
        else
            showPortraitMenu (facesButton);
    }

    void showPortraitMenu (juce::Component& target)
    {
        const auto* kept = portraits->find (look->getPortrait());
        portraitChooser.showMenu (target, kept != nullptr ? kept->id : juce::String(), [this, state = look->state] (const juce::String& id)
        {
            // Another clip was selected while its file was being read.
            if (! look || look->state != state || onEdit == nullptr)
                return;

            const auto* chosen = portraits->find (id);
            const auto reference = chosen != nullptr ? chosen->getReference() : model::VisualLook::Portrait();
            const auto usualSize = chosen != nullptr ? chosen->size : 0.0f, usualAcross = chosen != nullptr ? chosen->position : 0.0f,
                       usualDown = chosen != nullptr ? chosen->down : 0.0f;
            portraits->setUsual (id);

            onEdit ([reference, usualSize, usualAcross, usualDown] (model::VisualLook& edited, juce::UndoManager* um)
            {
                // Where it was last put, unless this clip has a place for one.
                if (edited.getPortrait().isEmpty() && ! reference.isEmpty() && ! edited.state.hasProperty (model::ids::visualSize))
                {
                    edited.setPortraitSize (usualSize, um);
                    edited.setAcross (usualAcross, um);
                    edited.setDown (usualDown, um);
                }

                edited.setPortrait (reference, um);
            }, true);
        });
    }

    static constexpr int portraitNoteHeight = 18;
    static constexpr int fontRowHeight = 26, fontNoteHeight = 34;   // the note: two lines
    inline static const juce::Colour missingColour { 0xffe0a060 };
    static constexpr int wordsHeight = 66, swatchHeight = forTouch (30, 44);
    static constexpr int beatChoices[] { 0, 2, 4, 8, 16, 32 };   // 0: as suits the frame

    // Drawn from the song, not from a file.
    bool isOverlay() const  { return content != model::VisualContent::pictures && content != model::VisualContent::none; }

    // Somewhere in the frame, and not all over it.
    bool hasPlace() const  { return isOverlay() && content != model::VisualContent::colour; }

    // Those that say where. A roll and a spectrum are as wide as the frame, so
    // there is only up and down to put them.
    std::vector<Knob*> placeKnobs()
    {
        switch (content)
        {
            case model::VisualContent::pianoRoll:
            case model::VisualContent::spectrum:   return { &position, &size };
            case model::VisualContent::text:       return { &across, &position, &size };
            case model::VisualContent::portrait:   return { &across, &down, &figure };
            case model::VisualContent::pictures:
            case model::VisualContent::colour:
            case model::VisualContent::none:       break;
        }

        return {};
    }

    // Upright frames get a taller box, or a roll in one is too small to judge.
    int previewHeight (int width) const
    {
        return isOverlay() && overlayScene.size.height > overlayScene.size.width ? width * 5 / 4 : width * 9 / 16;
    }

    // What is particular to what the clip shows: over the effect's rows, and under them.
    std::vector<Combo*> combosAbove() const
    {
        auto& self = const_cast<VisualClipPanel&> (*this);

        switch (content)
        {
            case model::VisualContent::pianoRoll:  return { &self.part, &self.lyrics, &self.beats, &self.colour };
            case model::VisualContent::spectrum:   return { &self.style, &self.colour };
            case model::VisualContent::text:       return { &self.weight, &self.align, &self.colour };
            case model::VisualContent::pictures:   return { &self.fit };
            case model::VisualContent::portrait:   return { &self.part };
            case model::VisualContent::colour:
            case model::VisualContent::none:       break;
        }

        return {};
    }

    std::vector<Combo*> combosBelow() const
    {
        auto& self = const_cast<VisualClipPanel&> (*this);
        return isOverlay() ? std::vector<Combo*> {} : std::vector<Combo*> { &self.loop, &self.speed };
    }

    void showControls()
    {
        const auto above = combosAbove(), below = combosBelow();

        for (auto* c : { &part, &lyrics, &beats, &style, &weight, &align, &colour, &fit, &loop, &speed })
        {
            const bool shows = std::find (above.begin(), above.end(), c) != above.end() || std::find (below.begin(), below.end(), c) != below.end();
            c->label.setVisible (shows);
            c->box.setVisible (shows);
        }

        const bool isPortrait = content == model::VisualContent::portrait;
        const auto show = [this] (Knob& k, bool shows)
        {
            k.label.setVisible (shows);
            k.dial.setVisible (shows);
            k.value.setVisible (shows && look.has_value());
        };

        // The only place that shows a knob's value: shown for all of them, those
        // of a kind selected before were drawn over the ones there now.
        for (auto* k : { &amount, &opacity })
            show (*k, true);

        const auto placing = placeKnobs();

        for (auto* k : { &position, &size, &across, &down, &figure })
            show (*k, std::find (placing.begin(), placing.end(), k) != placing.end());

        for (auto* k : { &outline, &shadow })
            show (*k, content == model::VisualContent::text);

        const auto name = content == model::VisualContent::text ? juce::String ("Y") : TRANS ("Position");
        position.label.setText (name, juce::dontSendNotification);
        position.dial.setTitle (name);

        for (juce::Component* c : std::initializer_list<juce::Component*> { &portraitButton, &facesButton, &portraitNote })
            c->setVisible (isPortrait);

        swatch.setVisible (content == model::VisualContent::colour);

        words.setVisible (content == model::VisualContent::text);
        showFont();
        resized();
    }

    void buildOverlayPreview (const std::optional<model::Song>& song, juce::Range<double> clipBeats)
    {
        overlayScene = {};

        if (! look || ! isOverlay() || ! song)
            return;

        overlayScene.songCopy = song->state.createCopy();
        const model::Song copy (overlayScene.songCopy);
        overlayScene.size = visual::getVideoSize (copy.getVideoShape());

        // Grey behind a text: over the black of an empty frame its edge and
        // shadow could be turned all the way with nothing to see.
        if (content == model::VisualContent::text)
        {
            model::VisualLook behind { juce::ValueTree (model::ids::VISUALCLIP) };
            behind.setColour (0xff74747e, nullptr);
            overlayScene.layers.push_back ({ {}, { { behind, clipBeats.getStart(), clipBeats.getEnd() } }, true, model::VisualContent::colour });
        }

        overlayScene.layers.push_back ({ {}, { { *look, clipBeats.getStart(), clipBeats.getEnd() } }, true, content });
        overlayScene.addSongContent (copy);
        overlaySeconds = { copy.secondsFromBeats (clipBeats.getStart()), copy.secondsFromBeats (clipBeats.getEnd()) };

        // The parts to choose from. One that is gone reads as all of them, as
        // it is drawn.
        partIds = { juce::String() };
        part.box.clear (juce::dontSendNotification);
        part.box.addItem (content == model::VisualContent::portrait ? TRANS ("Whoever sings") : TRANS ("All parts"), 1);

        for (const auto& generator : copy.getGenerators())
            if (generator.playsPatterns())
            {
                partIds.add (generator.getId());
                part.box.addItem (generator.getName().isNotEmpty() ? generator.getName() : juce::String ("-"), partIds.size());
            }

        part.box.setSelectedItemIndex (juce::jmax (0, partIds.indexOf (look->getSourceId())), juce::dontSendNotification);
    }

    // Something moving to see a spectrum's look by: the preview plays nothing.
    static visual::SpectrumLevels standInSpectrum (double seconds)
    {
        visual::SpectrumLevels levels {};
        const auto beat = (float) std::exp (-4.0 * std::fmod (seconds, 0.5));

        for (size_t i = 0; i < levels.size(); ++i)
        {
            const auto x = (float) i / (float) levels.size();
            levels[i] = juce::jlimit (0.0f, 1.0f, 0.35f + 0.18f * std::sin (x * 19.0f + (float) seconds * 5.0f)
                                                      + 0.12f * std::sin (x * 47.0f - (float) seconds * 8.0f) + beat * 0.45f * (1.0f - x));
        }

        return levels;
    }

    void timerCallback() override
    {
        if (look)
            repaint (previewBounds);
    }

    void styleLabel (juce::Label& label, const juce::String& text, juce::Justification justification)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (uiFont (fonts::small));
        label.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
        label.setJustificationType (justification);
        addAndMakeVisible (label);
    }

    void setUpCombo (Combo& c, const juce::String& name, const juce::StringArray& items,
                     std::function<void (model::VisualLook&, int, juce::UndoManager*)> apply)
    {
        styleLabel (c.label, name, juce::Justification::centredLeft);
        // The model's names, translated here (see lookNames).
        for (int i = 0; i < items.size(); ++i)
            c.box.addItem (TRANS (items[i]), i + 1);

        c.box.setTitle (name);
        c.box.onChange = [this, &c, applyIndex = std::move (apply)]
        {
            const int index = c.box.getSelectedItemIndex();

            if (onEdit && look && index >= 0)
                onEdit ([applyIndex, index] (model::VisualLook& target, juce::UndoManager* um) { applyIndex (target, index, um); },
                        true);
        };
        addAndMakeVisible (c.box);
    }

    void setUpKnob (Knob& k, const juce::String& name, std::function<void (model::VisualLook&, float, juce::UndoManager*)> apply)
    {
        styleLabel (k.label, name, juce::Justification::centred);
        styleLabel (k.value, {}, juce::Justification::centred);
        k.value.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8de));
        k.dial.setRange (0.0, 100.0, 1.0);
        k.dial.setTitle (name);
        k.dial.onDragStart = [&k] { k.gestureStarted = false; };
        k.dial.onValueChange = [this, &k, applyValue = std::move (apply)]
        {
            const auto percent = k.dial.getValue();
            k.setValue (percent);

            // One undo step per drag: the first change of a drag starts it,
            // the rest join it. A double-click reset is a step of its own.
            const bool dragging = k.dial.isMouseButtonDown();
            const bool newTransaction = ! dragging || ! k.gestureStarted;
            k.gestureStarted = dragging;

            const auto fraction = (float) (percent / 100.0);

            if (onEdit && look)
                onEdit ([applyValue, fraction] (model::VisualLook& target, juce::UndoManager* um) { applyValue (target, fraction, um); },
                        newTransaction);
        };
        addAndMakeVisible (k.dial);
    }

    // VisualLook's effect, interval and play mode names, which the lists above show
    // through TRANS: marked here so scripts/check-translations.py counts
    // their table entries as used. The rest (1/16, 8 fps, GIF) stay as they are.
    static constexpr const char* lookNames[] {
        NEEDS_TRANS ("None"), NEEDS_TRANS ("Shake"), NEEDS_TRANS ("Bounce"), NEEDS_TRANS ("Zoom"),
        NEEDS_TRANS ("Flash"), NEEDS_TRANS ("Spin"), NEEDS_TRANS ("Strobe"), NEEDS_TRANS ("Wobble"),
        NEEDS_TRANS ("1 bar"), NEEDS_TRANS ("Once"), NEEDS_TRANS ("Ping-pong"),
        NEEDS_TRANS ("Auto"), NEEDS_TRANS ("White"), NEEDS_TRANS ("Pink"), NEEDS_TRANS ("Orange"),
        NEEDS_TRANS ("Yellow"), NEEDS_TRANS ("Green"), NEEDS_TRANS ("Cyan"), NEEDS_TRANS ("Violet"),
        NEEDS_TRANS ("Bars"), NEEDS_TRANS ("Mirror"), NEEDS_TRANS ("Line"),
        NEEDS_TRANS ("Left"), NEEDS_TRANS ("Centre"), NEEDS_TRANS ("Right"),
        NEEDS_TRANS ("Show"), NEEDS_TRANS ("Hide"), NEEDS_TRANS ("Whole"), NEEDS_TRANS ("Fill the Frame")
    };

    visual::MediaCache& cache;
    model::Song previewSong { model::Song::create ("preview") };
    std::optional<model::VisualLook> look;

    // A clip drawn from the song: the scene of it alone, and the seconds it
    // is up for.
    model::VisualContent content = model::VisualContent::pictures;
    visual::VisualScene overlayScene;
    juce::Range<double> overlaySeconds;
    juce::StringArray partIds;   // the part list's, the first empty for all
    bool typing = false;

    juce::Rectangle<int> previewBounds;
    std::vector<visual::TextStyle> weights;   // the weight list's
    Combo effect, interval, loop, speed, part, beats, style, weight, align, colour, lyrics, fit;
    ColourSwatch swatch;
    Knob amount, opacity, position, size, across, down, figure, outline, shadow;
    VisualPlaceHandle placeHandle;
    juce::ValueTree moving;   // the clip its drag began on
    juce::TextButton portraitButton, facesButton, fontButton;
    juce::Label portraitNote, fontLabel, fontNote;
    std::optional<model::Song> liveSong;
    juce::SharedResourcePointer<Portraits> portraits;
    PortraitChooser portraitChooser;
    juce::TextEditor words;
};

} // namespace carve::app
