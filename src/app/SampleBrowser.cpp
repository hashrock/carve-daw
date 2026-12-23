#include "SampleBrowser.h"
#include "AppSettings.h"
#include "FactoryContent.h"
#include "Fonts.h"
#include "KeyNames.h"
#include "ChosenFile.h"
#include "SandboxAccess.h"
#include "visual/MediaCache.h"
#include "visual/VisualRenderer.h"

namespace carve::app
{

namespace
{
    const juce::Colour panelColour   (0xff1c1c20);
    const juce::Colour headerColour  (0xff26262c);
    const juce::Colour lineColour    (0xff3a3a40);
    const juce::Colour textColour    (0xffd8d8de);
    const juce::Colour dimColour     (0xff8a8a94);
    const juce::Colour selectColour  (0xff35608a);

    // Below this a press is a click, not the start of a drag: the same
    // allowance JUCE's own drag-and-drop uses.
    constexpr int dragThreshold = 5;
} // namespace

//==============================================================================
// SamplePreviewPlayer

SamplePreviewPlayer::SamplePreviewPlayer (juce::AudioDeviceManager& devicesToUse)
    : devices (devicesToUse)
{
    readThread.startThread();
    player.setSource (&transport);
    devices.addAudioCallback (&player);
}

SamplePreviewPlayer::~SamplePreviewPlayer()
{
    devices.removeAudioCallback (&player);
    player.setSource (nullptr);
    transport.setSource (nullptr);
    readerSource.reset();
    readThread.stopThread (1000);
}

bool SamplePreviewPlayer::play (const juce::File& file)
{
    stop();

    std::unique_ptr<juce::AudioFormatReader> reader (
        formats->readers.createReaderFor (file));

    if (reader == nullptr)
        return false;

    const auto sampleRate = reader->sampleRate;
    readerSource = std::make_unique<juce::AudioFormatReaderSource> (reader.release(), true);

    // Read ahead on the thread: a long file previewed straight off the disk
    // would glitch on the audio thread. The rate is the file's, so a 48k
    // sample previews at pitch on a 44.1k device.
    transport.setSource (readerSource.get(), 32768, &readThread, sampleRate);
    transport.setGain (0.8f);   // samples are recorded hot; this is an audition, not a mix
    transport.setPosition (0.0);
    transport.start();
    return true;
}

void SamplePreviewPlayer::stop()
{
    transport.stop();
    transport.setSource (nullptr);
    readerSource.reset();
}

bool SamplePreviewPlayer::isPlaying() const
{
    return transport.isPlaying();
}

//==============================================================================
// BrowserList

void BrowserList::setEntries (std::vector<Entry> newEntries)
{
    // Keep the selection on the same files across a rescan, so a folder that
    // gained a file under the pointer does not lose the row being auditioned.
    const auto focusedFile = focusedRow >= 0 && focusedRow < (int) entries.size()
                                 ? entries[(size_t) focusedRow].file : juce::File();
    auto selectedFiles = getSelectedFiles();

    entries = std::move (newEntries);
    thumbnails.clear();   // a rescan is when a picture may have been redrawn
    selectedRows.clear();
    focusedRow = -1;

    for (int i = 0; i < (int) entries.size(); ++i)
    {
        const auto& file = entries[(size_t) i].file;

        if (std::find (selectedFiles.begin(), selectedFiles.end(), file) != selectedFiles.end())
            selectedRows.push_back (i);

        if (file == focusedFile)
            focusedRow = i;
    }

    repaint();
}

const BrowserList::Entry* BrowserList::getEntry (int row) const
{
    if (row >= 0 && row < (int) entries.size())
        return &entries[(size_t) row];

    return nullptr;
}

std::vector<juce::File> BrowserList::getSelectedFiles() const
{
    std::vector<juce::File> files;

    for (int row : selectedRows)
        if (auto* entry = getEntry (row))
            files.push_back (entry->file);

    return files;
}

int BrowserList::getContentHeight() const
{
    return (int) entries.size() * rowHeight;
}

bool BrowserList::isSelected (int row) const
{
    return std::binary_search (selectedRows.begin(), selectedRows.end(), row);
}

juce::Rectangle<int> BrowserList::rowBounds (int row) const
{
    return { 0, row * rowHeight, getWidth(), rowHeight };
}

int BrowserList::rowAt (juce::Point<int> position) const
{
    const int row = position.y / rowHeight;
    return position.y >= 0 && row < (int) entries.size() ? row : -1;
}

void BrowserList::selectRow (int row, bool notify)
{
    selectedRows.clear();

    if (getEntry (row) != nullptr)
        selectedRows.push_back (row);

    focusRow (row, notify);
}

void BrowserList::focusRow (int row, bool notify)
{
    focusedRow = getEntry (row) != nullptr ? row : -1;
    ensureRowVisible (focusedRow);
    repaint();

    if (notify && focusedRow >= 0 && onRowFocused)
        onRowFocused (focusedRow);
}

void BrowserList::ensureRowVisible (int row)
{
    auto* viewport = findParentComponentOfClass<juce::Viewport>();

    if (viewport == nullptr || getEntry (row) == nullptr)
        return;

    const auto bounds = rowBounds (row);
    const auto view = viewport->getViewArea();

    if (bounds.getY() < view.getY())
        viewport->setViewPosition (view.getX(), bounds.getY());
    else if (bounds.getBottom() > view.getBottom())
        viewport->setViewPosition (view.getX(), bounds.getBottom() - view.getHeight());
}

void BrowserList::paint (juce::Graphics& g)
{
    g.fillAll (panelColour);

    if (entries.empty())
    {
        g.setColour (dimColour);
        g.setFont (uiFont (fonts::small));
        g.drawFittedText (emptyText, getLocalBounds().reduced (10, 4),
                          juce::Justification::centred, 3);
        return;
    }

    const auto clip = g.getClipBounds();

    for (int row = 0; row < (int) entries.size(); ++row)
    {
        const auto bounds = rowBounds (row);

        if (! bounds.intersects (clip))
            continue;

        const auto& entry = entries[(size_t) row];
        const bool selected = isSelected (row);

        if (selected)
        {
            g.setColour (selectColour.withAlpha (hasKeyboardFocus (true) ? 1.0f : 0.6f));
            g.fillRect (bounds);
        }
        else if (row == focusedRow)
        {
            g.setColour (juce::Colours::white.withAlpha (0.05f));
            g.fillRect (bounds);
        }

        auto area = bounds.reduced (8, 0);

        if (! entry.isFolder && visual::MediaCache::isSupported (entry.file))
        {
            // 16:9 at the row's height, the picture fitted inside.
            const auto box = area.removeFromLeft (30).toFloat().withSizeKeepingCentre (30.0f, 17.0f);
            g.setColour (juce::Colours::black);
            g.fillRect (box);

            if (const auto thumb = thumbnailFor (entry.file); thumb.isValid())
                g.drawImage (thumb, box, juce::RectanglePlacement::centred);
        }
        else
        {
            const auto iconSize = 12.0f;
            const auto iconArea = area.removeFromLeft (16).toFloat()
                                      .withSizeKeepingCentre (iconSize, iconSize);

            // Folders carry the accent so they read as places to go; files stay
            // quiet, since a folder of one-shots is a wall of them.
            g.setColour (entry.isFolder ? palette::strongAccent().withAlpha (0.85f) : dimColour);
            g.fillPath (icons::make (entry.isFolder ? Icon::folder : Icon::audioFile, iconArea));
        }

        area.removeFromLeft (6);
        g.setColour (selected ? juce::Colours::white : textColour);
        g.setFont (uiFont (fonts::small));
        g.drawText (entry.name.isNotEmpty() ? entry.name : entry.file.getFileName(),
                    area, juce::Justification::centredLeft, true);
    }

    if (getEntry (dividerAfterRow) != nullptr && dividerAfterRow < (int) entries.size() - 1)
    {
        g.setColour (lineColour);
        g.fillRect (rowBounds (dividerAfterRow).removeFromBottom (1).reduced (8, 0));
    }
}

juce::Image BrowserList::thumbnailFor (const juce::File& file)
{
    const auto key = file.getFullPathName();

    if (const auto found = thumbnails.find (key); found != thumbnails.end())
        return found->second;

    // Small enough that a folder of them costs little; twice the box for a
    // Retina screen.
    auto image = visual::getThumbnail (visual::getSharedMediaCache(), file);

    if (image.isValid())
    {
        const auto scale = juce::jmin (60.0f / (float) image.getWidth(), 34.0f / (float) image.getHeight(), 1.0f);
        image = image.rescaled (juce::jmax (1, juce::roundToInt ((float) image.getWidth() * scale)),
                                juce::jmax (1, juce::roundToInt ((float) image.getHeight() * scale)),
                                juce::Graphics::mediumResamplingQuality);
    }

    thumbnails[key] = image;
    return image;
}

void BrowserList::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    dragStarted = false;
    collapseOnMouseUp = false;

