#include "PortraitChooser.h"

#include <algorithm>

#include "ChosenFile.h"
#include "MessageBoxes.h"
#include "PortraitSettings.h"
#include "TouchUi.h"
#include "WindowHost.h"

namespace carve::app
{

class PortraitWindow final : public juce::DocumentWindow
{
public:
    PortraitWindow (const juce::String& portraitId, std::function<void()> onCloseCallback)
        : juce::DocumentWindow (TRANS ("Character"), juce::Colour (0xff232327), juce::DocumentWindow::closeButton),
          id (portraitId), onClose (std::move (onCloseCallback)), page (portraitId)
    {
        page.onDone = [this] { closeButtonPressed(); };
        page.setSize (400, 600);
        setContentNonOwned (&page, true);
        useSystemTitleBar (*this);
        setResizable (true, false);
        setResizeLimits (320, 420, 1200, 1400);
        centreWithSize (getWidth(), getHeight());
        setAlwaysOnTop (true);
        setVisible (true);
        toFront (true);
    }

    void closeButtonPressed() override
    {
        // The owner deletes this window, once the click that asked is over.
        juce::MessageManager::callAsync (onClose);
    }

    const juce::String id;

private:
    std::function<void()> onClose;
    PortraitSettings page;
};

namespace
{
    void showProblem (const juce::String& words)
    {
        showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Character"), words);
    }
}

PortraitChooser::PortraitChooser() = default;
PortraitChooser::~PortraitChooser() = default;

void PortraitChooser::showMenu (juce::Component& target, const juce::String& currentId, OnChosen onChosen)
{
    enum { settings = 1, fromFile, nobody, takeOff, firstKept = 100 };

    const auto* current = portraits->find (currentId);
    juce::PopupMenu menu;
    juce::StringArray ids;

    if (current != nullptr)
    {
        menu.addItem (settings, TRANS ("Faces and Credit..."));
        menu.addSeparator();
    }

    for (const auto& kept : portraits->getAll())
    {
        ids.add (kept.id);
        menu.addItem (firstKept + ids.size() - 1, kept.name, true, &kept == current);
    }

    menu.addSeparator();
    menu.addItem (fromFile, TRANS ("Choose a File (PSD or zip)..."));
    menu.addItem (nobody, TRANS ("No Character"), current != nullptr);

    if (current != nullptr)
        menu.addItem (takeOff, TRANS ("Remove <name> from This List").replace ("<name>", current->name));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target),
                        [this, there = std::weak_ptr<bool> (alive), safe = juce::Component::SafePointer (&target),
                         ids, currentId, chosenCallback = std::move (onChosen)] (int result)
    {
        if (there.expired() || safe == nullptr || result == 0)
            return;

        if (result == settings)
            showSettings (currentId);
        else if (result == fromFile)
            chooseFile (*safe, chosenCallback);
        else if (result == nobody)
            chosenCallback ({});
        else if (result == takeOff)
            askToRemove (currentId);
        else
            chosenCallback (ids[result - firstKept]);
    });
}

void PortraitChooser::askToRemove (const juce::String& id)
{
    const auto* kept = portraits->find (id);

    if (kept == nullptr)
        return;

    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon,
                                        TRANS ("Remove <name>?").replace ("<name>", kept->name),
                                        TRANS ("The app's copy of it and the faces chosen for it go. Songs that show it will ask for its file."),
                                        TRANS ("Remove"), TRANS ("Cancel"), nullptr,
                                        juce::ModalCallbackFunction::create ([this, there = std::weak_ptr<bool> (alive), id] (int result)
    {
        if (there.expired() || result == 0)
            return;

        if (window != nullptr && window->id == id)
            window.reset();

        portraits->remove (id);
    }));
}

void PortraitChooser::chooseFile (juce::Component& target, OnChosen onChosen)
{
    choose (target, TRANS ("Choose a Character"), {}, [this, chosenCallback = std::move (onChosen)] (const juce::String& id)
    {
        chosenCallback (id);
        showSettings (id);
    });
}

void PortraitChooser::locate (juce::Component& target, const model::Song& song, const model::VisualLook::Portrait& missing)
{
    choose (target, TRANS ("Locate <name>").replace ("<name>", missing.fileName), missing.path, [this, song, missing] (const juce::String& id)
    {
        if (const auto* kept = portraits->find (id))
            Portraits::relink (song, missing, *kept);
    });
}

void PortraitChooser::choose (juce::Component& target, const juce::String& title, const juce::String& wantedPath, OnChosen onChosen)
{
    chooser = std::make_shared<juce::FileChooser> (title, juce::File(), "*.zip;*.psd;*.psb");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, there = std::weak_ptr<bool> (alive), safe = juce::Component::SafePointer (&target),
                           wantedPath, chosenCallback = std::move (onChosen)] (const juce::FileChooser& result)
    {
        const auto file = takeChosenFile (result.getURLResult());

        if (there.expired() || file == juce::File())
            return;

        const auto add = [this, there, file, chosenCallback] (const visual::PortraitSource& source)
        {
            portraits->add (file, source, [there, chosenCallback] (const juce::String& id)
            {
                if (! there.expired())
                    chosenCallback (id);
            }, showProblem);
        };

        portraits->look (file, [there, safe, add, wantedPath] (const std::vector<visual::PortraitSource>& sources)
        {
            if (there.expired())
                return;

            const auto same = std::find_if (sources.begin(), sources.end(), [&wantedPath] (const auto& source)
            {
                return wantedPath.isNotEmpty() && source.path == wantedPath;
            });

            if (same != sources.end() || sources.size() == 1)
            {
                add (same != sources.end() ? *same : sources.front());
                return;
            }

            juce::PopupMenu menu;
            menu.addSectionHeader (TRANS ("Which character?"));

            for (size_t i = 0; i < sources.size(); ++i)
                menu.addItem ((int) i + 1, sources[i].name);

            menu.showMenuAsync (safe != nullptr ? juce::PopupMenu::Options().withTargetComponent (safe.getComponent()) : juce::PopupMenu::Options(),
                                [there, add, sources] (int which)
            {
                if (which > 0 && ! there.expired())
                    add (sources[(size_t) which - 1]);
            });
        }, showProblem);
    });
}

void PortraitChooser::showSettings (const juce::String& id)
{
    if (portraits->find (id) == nullptr)
        return;

    if (window != nullptr && window->id == id)
    {
        bringForward (*window);
        return;
    }

    window = std::make_unique<PortraitWindow> (id, [this, there = std::weak_ptr<bool> (alive)]
    {
        if (! there.expired())
            window.reset();
    });
}

} // namespace carve::app
