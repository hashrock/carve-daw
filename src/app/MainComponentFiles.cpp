// Songs as files: opening (from the menu, a drop, the system, the recent
// list, the demo and sample songs), saving and Save As (with the iPad's song
// folder), asking before discarding changes, song bundles and MIDI import.

#include "MainComponent.h"
#include "AppSettings.h"
#include "MessageBoxes.h"
#include "sync/SongPlugins.h"
#include "ChosenFile.h"
#include "SandboxAccess.h"
#include "UstVoiceReport.h"
#include "AppFiles.h"
#include "FactoryContent.h"
#include "model/DemoSong.h"
#include "model/MidiSongImport.h"
#include "model/SampleSongs.h"
#include "model/SongBundle.h"

namespace carve::app
{

//==============================================================================
// The recent songs, in the same properties file. juce::RecentlyOpenedFilesList
// does the ordering and the de-duplicating; all that is kept is its string.
// The properties file is the app's own settings on this device -- the list is
// never synced anywhere.
static constexpr const char* recentSongsKey = "recentSongs";

//==============================================================================
// Where the last song was opened from or saved to. Without one of its own the
// chooser opens on whatever the app browsed last, which is the sample library:
// picking samples happens many times per session and opening a song once, so
// the songs kept losing the race. In the app's settings file, beside the
// sample directory (AppSettings.h).
static constexpr const char* lastSongDirectoryKey = "lastSongDirectory";

// The folder the iPad's Save As writes into: one the user chose in Files,
// while the app still has it, else the app's own Documents.
static constexpr const char* songSaveFolderKey = "songSaveFolder";

juce::File MainComponent::songSaveFolder() const
{
    const juce::File chosen (AppSettings::get().getValue (songSaveFolderKey));

    if (chosen.isDirectory() && (appfiles::isInDocuments (chosen) || chosen == appfiles::documents()
                                 || sandbox::isInsideGrantedFolder (chosen)))
        return chosen;

    return appfiles::documents();
}

// A folder picked in Files is one the app may write anything into, which a
// picked file is not (see SandboxAccess.h): so the iPad saves songs where the
// user likes by being handed the folder, once, and kept on it.
void MainComponent::chooseSongFolder (std::function<void()> onChosen)
{
    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Choose a folder for songs"), appfiles::documents());
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectDirectories,
                              [safe = juce::Component::SafePointer (this), done = std::move (onChosen)]
                              (const juce::FileChooser& chooser)
    {
        if (safe == nullptr)
            return;

        const auto folder = takeChosenFile (chooser.getURLResult());

        if (folder.isDirectory())
            AppSettings::get()
                .setValue (songSaveFolderKey, folder.getFullPathName());

        if (done)
            done();
    });
}