    const int row = rowAt (e.getPosition());

    if (row < 0)
    {
        if (! e.mods.isAnyModifierKeyDown() || e.mods.isPopupMenu())
        {
            selectedRows.clear();
            repaint();
        }

        // The empty part of the list: a menu about the folder itself.
        if (e.mods.isPopupMenu() && onRowMenu)
            onRowMenu (-1, localAreaToGlobal (juce::Rectangle<int> (e.x, e.y, 1, 1)));

        return;
    }

    if (e.mods.isPopupMenu())
    {
        // The row under the pointer is what the menu is about; a selection
        // it is not part of is left alone only when it includes the row.
        if (! isSelected (row))
            selectRow (row, false);
        else
            focusRow (row, false);

        if (onRowMenu)
            onRowMenu (row, localAreaToGlobal (rowBounds (row)));

        return;
    }

    if (e.mods.isCommandDown())
    {
        // Toggle the row in and out of the selection.
        if (isSelected (row))
            selectedRows.erase (std::remove (selectedRows.begin(), selectedRows.end(), row),
                                selectedRows.end());
        else
            selectedRows.insert (std::upper_bound (selectedRows.begin(), selectedRows.end(), row), row);

        focusRow (row, isSelected (row));
        return;
    }

    if (e.mods.isShiftDown() && focusedRow >= 0)
    {
        // Everything between the anchor and here, the anchor staying put.
        selectedRows.clear();
        for (int i = juce::jmin (focusedRow, row); i <= juce::jmax (focusedRow, row); ++i)
            selectedRows.push_back (i);

        repaint();
        return;
    }

