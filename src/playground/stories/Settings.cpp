// The settings window's insides: the language section alone, on the window's
// background and at its width, then the Editing page alone, then both pages
// with their tabs.
//
// Whether the restart line shows depends on the language the playground is
// showing (--lang): it appears when the choice differs from it. "Same as
// System" also depends on this Mac's own language.

#include "app/AppSettings.h"
#include "app/EditingSettings.h"
#include "app/LanguageSettings.h"
#include "app/SettingsWindow.h"
#include "app/Shortcuts.h"
#include "app/TouchSettings.h"
#include "playground/StandInAudioDevice.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;

namespace
{
    class SettingsPanel : public juce::Component
    {
    public:
        SettingsPanel (localisation::Choice choice, bool canRestart)
            : language (choice, [] (localisation::Choice) {},
                        canRestart ? std::function<void()> ([] {}) : std::function<void()>())
        {
            addAndMakeVisible (language);
            setSize (560, LanguageSettings::preferredHeight + 24);
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }
        void resized() override                  { language.setBounds (getLocalBounds().reduced (14, 12)); }

    private:
        LanguageSettings language;
    };

    class PagesOnQuietDevices : public juce::Component
    {
    public:
        PagesOnQuietDevices (bool showEditing, int width, int height)
        {
            pages.show (showEditing);
            addAndMakeVisible (pages);
            setSize (width, height);
        }

        void resized() override  { pages.setBounds (getLocalBounds()); }

    private:
        carve::playground::StandInAudioDevices devices;
        MidiInputs midi { devices, AppSettings::get() };
        SettingsPages pages { devices, midi, nullptr };
    };
}

CARVE_STORY ("Windows", "SettingsLanguage")
{
    using Choice = localisation::Choice;

    story.add ("Same as System", [] { return std::make_unique<SettingsPanel> (Choice::system, true); });
    story.add ("English", [] { return std::make_unique<SettingsPanel> (Choice::english, true); });
    story.add ("Japanese", [] { return std::make_unique<SettingsPanel> (Choice::japanese, true); });

    // The iPad: no restart button, close and reopen instead.
    story.add ("English, no restart", [] { return std::make_unique<SettingsPanel> (Choice::english, false); });
    story.add ("Japanese, no restart", [] { return std::make_unique<SettingsPanel> (Choice::japanese, false); });
}

// Settings > Editing: the drag keys and the shortcuts, with nothing kept. Each
// variant starts from the defaults, whatever the one before it left.
CARVE_STORY ("Windows", "SettingsEditing")
{
    using namespace carve::app;

    story.add ("Defaults", []
    {
        shortcuts::restoreDefaults();
        return std::make_unique<EditingSettings>();
    });

    story.add ("Changed", []
    {
        shortcuts::restoreDefaults();

        selection::KeyAssignment keys;
        keys.give (selection::Job::copy, selection::Key::shift);
        shortcuts::setKeyAssignment (keys);
        shortcuts::setEdgeResizesPattern (false);
        shortcuts::clear (shortcuts::Command::analyzer);

        auto page = std::make_unique<EditingSettings>();
        page->assignKey (shortcuts::Command::duplicate, { 'b', juce::ModifierKeys::commandModifier, 0 });
        return page;
    });

    story.add ("Scroll keys", []
    {
        shortcuts::restoreDefaults();
        shortcuts::setKeyScrolling ({ KeyScrolling::Step::sixteenth, KeyScrolling::Acceleration::strong });
        auto page = std::make_unique<EditingSettings>();

        for (auto* child : page->getChildren())
            if (auto* list = dynamic_cast<juce::Viewport*> (child))
                list->setViewPosition (0, 360);

        return page;
    });

    story.add ("Waiting for a key", []
    {
        shortcuts::restoreDefaults();
        auto page = std::make_unique<EditingSettings>();
        page->startListening (shortcuts::Command::capture);
        return page;
    });
}

// The same page on a touch screen, which scrolls whole: on an iPad, and as
// wide as a phone (whose pencil row goes only in the app, where the window is
// known to be a phone's).
CARVE_STORY ("Windows", "SettingsEditingTouch")
{
    using namespace carve::app;

    const auto page = [] (touchsettings::Settings settings, int width, int height)
    {
        return [settings, width, height]
        {
            shortcuts::restoreDefaults();
            touchsettings::set (settings);
            auto made = std::make_unique<EditingSettings> (true);
            made->setSize (width, height);
            return made;
        };
    };

    const touchsettings::Settings changed { touchsettings::PenDrag::draw, touchsettings::Hold::menu, touchsettings::PencilDrag::draw };
    story.add ("iPad", page ({}, 560, 620));
    story.add ("iPad, changed", page (changed, 560, 620));
    story.add ("iPhone width", page ({}, 375, 560));
    story.add ("iPhone width, changed", page (changed, 375, 560));
}

// Both pages behind their tabs. The small ones are what is left inside the
// window on an iPad mini held sideways, where General has to scroll; a touch
// build (-DCARVE_FORCE_TOUCH_UI=ON) shows them at a finger's sizes.
CARVE_STORY ("Windows", "SettingsPages")
{
    const auto pages = [] (bool showEditing, int height)
    {
        return [showEditing, height]
        {
            shortcuts::restoreDefaults();
            return std::make_unique<PagesOnQuietDevices> (showEditing, SettingsComponent::preferredWidth, height);
        };
    };

    constexpr int whole = SettingsPages::tabsHeight + SettingsComponent::preferredHeight;
    constexpr int miniSideways = 640;

    story.add ("General", pages (false, whole));
    story.add ("Editing", pages (true, whole));
    story.add ("General, iPad mini sideways", pages (false, miniSideways));
    story.add ("Editing, iPad mini sideways", pages (true, miniSideways));
}
