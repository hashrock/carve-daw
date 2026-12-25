#include "QuickVideoComponent.h"

#include <juce_cryptography/juce_cryptography.h>

#include "AppFiles.h"
#include "AppSettings.h"
#include "ChosenFile.h"
#include "MessageBoxes.h"
#include "Palette.h"
#include "PhotosAndSharing.h"
#include "PictureFile.h"
#include "TouchUi.h"
#include "visual/VideoChoices.h"

namespace carve::app
{

namespace
{
    constexpr const char* pictureKey = "quickVideoPicture";
    constexpr const char* colourKey = "quickVideoColour";

    constexpr int margin = 12, gap = forTouch (6, 8), labelWidth = 72;
    constexpr int rowHeight = forTouch (26, touchTarget::minimum);
    constexpr int smallestPreview = 200;

    const juce::Colour dimTextColour { 0xff9a9aa4 };

    // Copies the app made. In its own data, not the song's folder: a photo
    // picked twice is one file, and trying a few leaves nothing among the
    // user's.
    juce::File getPicturesFolder()
    {
        return AppSettings::getFolder().getChildFile ("Video Pictures");
    }

    juce::File keepPicture (const juce::File& file)
    {
        // Twice the frame, for a wide picture cut to an upright one.
        const auto picture = loadPictureUpright (file, visual::MediaCache::maxHeight * 2);

        if (! picture.isValid())
            return {};

        juce::MemoryOutputStream bytes;
        juce::JPEGImageFormat jpeg;
        jpeg.setQuality (0.9f);

        if (! jpeg.writeImageToStream (picture, bytes))
            return {};

        const auto hash = juce::SHA256 (bytes.getData(), bytes.getDataSize()).toHexString();
        const auto kept = getPicturesFolder().getChildFile (juce::File::createLegalFileName (file.getFileNameWithoutExtension())
                                                              + " " + hash.substring (0, 8) + ".jpg");

        if (! kept.existsAsFile())
        {
            kept.getParentDirectory().createDirectory();

            if (! kept.replaceWithData (bytes.getData(), bytes.getDataSize()))
                return {};
        }

        return kept;
    }
}

void QuickVideoComponent::Preview::paint (juce::Graphics& g)
{
    g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
    const juce::RectanglePlacement placement (juce::RectanglePlacement::centred);
    const auto area = getLocalBounds().toFloat().reduced (1.0f);
    g.drawImage (image, area, placement);

    // Or a dark frame has no edge on the dark window.
    g.setColour (juce::Colour (0xff4a4a52));
    g.drawRect (placement.appliedTo (image.getBounds().toFloat(), area).expanded (1.0f), 1.0f);
}

QuickVideoComponent::QuickVideoComponent (model::Song s, juce::UndoManager& um)
    : song (std::move (s)), undoManager (um), isThere (model::readQuickVideo (song).has_value())
{
    if (const auto now = model::readQuickVideo (song))
    {
        video = *now;
    }
    else
    {
        // What the song says already, and what was used last.
        video.shape = song.hasVisualGenerator() || song.state.hasProperty (model::ids::videoShape) ? song.getVideoShape()
                                                                                                  : model::Song::VideoShape::portrait;
        video.sourceId = visual::getUsualPartToShow (visual::getPartsToShow (song));
        video.picture = getUsualPicture();

        if (const auto kept = AppSettings::get().getValue (colourKey); kept.isNotEmpty())
            video.colour = juce::Colour::fromString (kept).getARGB();

        if (const auto* usual = portraits->getUsual())
            takePortrait (juce::String (usual->id));
    }

    for (auto [label, words] : { std::pair (&shapeLabel, TRANS ("Frame")), std::pair (&sourceLabel, TRANS ("Piano Roll")), std::pair (&pictureLabel, TRANS ("Picture")),
                                 std::pair (&colourLabel, TRANS ("Background")), std::pair (&portraitLabel, TRANS ("Character")) })
    {
        label->setText (words, juce::dontSendNotification);
        label->setFont (uiFont (fonts::small));
        label->setColour (juce::Label::textColourId, dimTextColour);
        content.addAndMakeVisible (label);
    }

    note.setFont (uiFont (fonts::small));
    note.setColour (juce::Label::textColourId, dimTextColour);
    note.setJustificationType (juce::Justification::topLeft);
    note.setMinimumHorizontalScale (0.8f);

    shapeSwitch.onChoose = [this] (model::Song::VideoShape shape) { video.shape = shape; refresh(); };
    sourceBox.setTitle (TRANS ("Piano Roll"));
    sourceBox.onChange = [this] { video.sourceId = sourceIds[sourceBox.getSelectedItemIndex()]; refresh(); };
    lyricsButton.onClick = [this] { video.showsLyrics = lyricsButton.getToggleState(); refresh(); };
    pictureButton.onClick = [this] { showPictureMenu(); };
    swatch.setTitle (TRANS ("Background"));
    swatch.onClick = [this] { pickColour(); };
    portraitButton.onClick = [this] { showPortraitMenu(); };
    facesButton.onClick = [this]
    {
        if (const auto* kept = portraits->find (video.portrait))
            portraitChooser.showSettings (juce::String (kept->id));
    };

    for (juce::Component* c : std::initializer_list<juce::Component*> { &previewView, &shapeSwitch, &sourceBox, &lyricsButton, &pictureButton, &swatch,
                                                                        &portraitButton, &facesButton, &note })
        content.addAndMakeVisible (c);

    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    putButton.setButtonText (isThere ? TRANS ("Update and Edit") : TRANS ("Edit in the Song"));
    cancelButton.onClick = [this] { if (onDone != nullptr) onDone (false, false); };
    putButton.onClick = [this] { done (false); };
    exportButton.onClick = [this] { done (true); };
    addAndMakeVisible (cancelButton);
    addAndMakeVisible (putButton);
    addAndMakeVisible (exportButton);
    setCanExport (true);

    portraits->addListener (this);
    setSize (preferredWidth, preferredHeight);
    refresh();
}

QuickVideoComponent::~QuickVideoComponent()
{
    portraits->removeListener (this);
}

juce::File QuickVideoComponent::getUsualPicture()
{
    auto& settings = AppSettings::get();

    if (settings.containsKey (pictureKey))
    {
        const juce::File kept (settings.getValue (pictureKey));
        return kept.existsAsFile() ? kept : juce::File();
    }

    // The export dialog's short video kept one, before there was this.
    const auto before = AppSettings::getFolder().getChildFile ("Short Video Picture.jpg");
    return before.existsAsFile() ? keepPicture (before) : juce::File();
}

void QuickVideoComponent::setCanExport (bool can)
{
    exportButton.setVisible (can);

    // Whoever comes here wants a video, which the rows alone are not: they are
    // the main thing only where no file can be written.
    setButtonRole (exportButton, can ? ButtonRole::primary : ButtonRole::normal);
    setButtonRole (putButton, can ? ButtonRole::normal : ButtonRole::primary);
    resized();
}

void QuickVideoComponent::setChoices (const model::QuickVideo& choices)
{
    video = choices;
    refresh();
}

void QuickVideoComponent::put()
{
    auto& settings = AppSettings::get();
    settings.setValue (pictureKey, video.picture.getFullPathName());
    settings.setValue (colourKey, juce::Colour (video.colour).toString());

    if (const auto* kept = portraits->find (video.portrait))
        portraits->setUsual (juce::String (kept->id));
    else if (video.portrait.isEmpty())
        portraits->setUsual ({});

    undoManager.beginNewTransaction (TRANS ("Quick Video"));
    model::putQuickVideo (song, video, &undoManager);
}

void QuickVideoComponent::done (bool exports)
{
    put();

    if (onDone != nullptr)
        onDone (true, exports);
}

void QuickVideoComponent::refresh()
{
    shapeSwitch.setShape (video.shape);

    sourceIds = { juce::String() };
    sourceBox.clear (juce::dontSendNotification);
    sourceBox.addItem (TRANS ("Every track"), 1);

    for (const auto& part : visual::getPartsToShow (song))
    {
        const auto generator = song.findGenerator (part.generatorId);
        sourceIds.add (part.generatorId);
        sourceBox.addItem (generator && generator->getName().isNotEmpty() ? generator->getName() : TRANS ("Track") + " " + juce::String (sourceIds.size() - 1),
                           sourceIds.size());
    }

    sourceBox.setSelectedItemIndex (juce::jmax (0, sourceIds.indexOf (video.sourceId)), juce::dontSendNotification);

    // Only one part's are written.
    lyricsButton.setEnabled (video.sourceId.isNotEmpty());
    lyricsButton.setToggleState (video.showsLyrics, juce::dontSendNotification);

    const bool hasPicture = video.picture != juce::File();
    pictureButton.setButtonText (hasPicture ? TRANS ("Change the Picture...") : TRANS ("Choose a Picture..."));
    swatch.show (juce::Colour (video.colour));
    swatch.setVisible (! hasPicture);
    colourLabel.setVisible (! hasPicture);

    const auto* kept = portraits->find (video.portrait);
    juce::String words;

    if (kept != nullptr)
    {
        const auto id = kept->id;
        words = portraits->getProblem (id);

        if (portraits->getOpened (id) == nullptr && words.isEmpty())
        {
            portraits->want (id);
            words = TRANS ("Reading the character...");
        }
    }
    else if (! video.portrait.isEmpty())
    {
        words = TRANS ("<name> (missing)").replace ("<name>", video.portrait.fileName);
    }
    else if (portraits->isLoading())
    {
        words = TRANS ("Reading the character...");
    }

    if (words.isEmpty())
        words = isThere ? TRANS ("The rows made here before are changed. Rows of your own are left as they are.")
                        : TRANS ("The song gets a row for each of these, which can be changed by hand afterwards.");

    note.setText (words, juce::dontSendNotification);
    portraitButton.setButtonText (video.portrait.isEmpty() ? TRANS ("Choose a Character...") : video.portrait.name);
    facesButton.setEnabled (kept != nullptr);

    drawPreview();
    resized();
}

void QuickVideoComponent::drawPreview()
{
    model::Song copy (song.state.createCopy());
    model::putQuickVideo (copy, video, nullptr);
    const auto scene = visual::VisualScene::build (copy, nullptr);

    previewView.image = juce::Image (juce::Image::RGB, scene.size.width / 2, scene.size.height / 2, true);
    juce::Graphics g (previewView.image);
    visual::renderFrame (g, previewView.image.getBounds().toFloat(), scene, visual::getPreviewTime (scene), cache);
    previewView.repaint();
}

bool QuickVideoComponent::takePicture (const juce::File& file)
{
    const auto kept = keepPicture (file);

    if (kept == juce::File())
    {
        showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Picture"), TRANS ("Could not read") + " " + appfiles::describe (file));
        return false;
    }

    video.picture = kept;
    refresh();
    return true;
}

void QuickVideoComponent::showPictureMenu()
{
    enum { fromPhotos = 1, fromFile, none };
    juce::PopupMenu menu;

    if (hasPhotosAndSharing)
        menu.addItem (fromPhotos, TRANS ("Choose from Photos..."));

    menu.addItem (fromFile, TRANS ("Choose a File..."));
    menu.addItem (none, TRANS ("No Picture"), video.picture != juce::File());

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (pictureButton), [safe = juce::Component::SafePointer (this)] (int chosen)
    {
        if (safe == nullptr)
            return;

        if (chosen == fromPhotos)
            choosePhoto (*safe, [safe] (juce::File photo)
            {
                if (safe != nullptr && photo != juce::File())
                    safe->takePicture (photo);

                photo.deleteFile();
            });
        else if (chosen == fromFile)
            safe->choosePictureFile();
        else if (chosen == none)
        {
            safe->video.picture = juce::File();
            safe->refresh();
        }
    });
}

