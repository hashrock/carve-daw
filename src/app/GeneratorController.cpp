#include "GeneratorController.h"
#include "Portraits.h"
#include "AppSettings.h"
#include "ActivityIndicator.h"
#include "MessageBoxes.h"

#include <algorithm>
#include <atomic>
#include <map>

#include "DrumPadGrid.h"
#include "model/SingerSwap.h"
#include "model/VisualSampler.h"
#include "voice/SingerMatch.h"
#include "visual/FlipbookImport.h"
#include "visual/MediaCache.h"
#include "visual/VisualRenderer.h"
#include "model/MidiPatternIO.h"
#include "model/UstImport.h"
#include "voice/Voicebank.h"
#include "voice/VoicebankArchive.h"
#include "ChosenFile.h"
#include "SandboxAccess.h"
#include "AppFiles.h"
#include "TouchUi.h"
#include "UstVoiceReport.h"
#include "plugins/PluginHost.h"
#include "plugins/SfzPlugin.h"
#include "sync/InstrumentTypes.h"

namespace carve::app
{

GeneratorController::GeneratorController (model::Song songModel, juce::UndoManager& um)
    : song (std::move (songModel)), undoManager (um)
{
    song.state.addListener (this);
    refresh();   // picks the first generator, if the song opens with any
}

GeneratorController::~GeneratorController()
{
    song.state.removeListener (this);
    zipInstall.reset();   // stops the unpacking, which removes what it had written
    gifImport.reset();
}

// One bar of whatever the song opens in, so a 6/8 song doesn't hand every new
// pattern a bar and a third.
double GeneratorController::newPatternLengthBeats() const
{
    return song.getTimeSigAt (0.0).getBeatsPerBar();
}

namespace
{
// The kinds of generator the menus offer, by submenu and in menu order:
// what each is called (and so what a new one is named: "Drum Synth 3"), a
// word on what it is, shown beside the name, its type, the name it had
// before the instruments were renamed (an old song's "Slate 3" is still a
// name the app gave it), and whether it is made empty and so opens on its
// Inst tab to be filled. The add menu offers all of them; Replace
// Instrument the ones that play patterns. The rows without a group (audio,
// reference) sit on the menu itself, under the groups.
struct GeneratorChoice
{
    const char* group;
    const char* name;
    const char* hint;
    const char* type;
    const char* oldStem;
    bool opensSetup;
};

constexpr GeneratorChoice generatorChoices[]
{
    { NEEDS_TRANS ("Synth & Keys"), "Slate Synth",    NEEDS_TRANS ("subtractive synth"),     model::Generator::synthType,         "Slate",       false },
    { NEEDS_TRANS ("Synth & Keys"), "Wavetable Synth", NEEDS_TRANS ("wavetable synth"),      model::Generator::wavetableType,     "Wavetable",   false },
    { NEEDS_TRANS ("Synth & Keys"), "Modelled Piano", NEEDS_TRANS ("acoustic piano"),        model::Generator::pianoType,         "Piano",       false },
    { NEEDS_TRANS ("Synth & Keys"), "Electric Bass",  NEEDS_TRANS ("resynthesized Jazz Bass"), model::Generator::electricBassType,  "Bass",        false },
    { NEEDS_TRANS ("Synth & Keys"), "Modelled Bass",  NEEDS_TRANS ("electric bass, strings computed"), model::Generator::bassModelType, "Bass Model",  false },
    { NEEDS_TRANS ("Drums"),        "Drum Synth",     NEEDS_TRANS ("analog-style kit"),      model::Generator::drumSynthType,     "Drums",       false },
    { NEEDS_TRANS ("Drums"),        "Acoustic Drums", NEEDS_TRANS ("resynthesized kit"),     model::Generator::acousticDrumsType, "Drums",       false },
    { NEEDS_TRANS ("Drums"),        "Drum Sampler",   NEEDS_TRANS ("64 pads"),               model::Generator::drumKitType,       "Drum Kit",    false },
    { NEEDS_TRANS ("Drums"),        "Kick Designer",  NEEDS_TRANS ("gabber / hard kicks"),   model::Generator::gabberKickType,    "Gabber Kick", true },
    { NEEDS_TRANS ("Voice"),        "Modelled Voice (JP)", NEEDS_TRANS ("Japanese singer"),  model::Generator::vocalModelType,    "Vocal",       false },
    { NEEDS_TRANS ("Voice"),        "Modelled Voice (EN)", NEEDS_TRANS ("English singer"),   model::Generator::vocalModelEnType,  "Vocal EN",    false },
    { NEEDS_TRANS ("Voice"),        "UTAU Singer",    NEEDS_TRANS ("voicebank"),             model::Generator::utauType,          "Singer",      true },
    { "Sampler",      "Sampler",        NEEDS_TRANS ("one sample"),            model::Generator::samplerType,       "Sampler",     true },
    { "Sampler",      "SF2 Player",     ".sf2",                  model::Generator::soundFontType,     "SF2",         true },
    { "Sampler",      "SFZ Player",     NEEDS_TRANS ("sample library (.sfz)"), model::Generator::sfzType,  "SFZ",         true },
    { "Sampler",      "Break Slicer",   NEEDS_TRANS ("chops a drum loop"),     model::Generator::breakType,         "Break",       true },
    { NEEDS_TRANS ("Visual"),       NEEDS_TRANS ("Video track"), NEEDS_TRANS ("pictures and flipbooks"), model::Generator::visualSamplerType, "Video",      false },
    { NEEDS_TRANS ("Visual"),       "Piano Roll",     NEEDS_TRANS ("the song's notes going by"), model::Generator::visualPianoRollType, "Piano Roll", false },
    { NEEDS_TRANS ("Visual"),       "Spectrum",       NEEDS_TRANS ("the mix, as bars or a line"), model::Generator::visualSpectrumType, "Spectrum",   false },
    { NEEDS_TRANS ("Visual"),       "Text",           NEEDS_TRANS ("words over the picture"), model::Generator::visualTextType, "Text",       false },
    { NEEDS_TRANS ("Visual"),       NEEDS_TRANS ("Solid Colour"), NEEDS_TRANS ("a plain background"), model::Generator::visualColourType, "Colour", false },
    { NEEDS_TRANS ("Visual"),       NEEDS_TRANS ("Character"), NEEDS_TRANS ("a drawing that sings the words"), model::Generator::visualPortraitType, "Character", false },
    { nullptr,        NEEDS_TRANS ("Audio track"), "",                      model::Generator::audioType,         "Audio",       false },
    { nullptr,        NEEDS_TRANS ("Reference track"), "",                     model::Generator::referenceType,     "Reference",   false },
};

const GeneratorChoice* findChoiceForType (const juce::String& type)
{
    for (const auto& choice : generatorChoices)
        if (type == choice.type)
            return &choice;

    return nullptr;
}

// What a new generator of a choice is named: "Drum Synth 3" (an audio row
// "Audio 3").
juce::String newNameStem (const GeneratorChoice& choice)
{
    return choice.group != nullptr ? juce::String (choice.name) : juce::String (choice.oldStem);
}

// The stem of a name the app gave a generator of this type, "Drum Synth" for
// "Drum Synth 3" (or, from an older song, "Drums" for "Drums 3"); empty for
// a name the user gave it.
juce::String givenNameStem (const juce::String& name, const juce::String& type)
{
    const auto* choice = findChoiceForType (type);

    if (choice == nullptr)
        return {};

    for (const auto& stem : { newNameStem (*choice), juce::String (choice->oldStem) })
    {
        const auto rest = name.substring (stem.length());

        if (name.startsWith (stem + " ") && rest.length() > 1 && rest.substring (1).containsOnly ("0123456789"))
            return stem;
    }

    return {};
}

// What the add menu's and a row's menu's items give back, all in one place:
// the instruments are in both, among each one's own lines, and a number used
// twice does the wrong one's work.
enum MenuItem
{
    renameItem = 1,
    duplicateItem,
    newFlipbookItem,
    loadGifItem,
    chooseVoicebankItem,
    setOffsetItem,
    bounceToSlicerItem,
    bounceToFileItem,
    deleteItem,
    managePluginsItem,
    browseLibraryItem,
    firstChoiceItem,   // + the index in generatorChoices
    firstPluginItem = firstChoiceItem + (int) std::size (generatorChoices),
    firstLibraryItem = 100000   // past any plugin list
};

int menuItemFor (const GeneratorChoice& choice)
{
    return firstChoiceItem + (int) (&choice - generatorChoices);
}

const GeneratorChoice* findChoice (int menuItem)
{
    return menuItem >= firstChoiceItem && menuItem < firstPluginItem ? &generatorChoices[menuItem - firstChoiceItem] : nullptr;
}

// What Replace Instrument may turn a generator into: another instrument.
bool isInstrument (const GeneratorChoice& choice)
{
    return model::getGeneratorTypeInfo (choice.type).family == model::GeneratorFamily::instrument;
}

// The instrument plugins the menus offer: none in a build that hosts none
// (the App Store one), even if a settings file from another build lists some.
juce::Array<juce::PluginDescription> instrumentPlugins()
{
    juce::Array<juce::PluginDescription> instruments;

   #if CARVE_PLUGIN_HOSTING
    for (const auto& type : plugins::PluginHost::Ptr()->known.getTypes())
        if (type.isInstrument)
            instruments.add (type);
   #endif

    return instruments;
}

// The instruments as submenus of `menu`: a submenu a group of the built-in
// ones, then the plugins, by maker when there are several makers. The
// current instrument (a built-in type, or a plugin) is ticked, and so is the
// submenu it is in. Plugin items are firstPluginItem + their index in
// `instruments`. The ungrouped rows are left to the caller.
void addInstrumentMenus (juce::PopupMenu& menu, bool playingOnly, const juce::Array<juce::PluginDescription>& instruments,
                         const juce::String& currentType = {}, const juce::PluginDescription* currentPlugin = nullptr)
{
    juce::StringArray groups;

    for (const auto& choice : generatorChoices)
        if (choice.group != nullptr)
            groups.addIfNotAlreadyThere (choice.group);

    for (const auto& group : groups)
    {
        juce::PopupMenu sub;
        bool holdsCurrent = false;

        for (const auto& choice : generatorChoices)
        {
            const bool current = currentType == choice.type;
            if (choice.group == nullptr || group != choice.group || (playingOnly && ! isInstrument (choice)))
                continue;

            holdsCurrent = holdsCurrent || current;
            juce::PopupMenu::Item item (choice.name);
            item.setID (menuItemFor (choice)).setTicked (current);
            item.shortcutKeyDescription = TRANS (choice.hint);   // drawn dimmed on the right
            sub.addItem (std::move (item));
        }

        // "Sampler" by a key of its own: TRANS is one table for the whole
        // process, and the engine names its own sampler plugin through it.
        const auto label = group == "Sampler" ? juce::translate ("Sampler (instrument group)", "Sampler")
                                              : TRANS (group);
        menu.addSubMenu (label, sub, true, nullptr, holdsCurrent);
    }

    if (instruments.isEmpty())
        return;

    auto isCurrent = [&] (const juce::PluginDescription& d)
    {
        return currentType == "plugin" && currentPlugin != nullptr
                && currentPlugin->createIdentifierString() == d.createIdentifierString();
    };

    // By maker, each sorted by name; one maker's plugins go straight in.
    struct Caseless
    {
        bool operator() (const juce::String& a, const juce::String& b) const  { return a.compareIgnoreCase (b) < 0; }
    };

    std::map<juce::String, std::vector<int>, Caseless> byMaker;

    for (int i = 0; i < instruments.size(); ++i)
    {
        const auto maker = instruments[i].manufacturerName.trim();
        byMaker[maker.isEmpty() ? TRANS ("Other") : maker].push_back (i);
    }

    auto addPlugins = [&] (juce::PopupMenu& to, std::vector<int> indices)
    {
        std::sort (indices.begin(), indices.end(), [&] (int a, int b)
                   { return instruments[a].name.compareNatural (instruments[b].name) < 0; });

        bool any = false;

        for (auto i : indices)
        {
            to.addItem (firstPluginItem + i, instruments[i].name + "  (" + instruments[i].pluginFormatName + ")",
                        true, isCurrent (instruments[i]));
            any = any || isCurrent (instruments[i]);
        }

        return any;
    };

    juce::PopupMenu plugins;
    bool holdsCurrent = false;

    if (byMaker.size() == 1)
    {
        holdsCurrent = addPlugins (plugins, byMaker.begin()->second);
    }
    else
    {
        for (auto& [maker, indices] : byMaker)
        {
            juce::PopupMenu sub;
            const bool here = addPlugins (sub, indices);
            plugins.addSubMenu (maker, sub, true, nullptr, here);
            holdsCurrent = holdsCurrent || here;
        }
    }

    menu.addSubMenu (TRANS ("Plugins"), plugins, true, nullptr, holdsCurrent);
}
} // namespace

void GeneratorController::showAddGeneratorMenu (juce::Rectangle<int> screenArea)
{
    juce::PopupMenu menu;
    const auto instruments = instrumentPlugins();
    addInstrumentMenus (menu, false, instruments);

    // The sound library's installed packs, each a new singer or SF2 player
    // with it already loaded; then a way to get more.
    std::vector<std::pair<MediaKind, juce::File>> libraryItems;
    {
        juce::PopupMenu library;

        if (soundLibrary != nullptr)
        {
            for (const auto& [kind, mediaKind, header] : { std::tuple (SoundLibrary::Kind::voicebank, MediaKind::voicebank, "UTAU Singer"),
                                                           std::tuple (SoundLibrary::Kind::soundFont, MediaKind::soundFont, "SF2 Player"),
                                                           std::tuple (SoundLibrary::Kind::sfz, MediaKind::sfz, "SFZ Player") })
            {
                const auto installed = soundLibrary->getInstalledEntries (kind);

                if (installed.empty())
                    continue;

                library.addSectionHeader (header);

                for (const auto& [pack, entry] : installed)
                {
                    library.addItem (firstLibraryItem + static_cast<int> (libraryItems.size()), pack.displayName());
                    libraryItems.emplace_back (mediaKind, entry);
                }
            }
        }

        if (libraryItems.empty())
            library.addItem (-1, TRANS ("Nothing downloaded yet"), false);

        library.addSeparator();
        library.addItem (browseLibraryItem, TRANS ("Browse Sound Library..."));
        menu.addSubMenu (TRANS ("Sound Library"), library);
    }

    menu.addSeparator();

    for (const auto& choice : generatorChoices)
        if (choice.group == nullptr)
            menu.addItem (menuItemFor (choice), TRANS (choice.name));   // these two are not names elsewhere (see above)

   #if CARVE_PLUGIN_HOSTING
    menu.addSeparator();
    menu.addItem (managePluginsItem, TRANS ("Scan / manage plugins..."));
   #endif

    showMenuForThisPlatform (menu, juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                        [this, instruments, libraryItems] (int result)
    {
        if (result == managePluginsItem)
        {
            if (onManagePlugins)
                onManagePlugins();
        }
        else if (result == browseLibraryItem)
        {
            if (onOpenSoundLibrary)
                onOpenSoundLibrary();
        }
        else if (result >= firstLibraryItem && result < firstLibraryItem + static_cast<int> (libraryItems.size()))
        {
            const auto& [kind, entry] = libraryItems[static_cast<size_t> (result - firstLibraryItem)];
            addFromLibrary (kind, entry);
        }
        else if (const auto* choice = findChoice (result))
        {
            // The ones made empty (a sampler, a font player, a singer, a
            // slicer, the kick) open on their Inst tab to be filled, from a
            // chooser or the history, without anything waiting on it. The
            // rest play as they are made; their editors are there to shape
            // them, and a singer's piano roll to give it words. An audio or
            // reference row has no instrument at all: its clips are the
            // files dropped on it.
            addGenerator (newNameStem (*choice) + " " + juce::String (song.getNumGenerators() + 1),
                          choice->type, nullptr);

            if (choice->opensSetup && onOpenInstrumentForSetup)
                onOpenInstrumentForSetup();
        }
        else if (result >= firstPluginItem && result < firstPluginItem + instruments.size())
        {
            const auto& description = instruments.getReference (result - firstPluginItem);
            addGenerator (description.name, "plugin", &description);
        }
    });
}

model::Generator GeneratorController::addGenerator (const juce::String& name, const juce::String& type,
                                                    const juce::PluginDescription* description)
{
    undoManager.beginNewTransaction();
    auto generator = song.addGenerator (name, type, &undoManager);
    if (description != nullptr)
        generator.setPlugin (*description, &undoManager);

    // One pattern to start with, so the generator opens with something to draw
    // into rather than making the user ask for one first -- where it plays
    // patterns at all.
    selectedGeneratorId = generator.getId();
    selectedPatternId = generator.playsPatterns()
                            ? generator.createPattern (&undoManager, newPatternLengthBeats()).getId()
                            : juce::String();

    if (const auto pattern = generator.findPattern (selectedPatternId); pattern && placesFirstPattern && placesFirstPattern())
        song.getPlaylist().addClip (generator, *pattern, 0.0, &undoManager);

    if (generator.isVisual() && ! generator.showsPictures())
    {
        // In front of the pictures, which it is there to be seen over: a new
        // row goes in at the bottom, behind them all -- where a colour stays.
        if (generator.getVisualContent() != model::VisualContent::colour)
        {
            const auto generators = song.getGenerators();
            const bool isPortrait = generator.getVisualContent() == model::VisualContent::portrait;

            // A character stands behind the notes and the words.
            const auto topmost = std::find_if (generators.begin(), generators.end(), [isPortrait] (const model::Generator& g)
            {
                return g.isVisual() && (! isPortrait || g.showsPictures() || g.getVisualContent() == model::VisualContent::colour
                                         || g.getVisualContent() == model::VisualContent::portrait);
            });
            song.moveGenerator (generator, (int) std::distance (generators.begin(), topmost), &undoManager);
        }

        // All the way through; words, a bar.
        if (generator.getVisualContent() == model::VisualContent::text)
        {
            const auto slot = model::findPictureSlot (song, generator, getPlayheadBeat ? getPlayheadBeat() : 0.0);
            addOverlayClip (generator, slot.startBeat, slot.lengthBeats);
        }
        else
        {
            const auto bar = song.getTimeSigAt (0.0).getBeatsPerBar();
            addOverlayClip (generator, 0.0, juce::jmax (4.0 * bar, song.getLengthBeats()));
        }

        if (onPicturePlaced)
            onPicturePlaced();
    }

    refresh();
    fireSelectionChanged();
    return generator;
}

void GeneratorController::addOverlayClip (const model::Generator& generator, double startBeat, double lengthBeats)
{
    auto clip = song.getPlaylist().addVisualClip (generator, {}, startBeat, lengthBeats, &undoManager);

    if (generator.getVisualContent() == model::VisualContent::text)
        model::VisualLook (clip.state).setText (TRANS ("Text"), &undoManager);

    if (generator.getVisualContent() == model::VisualContent::portrait)
    {
        const juce::SharedResourcePointer<Portraits> portraits;

        if (const auto* usual = portraits->getUsual())
        {
            model::VisualLook look (clip.state);
            look.setPortrait (usual->getReference(), &undoManager);
            look.setPortraitSize (usual->size, &undoManager);
            look.setAcross (usual->position, &undoManager);
            look.setDown (usual->down, &undoManager);
        }
    }
}

void GeneratorController::newOverlayClip (const model::Generator& generator, double startBeat, double lengthBeats)
{
    undoManager.beginNewTransaction();
    addOverlayClip (generator, startBeat, lengthBeats);
}

//==============================================================================
// Samples

// Where the last sample came from. Samples live in whatever library the user
// keeps them in, and reopening at ~/Music every time means walking back down
// to it on every pad of a kit. Kept in the app's settings file
// (AppSettings.h).
static constexpr const char* lastSampleDirectoryKey = "lastSampleDirectory";

juce::File GeneratorController::getSampleBrowseDirectory() const
{
    const juce::File remembered (AppSettings::get()
                                     .getValue (lastSampleDirectoryKey));

    // A remembered folder that has since been deleted or unmounted would open
    // the chooser on nothing at all, so fall back rather than trust it.
    if (remembered.isDirectory())
        return remembered;

    return juce::File::getSpecialLocation (juce::File::userMusicDirectory);
}

void GeneratorController::rememberSampleDirectory (const juce::File& sample)
{
    AppSettings::get()
        .setValue (lastSampleDirectoryKey, sample.getParentDirectory().getFullPathName());
}

void GeneratorController::launchSampleChooser (std::function<void (const juce::File&)> onChosen)
{
    sampleChooser = std::make_unique<FileChooser> (
        TRANS ("Choose a sample"),
        getSampleBrowseDirectory(),
        audioFormats->readers.getWildcardForAllFormats());

    sampleChooser->launchAsync (juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectFiles,
                                [this, chosen = std::move (onChosen)] (const juce::FileChooser& chooser)
    {
        if (const auto sample = takeChosenFile (chooser.getURLResult()); sample.existsAsFile())
        {
            rememberSampleDirectory (sample);
            chosen (sample);
        }
    });
}

void GeneratorController::addSamplerGenerator (const juce::File& sample)
{
    auto generator = addGenerator (sample.getFileNameWithoutExtension(),
                                   model::Generator::samplerType, nullptr);
    generator.setSingleSound (sample, &undoManager);
    rememberMedia (MediaKind::sample, sample);
    refresh();
}

void GeneratorController::assignSample (model::Generator generator, const juce::File& sample)
{
    // Only a plain sampler: a drum kit's sounds are its pads, and one sample
    // stretched over the keyboard would silently delete the whole kit.
    if (! generator.isSampler())
        return;

    undoManager.beginNewTransaction();

    // One sample over the whole keyboard, replacing whatever was there. The
    // generator's own name is left alone -- it may well be the user's --
    // unless it is still the one it was made with.
    const bool wasEmpty = generator.getSounds().empty();
    generator.setSingleSound (sample, &undoManager);
    nameAfterFirstMedia (generator, wasEmpty, sample.getFileNameWithoutExtension());
    rememberMedia (MediaKind::sample, sample);
    refresh();
}

void GeneratorController::chooseSampleForSelected()
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isSampler())
        return;

    const auto generatorId = generator->getId();

    // The generator is looked up again inside the callback: the chooser is
    // asynchronous, and the song may have been replaced by then.
    launchSampleChooser ([this, generatorId] (const juce::File& sample)
    {
        if (auto target = song.findGenerator (generatorId))
            assignSample (*target, sample);
    });
}

