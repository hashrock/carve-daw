// JUCE's alerts on a phone, as fitAlertToPhone (TouchMetrics.h) lays them out.
// In a component the size of one: an alert goes by its parent's size.

#include "app/Fonts.h"
#include "app/TouchMetrics.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;

namespace
{
    struct AlertHarness : juce::Component
    {
        AlertHarness (const juce::String& title, const juce::String& message, juce::MessageBoxIconType icon,
                      const juce::StringArray& buttons, bool field = false)
            : alert (title, message, icon)
        {
            setSize (375, 812);
            addChildComponent (alert);

            if (field)
                alert.addTextEditor ("name", "Untitled");

            for (int i = 0; i < buttons.size(); ++i)
                alert.addButton (buttons[i], i);

            keepAboveOtherWindows (alert);
            alert.setVisible (true);
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff1e1e22)); }

        juce::AlertWindow alert;
    };
}

CARVE_STORY ("Windows", "PhoneAlerts")
{
    story.add ("Unsaved changes", []
    {
        return std::make_unique<AlertHarness> (TRANS ("Unsaved changes"),
                                               TRANS ("<name> has changes that have not been saved.").replace ("<name>", "Untitled"),
                                               juce::MessageBoxIconType::WarningIcon,
                                               juce::StringArray { TRANS ("Save"), TRANS ("Don't Save"), TRANS ("Cancel") });
    });
    story.add ("Save song", []
    {
        return std::make_unique<AlertHarness> (TRANS ("Save song"), TRANS ("In <folder>").replace ("<folder>", "Carve DAW/Songs"),
                                               juce::MessageBoxIconType::NoIcon,
                                               juce::StringArray { TRANS ("Save"), TRANS ("Choose Folder..."), TRANS ("Cancel") }, true);
    });
    story.add ("Two buttons", []
    {
        return std::make_unique<AlertHarness> (TRANS ("Delete <name>?").replace ("<name>", "Kasane Teto"),
                                               TRANS ("Songs that use it will be missing it until it is downloaded again."),
                                               juce::MessageBoxIconType::QuestionIcon,
                                               juce::StringArray { TRANS ("Delete"), TRANS ("Cancel") });
    });
}