    if (isSelected (row) && selectedRows.size() > 1)
    {
        // A press on one of several selected rows might be the start of a
        // drag of all of them, so the selection is kept until the release
        // says it was only a click.
        collapseOnMouseUp = true;
        focusRow (row, true);
        return;
    }

    selectRow (row, true);
}

void BrowserList::mouseDrag (const juce::MouseEvent& e)
{
    if (! draggable || dragStarted || e.mods.isPopupMenu()
         || e.getDistanceFromDragStart() < dragThreshold)
        return;

    const int row = rowAt (e.getMouseDownPosition());
    auto* entry = getEntry (row);

    if (entry == nullptr || entry->isFolder)
        return;

    // The rows being dragged: the whole selection when the press was on it,
    // the one row otherwise. Folders are left out -- no drop target takes one.
    juce::StringArray files;

    for (int selectedRow : isSelected (row) ? selectedRows : std::vector<int> { row })
        if (auto* selected = getEntry (selectedRow); selected != nullptr && ! selected->isFolder)
            files.add (selected->file.getFullPathName());

    if (files.isEmpty())
        return;

    dragStarted = true;
    collapseOnMouseUp = false;

    // An OS drag, not an in-process one: every drop target in the app takes
    // files the way the Finder hands them over, including the generator
    // window, which is a separate top-level window the in-process kind would
    // still reach but through targets the app does not have.
    juce::DragAndDropContainer::performExternalDragDropOfFiles (files, false, this);
}

void BrowserList::mouseUp (const juce::MouseEvent& e)
{
    if (collapseOnMouseUp && ! dragStarted && ! e.mouseWasDraggedSinceMouseDown())
        selectRow (rowAt (e.getMouseDownPosition()), false);

    collapseOnMouseUp = false;
    dragStarted = false;
}

void BrowserList::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int row = rowAt (e.getPosition());

    if (row >= 0 && onRowActivated)
        onRowActivated (row);
}

bool BrowserList::keyPressed (const juce::KeyPress& key)
{
    if (entries.empty())
        return false;

    auto step = [this] (int to)
    {
        selectRow (juce::jlimit (0, (int) entries.size() - 1, to), true);
        return true;
    };

    if (key == juce::KeyPress::upKey)
        return step (focusedRow < 0 ? 0 : focusedRow - 1);

    if (key == juce::KeyPress::downKey)
        return step (focusedRow < 0 ? 0 : focusedRow + 1);

    if (key == juce::KeyPress::homeKey)
        return step (0);

    if (key == juce::KeyPress::endKey)
        return step ((int) entries.size() - 1);

    if (key == juce::KeyPress::returnKey && focusedRow >= 0)
    {
        if (onRowActivated)
            onRowActivated (focusedRow);

        return true;
    }

    return false;
}