// The iPad's Save As: a name, and the song goes into the song folder under
// it -- the one it is already in where the app may write there, else the
// chosen one. A save panel could only offer places the song could not then
// be saved in; "Choose Folder..." hands the app a new one instead.
void MainComponent::saveSongIntoFolder (std::function<void (bool)> onDone, bool inChosenFolder)
{
    const auto suggested = currentFile != juce::File() ? currentFile.getFileNameWithoutExtension()
                         : song.getName().isNotEmpty() ? song.getName()
                                                       : juce::String ("Untitled");

    const auto ownFolder = currentFile.getParentDirectory();
    const auto folder = ! inChosenFolder && currentFile != juce::File()
                         && (appfiles::isInDocuments (currentFile) || sandbox::isInsideGrantedFolder (ownFolder))
                          ? ownFolder
                          : songSaveFolder();

    // Owned by the callback, so it goes when the box is answered.
    auto prompt = std::make_shared<juce::AlertWindow> (TRANS ("Save song"),
                                                       TRANS ("In <folder>").replace ("<folder>", appfiles::describe (folder)),
                                                       juce::MessageBoxIconType::NoIcon, this);
    prompt->addTextEditor ("name", suggested);
    prompt->addButton (TRANS ("Save"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    prompt->addButton (TRANS ("Choose Folder..."), 2);
    prompt->addButton (TRANS ("Cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));

    // Above the floating windows, as the look and feel puts its own alerts:
    // under the mixer, nothing could reach its buttons.
    prompt->setAlwaysOnTop (true);
    keepAboveOtherWindows (*prompt);

    prompt->enterModalState (true, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer (this), prompt, folder, done = std::move (onDone)] (int result) mutable
    {
        if (safe == nullptr)
            return;

        if (result == 2)
        {
            // Back to this box once a folder is picked (or the picker is
            // backed out of), now saying where it will go.
            safe->chooseSongFolder ([self = safe, then = std::move (done)]() mutable
            {
                if (self != nullptr)
                    self->saveSongIntoFolder (std::move (then), true);
            });

            return;
        }

        const auto name = juce::File::createLegalFileName (prompt->getTextEditorContents ("name").trim());

        if (result != 1 || name.isEmpty())
        {
            if (done)
                done (false);

            return;
        }

        // The song's own file again is a save; any other song of that name
        // is kept, and this one numbered beside it.
        auto file = folder.getChildFile (name + ".carve");

        if (file.exists() && file != safe->currentFile)
            file = appfiles::freshChild (folder, name, ".carve");

        const bool saved = safe->writeSongTo (file);

        if (done)
            done (saved);
    }), false);

    if (auto* editor = prompt->getTextEditor ("name"))
        editor->grabKeyboardFocus();
}

namespace
{
    // The zip is written on a thread of its own behind a progress window: a
    // song with a voicebank in it is hundreds of megabytes.
    class BundleWriter final : public juce::ThreadWithProgressWindow
    {
    public:
        BundleWriter (model::SongBundle planned, juce::String songName, juce::File target)
            : juce::ThreadWithProgressWindow (TRANS ("Exporting song with media..."), true, false),
              bundle (std::move (planned)), name (std::move (songName)), zipFile (std::move (target))
        {
        }

        void run() override
        {
            juce::TemporaryFile temp (zipFile);

            {
                juce::FileOutputStream out (temp.getFile());
                // How far along is the builder's to know and not to say while
                // it works, so the bar just shows that it is working.
                setProgress (-1.0);
                ok = out.openedOk() && model::writeSongBundle (bundle, name, out);
                setProgress (1.0);
            }

            ok = ok && temp.overwriteTargetFileWithTemporary();
        }

        void threadComplete (bool) override
        {
            const auto file = zipFile;
            const auto missing = bundle.missing;
            const bool written = ok;

            juce::String report;

            if (! written)
                report = TRANS ("Could not write <file>").replace ("<file>", appfiles::describe (file));
            else if (! missing.isEmpty())
                report = TRANS ("Exported to <file>, without these files, which could not be found:")
                             .replace ("<file>", appfiles::describe (file))
                         + "\n\n" + missing.joinIntoString ("\n");
            else if (appfiles::writesIntoDocuments)
                report = TRANS ("Exported to <file>").replace ("<file>", appfiles::describe (file));

            if (written && ! bundle.portraits.isEmpty())
            {
                if (report.isEmpty())
                    report = TRANS ("Exported to <file>").replace ("<file>", appfiles::describe (file));

                report << "\n\n" << TRANS ("These characters are not in it. Whoever opens the song needs their files, and is asked for them:")
                       << "\n\n" << bundle.portraits.joinIntoString ("\n");
            }

            if (report.isNotEmpty())
                showNativeMessage (written ? juce::MessageBoxIconType::InfoIcon
                                           : juce::MessageBoxIconType::WarningIcon,
                                   TRANS ("Export Song with Media"), report);
            else
                file.revealToUser();

            delete this;
        }

    private:
        model::SongBundle bundle;
        juce::String name;
        juce::File zipFile;
        bool ok = false;
    };
} // namespace

void MainComponent::exportSongBundle()
{
    const auto name = currentFile != juce::File() ? currentFile.getFileNameWithoutExtension()
                                                  : juce::String ("Untitled");

    if (appfiles::writesIntoDocuments)
    {
        writeSongBundleTo (appfiles::freshChild (appfiles::exports(), name, ".zip"));
        return;
    }

    const auto startAt = (currentFile != juce::File() ? currentFile.getParentDirectory() : songBrowseDirectory())
                             .getChildFile (name + ".zip");

    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Export Song with Media"), startAt, "*.zip");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& chooser)
    {
        if (const auto file = chooser.getResult(); file != juce::File())
            writeSongBundleTo (file.withFileExtension ("zip"));
    });
}

void MainComponent::writeSongBundleTo (const juce::File& zipFile)
{
    // The live plugins' state goes into the song first, as every save does.
    // Not an edit, and not a save of the song either: it is as unsaved
    // afterwards as it was before.
    storeHostedPluginStates();

    auto bundle = model::planSongBundle (song);
    const auto name = zipFile.getFileNameWithoutExtension();

    // Owned by itself from here: it deletes itself when done.
    auto* writer = new BundleWriter (std::move (bundle), name, zipFile);
    writer->launchThread();
}

void MainComponent::importMidiSong()
{
    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Import MIDI as Song"), songBrowseDirectory(),
                                                       model::midiio::fileWildcard);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer (this)] (const juce::FileChooser& chooser)
    {
        const auto file = takeChosenFile (chooser.getURLResult());

        if (safe != nullptr && file.existsAsFile())
            safe->importMidiSongFrom (file);
    });
}