void QuickVideoComponent::choosePictureFile()
{
    chooser = std::make_shared<juce::FileChooser> (TRANS ("Choose a Picture"), juce::File(), getPictureWildcard());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer (this)] (const juce::FileChooser& result)
    {
        if (const auto file = takeChosenFile (result.getURLResult()); safe != nullptr && file != juce::File())
            safe->takePicture (file);
    });
}

void QuickVideoComponent::pickColour()
{
    auto picker = std::make_unique<ColourPicker> (juce::Colour (video.colour), juce::Colour (video.colour));
    picker->onChange = [safe = juce::Component::SafePointer (this)] (juce::Colour chosen)
    {
        if (safe == nullptr)
            return;

        safe->video.colour = chosen.getARGB();
        safe->refresh();
    };
    juce::CallOutBox::launchAsynchronously (std::move (picker), swatch.getScreenBounds(), nullptr);
}

void QuickVideoComponent::showPortraitMenu()
{
    const auto* kept = portraits->find (video.portrait);
    portraitChooser.showMenu (portraitButton, kept != nullptr ? kept->id : juce::String(), [this] (const juce::String& id)
    {
        takePortrait (id);
        refresh();
    });
}

void QuickVideoComponent::takePortrait (const juce::String& id)
{
    const auto* kept = portraits->find (id);

    if (kept == nullptr)
    {
        video.portrait = {};
        return;
    }

    // Where it was last put, unless there was one here already.
    if (video.portrait.isEmpty())
    {
        video.portraitSize = kept->size;
        video.portraitAcross = kept->position;
        video.portraitDown = kept->down;
    }

    video.portrait = kept->getReference();
}