//==============================================================================
// SoundFonts

static constexpr const char* lastSoundFontDirectoryKey = "lastSoundFontDirectory";

void GeneratorController::launchSoundFontChooser (std::function<void (const juce::File&)> onChosen)
{
    const juce::File remembered (AppSettings::get()
                                     .getValue (lastSoundFontDirectoryKey));

    sampleChooser = std::make_unique<FileChooser> (
        TRANS ("Choose an SF2 file"),
        remembered.isDirectory() ? remembered : getSampleBrowseDirectory(),
        "*.sf2");

    sampleChooser->launchAsync (juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectFiles,
                                [chosen = std::move (onChosen)] (const juce::FileChooser& chooser)
    {
        if (const auto soundFont = takeChosenFile (chooser.getURLResult()); soundFont.existsAsFile())
        {
            AppSettings::get()
                .setValue (lastSoundFontDirectoryKey, soundFont.getParentDirectory().getFullPathName());
            chosen (soundFont);
        }
    });
}

void GeneratorController::addSoundFontGenerator (const juce::File& soundFont)
{
    auto generator = addGenerator (soundFont.getFileNameWithoutExtension(),
                                   model::Generator::soundFontType, nullptr);
    generator.setSoundFontFile (soundFont, &undoManager);
    rememberMedia (MediaKind::soundFont, soundFont);
    refresh();
}

void GeneratorController::assignSoundFont (model::Generator generator, const juce::File& soundFont)
{
    if (! generator.isSoundFont())
        return;

    undoManager.beginNewTransaction();
    const bool wasEmpty = generator.getSounds().empty();
    const auto replaced = generator.getSoundFontFile().getFileNameWithoutExtension();
    generator.setSoundFontFile (soundFont, &undoManager);
    nameAfterFirstMedia (generator, wasEmpty, soundFont.getFileNameWithoutExtension(), replaced);
    rememberMedia (MediaKind::soundFont, soundFont);
    refresh();
}

void GeneratorController::chooseSoundFontForSelected()
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isSoundFont())
        return;

    const auto generatorId = generator->getId();

    launchSoundFontChooser ([this, generatorId] (const juce::File& soundFont)
    {
        if (auto target = song.findGenerator (generatorId))
            assignSoundFont (*target, soundFont);
    });
}

void GeneratorController::soundFontDroppedOnSelected (const juce::File& soundFont)
{
    if (auto generator = getSelectedGenerator(); generator && soundFont.existsAsFile())
        assignSoundFont (*generator, soundFont);
}

void GeneratorController::setSoundFontPresetForSelected (int bank, int program)
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isSoundFont())
        return;

    if (generator->getSoundFontBank() == bank && generator->getSoundFontProgram() == program)
        return;

    undoManager.beginNewTransaction();
    generator->setSoundFontPreset (bank, program, &undoManager);
}

//==============================================================================
// SFZ instruments

static constexpr const char* lastSfzDirectoryKey = "lastSfzDirectory";

namespace
{
    // Whether the generator plays through the SFZ player: the engine's table
    // says, so no list of types is kept here.
    bool playsSfz (const model::Generator& generator)
    {
        return juce::String (sync::findInstrumentPluginType (generator.getType())) == plugins::SfzPlugin::xmlTypeName;
    }
}

void GeneratorController::launchSfzChooser (std::function<void (const juce::File&)> onChosen)
{
    const juce::File remembered (AppSettings::get().getValue (lastSfzDirectoryKey));

    sampleChooser = std::make_unique<FileChooser> (
        TRANS ("Choose an SFZ file"),
        remembered.isDirectory() ? remembered : getSampleBrowseDirectory(),
        "*.sfz");

    sampleChooser->launchAsync (juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectFiles,
                                [chosen = std::move (onChosen)] (const juce::FileChooser& chooser)
    {
        if (const auto sfz = takeChosenFile (chooser.getURLResult()); sfz.existsAsFile())
        {
            AppSettings::get().setValue (lastSfzDirectoryKey, sfz.getParentDirectory().getFullPathName());
            chosen (sfz);
        }
    });
}

void GeneratorController::addSfzGenerator (const juce::File& sfz)
{
    auto generator = addGenerator (sfz.getFileNameWithoutExtension(), model::Generator::sfzType, nullptr);
    generator.setSfzFile (sfz, &undoManager);
    rememberMedia (MediaKind::sfz, sfz);
    refresh();
}

