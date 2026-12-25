#pragma once

#include <functional>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ShortPortrait.h"

namespace carve::app
{

// The page over the export dialog for the character in a short video: how
// large it is and where it stands, the faces it sings with, whom to credit,
// and the readme and the terms that came with it.
//
// The faces are what the page is for. Which layer is which mouth is guessed
// from the names (visual::guess), so each is shown as it will be seen; one
// that is wrong is tapped, and another layer chosen for it.
class PortraitSettings : public juce::Component
{
public:
    explicit PortraitSettings (ShortPortrait&);
    ~PortraitSettings() override;

    std::function<void()> onDone;

    // The video as it is now, which the dialog draws anyway.
    void setFrame (juce::Image);

    // After ShortPortrait::onChange.
    void refresh();

    void paint (juce::Graphics&) override;
    void resized() override;

    // The layers to choose from for a face (a MouthShape's number, then the
    // eyes open and shut): the drawing's mouths or eyes, and under them all
    // the rest. An item's id is its part's number plus firstLayerId.
    juce::PopupMenu buildLayerMenu (int face) const;
    static constexpr int firstLayerId = 2;

private:
    static constexpr int numFaces = visual::numMouthShapes + 2;   // and the eyes, open and shut

    class Face;
    class Reader;

    static juce::String getFaceName (int face);
    static int& partOf (visual::PortraitLook&, int face);
    void showLayerMenu (int face);
    void showNotes();
    void openNote (const zip::Entry&);

    ShortPortrait& portrait;
    juce::Image frame;
    juce::Rectangle<int> frameBounds;
    std::shared_ptr<const visual::PortraitPicture> shown;   // what the faces were drawn from

    juce::Label title, sizeLabel, positionLabel, creditLabel, facesLabel, noteLabel;
    juce::Slider sizeSlider, positionSlider;
    juce::TextEditor creditEditor;
    juce::TextButton notesButton, doneButton;
    std::array<std::unique_ptr<Face>, (size_t) numFaces> faces;
    std::unique_ptr<Reader> reader;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PortraitSettings)
};

} // namespace carve::app