//==============================================================================
// SampleBrowser

SampleBrowser::SampleBrowser (juce::AudioDeviceManager& devices)
    : settings (createSettingsFile()),
      preview (devices)
{
    favouritesTitle.setText (TRANS ("Favorites"), juce::dontSendNotification);
    favouritesTitle.setColour (juce::Label::textColourId, dimColour);
    favouritesTitle.setFont (uiFont (fonts::small, juce::Font::bold));
    addAndMakeVisible (favouritesTitle);

    // Preview is a lit toggle like the transport's loop: on by default,
    // because a sample browser you cannot hear is a file list.
    previewButton.setFlat (true);
    previewButton.setClickingTogglesState (true);
    setAccentColour (previewButton, juce::TextButton::textColourOnId, palette::strongAccent);
    previewButton.setColour (juce::TextButton::textColourOffId, dimColour);
    previewButton.setTooltip (TRANS ("Preview files on click"));
    previewButton.onClick = [this]
    {
        settings->setValue ("preview", previewButton.getToggleState());

        if (! previewButton.getToggleState())
            preview.stop();
    };
    addAndMakeVisible (previewButton);

    addButton.setFlat (true);
    addButton.setTooltip (TRANS ("Add a folder to the favourites"));
    addButton.onClick = [this] { chooseFolderToAdd(); };
    addAndMakeVisible (addButton);

    putAwayButton.setFlat (true);
    putAwayButton.setTooltip (keynames::forPlatform (TRANS ("Put the browser away (<browser>)")));
    putAwayButton.setTitle (TRANS ("Put the browser away"));
    putAwayButton.onClick = [this] { if (onPutAway) onPutAway(); };
    addAndMakeVisible (putAwayButton);

    upButton.setFlat (true);
    upButton.setTooltip (TRANS ("Up a folder (Backspace)"));
    upButton.onClick = [this] { goUp(); };
    addAndMakeVisible (upButton);

    folderLabel.setColour (juce::Label::textColourId, textColour);
    folderLabel.setFont (uiFont (fonts::small));
    folderLabel.setMinimumHorizontalScale (1.0f);   // ellipsis, not squashed text
    addAndMakeVisible (folderLabel);

    // The star is the current folder's favourite state, and the way to
    // change it: lit while the folder is in the list above.
    starButton.setFlat (true);
    setAccentColour (starButton, juce::TextButton::textColourOnId, palette::strongAccent);
    starButton.setColour (juce::TextButton::textColourOffId, dimColour);
    starButton.setTooltip (TRANS ("Favourite this folder"));
    starButton.onClick = [this]
    {
        if (isFavourite (folder))
            removeFavourite (folder);
        else
            addFavourite (folder);
    };
    addAndMakeVisible (starButton);

    favouritesList.emptyText = "No favorites yet.\nPress + or drop a folder here.";
    favouritesList.onRowFocused = [this] (int row)
    {
        if (auto* entry = favouritesList.getEntry (row))
            setFolder (entry->file);
    };
    favouritesList.onRowActivated = favouritesList.onRowFocused;
    favouritesList.onRowMenu = [this] (int row, juce::Rectangle<int> area) { showFavouriteMenu (row, area); };

    folderList.draggable = true;
    folderList.onRowFocused = [this] (int row)
    {
        previewRow (row);
        updateLoadButton();
    };

    loadButton.setButtonText (TRANS ("Load into selected generator"));
    loadButton.onClick = [this]
    {
        if (auto* entry = folderList.getEntry (folderList.getFocusedRow()); entry != nullptr && ! entry->isFolder && onFileActivated)
            onFileActivated (entry->file);
    };
    addChildComponent (loadButton);
    loadButton.setVisible (isTouchUi);
    updateLoadButton();
    folderList.onRowActivated = [this] (int row)
    {
        auto* entry = folderList.getEntry (row);

        if (entry == nullptr)
            return;

        if (entry->isFolder)
            setFolder (entry->file);
        else if (onFileActivated)
            onFileActivated (entry->file);
    };
    folderList.onRowMenu = [this] (int row, juce::Rectangle<int> area) { showEntryMenu (row, area); };

    for (auto* viewport : { &favouritesViewport, &folderViewport })
    {
        viewport->setScrollBarsShown (true, false);
        viewport->setScrollBarThickness (scrollBarThickness (8));
        addAndMakeVisible (viewport);
    }

    favouritesViewport.setViewedComponent (&favouritesList, false);
    folderViewport.setViewedComponent (&folderList, false);

    // Enter and exit are delivered to the deepest component under the
    // pointer, which is one of the lists; listening to the children is how
    // the browser as a whole hears the pointer arrive and leave.
    addMouseListener (this, true);

    places = appPlaces();
    loadSettings();
    refreshFavourites();
    refreshFolder (true);

    startTimer (2000);
}