void GeneratorController::assignSfz (model::Generator generator, const juce::File& sfz)
{
    if (! playsSfz (generator))
        return;

    undoManager.beginNewTransaction();
    const bool wasEmpty = generator.getSounds().empty();
    const auto replaced = generator.getSfzFile().getFileNameWithoutExtension();
    generator.setSfzFile (sfz, &undoManager);
    nameAfterFirstMedia (generator, wasEmpty, sfz.getFileNameWithoutExtension(), replaced);
    rememberMedia (MediaKind::sfz, sfz);
    refresh();
}

void GeneratorController::chooseSfzForSelected()
{
    auto generator = getSelectedGenerator();

    if (! generator || ! playsSfz (*generator))
        return;

    const auto generatorId = generator->getId();

    launchSfzChooser ([this, generatorId] (const juce::File& sfz)
    {
        if (auto target = song.findGenerator (generatorId))
            assignSfz (*target, sfz);
    });
}

void GeneratorController::sfzDroppedOnSelected (const juce::File& sfz)
{
    if (auto generator = getSelectedGenerator(); generator && sfz.existsAsFile())
        assignSfz (*generator, sfz);
}

//==============================================================================
// Voicebanks

static constexpr const char* lastVoicebankDirectoryKey = "lastVoicebankDirectory";

void GeneratorController::launchVoicebankChooser (std::function<void (const juce::File&)> onChosen)
{
    const juce::File remembered (AppSettings::get()
                                     .getValue (lastVoicebankDirectoryKey));

    // Where voicebanks usually are: OpenUtau installs them here, and someone
    // with UTAU voicebanks most likely has OpenUtau.
    const auto openUtauSingers = voice::singers::openUtauFolder();

    const auto start = remembered.isDirectory()       ? remembered
                     : openUtauSingers.isDirectory()  ? openUtauSingers
                                                      : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);

    sampleChooser = std::make_unique<FileChooser> (TRANS ("Choose a voicebank folder"), start);

    sampleChooser->launchAsync (juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectDirectories,
                                [chosen = std::move (onChosen)] (const juce::FileChooser& chooser)
    {
        if (const auto folder = takeChosenFile (chooser.getURLResult()); folder.isDirectory())
        {
            AppSettings::get()
                .setValue (lastVoicebankDirectoryKey, folder.getParentDirectory().getFullPathName());
            chosen (folder);
        }
    });
}

void GeneratorController::addUtauGenerator (const juce::File& folder)
{
    showingVoicebankLoad (folder, [this, folder]
    {
        auto generator = addGenerator (voice::Voicebank::readName (folder), model::Generator::utauType, nullptr);
        generator.setVoicebankFolder (folder, &undoManager);
        rememberMedia (MediaKind::voicebank, folder);
        refresh();

        if (onVoiceUsed)
            onVoiceUsed (voice::Voicebank::readName (folder), {});
    });
}

void GeneratorController::showingVoicebankLoad (const juce::File& folder, std::function<void()> work)
{
    if (! runAfterShowing)
    {
        work();
        return;
    }

    runAfterShowing (TRANS ("Loading the voicebank <name>...").replace ("<name>", ActivityIndicator::shortName (voice::Voicebank::readName (folder))),
                     std::move (work));
}

void GeneratorController::assignVoicebank (model::Generator generator, const juce::File& folder)
{
    if (! generator.isUtau() || ! folder.isDirectory())
        return;

    // By id, not the generator itself: the song can change while the line
    // saying so is being drawn.
    showingVoicebankLoad (folder, [this, id = generator.getId(), folder]
    {
        if (auto target = song.findGenerator (id); target && target->isUtau())
            assignVoicebankNow (*target, folder);
    });
}

void GeneratorController::assignVoicebankNow (model::Generator generator, const juce::File& folder)
{
    // A UST's singers with no voice at all are given it together.
    juce::StringArray ids { generator.getId() };
    const bool isAwaiting = std::any_of (awaitingVoice.begin(), awaitingVoice.end(),
                                         [&ids] (const AwaitingVoice& w) { return w.generatorId == ids[0]; });

    if (isAwaiting && generator.getSounds().empty())
        ids.mergeArray (singersAwaiting (false));

    assignVoicebankNow (ids, folder);
}

void GeneratorController::assignVoicebankNow (const juce::StringArray& generatorIds, const juce::File& folder)
{
    undoManager.beginNewTransaction();
    std::optional<voice::ust::OtoTiming> otoTiming;   // read once, and only for a UST's

    for (const auto& id : generatorIds)
    {
        auto singer = song.findGenerator (id);

        if (! singer || ! singer->getTypeInfo().readsSingParams)   // gone, or made another instrument, since
            continue;

        const bool wasEmpty = singer->getSounds().empty();
        const auto replaced = wasEmpty ? juce::String() : voice::Voicebank::readName (singer->getVoicebankFolder());
        singer->setVoicebankFolder (folder, &undoManager);

        for (const auto& waiting : awaitingVoice)
        {
            if (waiting.generatorId != id)
                continue;

            if (! otoTiming)
                otoTiming = voice::ust::otoTimingOf (folder);

            if (auto pattern = singer->findPattern (waiting.patternId); pattern && *otoTiming)
                voice::ust::applyTiming (waiting.part, *pattern, *otoTiming, &undoManager);
        }

        if (id == generatorIds[0])
            nameAfterFirstMedia (*singer, wasEmpty, voice::Voicebank::readName (folder), replaced);
    }

    rememberMedia (MediaKind::voicebank, folder);
    refresh();
}

juce::StringArray GeneratorController::singersAwaiting (bool withStandIns) const
{
    juce::StringArray ids;

    for (const auto& waiting : awaitingVoice)
        if (const auto singer = song.findGenerator (waiting.generatorId);
            singer && singer->getTypeInfo().readsSingParams && (singer->getSounds().empty() || (withStandIns && waiting.hasStandIn)))
            ids.add (waiting.generatorId);

    return ids;
}

std::vector<model::Generator> GeneratorController::liveVoiceTargets() const
{
    std::vector<model::Generator> singers;

    for (const auto& id : voiceTargets)
        if (const auto singer = song.findGenerator (id); singer && singer->getTypeInfo().readsSingParams)
            singers.push_back (*singer);

    return singers;
}

juce::String GeneratorController::describeVoiceTargets() const
{
    const auto singers = liveVoiceTargets();

    if (singers.empty())
        return {};

    if (singers.size() == 1)
        return TRANS ("Sing <name> with This").replace ("<name>", ActivityIndicator::shortName (singers[0].getName()));

    const bool allEmpty = std::all_of (singers.begin(), singers.end(), [] (const auto& s) { return s.getSounds().empty(); });
    return (allEmpty ? TRANS ("Sing with This (<n> parts with no voicebank)") : TRANS ("Sing with This (<n> parts)"))
               .replace ("<n>", juce::String ((int) singers.size()));
}

void GeneratorController::libraryOpened()
{
    voiceTargets = singersAwaiting (false);
}

bool GeneratorController::hasStandInVoices() const
{
    return singersAwaiting (true).size() > singersAwaiting (false).size();
}

void GeneratorController::chooseVoicesForUst()
{
    voiceTargets = singersAwaiting (true);

    if (onOpenVoiceLibrary)
        onOpenVoiceLibrary();
}

void GeneratorController::ustOpened (const model::ustsong::Result& result, const std::vector<voice::ust::ImportedUst>& parts,
                                     const std::vector<model::ustsong::Voice>& voices)
{
    awaitingVoice.clear();

    if (result.singers.empty())
        return;

    for (size_t i = 0; i < result.singers.size() && i < parts.size(); ++i)
    {
        const bool isEmpty = result.singers[i].getSounds().empty();

        if (isEmpty || i >= voices.size() || ! voices[i].isSingers)
            awaitingVoice.push_back ({ result.singers[i].getId(), result.singers[i].getPattern (0).getId(), parts[i], ! isEmpty });
    }

    const auto withNone = singersAwaiting (false);
    selectGenerator (withNone.isEmpty() ? result.singers.front().getId() : withNone[0]);

    // For those alone: a stand-in sings already, and is changed when asked.
    if (! withNone.isEmpty())
    {
        voiceTargets = withNone;

        if (onOpenVoiceLibrary)
            onOpenVoiceLibrary();
    }
}

juce::File GeneratorController::getLastVoicebank() const
{
    for (const auto& item : getRecentMedia (MediaKind::voicebank))
        return item.file;

    return {};
}

juce::Array<juce::File> GeneratorController::getVoicebankPlaces() const
{
    juce::Array<juce::File> places;

    for (const auto& item : getRecentMedia (MediaKind::voicebank))
        places.addIfNotAlreadyThere (item.file);

    // All of the library's: the list above stops at so many.
    if (soundLibrary != nullptr)
        for (const auto& [pack, entry] : soundLibrary->getInstalledEntries (SoundLibrary::Kind::voicebank))
            places.addIfNotAlreadyThere (entry);

    places.add (appfiles::unpackedVoicebanks());

    // Before the folder below, which can be one as big as Downloads, and the
    // search stops after so many.
    places.add (voice::singers::openUtauFolder());

    if (const auto chosenIn = AppSettings::get().getValue (lastVoicebankDirectoryKey); juce::File::isAbsolutePath (chosenIn))
        places.add (juce::File (chosenIn));

    return places;
}

void GeneratorController::chooseVoicebankForSelected()
{
    // A zip is one file, which any system can hand over.
    if (! appfiles::canChooseFolders)
    {
        chooseVoicebankZipForSelected();
        return;
    }

    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isUtau())
        return;

    const auto generatorId = generator->getId();

    launchVoicebankChooser ([this, generatorId] (const juce::File& folder)
    {
        if (auto target = song.findGenerator (generatorId))
            assignVoicebank (*target, folder);
    });
}

void GeneratorController::setVoiceStyleValueForSelected (const juce::Identifier& id, double value)
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isUtau())
        return;

    undoManager.beginNewTransaction();
    generator->setVoiceStyleValue (id, value, &undoManager);
}

void GeneratorController::setPadParameterForSelected (int pad, int parameter, double value)
{
    if (auto generator = getSelectedGenerator())
        if (auto sound = drumkit::findSoundForPad (*generator, pad))
        {
            undoManager.beginNewTransaction();
            if (parameter == 0) sound->setGainDb ((float) value, &undoManager);
            if (parameter == 1) sound->setRootNote (drumkit::getNoteForPad (pad) - (int) value, &undoManager);
            if (parameter == 2) sound->setLengthSeconds (value, &undoManager);
        }
}

void GeneratorController::openSoundLibrary()
{
    if (onOpenSoundLibrary)
        onOpenSoundLibrary();
}

void GeneratorController::getVoiceForSelected()
{
    const auto generator = getSelectedGenerator();

    if (! generator || ! generator->getTypeInfo().readsSingParams)
        return;

    // One of a UST's that have none is given it together with the others.
    const auto awaiting = singersAwaiting (false);
    voiceTargets = awaiting.contains (generator->getId()) ? awaiting : juce::StringArray { generator->getId() };

    if (onOpenVoiceLibrary)
        onOpenVoiceLibrary();
}

juce::String GeneratorController::describeMissingVoice() const
{
    const auto singers = liveVoiceTargets();

    if (singers.empty() || ! std::all_of (singers.begin(), singers.end(), [] (const auto& s) { return s.getSounds().empty(); }))
        return {};

    const auto isFromUst = std::any_of (awaitingVoice.begin(), awaitingVoice.end(),
                                        [&singers] (const AwaitingVoice& w) { return w.generatorId == singers[0].getId(); });

    return isFromUst ? TRANS ("The UST is open. To hear it sung, choose a voicebank, download it, then use it.")
                     : TRANS ("This singer has no voice yet. Choose a voicebank, download it, then use it.");
}

double GeneratorController::getBeatsPerBar() const
{
    return song.getTimeSigAt (0.0).getBeatsPerBar();
}

void GeneratorController::voicebankDroppedOnSelected (const juce::File& folderOrZip)
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isUtau())
        return;

    if (folderOrZip.existsAsFile() && folderOrZip.hasFileExtension ("zip"))
        installVoicebankZip (folderOrZip, generator->getId());
    else
        assignVoicebank (*generator, folderOrZip);
}

//==============================================================================
// A voicebank's zip

// The unpacking, on a thread so the app stays usable through the seconds a
// bank of a few hundred megabytes takes, and the result handed back on the
// message thread. Destroying it stops the thread, and archive::install then
// takes away what it had written.
class GeneratorController::ZipInstall : private juce::Thread
{
public:
    using Done = std::function<void (const voice::archive::InstallResult&)>;

    ZipInstall (juce::File zipToUnpack, Done onDone)
        : juce::Thread ("Carve voicebank zip"), zip (std::move (zipToUnpack)), done (std::move (onDone))
    {
        startThread();
    }

    ~ZipInstall() override
    {
        *alive = false;
        stopThread (10000);
    }

    const juce::File& getZip() const  { return zip; }
    float getProgress() const          { return progress.load(); }

private:
    void run() override
    {
        auto outcome = voice::archive::install (zip, appfiles::unpackedVoicebanks(), [this] (double fraction)
        {
            progress = (float) fraction;
            return ! threadShouldExit();
        });

        juce::MessageManager::callAsync ([alivePtr = alive, onDone = done, result = std::move (outcome)]
        {
            if (*alivePtr)
                onDone (result);
        });
    }

    const juce::File zip;
    const Done done;
    std::atomic<float> progress { 0.0f };

