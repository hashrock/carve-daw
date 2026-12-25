#include "PortraitSettings.h"

#include "AppFiles.h"
#include "Fonts.h"
#include "PhotosAndSharing.h"
#include "TouchUi.h"
#include "base/JapaneseText.h"

namespace carve::app
{

namespace
{
    const juce::Colour backgroundColour { 0xff232327 };
    const juce::Colour textColour { 0xffd8d8dc };
    const juce::Colour dimTextColour { 0xff9a9aa4 };
    const juce::Colour warningColour { 0xffe0b050 };
    const juce::Colour cellColour { 0xff34343b };
    const juce::Colour outlineColour { 0xff4a4a52 };

    constexpr juce::int64 largestNote = 32 * 1024 * 1024;

    // Those shown here; the rest (.pdf, .html, .rtf) are another app's.
    bool isPlainNote (const juce::String& path)
    {
        return path.endsWithIgnoreCase (".txt") || path.endsWithIgnoreCase (".md");
    }
}

// One face, with the layer it is made by.
class PortraitSettings::Face : public juce::Button
{
public:
    explicit Face (const juce::String& name) : juce::Button (name) {}

    void set (juce::Image newPicture, const juce::String& layer)
    {
        picture = std::move (newPicture);
        layerName = layer;
        setTooltip (getName() + ": " + layer);
        repaint();
    }

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        auto area = getLocalBounds();
        g.setColour (cellColour.brighter (down ? 0.25f : highlighted ? 0.12f : 0.0f));
        g.fillRoundedRectangle (area.toFloat(), 4.0f);

        auto words = area.removeFromBottom (juce::jmin (32, area.getHeight() / 2)).reduced (4, 1);
        g.setFont (uiFont (fonts::small));
        g.setColour (textColour);
        g.drawText (getName(), words.removeFromTop (words.getHeight() / 2), juce::Justification::centred, true);
        g.setColour (dimTextColour);

        // Squeezed before it is cut: 口パク.あ and 口パク.い differ at the end.
        g.drawFittedText (layerName, words, juce::Justification::centred, 1, 0.6f);

        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (picture, area.reduced (2).toFloat(), juce::RectanglePlacement::centred);
    }

private:
    juce::Image picture;
    juce::String layerName;
};

// A readme, over the whole page.
class PortraitSettings::Reader : public juce::Component
{
public:
    Reader (const juce::String& name, const juce::String& words)
    {
        title.setText (name, juce::dontSendNotification);
        title.setFont (uiFont (fonts::normal));
        title.setColour (juce::Label::textColourId, textColour);
        text.setMultiLine (true);
        text.setReadOnly (true);
        text.setCaretVisible (false);
        text.setFont (juce::Font (uiFont (fonts::normal)));
        text.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff1b1b1f));
        text.setColour (juce::TextEditor::textColourId, textColour);
        text.setText (words, false);
        back.setButtonText (TRANS ("Back"));
        addAndMakeVisible (title);
        addAndMakeVisible (text);
        addAndMakeVisible (back);
    }

    void paint (juce::Graphics& g) override   { g.fillAll (backgroundColour); }

    void resized() override
    {
        auto area = getLocalBounds().reduced (14, 12);
        title.setBounds (area.removeFromTop (20));
        area.removeFromTop (6);
        back.setBounds (area.removeFromBottom (26).removeFromRight (96));
        area.removeFromBottom (8);
        text.setBounds (area);
    }

    juce::TextButton back;

private:
    juce::Label title;
    juce::TextEditor text;
};

