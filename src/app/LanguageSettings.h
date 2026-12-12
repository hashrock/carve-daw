#pragma once

#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "Localisation.h"
#include "TextFit.h"

namespace carve::app
{

// Settings > Language: System, English or 日本語.
//
// The choice is stored at once (onChoiceChanged) but shown only from the next
// launch. The app reads its words once: the menu bar and dialogs as they are
// made, and most components in their constructors -- the transport bar, the
// playlist, the generator and piano roll windows -- which keep them. Swapping
// the language in place would mean rebuilding the main component around the
// song, its undo history, the playing transport and every open window, for a
// setting that is changed about once. So when the choice differs from the
// language on screen, a line says it takes a restart, beside a button that
// restarts (onRestart; the app asks about unsaved changes first). Without
// onRestart -- the iPad, which cannot reopen itself -- the line asks the user
// to close and reopen the app instead.
//
// The three names are each in their own language (English, 日本語), so the
// one you can read is there whichever the app is showing; only "Same as
// System" is translated.
//
// No engine: it draws alone in the playground, and SettingsComponent wires
// it to the app's settings file (AppSettings.h).
class LanguageSettings : public juce::Component
{
public:
    using Choice = localisation::Choice;

    LanguageSettings (Choice initial,
                      std::function<void (Choice)> onChoiceChangedCallback,
                      std::function<void()> onRestartCallback)
        : onChoiceChanged (std::move (onChoiceChangedCallback)),
          onRestart (std::move (onRestartCallback))
    {
        heading.setFont (uiFont (fonts::normal));
        heading.setColour (juce::Label::textColourId, textColour);
        heading.setText (TRANS ("Language"), juce::dontSendNotification);

        box.addItem (TRANS ("Same as System"), idFor (Choice::system));
        box.addItem ("English", idFor (Choice::english));
        box.addItem (juce::String::fromUTF8 ("日本語"), idFor (Choice::japanese));
        box.setSelectedId (idFor (initial), juce::dontSendNotification);
        box.onChange = [this]
        {
            const auto choice = choiceFor (box.getSelectedId());

            if (onChoiceChanged)
                onChoiceChanged (choice);

            updateNotice();
        };

        notice.setFont (uiFont (fonts::small));
        notice.setColour (juce::Label::textColourId, dimTextColour);
        notice.setMinimumHorizontalScale (textFit::minimumScale);

        restartButton.setButtonText (TRANS ("Restart Now"));
        restartButton.onClick = [this]
        {
            if (onRestart)
                onRestart();
        };

        addAndMakeVisible (heading);
        addAndMakeVisible (box);
        addChildComponent (notice);
        addChildComponent (restartButton);

        updateNotice();
        setSize (400, preferredHeight);
    }

    static constexpr int preferredHeight = 18 + 4 + 26 + 6 + 24;

    Choice getChoice() const  { return choiceFor (box.getSelectedId()); }

    void resized() override
    {
        auto area = getLocalBounds();
        heading.setBounds (area.removeFromTop (18));
        area.removeFromTop (4);
        box.setBounds (area.removeFromTop (26).withWidth (juce::jmin (240, area.getWidth())));
        area.removeFromTop (6);

        auto row = area.removeFromTop (24);

        if (restartButton.isVisible())
        {
            const auto width = textFit::widthFor (restartButton, 110, row.getHeight());
            restartButton.setBounds (row.removeFromRight (width));
            row.removeFromRight (8);
        }

        notice.setBounds (row);
    }

private:
    const juce::Colour textColour { 0xffd8d8dc };
    const juce::Colour dimTextColour { 0xff9a9aa4 };

    static int idFor (Choice choice)  { return static_cast<int> (choice) + 1; }

    static Choice choiceFor (int id)
    {
        switch (id)
        {
            case 2:  return Choice::english;
            case 3:  return Choice::japanese;
            default: return Choice::system;
        }
    }

    // What the next launch will show against what is showing now.
    void updateNotice()
    {
        const auto* forced = localisation::forcedLanguage();
        const bool forcedSet = forced != nullptr && *forced != 0;
        const auto next = localisation::chosenLanguage (localisation::settingValue (getChoice()));
        const bool pending = localisation::wantsJapanese (next) != localisation::showingJapanese();

        if (forcedSet)
        {
            // For whoever set it: a development aid, so not translated.
            notice.setText ("CARVE_LANG=" + juce::String (forced) + " is set and decides the language.",   // notrans
                            juce::dontSendNotification);
        }
        else if (pending)
        {
            notice.setText (onRestart != nullptr ? TRANS ("Restart Carve DAW to switch the language.")
                                                 : TRANS ("Close and reopen Carve DAW to switch the language."),
                            juce::dontSendNotification);
        }

        notice.setVisible (forcedSet || pending);
        restartButton.setVisible (pending && ! forcedSet && onRestart != nullptr);
        resized();
    }

    std::function<void (Choice)> onChoiceChanged;
    std::function<void()> onRestart;

    juce::Label heading, notice;
    juce::ComboBox box;
    juce::TextButton restartButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LanguageSettings)
};

} // namespace carve::app
