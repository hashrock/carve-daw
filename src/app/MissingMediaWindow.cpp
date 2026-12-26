#include "MissingMediaWindow.h"
#include "Fonts.h"
#include "ChosenFile.h"
#include "AppFiles.h"
#include "SandboxAccess.h"

namespace carve::app
{

namespace
{
    constexpr int rowHeight = 44;
    constexpr int maxVisibleRows = 8;
    constexpr int windowWidth = 560;

    // How tall the note under the header has to be for all of it to show at
    // the window's width: it is one line in English and two in Japanese, and
    // a label too short for its text cuts it off with "...". Measured the way
    // the label draws it (drawFittedText), so the lines break where its do.
    int heightForAllOf (const juce::Label& label)
    {
        const auto border = label.getBorderSize();
        const auto width = windowWidth - 2 * 12 - border.getLeftAndRight();
        const auto font = label.getFont();

        juce::GlyphArrangement glyphs;
        glyphs.addFittedText (font, label.getText(), 0.0f, 0.0f, (float) width, 1000.0f,
                              juce::Justification::topLeft, 1000, label.getMinimumHorizontalScale());

        const auto lines = juce::jmax (1, juce::roundToInt (glyphs.getBoundingBox (0, -1, true).getHeight() / font.getHeight()));
        return juce::jmax (18, (int) std::ceil ((float) lines * font.getHeight()) + border.getTopAndBottom());
    }
} // namespace

MissingMediaComponent::Row::Row (MissingMediaComponent& owner, juce::ValueTree n)
    : node (std::move (n))
{
    const auto portrait = model::VisualLook (node).getPortrait();
    nameLabel.setText (portrait.isEmpty() ? model::FileRef::getFileName (node) : portrait.fileName, juce::dontSendNotification);
    nameLabel.setFont (uiFont (fonts::normal, juce::Font::bold));
    nameLabel.setColour (juce::Label::textColourId, juce::Colours::white);

    // Where the song last saw it: the folder is the clue to where it went.
    const auto file = model::FileRef::getFile (node);
    pathLabel.setText (! portrait.isEmpty() ? TRANS ("Character") + ": " + portrait.name
                       : file != juce::File() ? file.getParentDirectory().getFullPathName()
                                            : node[model::ids::relPath].toString(),
                       juce::dontSendNotification);
    pathLabel.setFont (uiFont (fonts::small));
    pathLabel.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));
    pathLabel.setMinimumHorizontalScale (0.5f);

    locateButton.onClick = [this, &owner] { owner.locate (*this); };

    addAndMakeVisible (nameLabel);
    addAndMakeVisible (pathLabel);
    addAndMakeVisible (locateButton);
}

void MissingMediaComponent::Row::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff2b2b30));
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
}

void MissingMediaComponent::Row::resized()
{
    auto area = getLocalBounds().reduced (8, 4);
    locateButton.setBounds (area.removeFromRight (84).withSizeKeepingCentre (84, 24));
    area.removeFromRight (8);
    nameLabel.setBounds (area.removeFromTop (18));
    pathLabel.setBounds (area);
}

MissingMediaComponent::MissingMediaComponent (model::Song s, std::function<void()> done)
    : song (std::move (s)), onDone (std::move (done))
{
    header.setFont (uiFont (fonts::title, juce::Font::bold));
    header.setColour (juce::Label::textColourId, juce::Colours::white);

    note.setText (appfiles::canChooseFolders ? TRANS ("Locate each file, or search a folder for all of them by name. "
                                                      "The song plays without them until they are found.")
                                             : TRANS ("Locate each file. The song plays without them until they are found."),
                  juce::dontSendNotification);
    note.setFont (uiFont (fonts::small));
    note.setColour (juce::Label::textColourId, juce::Colour (0xff8a8a94));

    viewport.setViewedComponent (&rowHolder, false);
    viewport.setScrollBarsShown (true, false);

    // The way out of this window that fixes the most at once.
    setButtonRole (searchButton, ButtonRole::primary);
    searchButton.onClick = [this] { searchInFolder(); };
    ignoreButton.onClick = [this] { if (onDone) onDone(); };

    for (auto* c : std::initializer_list<juce::Component*> { &header, &note, &viewport, &searchButton, &ignoreButton })
        addAndMakeVisible (c);

    searchButton.setVisible (appfiles::canChooseFolders);

    portraits->addListener (this);
    refresh();
}