PortraitSettings::PortraitSettings (const juce::String& portraitId, bool withPlace) : id (portraitId), hasPlace (withPlace)
{
    const auto style = [this] (juce::Label& label, juce::Colour colour, float height, const juce::String& words)
    {
        label.setFont (uiFont (height));
        label.setColour (juce::Label::textColourId, colour);
        label.setText (words, juce::dontSendNotification);
        addAndMakeVisible (label);
    };

    style (title, textColour, fonts::title, {});
    style (sizeLabel, dimTextColour, fonts::small, TRANS ("Size"));
    style (positionLabel, dimTextColour, fonts::small, TRANS ("Left and right"));
    style (creditLabel, dimTextColour, fonts::small, TRANS ("Credit"));
    style (facesLabel, dimTextColour, fonts::small, TRANS ("Click a face to change its layer"));
    style (noteLabel, warningColour, fonts::small, {});
    noteLabel.setJustificationType (juce::Justification::topLeft);

    if (isTouchUi)
        facesLabel.setText (TRANS ("Tap a face to change its layer"), juce::dontSendNotification);

    for (auto* slider : { &sizeSlider, &positionSlider })
    {
        slider->setSliderStyle (juce::Slider::LinearHorizontal);
        slider->setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        slider->onValueChange = [this] { portraits->setPlace (id, (float) sizeSlider.getValue(), (float) positionSlider.getValue()); };
        addAndMakeVisible (slider);
    }

    sizeSlider.setRange (model::VisualLook::smallestPortrait, model::VisualLook::largestPortrait);
    sizeSlider.setDoubleClickReturnValue (true, model::VisualLook::defaultPortraitSize);
    sizeSlider.setSkewFactorFromMidPoint (0.9);
    positionSlider.setRange (0.0, 1.0);
    positionSlider.setDoubleClickReturnValue (true, 0.5);

    creditEditor.setTooltip (TRANS ("Whom to name beside the video, as the character's terms ask. It can be copied once the video is written"));
    creditEditor.setFont (juce::Font (uiFont (fonts::normal)));
    creditEditor.onTextChange = [this] { portraits->setCredit (id, creditEditor.getText()); };
    creditEditor.onReturnKey = [this] { doneButton.grabKeyboardFocus(); };
    addAndMakeVisible (creditEditor);

    notesButton.setButtonText (TRANS ("Readme and Terms..."));
    notesButton.onClick = [this] { showNotes(); };
    addAndMakeVisible (notesButton);

    doneButton.setButtonText (TRANS ("Done"));
    doneButton.onClick = [this]
    {
        if (onDone != nullptr)
            onDone();
    };
    addAndMakeVisible (doneButton);

    for (int i = 0; i < numFaces; ++i)
    {
        faces[(size_t) i] = std::make_unique<Face> (getFaceName (i));
        faces[(size_t) i]->onClick = [this, i] { showLayerMenu (i); };
        addAndMakeVisible (*faces[(size_t) i]);
    }

    for (juce::Component* c : std::initializer_list<juce::Component*> { &sizeLabel, &sizeSlider, &positionLabel, &positionSlider })
        c->setVisible (hasPlace);

    portraits->addListener (this);
    portraits->want (id);
    refresh();
}

PortraitSettings::~PortraitSettings()
{
    portraits->removeListener (this);
}

juce::String PortraitSettings::getFaceName (int face)
{
    switch (face)
    {
        case 0:  return TRANS ("Mouth: a");
        case 1:  return TRANS ("Mouth: i");
        case 2:  return TRANS ("Mouth: u");
        case 3:  return TRANS ("Mouth: e");
        case 4:  return TRANS ("Mouth: o");
        case 5:  return TRANS ("Mouth shut");
        case 6:  return TRANS ("Eyes open");
        default: return TRANS ("Eyes shut");
    }
}

int& PortraitSettings::partOf (visual::PortraitLook& look, int face)
{
    if (face < visual::numMouthShapes)
        return look.mouths[(size_t) face];

    return face == visual::numMouthShapes ? look.eyesOpen : look.eyesClosed;
}

void PortraitSettings::setFrame (juce::Image image)
{
    frame = std::move (image);
    frameIsVideo = true;
    repaint (frameBounds.expanded (2));
}

void PortraitSettings::refresh()
{
    const auto* chosen = portraits->find (id);
    const auto* opened = portraits->getOpened (id);
    const bool ready = chosen != nullptr && opened != nullptr;

    for (auto* c : std::initializer_list<juce::Component*> { &sizeSlider, &positionSlider, &creditEditor })
        c->setEnabled (ready);

    notesButton.setEnabled (ready && ! opened->notes.empty());

    for (auto& face : faces)
        face->setEnabled (ready);

    if (chosen != nullptr)
        title.setText (chosen->name, juce::dontSendNotification);

    if (! ready)
    {
        noteLabel.setText (portraits->getProblem (id), juce::dontSendNotification);
        return;
    }

    const auto* drawing = opened->drawing.get();
    const auto picture = opened->picture;

    sizeSlider.setValue (chosen->size, juce::dontSendNotification);
    positionSlider.setValue (chosen->position, juce::dontSendNotification);

    if (creditEditor.getText() != chosen->credit)
        creditEditor.setText (chosen->credit, false);

    noteLabel.setText (! chosen->look.hasMouth() ? TRANS ("No mouths were found by their names. Choose a layer for each.")
                           : opened->approximate ? TRANS ("Some effects in this drawing are left out, so it may look a little different.")
                                                      : juce::String(),
                       juce::dontSendNotification);

    if (std::exchange (shown, picture) == picture)
        return;

    if (! frameIsVideo)
    {
        frame = picture->at (visual::MouthShape::closed, false);
        repaint (frameBounds.expanded (2));
    }

    // Around what moves, which is the face; all of the figure when nothing does.
    const juce::Rectangle<int> whole (picture->getWidth(), picture->getHeight());
    const auto moving = picture->getMovingArea();
    const auto side = juce::roundToInt (1.25f * (float) juce::jmax (moving.getWidth(), moving.getHeight()));
    const auto around = moving.isEmpty() ? whole : moving.withSizeKeepingCentre (side, side).getIntersection (whole);

    // No more pixels than are seen: each face is a copy of the figure.
    constexpr int facePixels = 220;
    const auto small = picture->shrunkTo (juce::jmax (1, picture->getHeight() * facePixels / juce::jmax (1, around.getHeight())));
    const auto scale = (float) small.getHeight() / (float) picture->getHeight();
    const auto area = (around.toFloat() * scale).getSmallestIntegerContainer()
                          .getIntersection ({ small.getWidth(), small.getHeight() });
    auto look = chosen->look;

    for (int i = 0; i < numFaces; ++i)
    {
        const auto mouth = i < visual::numMouthShapes ? (visual::MouthShape) i : visual::MouthShape::closed;
        const auto part = partOf (look, i);
        faces[(size_t) i]->set (small.at (mouth, i == numFaces - 1).getClippedImage (area).createCopy(),
                                juce::isPositiveAndBelow (part, (int) drawing->getParts().size())
                                    ? visual::guess::plainName (drawing->getParts()[(size_t) part].name)
                                    : TRANS ("(none)"));
    }
}