void MainComponent::importMidiSongFrom (const juce::File& file)
{
    if (midiImport != nullptr)
    {
        showTransientMessage (TRANS ("Still importing the last MIDI file"));
        return;
    }

    // The file's tempo and signatures only into a song with nothing placed
    // yet: in one already arranged they would move everything there.
    model::midiio::SongImportOptions options;
    options.takeTempoAndSignature = song.getPlaylist().getItems().empty();

    midiImportTarget = ImportTarget (song);
    midiImport = std::make_unique<MidiImportThread> (file, model::midiio::makeScratchFor (song), options,
                                                     [safe = juce::Component::SafePointer (this)] (MidiImportThread::Outcome outcome)
    {
        if (safe != nullptr)
            safe->finishMidiImport (std::move (outcome));
    });

    // How far it has got is the activity indicator's to say (addActivitySources).
}

void MainComponent::addActivitySources()
{
    using Activity = ActivityIndicator::Activity;

    // A MIDI file being cut up and built on its own thread (MidiImportThread).
    activity.addSource ([this]() -> std::optional<Activity>
    {
        if (midiImport == nullptr)
            return std::nullopt;

        return Activity { TRANS ("Importing <file>...").replace ("<file>", ActivityIndicator::shortName (midiImport->getFile().getFileName())),
                          midiImport->getProgress() };
    });

    // A UST being read, its backing unpacked (UstOpenThread).
    activity.addSource ([this]() -> std::optional<Activity>
    {
        if (ustOpening == nullptr)
            return std::nullopt;

        return Activity { TRANS ("Opening <file>...").replace ("<file>", ActivityIndicator::shortName (ustOpening->getFile().getFileName())), {} };
    });

    // A voicebank's zip being unpacked on its own thread (#166).
    activity.addSource ([this]() -> std::optional<Activity>
    {
        return generatorController != nullptr ? generatorController->getVoicebankUnpacking() : std::nullopt;
    });

    // A GIF being made a flipbook.
    activity.addSource ([this]() -> std::optional<Activity>
    {
        return generatorController != nullptr ? generatorController->getGifImporting() : std::nullopt;
    });

    // Notes the singers are still synthesising: a song with a sung part just
    // opened, or a UST just imported, plays with holes where these go.
    activity.addSource ([this]() -> std::optional<Activity>
    {
        const auto notes = voiceNotesLeft.update (sync::countPendingVoiceNotes (song));

        if (! notes)
            return std::nullopt;

        return Activity { TRANS ("Synthesising notes <done> of <total>")
                              .replace ("<done>", juce::String (notes->first))
                              .replace ("<total>", juce::String (notes->second)),
                          (float) notes->first / (float) notes->second };
    });
}