SampleBrowser::~SampleBrowser()
{
    stopTimer();
    removeMouseListener (this);
}

//==============================================================================
// Settings

std::unique_ptr<juce::PropertiesFile> SampleBrowser::createSettingsFile()
{
    // Its own file rather than a second handle on the mixer's: two
    // PropertiesFile objects on one path would each write the other's keys
    // back out stale. Same folder, so every setting the app has is in one
    // place (AppSettings.h).
    juce::PropertiesFile::Options options;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    options.millisecondsBeforeSaving = 500;

    return std::make_unique<juce::PropertiesFile> (
        AppSettings::getFolder().getChildFile ("browser.settings"),
        options);
}

void SampleBrowser::loadSettings()
{
    favourites.clear();

    if (auto xml = settings->getXmlValue ("favourites"))
        for (auto* child : xml->getChildIterator())
            if (juce::File file (child->getStringAttribute ("path")); file != juce::File())
            {
                // The factory kit, or the iPad's Documents, as another copy
                // of the app had them (see relocateIntoThisInstall).
                if (! file.isDirectory())
                    if (const auto moved = relocateIntoThisInstall (file); moved.isDirectory())
                        file = moved;

                favourites.push_back (file);
            }

    // The factory kit used to be seeded here as the first favourite, so a
    // first run found it at all. The places above the favourites show it
    // now; a list that still has it from then keeps it, as the user's.

    previewButton.setToggleState (settings->getBoolValue ("preview", true), juce::dontSendNotification);

    // The folder last looked at, then the first favourite, then the factory
    // kit -- a first run opens on something to hear, not on the music folder,
    // which on most machines is either empty or somebody's iTunes library --
    // then the music folder: whichever of them still exists.
    const juce::File remembered (settings->getValue ("folder"));

    if (remembered.isDirectory())
        folder = remembered;
    else if (! favourites.empty() && favourites.front().isDirectory())
        folder = favourites.front();
    else if (const auto drums = factoryDrumsFolder(); drums.isDirectory())
        folder = drums;
    else
        folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
}

void SampleBrowser::saveFavourites()
{
    juce::XmlElement xml ("FAVOURITES");

    for (const auto& file : favourites)
        xml.createNewChildElement ("FOLDER")->setAttribute ("path", file.getFullPathName());

    settings->setValue ("favourites", &xml);
}

bool SampleBrowser::wasShownLastSession() const
{
    return settings->getBoolValue ("visible", false);
}

void SampleBrowser::visibilityChanged()
{
    settings->setValue ("visible", isVisible());

    if (isVisible())
        refreshFolder (false);   // whatever changed on disk while it was hidden
    else
        preview.stop();
}

//==============================================================================
// Favourites

std::vector<browserplaces::Place> SampleBrowser::appPlaces()
{
    std::vector<browserplaces::Place> result;

    // The kit and whatever else ships with the app, inside the bundle.
    if (const auto content = factoryContentFolder(); content != juce::File())
        result.push_back ({ content, TRANS ("Factory Content"), true });

    // Where the Sound Library window installs its packs: deep in the
    // Library folder, which the Finder hides and the iPad has no way into.
    result.push_back ({ SoundLibrary::defaultRoot(), TRANS ("Sound Library"), true });

   #if JUCE_IOS
    // What the Files app shows as the app's own folder: where a sample
    // copied from AirDrop or another app lands, and the only folder an
    // iPad user can put things in without a picker.
    result.push_back ({ juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                        TRANS ("On My iPad"), true });
   #endif

    return result;
}

void SampleBrowser::setPlaces (std::vector<browserplaces::Place> newPlaces)
{
    places = std::move (newPlaces);
    refreshFavourites();
    updatePathRow();
}

bool SampleBrowser::isPlace (const juce::File& target) const
{
    return browserplaces::isBuiltIn (places, target);
}