juce::PopupMenu PortraitSettings::buildLayerMenu (int face) const
{
    const auto* chosen = portraits->find (id);
    const auto* opened = portraits->getOpened (id);

    if (chosen == nullptr || opened == nullptr)
        return {};

    const auto* drawing = opened->drawing.get();
    const auto& parts = drawing->getParts();
    std::vector<std::vector<int>> inside (parts.size() + 1);   // [0]: at the top

    // The front ones first, as drawing apps list them.
    for (int i = (int) parts.size(); --i >= 0;)
        inside[(size_t) (parts[(size_t) i].parent + 1)].push_back (i);

    auto look = chosen->look;
    const auto current = partOf (look, face);
    const auto idOf = [] (int part) { return part + firstLayerId; };
    const auto nameOf = [&parts] (int part) { return visual::guess::plainName (parts[(size_t) part].name); };
    const bool inLayers = chosen->source.kind == visual::PortraitSource::Kind::layers;

    juce::PopupMenu menu;
    menu.addSectionHeader (getFaceName (face));
    menu.addItem (idOf (-1), TRANS ("(none)"), true, current < 0);
    menu.addSeparator();

    const auto& guessed = drawing->getGuess();
    const auto group = face < visual::numMouthShapes ? guessed.mouthGroup : guessed.eyeGroup;

    if (juce::isPositiveAndBelow (group, (int) parts.size()))
        for (const auto part : inside[(size_t) group + 1])
            if (inLayers || ! parts[(size_t) part].isGroup)
                menu.addItem (idOf (part), nameOf (part), true, part == current);

    // A drawing's mouths may be anywhere in it; a folder's are in its folder.
    if (inLayers)
    {
        const std::function<juce::PopupMenu (int, int)> tree = [&] (int parent, int depth)
        {
            juce::PopupMenu level;

            if (parent >= 0)
            {
                level.addItem (idOf (parent), TRANS ("All of <group>").replace ("<group>", nameOf (parent)), true, parent == current);
                level.addSeparator();
            }

            for (const auto part : inside[(size_t) (parent + 1)])
            {
                if (parts[(size_t) part].isGroup && depth < 16)
                    level.addSubMenu (nameOf (part), tree (part, depth + 1));
                else
                    level.addItem (idOf (part), nameOf (part), true, part == current);
            }

            return level;
        };

        menu.addSeparator();
        menu.addSubMenu (TRANS ("Other layers"), tree (-1, 0));
    }

    return menu;
}

void PortraitSettings::showLayerMenu (int face)
{
    if (portraits->find (id) == nullptr)
        return;

    showMenuForThisPlatform (buildLayerMenu (face), juce::PopupMenu::Options().withTargetComponent (*faces[(size_t) face]),
                             [safe = juce::Component::SafePointer (this), face] (int result)
    {
        if (safe == nullptr || result <= 0)
            return;

        if (const auto* now = safe->portraits->find (safe->id))
        {
            auto changedLook = now->look;
            partOf (changedLook, face) = result - firstLayerId;
            safe->portraits->setLook (safe->id, changedLook);
        }
    });
}

