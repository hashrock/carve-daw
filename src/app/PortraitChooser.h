#pragma once

#include <functional>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "FileChooser.h"
#include "Portraits.h"

namespace carve::app
{

class PortraitWindow;

// Picking a character, wherever one is picked: the list of those the app has,
// a file of another, and the page of its faces and its terms. A member of
// what shows it; nothing is called back once that has gone.
class PortraitChooser
{
public:
    // Called with the id of the one picked, empty for nobody.
    using OnChosen = std::function<void (const juce::String& id)>;

    PortraitChooser();
    ~PortraitChooser();

    // The list, under `target`, with `currentId` ticked.
    void showMenu (juce::Component& target, const juce::String& currentId, OnChosen);

    // A file, and which of the characters in it, if there are several. A new
    // one's faces are shown at once: they were guessed, and its terms are
    // there to be read before it is used.
    void chooseFile (juce::Component& target, OnChosen);

    // The file of one a song names, for all of the song's clips that do.
    void locate (juce::Component& target, const model::Song&, const model::VisualLook::Portrait& missing);

    void showSettings (const juce::String& id);

private:
    void choose (juce::Component& target, const juce::String& title, const juce::String& wantedPath, OnChosen);
    void askToRemove (const juce::String& id);

    juce::SharedResourcePointer<Portraits> portraits;
    std::shared_ptr<FileChooser> chooser;
    std::unique_ptr<PortraitWindow> window;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PortraitChooser)
};

} // namespace carve::app