void QuickVideoComponent::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));
}

void QuickVideoComponent::resized()
{
    auto area = getLocalBounds().reduced (margin);
    auto buttons = area.removeFromBottom (rowHeight);
    area.removeFromBottom (gap);

    // Each as wide as its words need, all three on the narrowest phone too.
    const auto shared = juce::jmin (380, buttons.getWidth() - 2 * 8);
    cancelButton.setBounds (buttons.removeFromLeft (shared * 28 / 100));

    if (exportButton.isVisible())
    {
        exportButton.setBounds (buttons.removeFromRight (shared * 32 / 100));
        buttons.removeFromRight (8);
    }

    putButton.setBounds (buttons.removeFromRight (shared * 40 / 100));

    // The picture takes what the rows leave, but is never too small to judge.
    const int numRows = swatch.isVisible() ? 6 : 5;
    constexpr int noteHeight = 34;
    const auto rows = numRows * (rowHeight + gap) + noteHeight;
    const auto previewHeight = juce::jmax (smallestPreview, area.getHeight() - rows - gap);
    const auto height = previewHeight + gap + rows;

    viewport.setBounds (area);
    const auto width = area.getWidth() - (height > area.getHeight() ? viewport.getScrollBarThickness() : 0);
    content.setSize (width, height);

    auto inside = content.getLocalBounds();
    previewView.setBounds (inside.removeFromTop (previewHeight));
    inside.removeFromTop (gap);

    const auto row = [&inside] (juce::Label* label)
    {
        auto line = inside.removeFromTop (rowHeight);
        inside.removeFromTop (gap);
        const auto left = line.removeFromLeft (labelWidth);

        if (label != nullptr)
            label->setBounds (left);

        return line;
    };

    shapeSwitch.setBounds (row (&shapeLabel).withWidth (juce::jmin (VideoShapeSwitch::preferredWidth, width - labelWidth)));
    sourceBox.setBounds (row (&sourceLabel));
    lyricsButton.setBounds (row (nullptr));
    pictureButton.setBounds (row (&pictureLabel));

    if (swatch.isVisible())
        swatch.setBounds (row (&colourLabel));

    auto line = row (&portraitLabel);
    facesButton.setBounds (line.removeFromRight (84));
    line.removeFromRight (6);
    portraitButton.setBounds (line);
    note.setBounds (inside.removeFromTop (noteHeight));
}

} // namespace carve::app