void MainComponent::finishMidiImport (MidiImportThread::Outcome outcome)
{
    midiImport.reset();

    // Another song was opened while it was read: this one is not its place.
    if (! std::exchange (midiImportTarget, {}).isStill (song))
        return;

    const auto& file = outcome.file;

    if (! outcome.prepared)
    {
        showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                           TRANS ("Import failed"),
                           outcome.imported ? TRANS ("<file> has no notes in it.").replace ("<file>", file.getFileName())
                                            : TRANS ("Could not read <file> as a MIDI file.")
                                                  .replace ("<file>", file.getFileName()));
        return;
    }

    undoManager.beginNewTransaction();
    const auto result = model::midiio::commit (*outcome.prepared, song, &undoManager);
    showTransientMessage (TRANS ("Imported <file>").replace ("<file>", file.getFileName()));

    if (! result.generators.empty())
        generatorController->selectGenerator (result.generators.front().getId());
}

//==============================================================================
// A UST and its backing

// Where the last UST and the last backing were: they are handed out together.
static constexpr const char* lastUstDirectoryKey = "lastUstDirectory";

static juce::File ustBrowseDirectory()
{
    const juce::File remembered (AppSettings::get().getValue (lastUstDirectoryKey));
    return remembered.isDirectory() ? remembered
                                    : juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Downloads");
}

void MainComponent::openUst()
{
    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Open UST"), ustBrowseDirectory(),
                                                       juce::String (model::ustsong::fileWildcard) + ";" + model::ustsong::audioWildcard);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectMultipleItems,
                              [safe = juce::Component::SafePointer (this)] (const juce::FileChooser& chooser)
    {
        // The backing can be picked along with the UST.
        const auto chosen = takeChosenFiles (chooser.getURLResults());

        if (safe != nullptr && ! chosen.isEmpty())
            safe->openUstFiles (chosen);
    });
}

void MainComponent::openUstFiles (const juce::Array<juce::File>& files)
{
    if (ustOpening != nullptr || files.isEmpty())
        return;

    AppSettings::get().setValue (lastUstDirectoryKey, files.getFirst().getParentDirectory().getFullPathName());

    ustTarget = ImportTarget (song);
    ustOpening = std::make_unique<UstOpenThread> (files, UstOpenThread::Voicebanks { generatorController->getVoicebankPlaces(), generatorController->getLastVoicebank() },
                                                  [safe = juce::Component::SafePointer (this)] (UstOpenThread::Outcome outcome)
    {
        if (safe != nullptr)
            safe->finishUstOpen (std::make_shared<UstOpenThread::Outcome> (std::move (outcome)));
    });
}