    // Read on the message thread only, after the thread has posted: false
    // once this is gone, so a result that arrives after it is dropped.
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
};

static constexpr const char* lastVoicebankZipDirectoryKey = "lastVoicebankZipDirectory";

void GeneratorController::chooseVoicebankZipForSelected()
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isUtau())
        return;

    const juce::File remembered (AppSettings::get()
                                     .getValue (lastVoicebankZipDirectoryKey));

    sampleChooser = std::make_unique<FileChooser> (TRANS ("Choose a voicebank zip"),
                                                         remembered.isDirectory() ? remembered
                                                                                  : juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                                                                                        .getChildFile ("Downloads"),
                                                         "*.zip");

    sampleChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                [this, generatorId = generator->getId()] (const juce::FileChooser& chooser)
    {
        if (const auto zip = takeChosenFile (chooser.getURLResult()); zip.existsAsFile())
        {
            AppSettings::get()
                .setValue (lastVoicebankZipDirectoryKey, zip.getParentDirectory().getFullPathName());
            installVoicebankZip (zip, generatorId);
        }
    });
}

void GeneratorController::installVoicebankZip (const juce::File& zip, const juce::String& generatorId)
{
    if (zipInstall != nullptr)
    {
        showMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Voicebank"),
                     TRANS ("<file> is still being unpacked. Try again once it is done.")
                         .replace ("<file>", zipInstall->getZip().getFileName()));
        return;
    }

    zipInstall = std::make_unique<ZipInstall> (zip, [this, generatorId, zipName = zip.getFileName()]
                                                    (const voice::archive::InstallResult& result)
    {
        zipInstall.reset();

        using Problem = voice::archive::InstallResult::Problem;

        if (result.problem == Problem::cancelled)
            return;

        if (result.problem != Problem::none)
        {
            const auto message = [&]
            {
                switch (result.problem)
                {
                    case Problem::notAZip:      return TRANS ("<file> is not a zip this can read.").replace ("<file>", zipName);
                    case Problem::noOtoIni:     return TRANS ("<file> has no oto.ini in it, so it is not a UTAU voicebank.").replace ("<file>", zipName);
                    case Problem::cannotCreate: return TRANS ("Could not create <folder>.").replace ("<folder>", result.detail);
                    case Problem::cannotUnpack: return TRANS ("Could not unpack <name>. Is there room on the disk?").replace ("<name>", result.detail);
                    case Problem::cannotMove:   return TRANS ("Could not move the voicebank into place.");
                    case Problem::none:
                    case Problem::cancelled:    break;
                }

                return juce::String();
            }();

            showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Could not add the voicebank"), message);
            return;
        }

        // To the generator it was meant for, even if another is selected by
        // now; if that one has gone, the bank is still in the recent list.
        if (auto target = song.findGenerator (generatorId); target && target->isUtau())
            assignVoicebank (*target, result.folder);
        else
            rememberMedia (MediaKind::voicebank, result.folder);
    });
}

std::optional<ActivityIndicator::Activity> GeneratorController::getVoicebankUnpacking() const
{
    if (zipInstall == nullptr)
        return std::nullopt;

    return ActivityIndicator::Activity { TRANS ("Unpacking <file>...").replace ("<file>", ActivityIndicator::shortName (zipInstall->getZip().getFileName())),
                      zipInstall->getProgress() };
}

//==============================================================================
// Break slicer

static constexpr const char* lastBreakDirectoryKey = "lastBreakDirectory";

void GeneratorController::launchBreakChooser (std::function<void (const juce::File&)> onChosen)
{
    const juce::File remembered (AppSettings::get()
                                     .getValue (lastBreakDirectoryKey));

    sampleChooser = std::make_unique<FileChooser> (
        TRANS ("Choose a drum loop"),
        remembered.isDirectory() ? remembered : getSampleBrowseDirectory(),
        audioFormats->readers.getWildcardForAllFormats());

    sampleChooser->launchAsync (juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectFiles,
                                [chosen = std::move (onChosen)] (const juce::FileChooser& chooser)
    {
        if (const auto loop = takeChosenFile (chooser.getURLResult()); loop.existsAsFile())
        {
            AppSettings::get()
                .setValue (lastBreakDirectoryKey, loop.getParentDirectory().getFullPathName());
            chosen (loop);
        }
    });
}

double GeneratorController::getBreakLoopSeconds (const model::Generator& generator)
{
    const auto file = generator.getBreakFile();

    if (file != breakLengthFile || file.getLastModificationTime() != breakLengthStamp)
    {
        breakLengthFile = file;
        breakLengthStamp = file.getLastModificationTime();
        breakLengthSeconds = model::readAudioFileLengthSeconds (file);
    }

    return breakLengthSeconds;
}

void GeneratorController::assignBreak (model::Generator generator, const juce::File& loop)
{
    if (! generator.isBreak() || ! audioFormats->canOpen (loop))
        return;

    const auto seconds = model::readAudioFileLengthSeconds (loop);

    if (seconds <= 0.0)
        return;

    const auto beatsPerBar = song.getTimeSigAt (0.0).getBeatsPerBar();

    // The patterns that played the old loop as recorded play the new one as
    // recorded too; found before the old cuts are replaced, since that is
    // what they are compared with.
    std::vector<model::Pattern> asRecorded;

    if (const auto oldSeconds = getBreakLoopSeconds (generator); oldSeconds > 0.0)
        for (const auto& pattern : generator.getPatterns())
            if (generator.playsBreakAsRecorded (pattern, oldSeconds, beatsPerBar))
                asRecorded.push_back (pattern);

    undoManager.beginNewTransaction();

    const bool wasEmpty = generator.getSounds().empty();
    generator.setBreakFile (loop, seconds, beatsPerBar, &undoManager);
    nameAfterFirstMedia (generator, wasEmpty, loop.getFileNameWithoutExtension());
    rememberMedia (MediaKind::breakLoop, loop);

    // Otherwise the loop as recorded goes in the pattern the slicer was made
    // with, while that one is still empty, or in a new one beside the user's
    // own. Either way the first thing a loaded break does is sound like
    // itself.
    if (asRecorded.empty())
        for (const auto& pattern : generator.getPatterns())
            if (pattern.getId() == selectedPatternId && pattern.isEmpty())
                asRecorded.push_back (pattern);

    if (asRecorded.empty())
        selectedPatternId = generator.createBreakPattern (seconds, beatsPerBar, &undoManager).getId();

    for (auto& pattern : asRecorded)
        generator.fillBreakAsRecorded (pattern, seconds, beatsPerBar, &undoManager);

    selectedGeneratorId = generator.getId();
    refresh();
    fireSelectionChanged();
}

void GeneratorController::chooseBreakForSelected()
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isBreak())
        return;

    const auto generatorId = generator->getId();

    launchBreakChooser ([this, generatorId] (const juce::File& loop)
    {
        if (auto target = song.findGenerator (generatorId))
            assignBreak (*target, loop);
    });
}

void GeneratorController::breakDroppedOnSelected (const juce::File& loop)
{
    if (auto generator = getSelectedGenerator())
        assignBreak (*generator, loop);
}

void GeneratorController::editBreak (const std::function<void (model::Generator&, double)>& edit)
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isBreak())
        return;

    const auto seconds = getBreakLoopSeconds (*generator);
    const auto beatsPerBar = song.getTimeSigAt (0.0).getBeatsPerBar();

    std::vector<model::Pattern> asRecorded;

    for (const auto& pattern : generator->getPatterns())
        if (generator->playsBreakAsRecorded (pattern, seconds, beatsPerBar))
            asRecorded.push_back (pattern);

    undoManager.beginNewTransaction();
    edit (*generator, seconds);

    for (auto& pattern : asRecorded)
        generator->fillBreakAsRecorded (pattern, seconds, beatsPerBar, &undoManager);
}

void GeneratorController::setBreakCutsForSelected (const std::vector<double>& cuts)
{
    editBreak ([&] (model::Generator& generator, double seconds)
    {
        generator.setBreakSlices (cuts, seconds, &undoManager);
    });
}

void GeneratorController::moveBreakCutForSelected (int index, double seconds)
{
    editBreak ([&] (model::Generator& generator, double loopSeconds)
    {
        generator.moveBreakSlice (index, seconds, loopSeconds, &undoManager);
    });
}

void GeneratorController::addBreakCutForSelected (double seconds)
{
    editBreak ([&] (model::Generator& generator, double loopSeconds)
    {
        generator.insertBreakSlice (seconds, loopSeconds, &undoManager);
    });
}

void GeneratorController::removeBreakCutForSelected (int index)
{
    editBreak ([&] (model::Generator& generator, double)
    {
        generator.removeBreakSlice (index, &undoManager);
    });
}

void GeneratorController::setBreakBarsForSelected (int bars)
{
    if (auto generator = getSelectedGenerator(); ! generator || generator->getBreakBars() == bars)
        return;

    editBreak ([&] (model::Generator& generator, double)
    {
        generator.setBreakBars (bars, &undoManager);
    });
}

void GeneratorController::setBreakRepitchForSelected (bool repitch)
{
    if (auto generator = getSelectedGenerator(); generator && generator->isBreak()
                                                 && generator->isBreakRepitched() != repitch)
    {
        undoManager.beginNewTransaction();
        generator->setBreakRepitched (repitch, &undoManager);
    }
}

//==============================================================================
// History

namespace
{
    const char* recentKeyFor (MediaKind kind)
    {
        switch (kind)
        {
            case MediaKind::sample:     return "recentSamples";
            case MediaKind::soundFont:  return "recentSoundFonts";
            case MediaKind::sfz:        return "recentSfz";
            case MediaKind::voicebank:  return "recentVoicebanks";
            case MediaKind::breakLoop:  return "recentBreaks";
        }

        return "recentSamples";
    }

    constexpr int maxRecentMedia = 10;
}

void GeneratorController::rememberMedia (MediaKind kind, const juce::File& file)
{
    auto& properties = AppSettings::get();

    juce::RecentlyOpenedFilesList recent;
    recent.setMaxNumberOfItems (maxRecentMedia);
    recent.restoreFromString (properties.getValue (recentKeyFor (kind)));
    recent.addFile (file);
    properties.setValue (recentKeyFor (kind), recent.toString());
}

std::vector<RecentMediaList::Item> GeneratorController::getRecentMedia (MediaKind kind) const
{
    juce::RecentlyOpenedFilesList recent;
    recent.setMaxNumberOfItems (maxRecentMedia);
    recent.restoreFromString (AppSettings::get().getValue (recentKeyFor (kind)));

    std::vector<RecentMediaList::Item> items;

    for (int i = 0; i < recent.getNumFiles(); ++i)
    {
        const auto file = recent.getFile (i);

        if (kind == MediaKind::voicebank ? ! file.isDirectory() : ! file.existsAsFile())
            continue;   // moved or deleted since: nothing to load

        items.push_back ({ file, kind == MediaKind::voicebank ? voice::Voicebank::readName (file)
                                                              : file.getFileName() });
    }

    // Then whatever the sound library has installed and the list does not
    // already show.
    if (soundLibrary != nullptr && (kind == MediaKind::voicebank || kind == MediaKind::soundFont || kind == MediaKind::sfz))
    {
        const auto libraryKind = kind == MediaKind::voicebank ? SoundLibrary::Kind::voicebank
                               : kind == MediaKind::sfz       ? SoundLibrary::Kind::sfz
                                                              : SoundLibrary::Kind::soundFont;

        for (const auto& [pack, entry] : soundLibrary->getInstalledEntries (libraryKind))
        {
            const auto listed = std::find_if (items.begin(), items.end(),
                                              [&e = entry] (const RecentMediaList::Item& i) { return i.file == e; });

            if (listed == items.end())
                items.push_back ({ entry, pack.displayName(), true });
            else
                *listed = { entry, pack.displayName(), true };
        }
    }

    return items;
}

void GeneratorController::addFromLibrary (MediaKind kind, const juce::File& entry)
{
    if (kind == MediaKind::voicebank && entry.isDirectory())
    {
        // The library was opened for these singers: it is theirs, not another
        // singer's. They stay its targets, so another can be tried after it.
        if (! liveVoiceTargets().empty())
        {
            showingVoicebankLoad (entry, [this, ids = voiceTargets, entry]
            {
                assignVoicebankNow (ids, entry);

                juce::StringArray names;
                for (const auto& id : ids)
                    if (const auto singer = song.findGenerator (id); singer && singer->getVoicebankFolder() == entry)
                        names.add (singer->getName());

                if (onVoiceUsed && ! names.isEmpty())
                    onVoiceUsed (voice::Voicebank::readName (entry), names);
            });
            return;
        }

        addUtauGenerator (entry);
    }
    else if (kind == MediaKind::soundFont && entry.existsAsFile())
        addSoundFontGenerator (entry);
    else if (kind == MediaKind::sfz && entry.existsAsFile())
        addSfzGenerator (entry);
}

void GeneratorController::recentMediaChosen (MediaKind kind, const juce::File& file)
{
    auto generator = getSelectedGenerator();

    if (! generator)
        return;

    switch (kind)
    {
        case MediaKind::sample:     assignSample (*generator, file); break;
        case MediaKind::soundFont:  assignSoundFont (*generator, file); break;
        case MediaKind::sfz:        assignSfz (*generator, file); break;
        case MediaKind::voicebank:  assignVoicebank (*generator, file); break;
        case MediaKind::breakLoop:  assignBreak (*generator, file); break;
    }
}

