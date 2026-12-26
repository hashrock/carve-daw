#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ColourPicker.h"
#include "FileChooser.h"
#include "PortraitChooser.h"
#include "VideoShapeSwitch.h"
#include "model/QuickVideo.h"
#include "visual/MediaCache.h"

namespace carve::app
{

// A video for the song in a few choices (model::QuickVideo): which way up,
// whose notes, what is behind them, who sings. What it shows is the rows it
// will put into the song, drawn as they will be. Opened again, it is the same
// rows it changes.
class QuickVideoComponent : public juce::Component,
                            private Portraits::Listener
{
public:
    QuickVideoComponent (model::Song, juce::UndoManager&);
    ~QuickVideoComponent() override;

    // Done with: `exports` when the video is to be written now.
    std::function<void (bool wasPut, bool exports)> onDone;

    // Whether there is anything on this machine to write a video with.
    void setCanExport (bool);

    // The choices, and the rows for them put into the song.
    const model::QuickVideo& getChoices() const   { return video; }
    void setChoices (const model::QuickVideo&);
    void put();

    // A picture of the user's for the background: a copy the right way up is
    // kept, since a photo may be on its side, of a kind the video does not
    // read, or gone from where it was tomorrow. False if it cannot be read.
    bool takePicture (const juce::File&);

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int preferredWidth = 420, preferredHeight = 640;

private:
    void portraitsChanged() override  { refresh(); }
    void refresh();
    void drawPreview();

    void showPictureMenu();
    void choosePictureFile();
    void pickColour();
    void showPortraitMenu();
    void takePortrait (const juce::String& id);
    void done (bool exports);

    juce::File getUsualPicture();

    model::Song song;
    juce::UndoManager& undoManager;
    model::QuickVideo video;
    const bool isThere;             // the rows, before this was opened
    juce::StringArray sourceIds;    // the part list's, the first empty for all

    juce::Image preview;
    visual::MediaCache cache;

    // The rows of choices and the picture over them, which scroll where the
    // window is shorter than they are; the buttons stay put.
    struct Preview final : juce::Component
    {
        void paint (juce::Graphics&) override;
        juce::Image image;
    };

    juce::Viewport viewport;
    juce::Component content;
    Preview previewView;
    juce::Label shapeLabel, sourceLabel, pictureLabel, colourLabel, portraitLabel, note;
    VideoShapeSwitch shapeSwitch;
    juce::ComboBox sourceBox;
    juce::ToggleButton lyricsButton { TRANS ("Show the lyrics") };
    juce::TextButton pictureButton, portraitButton, facesButton { TRANS ("Faces...") };
    ColourSwatch swatch;
    juce::TextButton cancelButton { TRANS ("Cancel") }, exportButton { TRANS ("Export...") }, putButton;

    std::shared_ptr<FileChooser> chooser;
    juce::SharedResourcePointer<Portraits> portraits;
    PortraitChooser portraitChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (QuickVideoComponent)
};

} // namespace carve::app