void MainComponent::finishUstOpen (const std::shared_ptr<UstOpenThread::Outcome>& outcome)
{
    ustOpening.reset();
    const auto target = std::exchange (ustTarget, {});

    // Another song was opened while it was read: this one is not its place.
    if (! target.isStill (song))
    {
        sayUstNotAdded (*outcome);
        return;
    }

    if (! outcome->prepared)
    {
        const auto& unreadable = outcome->reading.unreadable;
        showNativeMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Open failed"),
                           unreadable.isEmpty() ? TRANS ("There is no UST in <file>.").replace ("<file>", outcome->files.getFirst().getFileName())
                                                : TRANS ("Could not read <file> as a UTAU sequence.").replace ("<file>", unreadable[0]));
        return;
    }

    // The backing was here first: the UST joins it.
    if (model::ustsong::takesParts (song))
    {
        addUst (*outcome);
        return;
    }

    // A song begun some other way -- the pictures first, or the main part --
    // may be what the UST is for.
    if (song.getNumGenerators() == 0)
    {
        openUstAsNewSong (outcome);
        return;
    }

    juce::AlertWindow::showYesNoCancelBox (juce::MessageBoxIconType::QuestionIcon, TRANS ("Open UST"),
                                           describeAddingUst (*outcome->prepared, song),
                                           TRANS ("Add to This Song"), TRANS ("Open as a New Song"), TRANS ("Cancel"), this,
                                           juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer (this), outcome, target] (int result)
    {
        if (safe == nullptr)
            return;

        // The song asked about, and no other opened with the question up.
        if (result == 1 && ! target.isStill (safe->song))
            safe->sayUstNotAdded (*outcome);
        else if (result == 1)
            safe->addUst (*outcome);
        else if (result == 2)
            safe->openUstAsNewSong (outcome);
    }));
}

void MainComponent::sayUstNotAdded (const UstOpenThread::Outcome& outcome)
{
    showTransientMessage (TRANS ("<file> was not added: another song was opened while it was being read")
                              .replace ("<file>", outcome.files.getFirst().getFileName()));
}

void MainComponent::openUstAsNewSong (const std::shared_ptr<UstOpenThread::Outcome>& outcome)
{
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this), outcome] (bool goAhead)
    {
        if (safe == nullptr || ! goAhead)
            return;

        safe->loadSong (model::Song::create ("Untitled"));
        safe->addUst (*outcome);
    });
}

void MainComponent::addUst (const UstOpenThread::Outcome& outcome)
{
    // An edit like any other, a new song's too: undone in one step, and asked
    // about before it is thrown away.
    undoManager.beginNewTransaction();
    const auto result = model::ustsong::commit (*outcome.prepared, song, outcome.backing.file, TRANS ("Backing"), &undoManager);

    // It is on the playlist, and Pattern mode would play none of it.
    transportBar->setPatternMode (false);
    generatorController->ustOpened (result, outcome.reading.parts, outcome.voices);

    juce::StringArray left;

    for (const auto& name : outcome.reading.unreadable)
        left.add (TRANS ("Could not read <file> as a UTAU sequence.").replace ("<file>", name));

    left.addArray (describeUstLeftOut (outcome.reading.parts));

    // Which voicebank each part got, and what became of the backing.
    const auto& parts = outcome.reading.parts;
    const bool anySinger = std::any_of (parts.begin(), parts.end(), [] (const auto& part) { return part.singer.isNotEmpty(); });
    auto news = describeUstVoices (parts, outcome.voices);
    const auto backing = describeUstBacking (outcome.reading, outcome.backing, result);
    left.addArray (backing.problems);

    // More than a line that goes away by itself can say stays until read.
    const bool isLong = ! left.isEmpty() || news.size() > 1 || (anySinger && parts.size() > 1);

    if (backing.loaded.isNotEmpty())
        news.add (backing.loaded);

    news.addArray (left);

    // One sung with another voicebank than it asks for can be given its own.
    // With none at all, the library is open already.
    const bool canChange = generatorController->hasStandInVoices();
    const auto change = [safe = juce::Component::SafePointer (this)]
    {
        if (safe != nullptr)
            safe->generatorController->chooseVoicesForUst();
    };

    if (! isLong)
        transientMessage.show (news.joinIntoString ("\n"), canChange ? TRANS ("Choose Voicebank...") : juce::String(), change);
    else if (! canChange)
        showNativeMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Imported"), news.joinIntoString ("\n\n"));
    else
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::InfoIcon, TRANS ("Imported"), news.joinIntoString ("\n\n"),
                                            TRANS ("Choose Voicebank..."), TRANS ("Close"), this,
                                            juce::ModalCallbackFunction::create ([change] (int button)
        {
            if (button == 1)
                change();
        }));
}

