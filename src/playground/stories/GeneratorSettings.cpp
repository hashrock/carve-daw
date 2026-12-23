// Settings > Accent colour, Generator window and Updates, under the language section as the
// settings window shows them. SettingsComponent itself needs the engine (its
// audio half is the device manager's own selector), so the sections are shown
// here alone, on the window's background, with the lines it draws under them.

#include "app/AccentSettings.h"
#include "app/GeneratorWindowSettings.h"
#include "app/LanguageSettings.h"
#include "app/UpdateSettings.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;

namespace
{
    class SettingsSections : public juce::Component
    {
    public:
        SettingsSections (bool split, bool automaticUpdates)
            : language (localisation::Choice::system, [] (localisation::Choice) {}, [] {}),
              accentSettings (palette::accent(), [] (juce::Colour colour) { setAccent (colour); }),
              generatorWindow (split, [] (bool) {}),
              updates (automaticUpdates, [] (bool) {})
        {
            addAndMakeVisible (language);
            addAndMakeVisible (accentSettings);
            addAndMakeVisible (generatorWindow);
            addAndMakeVisible (updates);
            setSize (560, 12 + LanguageSettings::preferredHeight + 21
                              + AccentSettings::preferredHeight + 21
                              + GeneratorWindowSettings::preferredHeight + 21
                              + UpdateSettings::preferredHeight + 21);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff232327));
            g.setColour (juce::Colour (0xff3a3a40));
            g.drawHorizontalLine (language.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);
            g.drawHorizontalLine (accentSettings.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);
            g.drawHorizontalLine (generatorWindow.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);
            g.drawHorizontalLine (updates.getBottom() + 10, 14.0f, (float) getWidth() - 14.0f);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced (14, 12);
            language.setBounds (area.removeFromTop (LanguageSettings::preferredHeight));
            area.removeFromTop (21);
            accentSettings.setBounds (area.removeFromTop (AccentSettings::preferredHeight));
            area.removeFromTop (21);
            generatorWindow.setBounds (area.removeFromTop (GeneratorWindowSettings::preferredHeight));
            area.removeFromTop (21);
            updates.setBounds (area.removeFromTop (UpdateSettings::preferredHeight));
        }

    private:
        LanguageSettings language;
        AccentSettings accentSettings;
        GeneratorWindowSettings generatorWindow;
        UpdateSettings updates;
    };
}

CARVE_STORY ("Windows", "SettingsGeneratorWindow")
{
    story.add ("Tabs (off)", [] { return std::make_unique<SettingsSections> (false, false); });
    story.add ("Split (on)", [] { return std::make_unique<SettingsSections> (true, false); });
    story.add ("Updates checked automatically", [] { return std::make_unique<SettingsSections> (false, true); });
}