void PortraitSettings::showNotes()
{
    const auto* opened = portraits->getOpened (id);

    if (opened == nullptr)
        return;

    const auto notes = opened->notes;

    if (notes.size() == 1)
    {
        openNote (notes.front());
        return;
    }

    juce::PopupMenu menu;

    for (size_t i = 0; i < notes.size(); ++i)
        menu.addItem ((int) i + 1, zip::partsOf (notes[i].path).joinIntoString (" / "));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (notesButton),
                        [safe = juce::Component::SafePointer (this), notes] (int result)
    {
        if (safe != nullptr && juce::isPositiveAndNotGreaterThan (result, (int) notes.size()) && result > 0)
            safe->openNote (notes[(size_t) result - 1]);
    });
}

void PortraitSettings::openNote (const zip::Entry& note)
{
    const auto* chosen = portraits->find (id);

    if (chosen == nullptr)
        return;

    const auto name = zip::partsOf (note.path).joinIntoString ("/").fromLastOccurrenceOf ("/", false, false);
    const auto bytes = zip::readEntry (chosen->file, note, largestNote);

    if (isPlainNote (note.path) || ! bytes)
    {
        reader = std::make_unique<Reader> (name, bytes ? text::decode (bytes->getData(), bytes->getSize())
                                                       : TRANS ("Could not read") + " " + name);
        reader->back.onClick = [this]
        {
            // After the click is over: the button is in what goes.
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer (this)]
            {
                if (safe != nullptr)
                    safe->reader.reset();
            });
        };
        addAndMakeVisible (*reader);
        reader->setBounds (getLocalBounds());
        return;
    }

    // Left in the temporary folder: there is no knowing when the other app is
    // done with it.
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Carve Portrait Notes");
    const auto file = folder.getChildFile (juce::File::createLegalFileName (name));

    if (folder.createDirectory().failed() || ! file.replaceWithData (bytes->getData(), bytes->getSize()))
        return;

    if (hasPhotosAndSharing)
        shareFile (notesButton, file);
    else
        file.startAsProcess();
}

void PortraitSettings::paint (juce::Graphics& g)
{
    g.fillAll (backgroundColour);

    if (frame.isValid() && ! frameBounds.isEmpty())
    {
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (frame, frameBounds.toFloat(), juce::RectanglePlacement::centred);
        g.setColour (outlineColour);
        g.drawRect (frameBounds.expanded (1));
    }
}

void PortraitSettings::resized()
{
    if (reader != nullptr)
        reader->setBounds (getLocalBounds());

    auto area = getLocalBounds().reduced (14, 12);

    // No wider than it is of use, on an iPad's whole screen.
    area = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), 640), area.getHeight());

    title.setBounds (area.removeFromTop (20));
    area.removeFromTop (6);

    auto buttons = area.removeFromBottom (26);
    doneButton.setBounds (buttons.removeFromRight (96));
    area.removeFromBottom (6);
    noteLabel.setBounds (area.removeFromBottom (30));
    area.removeFromBottom (2);

    // Two rows of four faces, and the video and its settings over them.
    constexpr int settingsHeight = 158, gap = 6;
    const auto cellWidth = (area.getWidth() - 3 * gap) / 4;
    const auto cellHeight = juce::jmin (cellWidth + 32, (area.getHeight() - settingsHeight - 20 - 6 - gap) / 2);

    for (int row = 2; --row >= 0;)
    {
        auto line = area.removeFromBottom (cellHeight);

        for (int i = 0; i < 4; ++i)
        {
            faces[(size_t) (row * 4 + i)]->setBounds (line.removeFromLeft (cellWidth));
            line.removeFromLeft (gap);
        }

        if (row > 0)
            area.removeFromBottom (gap);
    }

    facesLabel.setBounds (area.removeFromBottom (20));
    area.removeFromBottom (6);

    const auto frameHeight = juce::jmin (area.getHeight(), area.getWidth() * 7 / 10);
    frameBounds = area.removeFromLeft (frameHeight * 9 / 16).withHeight (frameHeight).reduced (1);
    area.removeFromLeft (10);

    auto settings = area.removeFromTop (settingsHeight);

    for (auto [label, slider] : { std::pair (&sizeLabel, &sizeSlider), std::pair (&positionLabel, &positionSlider) })
    {
        if (! hasPlace)
            break;

        label->setBounds (settings.removeFromTop (14));
        slider->setBounds (settings.removeFromTop (24));
        settings.removeFromTop (2);
    }

    creditLabel.setBounds (settings.removeFromTop (14));
    settings.removeFromTop (2);
    creditEditor.setBounds (settings.removeFromTop (24));
    settings.removeFromTop (8);
    notesButton.setBounds (settings.removeFromTop (26));
}

} // namespace carve::app