void MainComponent::chooseBacking (const juce::String& generatorId)
{
    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Load Backing"), ustBrowseDirectory(), model::ustsong::audioWildcard);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer (this), generatorId] (const juce::FileChooser& chooser)
    {
        const auto file = takeChosenFile (chooser.getURLResult());

        if (safe == nullptr || ! file.existsAsFile())
            return;

        const auto track = safe->song.findGenerator (generatorId);

        if (! track)
            return;

        AppSettings::get().setValue (lastUstDirectoryKey, file.getParentDirectory().getFullPathName());
        safe->undoManager.beginNewTransaction();

        if (! model::ustsong::placeBacking (safe->song, *track, file, &safe->undoManager))
        {
            showNativeMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Open failed"),
                               TRANS ("Could not read <file>").replace ("<file>", file.getFileName()));
            return;
        }

        // Pattern mode does not play it.
        safe->transportBar->setPatternMode (false);
    });
}

juce::File MainComponent::songBrowseDirectory() const
{
    const juce::File remembered (AppSettings::get()
                                     .getValue (lastSongDirectoryKey));

    // A folder that has since been deleted or unmounted would open the chooser
    // on nothing at all, so fall back rather than trust it.
    if (remembered.isDirectory())
        return remembered;

    return juce::File::getSpecialLocation (juce::File::userMusicDirectory);
}

void MainComponent::rememberSongDirectory (const juce::File& songFile)
{
    AppSettings::get()
        .setValue (lastSongDirectoryKey, songFile.getParentDirectory().getFullPathName());
}

//==============================================================================
void MainComponent::rememberRecentSong (const juce::File& songFile)
{
    recentSongs.addFile (songFile);
    AppSettings::get().setValue (recentSongsKey, recentSongs.toString());
}

void MainComponent::restoreRecentSongs()
{
    juce::RecentlyOpenedFilesList stored;
    stored.setMaxNumberOfItems (recentSongs.getMaxNumberOfItems());
    stored.restoreFromString (AppSettings::get().getValue (recentSongsKey));

    // On the iPad the app's Documents folder moves with every update -- the
    // container's id is part of its path -- so every song saved there would
    // otherwise read as gone after one, and recentSongNames would drop the
    // lot. They are where they were within Documents; relocateIntoThisInstall
    // knows the way, as it does for a song's samples. Oldest first, since
    // addFile puts each one at the front.
    recentSongs.clear();
    bool relocated = false;

    for (int i = stored.getNumFiles(); --i >= 0;)
    {
        auto file = stored.getFile (i);

        if (! file.existsAsFile())
        {
            if (const auto moved = relocateIntoThisInstall (file); moved.existsAsFile())
            {
                file = moved;
                relocated = true;
            }
        }

        recentSongs.addFile (file);
    }

    // Written back, so the next launch starts from the paths as they are now.
    if (relocated)
        AppSettings::get().setValue (recentSongsKey, recentSongs.toString());
}

void MainComponent::clearRecentSongs()
{
    recentSongs.clear();
    AppSettings::get().removeValue (recentSongsKey);
}

juce::StringArray MainComponent::recentSongNames()
{
    // A song that has been moved or deleted since would open onto an error
    // box, so it leaves the list here rather than sitting in the menu.
    recentSongs.removeNonExistentFiles();

    juce::StringArray names;

    for (int i = 0; i < recentSongs.getNumFiles(); ++i)
        names.add (recentSongs.getFile (i).getFileName());

    return names;
}

void MainComponent::openRecentSong (int index)
{
    // Between the menu being built and an item being picked the file could
    // have gone away, and removeNonExistentFiles above may have shifted the
    // list; both come out as an index with no file behind it.
    const auto file = recentSongs.getFile (index);

    if (! file.existsAsFile())
        return;

    confirmDiscardChanges ([safe = juce::Component::SafePointer (this), file] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->openSongFile (file);
    });
}