void GeneratorController::nameAfterFirstMedia (model::Generator& generator, bool wasEmpty, const juce::String& newName,
                                               const juce::String& replacedName)
{
    if (newName.isEmpty())
        return;

    const auto name = generator.getName();

    if (wasEmpty ? givenNameStem (name, generator.getType()).isEmpty() : name != replacedName)
        return;

    // Its first pattern was named from the placeholder too ("Si1" for
    // "Singer 1"); while that one is still empty and still so named, it
    // follows the generator's new name the way it would have been named
    // from it. A pattern with notes in it is the user's by now.
    for (auto pattern : generator.getPatterns())
        if (pattern.getNumNotes() == 0
             && pattern.getName() == model::patternStemForGenerator (name) + "1")
            pattern.setName (model::patternStemForGenerator (newName) + "1", &undoManager);

    generator.setName (newName, &undoManager);
}

bool GeneratorController::canImportAudioFiles (const juce::StringArray& files) const
{
    for (const auto& path : files)
        if (audioFormats->canOpen (juce::File (path)))
            return true;

    return false;
}

void GeneratorController::sampleFilesDropped (const juce::StringArray& files)
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->isSampler())
        return;

    for (const auto& path : files)
    {
        if (const juce::File sample (path); audioFormats->canOpen (sample))
        {
            assignSample (*generator, sample);
            return;
        }
    }
}

void GeneratorController::loadSampleIntoSelected (const juce::File& sample)
{
    auto generator = getSelectedGenerator();

    // A picture is not a sample: it goes onto a video track, which has no
    // instrument to load and shows its pictures as clips on the playlist.
    if (visual::MediaCache::isSupported (sample))
    {
        loadPicture (generator, sample);
        return;
    }

    if (! audioFormats->canOpen (sample))
        return;

    // A slicer takes the file as its loop.
    if (generator && generator->isBreak())
    {
        assignBreak (*generator, sample);
        return;
    }

    if (generator && generator->isDrumKit())
    {
        // The first pad with nothing on it: filling a kit from the browser
        // is one double-click per pad, in pad order. A full kit takes
        // nothing -- replacing a pad by accident is what the pad menu is for.
        for (int pad = 0; pad < drumkit::numPads; ++pad)
        {
            if (! drumkit::findSoundForPad (*generator, pad))
            {
                assignPadSample (*generator, pad, sample);
                return;
            }
        }

        return;
    }

    if (generator && generator->isSampler())
    {
        assignSample (*generator, sample);
        return;
    }

    addSamplerGenerator (sample);
}

model::Generator GeneratorController::loadPicture (std::optional<model::Generator> generator, const juce::File& picture,
                                                   std::optional<model::VisualLook::Rate> rate)
{
    // Into the selected video track, at the playhead the way New Flipbook
    // lands. With anything else selected a new video track takes it, as a
    // sample with no sampler to take it makes a new sampler, and as a picture
    // dropped on a row of sound does on the playlist.
    if (generator && generator->showsPictures())
        undoManager.beginNewTransaction();
    else
        generator = addGenerator ("Video", model::Generator::visualSamplerType, nullptr);

    const auto slot = model::findPictureSlot (song, *generator, getPlayheadBeat ? getPlayheadBeat() : 0.0);
    auto clip = song.getPlaylist().addVisualClip (*generator, picture, slot.startBeat, slot.lengthBeats, &undoManager);

    if (rate)
        model::VisualLook (clip.state).setRate (*rate, &undoManager);

    if (onPicturePlaced)
        onPicturePlaced();

    return *generator;
}

//==============================================================================
// Drum pads

void GeneratorController::padClicked (int pad, juce::Rectangle<int> screenArea)
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->hasPads())
        return;

    const auto generatorId = generator->getId();

    // The generator is looked up again inside every callback: the chooser and
    // the menu are asynchronous, and the song may have been replaced by then.
    auto chooseSample = [this, generatorId, pad]
    {
        launchSampleChooser ([this, generatorId, pad] (const juce::File& file)
        {
            if (auto target = song.findGenerator (generatorId))
                assignPadSample (*target, pad, file);
        });
    };

    const auto existing = drumkit::findSoundForPad (*generator, pad);

    if (! existing)
    {
        chooseSample();
        return;
    }

    juce::PopupMenu menu;
    menu.addItem (1, TRANS ("Replace sample..."));
    menu.addSeparator();
    menu.addItem (2, TRANS ("Clear pad"));

    menu.showMenuAsync (menuOptions (juce::PopupMenu::Options().withTargetScreenArea (screenArea)),
                        [this, generatorId, pad, chooseSample] (int result)
    {
        if (result == 1)
        {
            chooseSample();
        }
        else if (result == 2)
        {
            if (auto target = song.findGenerator (generatorId))
                clearPad (*target, pad);
        }
    });
}

void GeneratorController::setPadSound (model::Generator& generator, int pad, const juce::File& sample)
{
    if (pad < 0 || pad >= drumkit::numPads)
        return;

    // Whatever the pad had goes: two sounds on one note would both fire, which
    // is never what assigning a sample to a pad means.
    if (auto existing = drumkit::findSoundForPad (generator, pad))
        generator.removeSound (*existing, &undoManager);

    const int note = drumkit::getNoteForPad (pad);
    auto sound = generator.addSound (sample, &undoManager);

    // Root note == the pad's note, so the sample plays back untransposed, and
    // a one-note key range, so it answers to this pad and nothing else.
    sound.setRootNote (note, &undoManager);
    sound.setKeyRange (note, note, &undoManager);
}

void GeneratorController::assignPadSample (model::Generator generator, int pad, const juce::File& sample)
{
    if (! generator.hasPads())
        return;

    undoManager.beginNewTransaction();
    setPadSound (generator, pad, sample);
    refresh();
}

void GeneratorController::newFlipbook (model::Generator generator, double startBeat,
                                       std::optional<double> lengthBeats)
{
    const auto file = appfiles::freshChild (appfiles::flipbooks(), generator.getName(),
                                            visual::Flipbook::fileExtension);

    if (! createFlipbook (file))
        return;

    undoManager.beginNewTransaction();
    auto playlist = song.getPlaylist();

    if (lengthBeats)
    {
        auto clip = playlist.addVisualClip (generator, file, startBeat, *lengthBeats, &undoManager);
        model::VisualLook (clip.state).setRate (model::VisualLook::Rate::fps12, &undoManager);
        editFlipbook (file);
        return;
    }

    // A bar at the playhead, or the first free bar after it.
    const auto slot = model::findPictureSlot (song, generator, startBeat);
    auto clip = playlist.addVisualClip (generator, file, slot.startBeat, slot.lengthBeats, &undoManager);

    // Drawn at a dozen frames a second unless told otherwise.
    model::VisualLook (clip.state).setRate (model::VisualLook::Rate::fps12, &undoManager);

    editFlipbook (file);
}

bool GeneratorController::createFlipbook (const juce::File& file)
{
    if (visual::Flipbook (visual::getFlipbookShape (song.getVideoShape())).save (file))
        return true;

    showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("New Flipbook"),
                 TRANS ("Could not write") + " " + appfiles::describe (file));
    return false;
}

// The key is from when the menus opened flipbooks.
static constexpr const char* lastGifDirectoryKey = "lastFlipbookDirectory";

juce::File GeneratorController::getGifBrowseDirectory() const
{
    const juce::File remembered (AppSettings::get().getValue (lastGifDirectoryKey));
    return remembered.isDirectory() ? remembered : appfiles::flipbooks();
}

std::optional<model::Generator> GeneratorController::findVideoTrack() const
{
    const auto isVideo = [] (const model::Generator& generator) { return generator.showsPictures(); };

    if (auto selected = getSelectedGenerator(); selected && isVideo (*selected))
        return selected;

    for (const auto& generator : song.getGenerators())
        if (isVideo (generator))
            return generator;

    return std::nullopt;
}

void GeneratorController::newFlipbookInSong()
{
    const auto track = findVideoTrack();
    const auto file = appfiles::freshChild (appfiles::flipbooks(), track ? track->getName() : "Video",
                                            visual::Flipbook::fileExtension);

    if (! createFlipbook (file))
        return;

    loadPicture (track, file, model::VisualLook::Rate::fps12);
    editFlipbook (file);
}

void GeneratorController::loadGif (const juce::String& generatorId)
{
    sampleChooser = std::make_unique<FileChooser> (TRANS ("Load GIF"), getGifBrowseDirectory(), "*.gif");

    sampleChooser->launchAsync (juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectFiles,
                                [this, generatorId] (const juce::FileChooser& chooser)
    {
        const auto file = takeChosenFile (chooser.getURLResult());

        if (! file.existsAsFile())
            return;

        if (const auto media = visual::getSharedMediaCache().get (file); media == nullptr || media->frames.empty())
        {
            showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Load GIF"), TRANS ("Could not read") + " " + appfiles::describe (file));
            return;
        }

        // Where the next chooser starts, and so that the song can still show
        // it at the next launch.
        AppSettings::get().setValue (lastGifDirectoryKey, file.getParentDirectory().getFullPathName());
        sandbox::rememberAccess (file);

        // Its row may be gone by now.
        auto track = generatorId.isEmpty() ? findVideoTrack() : song.findGenerator (generatorId);

        if (track || generatorId.isEmpty())
            loadPicture (track, file, visual::Flipbook::isFlipbookFile (file) ? std::optional (getFlipbookRate (file)) : std::nullopt);
    });
}

// A GIF made a flipbook and saved, on a thread: one of a few hundred frames
// takes seconds. As ZipInstall, destroying it stops the thread, and the result
// is handed back on the message thread.
class GeneratorController::GifImport : private juce::Thread
{
public:
    struct Outcome
    {
        std::optional<visual::FlipbookImport> imported;
        juce::File saved;       // none when it could not be written anywhere
    };

    using Done = std::function<void (const std::shared_ptr<Outcome>&)>;

    // Saved in the first of `folders` that takes it.
    GifImport (juce::File gifToRead, juce::Array<juce::File> foldersToTry, visual::Flipbook::Shape shapeWanted, Done onDone)
        : juce::Thread ("Carve GIF import"), gif (std::move (gifToRead)), folders (std::move (foldersToTry)), wanted (shapeWanted), done (std::move (onDone))
    {
        startThread();
    }

    // Waited for however long: it stops between frames, and what follows
    // them is one file written.
    ~GifImport() override
    {
        *alive = false;
        stopThread (-1);
    }

    const juce::File& getFile() const  { return gif; }
    float getProgress() const          { return progress.load(); }

private:
    void run() override
    {
        auto outcome = std::make_shared<Outcome>();

        if (juce::MemoryBlock data; gif.loadFileAsData (data))
            outcome->imported = visual::importGif (data.getData(), data.getSize(), [this] (double fraction)
            {
                progress = (float) fraction * 0.8f;
                return ! threadShouldExit();
            }, wanted);

        if (threadShouldExit())
            return;

        if (outcome->imported)
        {
            const auto name = gif.getFileNameWithoutExtension() + " (Flipbook)";

            for (const auto& folder : folders)
            {
                const auto file = appfiles::freshChild (folder, name, visual::Flipbook::fileExtension);

                if (outcome->imported->book.save (file))
                {
                    outcome->saved = file;
                    break;
                }
            }
        }

        juce::MessageManager::callAsync ([alivePtr = alive, onDone = done, outcome]
        {
            if (*alivePtr)
                onDone (outcome);
        });
    }

    const juce::File gif;
    const juce::Array<juce::File> folders;
    const visual::Flipbook::Shape wanted;
    const Done done;
    std::atomic<float> progress { 0.0f };
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);   // as ZipInstall's
};

void GeneratorController::importGifAsFlipbook (const juce::File& gif)
{
    if (gifImport != nullptr)
    {
        showMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Edit Flipbook"),
                     TRANS ("<file> is still being opened. Try again once it is done.")
                         .replace ("<file>", gifImport->getFile().getFileName()));
        return;
    }

    // Beside the GIF, or with the app's own where nothing can be written
    // there: elsewhere in Files on the iPad, or, inside the sandbox, the
    // folder of a file that was chosen on its own.
    juce::Array<juce::File> folders;

    if (appfiles::canSaveInPlace (gif))
        folders.add (gif.getParentDirectory());

    folders.addIfNotAlreadyThere (appfiles::flipbooks());

    gifImport = std::make_unique<GifImport> (gif, folders, visual::getFlipbookShape (song.getVideoShape()), [this, gif] (const std::shared_ptr<GifImport::Outcome>& outcome)
    {
        gifImport.reset();

        if (! outcome->imported)
        {
            showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Edit Flipbook"), TRANS ("Could not read") + " " + appfiles::describe (gif));
            return;
        }

        if (outcome->saved == juce::File())
        {
            showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Edit Flipbook"),
                         TRANS ("Could not write") + " " + appfiles::describe (appfiles::flipbooks()));
            return;
        }

        // Every clip that shows the GIF, as every clip that shows a flipbook
        // changes with it. None may be left: undone, or another song opened.
        std::vector<model::VisualClip> showing;

        for (const auto& clip : song.getPlaylist().getVisualClips())
            if (clip.getFile() == gif)
                showing.push_back (clip);

        if (showing.empty())
        {
            outcome->saved.deleteFile();   // made just now, and of no use to anyone
            return;
        }

        sandbox::rememberAccess (outcome->saved);
        undoManager.beginNewTransaction();

        for (auto& clip : showing)
            clip.setFile (outcome->saved, &undoManager);

        if (! editFlipbook (outcome->saved))
            return;

        const bool beside = outcome->saved.getParentDirectory() == gif.getParentDirectory();

        // Only what the user would not see for themselves.
        juce::StringArray notes;

        if (outcome->imported->coloursReduced)
            notes.add (TRANS ("It has <n> colours, more than the 256 a flipbook can have, so they were reduced to that many.")
                           .replace ("<n>", juce::String (outcome->imported->numColours)));

        if (outcome->imported->framesLeftOut > 0)
            notes.add (TRANS ("The last <n> frames were left out: a flipbook has at most 999.")
                           .replace ("<n>", juce::String (outcome->imported->framesLeftOut)));

        if (! beside)
            notes.add (TRANS ("What you draw is saved in <file>.").replace ("<file>", appfiles::describe (outcome->saved)));

        if (! notes.isEmpty())
        {
            notes.add (TRANS ("The original GIF was not changed."));
            showMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Edit Flipbook"), notes.joinIntoString ("\n\n"));
        }
    });
}