bool SampleBrowser::isFavourite (const juce::File& target) const
{
    return std::find (favourites.begin(), favourites.end(), target) != favourites.end();
}

void SampleBrowser::addFavourite (const juce::File& target)
{
    // One of the app's places is listed already, and always.
    if (! target.isDirectory() || isFavourite (target) || isPlace (target))
        return;

    favourites.push_back (target);
    saveFavourites();
    refreshFavourites();
    updatePathRow();
}

void SampleBrowser::removeFavourite (const juce::File& target)
{
    favourites.erase (std::remove (favourites.begin(), favourites.end(), target), favourites.end());
    saveFavourites();
    refreshFavourites();
    updatePathRow();
}

void SampleBrowser::refreshFavourites()
{
    placeRows = browserplaces::rows (places, favourites);

    std::vector<BrowserList::Entry> entries;
    int lastPlace = -1;

    for (const auto& row : placeRows)
    {
        if (row.builtIn)
            lastPlace = (int) entries.size();

        entries.push_back ({ row.folder, true, row.name });
    }

    favouritesList.dividerAfterRow = lastPlace;
    favouritesList.setEntries (std::move (entries));

    // The current folder's row is the selected one, so the two panes agree.
    for (int i = 0; i < (int) placeRows.size(); ++i)
        if (placeRows[(size_t) i].folder == folder)
            favouritesList.selectRow (i, false);

    resized();   // the pane is as tall as its rows, so a change here moves the split
}

void SampleBrowser::chooseFolderToAdd()
{
    folderChooser = std::make_unique<juce::FileChooser> (TRANS ("Add a folder of samples"), folder);

    folderChooser->launchAsync (juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectDirectories,
                                [this] (const juce::FileChooser& chooser)
    {
        if (const auto chosen = takeChosenFile (chooser.getURLResult()); chosen.isDirectory())
        {
            sandbox::rememberAccess (chosen);
            addFavourite (chosen);
            setFolder (chosen);
        }
    });
}

void SampleBrowser::showFavouriteMenu (int row, juce::Rectangle<int> screenArea)
{
    auto* entry = favouritesList.getEntry (row);

    if (entry == nullptr)
        return;

    const auto target = entry->file;

    juce::PopupMenu menu;
    menu.addSectionHeader (entry->name.isNotEmpty() ? entry->name : target.getFileName());

    // The app's own places stay: there is nothing to remove them from.
    if (! isPlace (target))
        menu.addItem (1, TRANS ("Remove from favorites"));

    menu.addItem (2, TRANS ("Reveal in Finder"));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                        [this, target] (int result)
    {
        if (result == 1)
            removeFavourite (target);
        else if (result == 2)
            target.revealToUser();
    });
}

//==============================================================================
// The folder pane

bool SampleBrowser::isAudioFile (const juce::File& file) const
{
    // The engine's read formats by extension, so what is listed is what a
    // pad or the playlist will accept -- but not through canOpen, which also
    // says yes to MIDI files, and a .mid is not a sample.
    return formats->readers.findFormatForFileExtension (file.getFileExtension()) != nullptr;
}

std::vector<BrowserList::Entry> SampleBrowser::scanFolder (const juce::File& target) const
{
    std::vector<BrowserList::Entry> folders, files;

    if (! target.isDirectory())
        return {};

    for (const auto& child : target.findChildFiles (juce::File::findFilesAndDirectories, false))
    {
        if (child.isHidden())
            continue;

        if (child.isDirectory())
            folders.push_back ({ child, true, {} });
        else if (isAudioFile (child) || visual::MediaCache::isSupported (child))
            files.push_back ({ child, false, {} });
    }

    auto byName = [] (const BrowserList::Entry& a, const BrowserList::Entry& b)
    {
        return a.file.getFileName().compareNatural (b.file.getFileName()) < 0;
    };

    std::sort (folders.begin(), folders.end(), byName);
    std::sort (files.begin(), files.end(), byName);

    // Folders first, the way every browser lists them: the places to go
    // before the things to grab.
    folders.insert (folders.end(), files.begin(), files.end());
    return folders;
}

void SampleBrowser::setFolder (const juce::File& newFolder)
{
    if (newFolder == folder)
        return;

    preview.stop();
    folder = newFolder;
    settings->setValue ("folder", folder.getFullPathName());
    refreshFolder (true);
    refreshFavourites();   // reselects the row that is this folder, if any
    folderViewport.setViewPosition (0, 0);
}