void MainComponent::saveSong (std::function<void (bool)> onDone)
{
    // On the iPad a song opened from elsewhere in Files can be read but not
    // saved over (see AppFiles.h) -- unless it sits in a folder the user
    // handed over -- so saving it means naming a copy.
    if (currentFile != juce::File() && appfiles::canSaveInPlace (currentFile))
    {
        const bool saved = writeSongTo (currentFile);

        if (onDone)
            onDone (saved);

        return;
    }

    saveSongAs (std::move (onDone));
}

void MainComponent::saveSongAs (std::function<void (bool)> onDone)
{
    if (appfiles::writesIntoDocuments)
    {
        saveSongIntoFolder (std::move (onDone));
        return;
    }

    const auto startAt = currentFile != juce::File() ? currentFile : songBrowseDirectory();

    fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Save song"), startAt, "*.carve");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this, done = std::move (onDone)] (const juce::FileChooser& chooser)
    {
        auto file = chooser.getResult();

        // Backing out of the chooser is not an error, but it is not a save
        // either -- and whoever asked for one needs to know the difference.
        if (file == juce::File())
        {
            if (done)
                done (false);

            return;
        }

        const bool saved = writeSongTo (file.withFileExtension ("carve"));

        if (done)
            done (saved);
    });
}

bool MainComponent::writeSongTo (const juce::File& file)
{
    // An external plugin's state only exists inside the live instance until
    // this copies it into the model, so every save has to come through here.
    storeHostedPluginStates();

    if (! song.saveToFile (file))
    {
        showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                           TRANS ("Save failed"),
                           TRANS ("Could not write <file>").replace ("<file>", appfiles::describe (file)));
        return false;
    }

    currentFile = file;
    sandbox::rememberAccess (file);   // so the next launch can save over it, and reopen it
    rememberSongDirectory (file);
    rememberRecentSong (file);
    markSaved();
    return true;
}

void MainComponent::confirmDiscardChanges (std::function<void (bool)> onResolved)
{
    // What is being recorded is part of what would be lost.
    if (audioRecording != nullptr)
        audioRecording->finish();

    // Asked now, not as of the last tick: a knob may have moved since.
    refreshUnsavedChanges();

    if (! hasUnsavedChanges)
    {
        onResolved (true);
        return;
    }

    const auto documentName = currentFile != juce::File() ? currentFile.getFileName()
                                                          : juce::String ("Untitled");

    // showYesNoCancelBox rather than a MessageBoxOptions alert: its three
    // buttons come back as documented values (1 / 2 / 0) whether the look and
    // feel draws the box itself or hands it to the OS, which the generic
    // showAsync does not promise.
    juce::AlertWindow::showYesNoCancelBox (
        juce::MessageBoxIconType::WarningIcon,
        TRANS ("Unsaved changes"),
        TRANS ("<name> has changes that have not been saved.").replace ("<name>", documentName),
        TRANS ("Save"), TRANS ("Don't Save"), TRANS ("Cancel"),
        this,
        juce::ModalCallbackFunction::create (
            [safe = juce::Component::SafePointer (this),
             resolved = std::move (onResolved)] (int result)
    {
        if (safe == nullptr)
            return;

        if (result == 2)            // Don't Save
        {
            resolved (true);
            return;
        }

        if (result != 1)            // Cancel, or the box dismissed some other way
        {
            resolved (false);
            return;
        }

        // Save, and go ahead only if the song actually reached disk: a
        // cancelled chooser or a failed write must not take it with them.
        safe->saveSong (resolved);
    }));
}

void MainComponent::newSong()
{
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this)] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->loadSong (model::Song::create ("Untitled"));
    });
}

void MainComponent::closeSong()
{
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this)] (bool goAhead)
    {
        // One of its flipbooks cannot be saved: it stays, and says so.
        if (safe == nullptr || ! goAhead || ! safe->generatorController->closeFlipbook())
            return;

        // As the app opens: on an empty song, and with none of the windows
        // that look at one.
        safe->analyzerWindow.reset();
        safe->mixCheckWindow.reset();
        safe->loadSong (model::Song::create ("Untitled"));
        safe->playlistViewport.setViewPosition (0, 0);
    });
}