std::optional<ActivityIndicator::Activity> GeneratorController::getGifImporting() const
{
    if (gifImport == nullptr)
        return std::nullopt;

    return ActivityIndicator::Activity { TRANS ("Opening <file>...").replace ("<file>", ActivityIndicator::shortName (gifImport->getFile().getFileName())),
                                         gifImport->getProgress() };
}

void GeneratorController::editClipPicture (const juce::File& file)
{
    // A GIF from anywhere else has no drawing in it to go on with: one is
    // made from its pictures, in a file of its own.
    if (visual::Flipbook::isFlipbookFile (file))
        editFlipbook (file);
    else
        importGifAsFlipbook (file);
}

std::optional<model::VisualLook::Rate> GeneratorController::findClipRate (const juce::File& file) const
{
    for (const auto& clip : song.getPlaylist().getVisualClips())
        if (clip.getFile() == file)
            return model::VisualLook (clip.state).getRate();

    return std::nullopt;
}

std::optional<double> GeneratorController::getClipFrameSeconds (const juce::File& file) const
{
    const auto rate = findClipRate (file);

    if (! rate)
        return std::nullopt;

    const auto beatSeconds = 60.0 / song.getTempoAt (0.0);

    switch (*rate)
    {
        case model::VisualLook::Rate::sixteenth:  return beatSeconds / 4.0;
        case model::VisualLook::Rate::eighth:     return beatSeconds / 2.0;
        case model::VisualLook::Rate::quarter:    return beatSeconds;
        case model::VisualLook::Rate::fps8:       return 1.0 / 8.0;
        case model::VisualLook::Rate::fps12:      return 1.0 / 12.0;
        case model::VisualLook::Rate::source:     break;
    }

    return std::nullopt;
}

model::VisualLook::Rate GeneratorController::getFlipbookRate (const juce::File& file)
{
    using Rate = model::VisualLook::Rate;
    const auto book = visual::Flipbook::load (file);

    // Named where a clip's Speed has it, so the clip's panel reads as a new
    // flipbook's does.
    switch ((book ? book->getFrameRate() : std::nullopt).value_or (visual::Flipbook::defaultFrameRate))
    {
        case 8:   return Rate::fps8;
        case 12:  return Rate::fps12;
        default:  return Rate::source;
    }
}

juce::String GeneratorController::placeFlipbookInSong (const juce::File& file)
{
    // As fast as it has been playing in the editor: a second clip like the
    // first, and the first at the file's own speed.
    const auto rate = findClipRate (file).value_or (getFlipbookRate (file));

    return TRANS ("Placed on <track>").replace ("<track>", loadPicture (getSelectedGenerator(), file, rate).getName());
}

juce::String GeneratorController::getFlipbookNameToPlace() const
{
    if (flipbookWindow == nullptr || findClipRate (flipbookWindow->getEditor().getFile()))
        return {};

    return flipbookWindow->getEditor().getFile().getFileNameWithoutExtension();
}

void GeneratorController::placeOpenFlipbook()
{
    if (flipbookWindow != nullptr)
        flipbookWindow->getEditor().placeInSong();
}

bool GeneratorController::closeFlipbook()
{
    if (flipbookWindow == nullptr)
        return true;

    if (! flipbookWindow->closeQuietly())
    {
        bringForward (*flipbookWindow);
        flipbookWindow->closeButtonPressed();   // asks what to do
        return false;
    }

    flipbookWindow.reset();
    return true;
}

bool GeneratorController::editFlipbook (const juce::File& file)
{
    // Open already: brought forward, never loaded a second time -- the copy
    // on disk may be a moment behind the one in the window.
    if (flipbookWindow != nullptr && flipbookWindow->getEditor().getFile() == file)
    {
        bringForward (*flipbookWindow);
        return true;
    }

    // Another one open: saved before this one is read, and left open (with
    // the user told) if it cannot be.
    if (! closeFlipbook())
        return false;

    bool damaged = false;
    auto book = visual::Flipbook::load (file, &damaged);

    if (! book || damaged)
    {
        // A damaged one still plays what could be read, but is not opened:
        // saving that over the file would make the damage permanent.
        showMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Edit Flipbook"),
                     TRANS ("Could not read") + " " + appfiles::describe (file)
                         + (damaged ? "\n\n" + TRANS ("Part of it is damaged, so it was not opened and nothing in it was changed.")
                                    : juce::String()));
        return false;
    }

    auto editor = std::make_unique<FlipbookEditor> (std::move (*book), file);

    // Played in the editor as the first clip that shows it plays it.
    editor->getClipFrameSeconds = [this, file] { return getClipFrameSeconds (file); };
    editor->setPlaceInSong ([this] (const juce::File& saved) { return placeFlipbookInSong (saved); },
                            [this] (const juce::File& saved) { return findClipRate (saved).has_value(); });
    editor->updateSpeed();

    // How the editor was last shown -- the backdrop, the panel's side, the
    // onion skin -- is
    // the user's, kept with the app's settings rather than in any one file.
    {
        auto& properties = AppSettings::get();
        FlipbookEditor::View view;
        view.backdrop = FlipbookEditor::backdropFromName (properties.getValue ("flipbookBackdrop"));
        view.panelOnRight = properties.getBoolValue ("flipbookPanelOnRight", false);

        auto& onion = view.onion;
        onion.shown = properties.getBoolValue ("flipbookOnion", onion.shown);
        onion.after = properties.getBoolValue ("flipbookOnionAfter", onion.after);
        onion.before = ! onion.after || properties.getBoolValue ("flipbookOnionBefore", onion.before);
        onion.loops = properties.getBoolValue ("flipbookOnionLoops", onion.loops);
        editor->setView (view);
    }

    editor->onViewChanged = [] (const FlipbookEditor::View& view)
    {
        auto& properties = AppSettings::get();
        properties.setValue ("flipbookBackdrop", FlipbookEditor::backdropName (view.backdrop));
        properties.setValue ("flipbookPanelOnRight", view.panelOnRight);
        properties.setValue ("flipbookOnion", view.onion.shown);
        properties.setValue ("flipbookOnionBefore", view.onion.before);
        properties.setValue ("flipbookOnionAfter", view.onion.after);
        properties.setValue ("flipbookOnionLoops", view.onion.loops);
    };

    editor->onSaved = [this] (const juce::File& saved)
    {
        visual::getSharedMediaCache().invalidate (saved);
        refresh();
    };

    flipbookWindow = std::make_unique<FlipbookWindow> (
        file.getFileNameWithoutExtension(), std::move (editor),
        [this] { juce::MessageManager::callAsync ([this] { flipbookWindow.reset(); }); });
    return true;
}

void GeneratorController::clearPad (model::Generator generator, int pad)
{
    auto sound = drumkit::findSoundForPad (generator, pad);

    if (! sound)
        return;

    undoManager.beginNewTransaction();
    generator.removeSound (*sound, &undoManager);
    refresh();
}

void GeneratorController::padFilesDropped (int startPad, const juce::StringArray& files)
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->hasPads())
        return;

    // One transaction for the whole drop: dropping a handful of one-shots at
    // once is a single gesture, and undo should take the whole kit back.
    undoManager.beginNewTransaction();

    int pad = startPad;

    for (const auto& path : files)
    {
        if (pad >= drumkit::numPads)
            break;

        const juce::File sample (path);

        if (audioFormats->canOpen (sample))
            setPadSound (*generator, pad++, sample);
    }

    refresh();
}

int GeneratorController::sendBreakSlicesToKit (const std::vector<int>& slices, const juce::String& kitId)
{
    auto slicer = getSelectedGenerator();

    if (! slicer || ! slicer->isBreak() || slices.empty())
        return 0;

    const auto loop = slicer->getBreakFile();
    const auto loopSeconds = getBreakLoopSeconds (*slicer);
    const auto cuts = slicer->getBreakSlices();

    if (loopSeconds <= 0.0 || cuts.empty())
        return 0;

    const auto slicerId = slicer->getId();
    const auto slicerPatternId = selectedPatternId;
    const auto stem = slicer->getName();

    std::optional<model::Generator> kit;

    if (kitId.isEmpty())
    {
        // addGenerator is its own transaction, and the pads go into it.
        kit = addGenerator (stem + " Kit", model::Generator::drumKitType, nullptr);
    }
    else
    {
        kit = song.findGenerator (kitId);

        if (! kit || ! kit->isDrumKit())
            return 0;

        undoManager.beginNewTransaction();
    }

    int sent = 0, pad = 0;

    for (const auto slice : slices)
    {
        if (slice < 0 || slice >= (int) cuts.size())
            continue;

        while (pad < drumkit::numPads && drumkit::findSoundForPad (*kit, pad))
            ++pad;

        if (pad >= drumkit::numPads)
            break;

        const auto start = cuts[(size_t) slice];
        const auto end = slice + 1 < (int) cuts.size() ? cuts[(size_t) slice + 1] : loopSeconds;

        setPadSound (*kit, pad, loop);

        if (auto sound = drumkit::findSoundForPad (*kit, pad))
        {
            sound->setRegion (start, end - start, &undoManager);
            sound->setName (stem + " #" + juce::String (slice + 1), &undoManager);
        }

        ++sent;
    }

    // Back on the slicer, so the next slice can be picked out without
    // going looking for it again.
    selectedGeneratorId = slicerId;
    selectedPatternId = slicerPatternId;
    refresh();
    fireSelectionChanged();
    return sent;
}

void GeneratorController::rememberBounce (const juce::File& file)
{
    rememberMedia (MediaKind::breakLoop, file);
    rememberMedia (MediaKind::sample, file);
}

std::vector<std::pair<juce::String, juce::String>> GeneratorController::getDrumKits() const
{
    std::vector<std::pair<juce::String, juce::String>> kits;

    for (const auto& generator : song.getGenerators())
        if (generator.isDrumKit())
            kits.emplace_back (generator.getId(), generator.getName());

    return kits;
}

void GeneratorController::addSlicerFromBounce (const juce::File& loop, double lengthBeats, const juce::String& name)
{
    const auto seconds = model::readAudioFileLengthSeconds (loop);

    if (seconds <= 0.0 || lengthBeats <= 0.0)
        return;

    const auto beatsPerBar = song.getTimeSigAt (0.0).getBeatsPerBar();
    auto slicer = addGenerator (name, model::Generator::breakType, nullptr);

    // Into addGenerator's transaction: one undo takes the whole bounce back.
    // The bars are known rather than guessed -- the render is exactly this
    // long -- and the cuts fall on the grid it was rendered from.
    slicer.setBreakFile (loop, seconds, beatsPerBar, &undoManager);
    slicer.setBreakBars (juce::jmax (1, (int) std::lround (lengthBeats / beatsPerBar)), &undoManager);

    const auto count = juce::jlimit (1, model::Generator::maxBreakSlices, (int) std::lround (lengthBeats * 4.0));
    std::vector<double> starts;

    for (int i = 0; i < count; ++i)
        starts.push_back (seconds * i / count);

    slicer.setBreakSlices (std::move (starts), seconds, &undoManager);
    rememberMedia (MediaKind::breakLoop, loop);

    // The pattern addGenerator made, filled with the loop as rendered.
    for (auto pattern : slicer.getPatterns())
        if (pattern.getId() == selectedPatternId)
            slicer.fillBreakAsRecorded (pattern, seconds, beatsPerBar, &undoManager);

    refresh();
    fireSelectionChanged();
}

//==============================================================================
// Selection

void GeneratorController::setSong (model::Song newSong)
{
    song.state.removeListener (this);
    song = std::move (newSong);
    song.state.addListener (this);

    selectedGeneratorId = song.getNumGenerators() > 0 ? song.getGenerator (0).getId()
                                                      : juce::String();
    selectedPatternId.clear();
    lastPatternByGenerator.clear();   // ids from another song mean nothing here
    awaitingVoice.clear();
    voiceTargets.clear();
    refresh();
    fireSelectionChanged();
}

void GeneratorController::selectGenerator (const juce::String& generatorId)
{
    if (generatorId == selectedGeneratorId || ! song.findGenerator (generatorId))
        return;

    // Selecting a generator selects the pattern it was last left on (its
    // first, the first time) unless the current pattern already belongs to
    // it; refresh does that.
    selectedGeneratorId = generatorId;
    refresh();
    fireSelectionChanged();
}