void SampleBrowser::goUp()
{
    const auto parent = folder.getParentDirectory();

    if (parent != folder && parent.isDirectory())
        setFolder (parent);
}

void SampleBrowser::refreshFolder (bool force)
{
    auto entries = scanFolder (folder);

    if (! force && entries == folderList.getEntries())
        return;

    folderList.emptyText = folder.isDirectory() ? "No audio files here" : "Folder not found";
    folderList.setEntries (std::move (entries));
    updatePathRow();
    layoutLists();
    updateLoadButton();
}

void SampleBrowser::updatePathRow()
{
    // One of the app's places by the name the pane above gives it: the
    // factory content's folder is called Content, which says nothing.
    auto name = folder.getFileName().isNotEmpty() ? folder.getFileName() : folder.getFullPathName();

    for (const auto& place : places)
        if (place.folder == folder)
            name = place.getDisplayName();

    folderLabel.setText (name, juce::dontSendNotification);
    folderLabel.setTooltip (folder.getFullPathName());

    const auto parent = folder.getParentDirectory();
    upButton.setEnabled (parent != folder && parent.isDirectory());
    // One of the app's places is as good as a favourite already, and
    // cannot stop being one: lit, and nothing to press.
    starButton.setEnabled (folder.isDirectory() && ! isPlace (folder));
    starButton.setToggleState (isFavourite (folder) || isPlace (folder), juce::dontSendNotification);
}

void SampleBrowser::timerCallback()
{
    // A folder being filled from the Finder or a render shows up without a
    // reload; setEntries keeps the selection when nothing moved.
    if (isShowing())
        refreshFolder (false);
}

void SampleBrowser::previewRow (int row)
{
    auto* entry = folderList.getEntry (row);

    if (entry == nullptr || entry->isFolder || ! isAudioFile (entry->file) || ! previewButton.getToggleState())
    {
        preview.stop();
        return;
    }

    preview.play (entry->file);
}

void SampleBrowser::stopPreview()
{
    preview.stop();
}

void SampleBrowser::showEntryMenu (int row, juce::Rectangle<int> screenArea)
{
    auto* entry = folderList.getEntry (row);
    const auto here = folder;

    // Things made here rather than done to a file.
    auto addMakeItems = [&] (juce::PopupMenu& menu)
    {
        if (onNewFlipbook && here.isDirectory())
            menu.addItem (10, TRANS ("New Flipbook..."));
    };

    auto handleMake = [safe = juce::Component::SafePointer (this), here] (int result)
    {
        if (result == 10 && safe != nullptr && safe->onNewFlipbook)
            safe->onNewFlipbook (here);
    };

    if (entry == nullptr)
    {
        juce::PopupMenu menu;
        addMakeItems (menu);

        if (menu.getNumItems() > 0)
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (screenArea), handleMake);

        return;
    }

    const auto target = entry->file;
    const bool isFolder = entry->isFolder;

    juce::PopupMenu menu;
    menu.addSectionHeader (target.getFileName());

    if (isFolder)
    {
        if (! isPlace (target))
            menu.addItem (1, isFavourite (target) ? TRANS ("Remove from favorites") : TRANS ("Add to favorites"));
    }
    else
        menu.addItem (3, TRANS ("Load into selected generator"));

    menu.addItem (2, TRANS ("Reveal in Finder"));
    menu.addSeparator();
    addMakeItems (menu);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                        [this, target, isFolder, handleMake] (int result)
    {
        handleMake (result);

        if (result == 1 && isFolder)
        {
            if (isFavourite (target))
                removeFavourite (target);
            else
                addFavourite (target);
        }
        else if (result == 2)
            target.revealToUser();
        else if (result == 3 && onFileActivated)
            onFileActivated (target);
    });
}

//==============================================================================
// Layout and painting

void SampleBrowser::layoutLists()
{
    auto fit = [] (juce::Viewport& viewport, BrowserList& list)
    {
        const int content = list.getContentHeight();
        const bool scrolls = content > viewport.getHeight();
        const int width = viewport.getWidth() - (scrolls ? viewport.getScrollBarThickness() : 0);

        // At least the viewport's height, so the empty text has room and a
        // click below the last row still lands on the list.
        list.setSize (juce::jmax (1, width), juce::jmax (content, viewport.getHeight()));
    };

    fit (favouritesViewport, favouritesList);
    fit (folderViewport, folderList);
}

