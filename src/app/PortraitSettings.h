#pragma once

#include <functional>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Portraits.h"

namespace carve::app
{

// A page for one of the app's characters: the faces it sings with, whom to
// credit, and the readme and the terms that came with it. The same in every
// song it is in.
//
// The faces are what the page is for. Which layer is which mouth is guessed
// from the names (visual::guess), so each is shown as it will be seen; one
// that is wrong is tapped, and another layer chosen for it.
class PortraitSettings : public juce::Component,
                         private Portraits::Listener
{
public:
    explicit PortraitSettings (const juce::String& portraitId);
    ~PortraitSettings() override;

    std::function<void()> onDone;

    void paint (juce::Graphics&) override;
    void resized() override;

    // The layers to choose from for a face (a MouthShape's number, then the
    // eyes open and shut): the drawing's mouths or eyes, and under them all
    // the rest. An item's id is its part's number plus firstLayerId.
    juce::PopupMenu buildLayerMenu (int face) const;
    static constexpr int firstLayerId = 2;

private:
    void portraitsChanged() override  { refresh(); }
    void refresh();

    static constexpr int numFaces = visual::numMouthShapes + 2;   // and the eyes, open and shut

    class Face;
    class Reader;

    static juce::String getFaceName (int face);
    static int& partOf (visual::PortraitLook&, int face);
    void showLayerMenu (int face);
    void showNotes();
    void openNote (const zip::Entry&);

    juce::SharedResourcePointer<Portraits> portraits;
    const juce::String id;
    juce::Image frame;
    juce::Rectangle<int> frameBounds;
    std::shared_ptr<const visual::PortraitPicture> shown;   // what the faces were drawn from

    juce::Label title, creditLabel, facesLabel, noteLabel;
    juce::TextEditor creditEditor;
    juce::TextButton notesButton, doneButton;
    std::array<std::unique_ptr<Face>, (size_t) numFaces> faces;
    std::unique_ptr<Reader> reader;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PortraitSettings)
};

} // namespace carve::app