std::vector<GeneratorController::CurrentPattern> GeneratorController::getCurrentPatterns() const
{
    std::vector<CurrentPattern> current;

    for (const auto& generator : song.getGenerators())
    {
        if (generator.getNumPatterns() == 0)
            continue;

        // The selected generator's pattern is read from the selection itself:
        // the map is only written by ensureValidSelection, and a caller
        // reached from a selection change wants what was just picked.
        auto patternId = generator.getId() == selectedGeneratorId ? selectedPatternId : juce::String();

        if (patternId.isEmpty())
            if (const auto remembered = lastPatternByGenerator.find (generator.getId());
                remembered != lastPatternByGenerator.end() && generator.findPattern (remembered->second))
                patternId = remembered->second;

        if (patternId.isEmpty())
            patternId = generator.getPattern (0).getId();

        current.push_back ({ generator.getId(), patternId });
    }

    return current;
}

void GeneratorController::selectPattern (const juce::String& patternId)
{
    if (patternId.isEmpty())
        return;

    // refresh falls back to the first pattern if this id isn't one of the
    // selected generator's, so a stale id can't leave a bad selection.
    selectedPatternId = patternId;
    refresh();
    fireSelectionChanged();
}

std::optional<model::Generator> GeneratorController::getSelectedGenerator() const
{
    return song.findGenerator (selectedGeneratorId);
}

juce::String GeneratorController::getSelectedGeneratorId() const
{
    return selectedGeneratorId;
}

juce::String GeneratorController::getSelectedPatternId() const
{
    return selectedPatternId;
}

void GeneratorController::createPattern()
{
    auto generator = getSelectedGenerator();

    if (! generator || ! generator->playsPatterns())
        return;

    undoManager.beginNewTransaction();
    auto pattern = generator->createPattern (&undoManager, newPatternLengthBeats());
    selectedPatternId = pattern.getId();
    refresh();
    fireSelectionChanged();
}

void GeneratorController::clonePattern()
{
    auto generator = getSelectedGenerator();

    if (! generator)
        return;

    if (auto pattern = generator->findPattern (selectedPatternId))
        duplicatePattern (generator->getId(), pattern->getId(), generator->getId());
}

bool GeneratorController::capturePattern (const std::vector<model::capture::PlayedNote>& played)
{
    // A phrase is over once nothing has sounded for this many bars, which is
    // what tells the last idea from the one before it.
    constexpr double gapBars = 2.0;

    auto generator = getSelectedGenerator();

    if (! generator || ! generator->playsPatterns() || played.empty())
        return false;

    const auto beatsPerBar = newPatternLengthBeats();
    const auto captured = model::capture::toPattern (model::capture::lastPhrase (played, gapBars * beatsPerBar),
                                                     beatsPerBar);

    undoManager.beginNewTransaction ("Capture");
    auto pattern = generator->addPattern (generator->makeUniquePatternName ("Capture"),
                                          captured.lengthBeats, &undoManager);

    for (const auto& note : captured.notes)
        pattern.addNote (note.startBeat, note.lengthBeats, note.pitch, note.velocity, &undoManager);

    selectPattern (pattern.getId());
    return true;
}

//==============================================================================
// The pattern menu: rename, delete, copy to another generator, MIDI in and out

void GeneratorController::showPatternMenu (juce::Rectangle<int> screenArea,
                                           const std::function<void (juce::PopupMenu&)>& addRollItems)
{
    auto generator = getSelectedGenerator();

    // An audio generator has no patterns at all, and the picker is disabled
    // for one -- but a stale click could still arrive while it is being
    // swapped.
    if (! generator || ! generator->playsPatterns())
        return;

    const auto generatorId = generator->getId();
    const auto pattern = generator->findPattern (selectedPatternId);

    if (! pattern)
        return;

    const auto patternId = pattern->getId();

    // Which generators the pattern could be copied to, in list order, so the
    // menu ids below index straight into this.
    juce::StringArray otherGeneratorIds;
    juce::PopupMenu copyToMenu;

    for (const auto& other : song.getGenerators())
    {
        if (other.getId() == generatorId || ! other.playsPatterns())
            continue;

        otherGeneratorIds.add (other.getId());
        copyToMenu.addItem (100 + otherGeneratorIds.size() - 1, other.getName());
    }

    juce::PopupMenu menu;
    menu.addSectionHeader (pattern->getName());
    menu.addItem (4, TRANS ("Rename..."));

    if (copyToMenu.getNumItems() > 0)
        menu.addSubMenu (TRANS ("Copy to generator"), copyToMenu);

    if (addRollItems)
        addRollItems (menu);   // they act by themselves

    menu.addSeparator();
    menu.addItem (2, TRANS ("Export as MIDI..."));
    menu.addItem (3, pattern->isEmpty() ? TRANS ("Import MIDI...")
                                        : TRANS ("Import MIDI (replaces <name>)...").replace ("<name>", pattern->getName()));

    if (generator->getTypeInfo().readsSingParams)
        menu.addItem (6, pattern->isEmpty() ? TRANS ("Import UST...")
                                            : TRANS ("Import UST (replaces <name>)...").replace ("<name>", pattern->getName()));

    // The last pattern stays: the piano roll and the playlist both address one
    // by id, and a generator with none to select would leave both pointing at
    // nothing.
    menu.addSeparator();
    menu.addItem (5, TRANS ("Delete"), generator->getNumPatterns() > 1);

    showMenuForThisPlatform (menu, juce::PopupMenu::Options()
                            .withTargetScreenArea (screenArea),
                        [this, generatorId, patternId, otherGeneratorIds] (int result)
    {
        if (result == 2)
            exportPatternToMidi (generatorId, patternId);
        else if (result == 3)
            importMidiIntoPattern (generatorId, patternId);
        else if (result == 6)
            importUstIntoPattern (generatorId, patternId);
        else if (result == 4)
            renamePattern (generatorId, patternId);
        else if (result == 5)
            deletePattern (generatorId, patternId);
        else if (result >= 100 && result < 100 + otherGeneratorIds.size())
            duplicatePattern (generatorId, patternId, otherGeneratorIds[result - 100]);
    });
}

void GeneratorController::duplicatePattern (const juce::String& generatorId,
                                            const juce::String& patternId,
                                            const juce::String& destinationGeneratorId)
{
    auto source = song.findGenerator (generatorId);
    auto destination = song.findGenerator (destinationGeneratorId);

    if (! source || ! destination)
        return;

    auto pattern = source->findPattern (patternId);

    if (! pattern)
        return;

    undoManager.beginNewTransaction();
    auto copy = destination->duplicatePattern (*pattern, &undoManager);

    // Land on the copy: cloning is the middle of "make one, clone it, vary
    // it", so the next edit belongs to the new one.
    selectedGeneratorId = destination->getId();
    selectedPatternId = copy.getId();
    refresh();
    fireSelectionChanged();
}

void GeneratorController::showGeneratorMenu (const juce::String& generatorId,
                                             juce::Rectangle<int> screenArea)
{
    if (auto built = buildGeneratorMenu (generatorId); built.chosen)
        showMenuForThisPlatform (built.menu, juce::PopupMenu::Options().withTargetScreenArea (screenArea), std::move (built.chosen));
}

GeneratorController::GeneratorMenu GeneratorController::buildGeneratorMenu (const juce::String& generatorId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator)
        return {};

    juce::PopupMenu menu;
    menu.addSectionHeader (generator->getName());
    menu.addItem (renameItem, TRANS ("Rename..."));
    menu.addItem (duplicateItem, TRANS ("Duplicate"));

    // A video track's one thing to make here: its pictures come from the
    // browser or a file, but a flipbook is drawn from nothing.
    if (generator->showsPictures())
    {
        menu.addItem (newFlipbookItem, TRANS ("New Flipbook..."));
        menu.addItem (loadGifItem, TRANS ("Load GIF..."));
    }

    // What a sung part and its backing need when they are out of time, or
    // sung by the wrong voice.
    if (generator->getTypeInfo().readsSingParams)
        menu.addItem (chooseVoicebankItem, TRANS ("Choose Voicebank..."));

    const auto items = song.getPlaylist().getItems();

    if (onSetOffset && std::any_of (items.begin(), items.end(), [&generatorId] (const model::PlaylistItem& item)
                                    { return item.getGeneratorId() == generatorId && item.getKind() != model::PlaylistItem::Kind::visual; }))
        menu.addItem (setOffsetItem, TRANS ("Set Offset in Seconds..."));

    // Every instrument the add menu offers, the one it has now ticked: the
    // patterns, clips, effects and mixer stay, and only what plays the
    // notes changes. An audio row plays files, not notes, so it has none.
    juce::Array<juce::PluginDescription> instruments;

    if (generator->canReplaceInstrument())
    {
        juce::PopupMenu replaceMenu;
        instruments = instrumentPlugins();
        const auto current = generator->getPluginDescription();
        addInstrumentMenus (replaceMenu, true, instruments, generator->getType(),
                            current ? &*current : nullptr);

        menu.addSubMenu (TRANS ("Replace Instrument"), replaceMenu);
    }

    // A part rendered to a loop: to chop up again, or to keep. A reference
    // row is someone else's record, not a part, and a visual sampler has
    // nothing to render.
    if (generator->makesSound() && ! generator->isReference() && onBounceRequested)
    {
        juce::String whyNot;
        const auto range = describeBounce ? describeBounce (generatorId, whyNot) : juce::String();

        juce::PopupMenu bounceMenu;

        if (range.isNotEmpty())
        {
            bounceMenu.addSectionHeader (range);
            bounceMenu.addItem (bounceToSlicerItem, TRANS ("To New Slicer"));
            bounceMenu.addItem (bounceToFileItem, TRANS ("To File"));
        }
        else
            bounceMenu.addItem (-1, whyNot.isNotEmpty() ? whyNot : TRANS ("Nothing to bounce"), false);

        menu.addSeparator();
        menu.addSubMenu (TRANS ("Bounce"), bounceMenu);
    }

    menu.addSeparator();
    menu.addItem (deleteItem, TRANS ("Delete"));

    // Looked up again inside: the menu is asynchronous, and the song may have
    // been replaced by then.
    return { menu, [this, generatorId, instruments] (int result)
    {
        if ((result == bounceToSlicerItem || result == bounceToFileItem) && onBounceRequested)
            onBounceRequested (generatorId, result == bounceToSlicerItem);
        else if (result == renameItem)
            renameGenerator (generatorId);
        else if (result == deleteItem)
            deleteGenerator (generatorId);
        else if (result == duplicateItem)
            duplicateGenerator (generatorId);
        else if (result == newFlipbookItem)
        {
            if (auto target = song.findGenerator (generatorId))
                newFlipbook (*target, getPlayheadBeat ? getPlayheadBeat() : 0.0);
        }
        else if (result == loadGifItem)
            loadGif (generatorId);
        else if (result == setOffsetItem && onSetOffset)
            onSetOffset (generatorId);
        else if (result == chooseVoicebankItem)
        {
            voiceTargets = juce::StringArray { generatorId };

            if (onOpenVoiceLibrary)
                onOpenVoiceLibrary();
        }
        else if (const auto* choice = findChoice (result); choice != nullptr && isInstrument (*choice))
            replaceInstrument (generatorId, choice->type, newNameStem (*choice), nullptr, choice->opensSetup);
        else if (result >= firstPluginItem && result < firstPluginItem + instruments.size())
        {
            const auto& description = instruments.getReference (result - firstPluginItem);
            replaceInstrument (generatorId, "plugin", description.name, &description, false);
        }
    } };
}

void GeneratorController::duplicateGenerator (const juce::String& generatorId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator)
        return;

    // An external plugin's own state is in the plugin; the copy is made
    // from the song, so it goes into it first.
    if (onStoreHostedPluginStates)
        onStoreHostedPluginStates();

    undoManager.beginNewTransaction();
    auto copy = song.duplicateGenerator (*generator, &undoManager);

    // The copy is selected, on the pattern its source was showing.
    selectedGeneratorId = copy.getId();
    selectedPatternId = {};

    if (auto shown = lastPatternByGenerator.find (generatorId); shown != lastPatternByGenerator.end())
        for (int i = 0; i < generator->getNumPatterns() && i < copy.getNumPatterns(); ++i)
            if (generator->getPattern (i).getId() == shown->second)
                selectedPatternId = copy.getPattern (i).getId();

    refresh();
    fireSelectionChanged();
}

void GeneratorController::replaceInstrument (const juce::String& generatorId, const juce::String& type,
                                             const juce::String& stem, const juce::PluginDescription* description,
                                             bool opensSetup)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator || ! generator->canReplaceInstrument())
        return;

    // Reading the banks can take seconds, so behind the line saying so.
    if (const auto recent = getRecentMedia (MediaKind::voicebank);
        model::getGeneratorTypeInfo (type).readsSingParams && ! recent.empty())
    {
        showingVoicebankLoad (recent.front().file, [this, generatorId, type, stem, opensSetup, recent]
        {
            const auto target = song.findGenerator (generatorId);

            if (! target)
                return;

            std::vector<juce::File> folders;

            for (const auto& item : recent)
                folders.push_back (item.file);

            const auto& was = target->getTypeInfo();
            const auto bank = model::singing::findVoicebankFor (folders, was.singsLyrics ? std::optional (was.lyricReading) : std::nullopt);
            replaceInstrumentNow (generatorId, type, stem, nullptr, opensSetup, bank.value_or (juce::File()));
        });
        return;
    }

    replaceInstrumentNow (generatorId, type, stem, description, opensSetup, {});
}