void SampleBrowser::updateLoadButton()
{
    const auto* entry = folderList.getEntry (folderList.getFocusedRow());
    loadButton.setEnabled (entry != nullptr && ! entry->isFolder);
}

void SampleBrowser::resized()
{
    auto area = getLocalBounds();
    area.removeFromRight (1);   // the divider

    if (loadButton.isVisible())
        loadButton.setBounds (area.removeFromBottom (touchTarget::listRow + 8).reduced (6, 4));

    auto header = area.removeFromTop (headerHeight).reduced (4, 2);
    putAwayButton.setBounds (header.removeFromRight (headerButtonWidth));
    addButton.setBounds (header.removeFromRight (headerButtonWidth));
    previewButton.setBounds (header.removeFromRight (headerButtonWidth));
    favouritesTitle.setBounds (header.withTrimmedLeft (4));

    // The favourites pane is as tall as its rows, up to a handful, so a
    // short list leaves the room to the folder below it.
    const int favouriteRows = juce::jlimit (2, maxFavouriteRows, (int) placeRows.size());
    favouritesViewport.setBounds (area.removeFromTop (favouriteRows * BrowserList::rowHeight));

    area.removeFromTop (1);   // divider

    auto pathRow = area.removeFromTop (headerHeight).reduced (4, 2);
    upButton.setBounds (pathRow.removeFromLeft (headerButtonWidth));
    starButton.setBounds (pathRow.removeFromRight (headerButtonWidth));
    folderLabel.setBounds (pathRow.withTrimmedLeft (2));

    folderViewport.setBounds (area);
    layoutLists();
}

void SampleBrowser::paint (juce::Graphics& g)
{
    g.fillAll (panelColour);

    g.setColour (headerColour);
    g.fillRect (0, 0, getWidth(), headerHeight);
    g.fillRect (0, favouritesViewport.getBottom() + 1, getWidth(), headerHeight);

    g.setColour (lineColour);
    g.fillRect (getWidth() - 1, 0, 1, getHeight());
    g.fillRect (0, favouritesViewport.getBottom(), getWidth(), 1);

    // A folder held over the browser is about to become a favourite.
    if (folderDragOver)
    {
        g.setColour (palette::strongAccent());
        g.drawRect (favouritesViewport.getBounds().expanded (0, 1), 2);
    }
}

bool SampleBrowser::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::backspaceKey
         || key == juce::KeyPress (juce::KeyPress::upKey, juce::ModifierKeys::commandModifier, 0))
    {
        goUp();
        return true;
    }

    return false;
}

void SampleBrowser::mouseEnter (const juce::MouseEvent&)
{
    if (onShortcutHelpChanged)
        onShortcutHelpChanged ({ { "click", "preview" },
                                 { "drag", "to pad / sampler / playlist" },
                                 { "double click", "open folder / load sample" },
                                 { "Backspace", "up a folder" },
                                 { "Cmd+click", "extend selection" },
                                 { "right click", "favorite, reveal" },
                                 { "<browser>", "hide browser" } });
}

void SampleBrowser::mouseExit (const juce::MouseEvent&)
{
    // Only when the pointer has really left: moving between the panes
    // reports an exit from the browser too, since the lists are children.
    if (! isMouseOver (true) && onShortcutHelpChanged)
        onShortcutHelpChanged ({});
}

//==============================================================================
// Folders dropped from the Finder become favourites

bool SampleBrowser::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
        if (juce::File (path).isDirectory())
            return true;

    return false;
}

void SampleBrowser::fileDragEnter (const juce::StringArray&, int, int)
{
    folderDragOver = true;
    repaint();
}

void SampleBrowser::fileDragExit (const juce::StringArray&)
{
    folderDragOver = false;
    repaint();
}

void SampleBrowser::filesDropped (const juce::StringArray& files, int, int)
{
    folderDragOver = false;
    repaint();

    juce::File first;

    for (const auto& path : files)
    {
        if (const juce::File dropped (path); dropped.isDirectory())
        {
            sandbox::rememberAccess (dropped);
            addFavourite (dropped);

            if (first == juce::File())
                first = dropped;
        }
    }

    // Land in the first one: dropping a folder here means "I want to browse
    // this", and a favourite that has to be clicked next is half a gesture.
    if (first != juce::File())
        setFolder (first);
}

} // namespace carve::app
