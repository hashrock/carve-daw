// Settings > Language. SettingsComponent itself needs the engine (its audio
// half is the device manager's own selector), so the language section is a
// component of its own and is shown here alone, on the settings window's
// background and at its width.
//
// Whether the restart line shows depends on the language the playground is
// showing (--lang): it appears when the choice differs from it. "Same as
// System" also depends on this Mac's own language.

#include "app/EditingSettings.h"
#include "app/LanguageSettings.h"
#include "app/Shortcuts.h"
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

    story.add ("Waiting for a key", []
    {
        shortcuts::restoreDefaults();
        auto page = std::make_unique<EditingSettings>();
        page->startListening (shortcuts::Command::capture);
        return page;
    });
}