void GeneratorController::replaceInstrumentNow (const juce::String& generatorId, const juce::String& type,
                                                const juce::String& stem, const juce::PluginDescription* description,
                                                bool opensSetup, const juce::File& voicebank)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator || ! generator->canReplaceInstrument())
        return;

    // A name the app gave it ("Slate Synth 3", or a plugin's own name) goes with
    // the instrument it named: "Piano 3". One the user gave it stays.
    const auto oldStem = [&]() -> juce::String
    {
        if (generator->isPlugin())
            if (auto current = generator->getPluginDescription())
                return current->name;

        return givenNameStem (generator->getName(), generator->getType());
    }();

    const auto name = generator->getName();
    juce::String newName;

    if (oldStem.isNotEmpty() && name.startsWith (oldStem))
    {
        const auto rest = name.substring (oldStem.length());

        if (rest.isEmpty() || (rest.startsWithChar (' ') && rest.substring (1).containsOnly ("0123456789")
                                && rest.length() > 1))
            newName = stem + rest;
    }

    // An external instrument's own state into the song first, so an undo
    // brings it back as it was rather than as it was last saved.
    if (onStoreHostedPluginStates)
        onStoreHostedPluginStates();

    undoManager.beginNewTransaction();
    generator->replaceInstrument (type, description, &undoManager);

    if (voicebank != juce::File())
        generator->setVoicebankFolder (voicebank, &undoManager);

    if (newName.isNotEmpty() && newName != name)
        generator->setName (newName, &undoManager);

    selectedGeneratorId = generatorId;
    refresh();
    fireSelectionChanged();

    if (opensSetup && onOpenInstrumentForSetup)
        onOpenInstrumentForSetup();
}

void GeneratorController::renameGenerator (const juce::String& generatorId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator)
        return;

    renameWindow = std::make_unique<juce::AlertWindow> (TRANS ("Rename generator"), juce::String(),
                                                        juce::MessageBoxIconType::NoIcon);
    renameWindow->addTextEditor ("name", generator->getName(), TRANS ("Name"));
    renameWindow->addButton (TRANS ("Rename"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    renameWindow->addButton (TRANS ("Cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    keepAboveOtherWindows (*renameWindow);

    renameWindow->enterModalState (true, juce::ModalCallbackFunction::create (
        [this, generatorId] (int result)
    {
        // Read before the window goes; see renamePattern for the shape.
        const auto name = result == 1 ? renameWindow->getTextEditorContents ("name").trim()
                                      : juce::String();

        juce::MessageManager::callAsync ([this] { renameWindow.reset(); });

        if (name.isEmpty())
            return;

        if (auto target = song.findGenerator (generatorId))
        {
            undoManager.beginNewTransaction();
            target->setName (name, &undoManager);
        }
    }));
}

void GeneratorController::deleteGenerator (const juce::String& generatorId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator)
        return;

    // No confirmation: it is one press of cmd-Z away, and the model takes
    // the generator's clips and sidechains with it so nothing dangles.
    undoManager.beginNewTransaction();
    song.removeGenerator (*generator, &undoManager);
    refresh();   // ensureValidSelection moves the selection off it
    fireSelectionChanged();
}

void GeneratorController::renamePattern (const juce::String& generatorId,
                                         const juce::String& patternId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator)
        return;

    auto pattern = generator->findPattern (patternId);

    if (! pattern)
        return;

    renameWindow = std::make_unique<juce::AlertWindow> (TRANS ("Rename pattern"), juce::String(),
                                                        juce::MessageBoxIconType::NoIcon);
    renameWindow->addTextEditor ("name", pattern->getName(), TRANS ("Name"));
    renameWindow->addButton (TRANS ("Rename"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    renameWindow->addButton (TRANS ("Cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    keepAboveOtherWindows (*renameWindow);

    renameWindow->enterModalState (true, juce::ModalCallbackFunction::create (
        [this, generatorId, patternId] (int result)
    {
        // Read before the window goes, and the song looked up again: the box
        // was modal, but a reload could still have replaced the song under it.
        const auto name = result == 1 ? renameWindow->getTextEditorContents ("name").trim()
                                      : juce::String();

        // Deferred: the window is what is running this callback, and it is
        // still on screen until the message loop comes back round.
        juce::MessageManager::callAsync ([this] { renameWindow.reset(); });

        if (name.isEmpty())
            return;

        auto current = song.findGenerator (generatorId);

        if (! current)
            return;

        if (auto currentPattern = current->findPattern (patternId))
        {
            undoManager.beginNewTransaction();
            currentPattern->setName (name, &undoManager);
            refresh();
            fireSelectionChanged();
        }
    }));
}

void GeneratorController::deletePattern (const juce::String& generatorId,
                                         const juce::String& patternId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator)
        return;

    auto pattern = generator->findPattern (patternId);

    // The last one stays, for the reason the menu item is greyed out for.
    if (! pattern || generator->getNumPatterns() <= 1)
        return;

    // Deleting a pattern the playlist plays would leave clips pointing at
    // nothing, so those go with it. Undo takes the whole thing back.
    undoManager.beginNewTransaction();

    auto playlist = song.getPlaylist();

    for (const auto& clip : playlist.getClips())
        if (clip.getPatternId() == patternId)
            playlist.removeClip (clip, &undoManager);

    generator->removePattern (*pattern, &undoManager);

    // refresh's fallback picks the generator's first pattern, which is what a
    // deletion should land on -- nothing here has to name the next selection.
    selectedPatternId.clear();
    refresh();
    fireSelectionChanged();
}

void GeneratorController::exportPatternToMidi (const juce::String& generatorId,
                                               const juce::String& patternId)
{
    auto generator = song.findGenerator (generatorId);

    if (! generator)
        return;

    auto pattern = generator->findPattern (patternId);

    if (! pattern)
        return;

    // Named after both, because a folder of files called "Ba1.mid" says
    // nothing a week later about which instrument each one was for.
    const auto name = generator->getName() + " - " + pattern->getName();
    const auto suggested = juce::File::createLegalFileName (name + ".mid");

    auto write = [this, generatorId, patternId] (juce::File destination)
    {
        if (destination == juce::File())
            return false;

        if (destination.getFileExtension().isEmpty())
            destination = destination.withFileExtension ("mid");

        // Looked up again rather than captured: the chooser is asynchronous,
        // and the song may have been replaced while it stood open.
        auto current = song.findGenerator (generatorId);

        if (! current)
            return false;

        auto currentPattern = current->findPattern (patternId);

        if (! currentPattern)
            return false;

        // The song's tempo and meter, not the pattern's: a pattern has neither,
        // and these are what it is being played at here.
        if (! model::midiio::writePattern (*currentPattern, destination, song.getTempo(),
                                           song.getTimeSigAt (0.0)))
        {
            showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                               TRANS ("Export failed"),
                               TRANS ("Could not write <file>").replace ("<file>", appfiles::describe (destination)));
            return false;
        }

        return true;
    };

    // The iPad writes into the app's own folder and says where (AppFiles.h).
    if (appfiles::writesIntoDocuments)
    {
        const auto destination = appfiles::freshChild (appfiles::exports(), name, ".mid");

        if (write (destination))
            showNativeMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Exported"),
                               TRANS ("Saved to <file>").replace ("<file>", appfiles::describe (destination)));
        return;
    }

    midiChooser = std::make_unique<FileChooser> (
        TRANS ("Export pattern as MIDI"),
        juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile (suggested),
        model::midiio::fileWildcard);

    midiChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [write] (const juce::FileChooser& chooser) { write (chooser.getResult()); });
}

void GeneratorController::importMidiIntoPattern (const juce::String& generatorId,
                                                 const juce::String& patternId)
{
    midiChooser = std::make_unique<FileChooser> (
        TRANS ("Import MIDI into pattern"),
        juce::File::getSpecialLocation (juce::File::userMusicDirectory),
        model::midiio::fileWildcard);

    midiChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [this, generatorId, patternId] (const juce::FileChooser& chooser)
    {
        const auto source = takeChosenFile (chooser.getURLResult());

        if (! source.existsAsFile())
            return;

        const auto imported = model::midiio::readFile (source);

        if (! imported)
        {
            showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                               TRANS ("Import failed"),
                               TRANS ("Could not read <file> as a MIDI file.")
                                   .replace ("<file>", source.getFileName()));
            return;
        }

        auto generator = song.findGenerator (generatorId);

        if (! generator)
            return;

        auto pattern = generator->findPattern (patternId);

        if (! pattern)
            return;

        undoManager.beginNewTransaction();

        // An empty pattern holds nothing of the user's, so it takes the file's
        // name and the picker says what was imported. One with notes in it is
        // being replaced, but its name was the user's choice and stays.
        if (imported->name.isNotEmpty() && pattern->isEmpty())
            pattern->setName (imported->name, &undoManager);

        model::midiio::applyToPattern (*imported, *pattern, newPatternLengthBeats(), &undoManager);

        selectedPatternId = pattern->getId();
        refresh();
        fireSelectionChanged();
    });
}

void GeneratorController::importUstIntoPattern (const juce::String& generatorId,
                                                const juce::String& patternId)
{
    midiChooser = std::make_unique<FileChooser> (
        TRANS ("Import UST into pattern"),
        juce::File::getSpecialLocation (juce::File::userMusicDirectory),
        voice::ust::fileWildcard);

    midiChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [this, generatorId, patternId] (const juce::FileChooser& chooser)
    {
        const auto source = takeChosenFile (chooser.getURLResult());

        if (! source.existsAsFile())
            return;

        const auto imported = voice::ust::readFile (source);

        if (! imported)
        {
            showNativeMessage (juce::MessageBoxIconType::WarningIcon,
                               TRANS ("Import failed"),
                               TRANS ("Could not read <file> as a UTAU sequence.")
                                   .replace ("<file>", source.getFileName()));
            return;
        }

        auto generator = song.findGenerator (generatorId);

        if (! generator || ! generator->isUtau())
            return;

        auto pattern = generator->findPattern (patternId);

        if (! pattern)
            return;

        const auto style = generator->getVoiceStyle();
        voice::ust::ApplyOptions options;
        options.voice = { style.vibrato, style.vibratoRate, style.portamento };
        options.songMsPerBeat = 60000.0 / song.getTempoAt (0.0);
        options.beatsPerBar = newPatternLengthBeats();

        // The UST's preutterance and overlap are read against the singer's
        // own oto.ini; without a voicebank loaded there is nothing to read
        // them against, and they are left to the oto.ini.
        options.otoTiming = voice::ust::otoTimingOf (generator->getVoicebankFolder());

        undoManager.beginNewTransaction();

        if (imported->name.isNotEmpty() && pattern->isEmpty())
            pattern->setName (imported->name, &undoManager);

        voice::ust::applyToPattern (*imported, *pattern, options, &undoManager);

        selectedPatternId = pattern->getId();
        refresh();
        fireSelectionChanged();

        // What it did not carry over: said once, not in the way.
        juce::StringArray notes;

        if (std::abs (imported->getTempo() - song.getTempoAt (0.0)) > 0.01)
            notes.add (TRANS ("The UST is at <ust> BPM and the song at <song> BPM: the notes keep their beats.")
                           .replace ("<ust>", juce::String (imported->getTempo(), 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."))
                           .replace ("<song>", juce::String (song.getTempoAt (0.0), 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".")));

        notes.addArray (describeUstLeftOut ({ *imported }));

        if (! options.otoTiming
            && voice::ust::needsOtoTiming (*imported))
            notes.add (TRANS ("No voicebank is loaded, so the UST's preutterance and overlap were not read."));

        if (! notes.isEmpty())
            showNativeMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Imported"),
                               notes.joinIntoString ("\n"));
    });
}

//==============================================================================

void GeneratorController::ensureValidSelection()
{
    auto generator = song.findGenerator (selectedGeneratorId);

    // An undo or a reload can have taken the generator out from under us:
    // fall back to the first one, the way the old list view clamped its row.
    if (! generator)
    {
        generator = song.getNumGenerators() > 0 ? std::optional<model::Generator> (song.getGenerator (0))
                                                : std::nullopt;
        selectedGeneratorId = generator ? generator->getId() : juce::String();
        selectedPatternId.clear();
    }

    // The piano roll follows this id, so it must never dangle: fall back to
    // the pattern this generator was last left on, then to its first.
    if (generator && ! generator->findPattern (selectedPatternId))
    {
        selectedPatternId.clear();

        if (const auto remembered = lastPatternByGenerator.find (generator->getId());
            remembered != lastPatternByGenerator.end() && generator->findPattern (remembered->second))
            selectedPatternId = remembered->second;
        else if (generator->getNumPatterns() > 0)
            selectedPatternId = generator->getPattern (0).getId();
    }

    // Every path that changes the selection comes through here before it is
    // announced, so this is the one place the generator's pattern is noted.
    if (generator && selectedPatternId.isNotEmpty())
        lastPatternByGenerator[generator->getId()] = selectedPatternId;
}

void GeneratorController::refresh()
{
    const auto generatorBefore = selectedGeneratorId;
    const auto patternBefore = selectedPatternId;

    ensureValidSelection();

    if (onPatternsChanged)
        onPatternsChanged();

    if (flipbookWindow != nullptr)
        flipbookWindow->getEditor().updatePlaceButton();

    // The fallback above is a real selection change (a deleted generator, an
    // undone pattern), and the host must hear about those the same way it
    // hears about deliberate ones.
    if (generatorBefore != selectedGeneratorId || patternBefore != selectedPatternId)
        fireSelectionChanged();
}

void GeneratorController::fireSelectionChanged()
{
    if (onSelectionChanged)
        onSelectionChanged (selectedGeneratorId, selectedPatternId);
}

} // namespace carve::app