MissingMediaComponent::~MissingMediaComponent()
{
    portraits->removeListener (this);
}

void MissingMediaComponent::refreshOrFinish()
{
    refresh();

    // Not while one just found is still being read in.
    if (rows.empty() && ! portraits->isLoading() && onDone)
        onDone();
}

void MissingMediaComponent::refresh()
{
    rows.clear();
    rowHolder.removeAllChildren();

    auto missing = song.findMissingMedia();

    for (const auto& clip : portraits->findMissing (song))
        missing.push_back (clip.state);

    // Rebuilt rather than kept: a relink through either button can resolve
    // several rows at once (two placements of one file), and the list is
    // short enough that keeping it in step by hand would only add ways to
    // be wrong.
    for (const auto& node : missing)
    {
        auto row = std::make_unique<Row> (*this, node);
        rowHolder.addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }

    header.setText ((missing.size() == 1 ? TRANS ("<n> file could not be found")
                                         : TRANS ("<n> files could not be found"))
                        .replace ("<n>", juce::String (missing.size())),
                    juce::dontSendNotification);

    // Sized to the list, up to a screenful: the owner's window wraps this
    // component, so a change here moves the window's bottom edge.
    const auto visibleRows = juce::jlimit (1, maxVisibleRows, (int) rows.size());
    setSize (windowWidth, 12 + 22 + heightForAllOf (note) + 10 + visibleRows * rowHeight + 10 + 26 + 12);
    resized();
}

void MissingMediaComponent::locate (Row& row)
{
    const auto node = row.node;

    if (const auto portrait = model::VisualLook (node).getPortrait(); ! portrait.isEmpty())
    {
        portraitChooser.locate (*this, song, portrait);
        return;
    }

    const auto name = model::FileRef::getFileName (node);
    const auto extension = name.fromLastOccurrenceOf (".", true, false);

    chooser = std::make_shared<FileChooser> (TRANS ("Locate <name>").replace ("<name>", name),
                                                   model::FileRef::getFile (node).getParentDirectory(),
                                                   extension.isNotEmpty() ? "*" + extension : "*");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer (this), node] (const juce::FileChooser& fc)
    {
        const auto file = takeChosenFile (fc.getURLResult());

        if (safe == nullptr || file == juce::File())
            return;

        // Not undoable: this is the load being finished, not an edit of the
        // song, and the same choice resolveMediaPaths makes.
        model::FileRef::setFile (node, file, nullptr);
        safe->refreshOrFinish();
    });
}

void MissingMediaComponent::searchInFolder()
{
    chooser = std::make_shared<FileChooser> (TRANS ("Search for missing files in..."), juce::File());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer (this)] (const juce::FileChooser& fc)
    {
        const auto folder = takeChosenFile (fc.getURLResult());

        if (safe == nullptr || folder == juce::File())
            return;

        // The whole folder, not only what is found in it now: whatever is
        // still missing may turn up here later.
        sandbox::rememberAccess (folder);
        safe->song.relinkMissingMedia (folder, nullptr);
        safe->refreshOrFinish();
        safe->portraits->findInFolder (safe->song, folder, false, {});
    });
}

void MissingMediaComponent::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));

    // A frame around the list so it reads as one, with the rows separated
    // inside it.
    g.setColour (juce::Colour (0xff3a3a40));
    g.drawRect (viewport.getBounds().expanded (1));
}

void MissingMediaComponent::resized()
{
    auto area = getLocalBounds().reduced (12);

    header.setBounds (area.removeFromTop (22));
    note.setBounds (area.removeFromTop (heightForAllOf (note)));
    area.removeFromTop (10);

    auto footer = area.removeFromBottom (26);
    area.removeFromBottom (10);

    ignoreButton.setBounds (footer.removeFromRight (80));
    footer.removeFromRight (8);
    searchButton.setBounds (footer.removeFromRight (140));

    viewport.setBounds (area);

    const auto rowWidth = viewport.getMaximumVisibleWidth();
    rowHolder.setSize (rowWidth, (int) rows.size() * rowHeight);

    int y = 0;

    for (auto& row : rows)
    {
        row->setBounds (0, y, rowWidth, rowHeight);
        y += rowHeight;
    }
}

} // namespace carve::app