void MainComponent::openDemoSong()
{
    // The demo has no file behind it: it opens as an unsaved "Untitled", so
    // that playing with it and then saving asks where, rather than
    // overwriting whatever was open before.
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this)] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->activity.runAfterShowing (TRANS ("Opening the demo song..."), [safe]
            {
                if (safe != nullptr)
                    safe->loadSong (model::buildDemoSong());
            });
    });
}

void MainComponent::openSampleSong (int index)
{
    // Like the demo: built rather than loaded, so it opens as an unsaved
    // "Untitled" and saving it asks where rather than writing over anything
    // -- least of all over the copy the app ships with.
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this), index] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->activity.runAfterShowing (TRANS ("Opening the sample song..."), [safe, index]
            {
                if (safe != nullptr)
                    safe->loadSong (model::buildSampleSong (index));
            });
    });
}

void MainComponent::openSong()
{
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this)] (bool goAhead)
    {
        if (safe == nullptr || ! goAhead)
            return;

        safe->fileChooser = std::make_shared<juce::FileChooser> (TRANS ("Open song"), safe->songBrowseDirectory(),
                                                                 songWildcard);
        safe->fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                            | juce::FileBrowserComponent::canSelectFiles,
                                        [safe] (const juce::FileChooser& chooser)
        {
            const auto file = takeChosenFile (chooser.getURLResult());

            if (safe != nullptr && file != juce::File())
                safe->openSongFile (file);
        });
    });
}

void MainComponent::openSongFromSystem (const juce::File& file)
{
    confirmDiscardChanges ([safe = juce::Component::SafePointer (this), file] (bool goAhead)
    {
        if (safe != nullptr && goAhead)
            safe->openSongFile (file);
    });
}

bool MainComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    return songdrop::kindOf (files) != songdrop::Kind::none;
}

void MainComponent::fileDragEnter (const juce::StringArray& files, int, int)
{
    songDropOverlay.show (songdrop::kindOf (files));
}

void MainComponent::fileDragExit (const juce::StringArray&)
{
    songDropOverlay.show (songdrop::Kind::none);
}

void MainComponent::filesDropped (const juce::StringArray& files, int, int)
{
    songDropOverlay.show (songdrop::Kind::none);

    switch (songdrop::kindOf (files))
    {
        case songdrop::Kind::song:  openSongFromSystem (juce::File (files[0])); break;
        case songdrop::Kind::midi:  importMidiSongFrom (juce::File (files[0])); break;
        case songdrop::Kind::none:  break;

        case songdrop::Kind::ust:
        {
            juce::Array<juce::File> dropped;

            for (const auto& path : files)
                dropped.add (juce::File (path));

            openUstFiles (dropped);
            break;
        }
    }
}

void MainComponent::openSongFile (const juce::File& file)
{
    // Reading the file and building the song's instruments hold the message
    // thread, so the line saying so has to be drawn before they start.
    activity.runAfterShowing (TRANS ("Opening <file>...").replace ("<file>", ActivityIndicator::shortName (file.getFileName())),
                              [safe = juce::Component::SafePointer (this), file]
    {
        if (safe != nullptr)
            safe->openSongFileNow (file);
    });
}

void MainComponent::openSongFileNow (const juce::File& file)
{
    if (auto loaded = model::Song::loadFromFile (file))
    {
        sandbox::rememberAccess (file);   // so Open Recent can open it next time
        rememberSongDirectory (file);
        rememberRecentSong (file);
        loadSong (*loaded, file);
        return;
    }

    showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                       TRANS ("Open failed"),
                       TRANS ("Could not read <file>").replace ("<file>", file.getFullPathName()));
}

} // namespace carve::app
