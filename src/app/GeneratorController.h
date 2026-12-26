#pragma once

#include <map>
#include <optional>
#include "base/PerfProbe.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include "ActivityIndicator.h"
#include "EditorHost.h"
#include "FileChooser.h"
#include "FlipbookEditor.h"
#include "model/VisualSampler.h"
#include "RecentMediaList.h"
#include "SoundLibrary.h"
#include "model/AudioFormats.h"
#include "model/Capture.h"
#include "model/SongModel.h"
#include "model/UstSongImport.h"

namespace carve::app
{

// The selection authority and model-edit hub the generator panel used to be,
// with the panel's UI gone: the playlist's row labels are the generator list
// now, and the generator window's header is the pattern picker. What is left
// here is everything those views call back into -- which generator and
// pattern are selected, making and cloning and deleting patterns, the
// add-generator menu, sample and drum-pad assignment, and pattern MIDI in/out.
//
// It is the generator window's EditorHost: the picker, the pads and the
// built-in editors call the methods marked override below directly.
class GeneratorController : public EditorHost,
                            private juce::ValueTree::Listener,
                            private juce::AsyncUpdater
{
public:
    GeneratorController (model::Song songModel, juce::UndoManager& um);
    ~GeneratorController() override;

    // (generatorId, patternId) — patternId may be empty if none exists
    std::function<void (const juce::String&, const juce::String&)> onSelectionChanged;
    std::function<void()> onManagePlugins;

    // The Add menu's "Sound Library > Browse..." item: open the library's
    // window, to download more.
    std::function<void()> onOpenSoundLibrary;

    // The library with only its voicebanks, for the singers describeVoiceTargets
    // speaks of.
    std::function<void()> onOpenVoiceLibrary;

    // A row's Offset: the owner has the clip panel to type it in.
    std::function<void (const juce::String& generatorId)> onSetOffset;

    // A generator was just made that has nothing to play yet -- a sampler, a
    // SoundFont player, a singer -- and it is selected: its Inst tab is
    // where it gets something, so the owner should open it there. Nothing
    // is asked for on the way: the tab offers a chooser and the history.
    std::function<void()> onOpenInstrumentForSetup;

    // What each kind of instrument was last given, newest first, and only
    // what is still on disk. For the empty Inst tabs' Recent lists.
    std::vector<RecentMediaList::Item> getRecentMedia (MediaKind) const override;

    // The sound library's installed packs join the recent ones in the Inst
    // tabs' lists, and its window's Use button comes through addFromLibrary:
    // a new singer or SF2 player with the pack loaded, selected.
    void setSoundLibrary (const SoundLibrary* library)  { soundLibrary = library; }
    void addFromLibrary (MediaKind, const juce::File& entry);

    // A voicebank was used from the library, and is read: who sings with it
    // now, or nobody when it was made a new singer.
    std::function<void (const juce::String& voicebank, const juce::StringArray& singers)> onVoiceUsed;

    // The library was opened for everything in it: a voicebank used from it
    // is for a UST's singers that have none, or else for a new singer.
    void libraryOpened();

    // What using a voicebank from the library does, for its button: "sing
    // the three parts that have none". Empty for a new singer.
    juce::String describeVoiceTargets() const;

    // Why the library is open, for the top of it, while those singers have no
    // voicebank at all. Empty once they have.
    juce::String describeMissingVoice() const;

    // A Recent entry clicked: loads it into the selected generator, if that
    // is the kind it is for.
    void recentMediaChosen (MediaKind, const juce::File&) override;

    // Fired after every refresh, which any change to the song tree triggers,
    // so the generator window can restock its pattern picker and recolour its
    // pads without listening to the tree itself.
    std::function<void()> onPatternsChanged;

    // Runs work that will hold the message thread (reading a voicebank) once
    // `text` saying so is on screen; unset, the work runs straight away.
    std::function<void (const juce::String& text, std::function<void()> work)> runAfterShowing;

    void setSong (model::Song newSong);
    void selectGenerator (const juce::String& generatorId);

    // Selects one of the current generator's patterns. Call after
    // selectGenerator: selecting a generator picks the pattern it was last
    // left on (its first, to begin with), so the order matters.
    void selectPattern (const juce::String& patternId) override;

    juce::String getSelectedGeneratorId() const;
    juce::String getSelectedPatternId() const;
    std::optional<model::Generator> getSelectedGenerator() const;

    // Every generator's current pattern, in generator order: the one its
    // window last showed, or its first until one has been picked. Generators
    // without a pattern (audio, or emptied by an undo) are left out. Pattern
    // mode plays all of these together -- the pattern under each instrument,
    // not just the one under the cursor.
    struct CurrentPattern
    {
        juce::String generatorId, patternId;
    };
    std::vector<CurrentPattern> getCurrentPatterns() const;

    // The picker's New button: a fresh, empty, automatically named pattern on
    // the selected generator, selected on the spot. Nothing to type, so a new
    // pattern costs one click.
    void createPattern() override;

    // The picker's Clone button (and cmd-D): a copy of the selected pattern,
    // named after it, selected on the spot. The same one click -- cloning is
    // the middle of "make one, clone it, vary it", and a dialog there is what
    // breaks the take.
    void clonePattern() override;

    // Capture: the last phrase of what was played becomes a new pattern of the
    // selected generator, selected on the spot, as one undoable step. False
    // when there was nothing to capture or nowhere to put it.
    bool capturePattern (const std::vector<model::capture::PlayedNote>& played);

    // The picker's menu button: rename, delete, copy to another generator,
    // the roll's own items, MIDI in and out. screenArea is where to hang the menu.
    void showPatternMenu (juce::Rectangle<int> screenArea,
                          const std::function<void (juce::PopupMenu&)>& addRollItems) override;

    // The add-generator menu (synth / sampler / drum kit / plugin / audio),
    // hung off screenArea -- the playlist's "+ Generator" button.
    void showAddGeneratorMenu (juce::Rectangle<int> screenArea);

    // Copies the external plugins' own states into the song
    // (sync::storeHostedPluginStates): a duplicate is made from the song,
    // and what a plugin's own window changed is only in the plugin until
    // this runs.
    std::function<void()> onStoreHostedPluginStates;

    // The generator menu's Bounce submenu: render this generator's track,
    // then make a slicer of it (toSlicer) or just keep the file. The owner
    // holds the Edit, so the owner does the render -- and says what it would
    // render, which heads the submenu: a bounce whose range is not shown is a
    // bounce of who knows what.
    std::function<void (const juce::String& generatorId, bool toSlicer)> onBounceRequested;

    // What a bounce of this generator would cover, in words ("Bars 5-8
    // (Loop)"), or empty with whyNot set when there is nothing to bounce.
    std::function<juce::String (const juce::String& generatorId, juce::String& whyNot)> describeBounce;

    // A generator's own menu -- rename, duplicate, replace its instrument,
    // delete -- hung off screenArea, which is its row label on the playlist.
    void showGeneratorMenu (const juce::String& generatorId, juce::Rectangle<int> screenArea);

    // The menu itself, and what a choice in it does, apart from the showing:
    // so a test can choose. Nothing in it for a generator that is gone.
    struct GeneratorMenu
    {
        juce::PopupMenu menu;
        std::function<void (int result)> chosen;
    };
    GeneratorMenu buildGeneratorMenu (const juce::String& generatorId);

    // The plain sampler's "one sample across the whole keyboard" chooser, for
    // the generator window's Load Sample button. Ignored unless the selected
    // generator is a plain sampler -- a drum kit's sounds are its pads.
    void chooseSampleForSelected() override;

    // The drum pads in the generator window's Inst tab. A click on an empty
    // pad opens the sample chooser; on a filled one, a replace/clear menu hung
    // off screenArea. Drops fill pads from startPad on.
    void padClicked (int pad, juce::Rectangle<int> screenArea) override;
    void padFilesDropped (int startPad, const juce::StringArray& files) override;

    // Files dropped on a plain sampler's Inst tab: the first one the engine
    // can read replaces its sample. Ignored for every other kind, whose
    // drops land elsewhere (a kit's on its pads).
    void sampleFilesDropped (const juce::StringArray& files) override;

    // The browser's double-click. What "load" means depends on what is
    // selected: a plain sampler takes the file as its sample, a drum kit
    // puts it on its first empty pad, and anything else gets a new sampler
    // generator made from it -- the add menu's "Sampler..." without the
    // chooser. A picture goes onto the selected video track, or a new one,
    // as a bar-long clip at the playhead (see loadPicture).
    void loadSampleIntoSelected (const juce::File& sample);

    // A picture was put on the playlist by loadSampleIntoSelected. Pictures
    // show only in Song mode, so the owner switches to it: in Pattern mode the
    // clip would land out of sight and the load would look like it did nothing.
    std::function<void()> onPicturePlaced;

    // The SF2 player's Inst tab: its Load button, an .sf2 dropped on it, and
    // a preset picked from its list. All three are ignored unless the
    // selected generator is a SoundFont one, and each is one undoable step.
    void chooseSoundFontForSelected() override;
    void soundFontDroppedOnSelected (const juce::File& soundFont) override;
    void setSoundFontPresetForSelected (int bank, int program) override;

    // The SFZ player's Inst tab: its Load button and an .sfz dropped on it.
    // Ignored unless the selected generator is an SFZ player.
    void chooseSfzForSelected() override;
    void sfzDroppedOnSelected (const juce::File& sfz) override;

    // The singer's Inst tab: its Load button and a voicebank folder dropped
    // on it. Ignored unless the selected generator is a UTAU one.
    void chooseVoicebankForSelected() override;
    void chooseVoicebankZipForSelected() override;
    void voicebankDroppedOnSelected (const juce::File& folderOrZip) override;

    // The line for the activity indicator while a voicebank's zip is being
    // unpacked; nothing the rest of the time.
    std::optional<ActivityIndicator::Activity> getVoicebankUnpacking() const;

    // And while a GIF is being made a flipbook.
    std::optional<ActivityIndicator::Activity> getGifImporting() const;

    // The break slicer's Inst tab. A loop comes from the Load button, a drop
    // or the browser; each edit of its cuts, bars or repitch is one undo
    // step. All are ignored unless the selected generator is a slicer.
    void chooseBreakForSelected() override;
    void breakDroppedOnSelected (const juce::File& loop) override;
    void setBreakCutsForSelected (const std::vector<double>& cuts) override;
    void moveBreakCutForSelected (int index, double seconds) override;
    void addBreakCutForSelected (double seconds) override;
    void removeBreakCutForSelected (int index) override;
    void setBreakBarsForSelected (int bars) override;
    void setBreakRepitchForSelected (bool repitch) override;

    // The slicer's right-click: slices of the selected slicer put on a drum
    // kit's empty pads, in order -- each pad that stretch of the loop, not a
    // file of its own (SamplerSound::setRegion). An empty kitId makes a new
    // kit named after the slicer. One undo step; the slicer stays selected.
    // Returns how many slices found a pad.
    int sendBreakSlicesToKit (const std::vector<int>& slices, const juce::String& kitId) override;

    // Every drum kit in the song, as { id, name }, for that menu.
    std::vector<std::pair<juce::String, juce::String>> getDrumKits() const override;

    // A bounce's other half: a new slicer playing `loop`, which is exactly
    // lengthBeats of the song, cut on its sixteenths (at most
    // Generator::maxBreakSlices of them), with a pattern that plays it back
    // as rendered. Selected, like anything added.
    void addSlicerFromBounce (const juce::File& loop, double lengthBeats, const juce::String& name);

    // A bounced file into the slicer's and the sampler's Recent lists, so it
    // is one click from being loaded into either.
    void rememberBounce (const juce::File&);

    // One of the singer's voice knobs, let go of: one undo step.
    void setVoiceStyleValueForSelected (const juce::Identifier&, double value) override;

    // The selected drum kit pad's Volume, Pitch or Length knob (parameter 0,
    // 1, 2) turned: an undo step for each change the knob reports. Ignored
    // for a pad with no sound.
    void setPadParameterForSelected (int pad, int parameter, double value) override;

    // The singer's "Get More Singers...": onOpenSoundLibrary, as the Add
    // menu's Browse does.
    void openSoundLibrary() override;
    void getVoiceForSelected() override;

    // The bar length the slicer turns its bars into a tempo with: the
    // song's, at its start.
    double getBeatsPerBar() const override;

    // Whether the engine can read any of these as audio, for the pad grid's
    // drag-over test.
    bool canImportAudioFiles (const juce::StringArray& files) const override;

    // A flipbook, drawn in a window of its own. A new one is made in the
    // flipbooks folder and placed on the video track's row before the window
    // opens, so it plays while it is drawn: over exactly the stretch given,
    // or, with no length, a bar at the first free bar from startBeat. One
    // window at a time.
    void newFlipbook (model::Generator, double startBeat, std::optional<double> lengthBeats = std::nullopt);

    // A clip on a piano roll's, a spectrum's or a text's row, drawn over the
    // stretch given.
    void newOverlayClip (const model::Generator&, double startBeat, double lengthBeats);

    // The export's Draw or Load a GIF, for a song with nothing to watch: a new
    // flipbook, or a GIF from a file, on the video track selected, else the
    // song's first, else a new one, at the playhead.
    void newFlipbookInSong();

    // The same from a video track's own menu, onto that one. The GIF is played
    // as it is; its clip can make a flipbook of it (editClipPicture).
    void loadGif (const juce::String& generatorId = {});

    // Edit Flipbook on a clip: the flipbook it shows, or, for any other GIF, a
    // flipbook made of it first, which the clips that show the GIF then show
    // instead.
    void editClipPicture (const juce::File&);

    // The editor's window, saved and closed. False when it could not be
    // saved: it is still open, asking what to do.
    bool closeFlipbook();

    // A UST just opened (model/UstSongImport.h): its first singer selected,
    // or, where some have no voicebank to sing them, the first of those, and
    // the sound library opened to pick one. The one picked goes to all of its
    // singers that still have none, with the timing the UST asks for read
    // against it.
    void ustOpened (const model::ustsong::Result&, const std::vector<voice::ust::ImportedUst>& parts,
                    const std::vector<model::ustsong::Voice>& voices);

    // Whether some of them were given another voicebank than the one they
    // name, and the library opened to pick another for those (and for the
    // ones with none).
    bool hasStandInVoices() const;
    void chooseVoicesForUst();

    // The flipbook open in the editor, for the menus that offer to place it;
    // empty with none open, or one the song has already.
    juce::String getFlipbookNameToPlace() const;
    void placeOpenFlipbook();

    // The voicebank used last, or failing that one the library has; none on
    // a first run.
    juce::File getLastVoicebank() const;

    // Where the user's voicebanks are, for finding one by its name
    // (voice/SingerMatch.h): the ones used lately, the library's, the ones
    // unpacked from zips, OpenUtau's, and the folder one was last chosen in.
    juce::Array<juce::File> getVoicebankPlaces() const;

    // Whether a new instrument's first pattern goes onto the playlist too, at
    // bar 1: while the playlist is on show, where a row with nothing in it
    // gives nothing to open. In Pattern mode it is on show as it is, and a
    // clip put where nobody is looking would be heard later.
    std::function<bool()> placesFirstPattern;

    // Where New Flipbook in a video track's menu puts it.
    std::function<double()> getPlayheadBeat;

    // False when it could not be opened, the user having been told why.
    bool editFlipbook (const juce::File&);

private:
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { triggerAsyncUpdate(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override              { triggerAsyncUpdate(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override       { triggerAsyncUpdate(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override               { triggerAsyncUpdate(); }
    void valueTreeParentChanged (juce::ValueTree&) override                             {}
    void handleAsyncUpdate() override  { carve::perf::Scope perfProbe ("controller.refresh"); refresh(); }

    void refresh();
    void fireSelectionChanged();
    double newPatternLengthBeats() const;
    model::Generator addGenerator (const juce::String& name, const juce::String& type,
                                   const juce::PluginDescription* description);

    // newOverlayClip, in the transaction already open.
    void addOverlayClip (const model::Generator&, double startBeat, double lengthBeats);

    // The sampler side. A sample is picked with a file chooser (or a drop);
    // there is no key-zone editor, so one sample covers the whole keyboard and
    // replaces whatever the generator had.
    void launchSampleChooser (std::function<void (const juce::File&)> onChosen);

    // The chooser reopens where the last sample was picked from, so filling a
    // kit pad by pad does not walk back down to the sample library each time.
    juce::File getSampleBrowseDirectory() const;
    void rememberSampleDirectory (const juce::File& sample);
    void addSamplerGenerator (const juce::File& sample);

    // The SoundFont side: the same shape as the sampler's, with a chooser
    // that only offers .sf2 files and remembers its own folder -- fonts and
    // samples rarely live together.
    void launchSoundFontChooser (std::function<void (const juce::File&)> onChosen);
    void addSoundFontGenerator (const juce::File& soundFont);

    // The SFZ side: the same again, with a chooser of its own folder (an
    // instrument's folder of samples is not where fonts are kept).
    void launchSfzChooser (std::function<void (const juce::File&)> onChosen);
    void addSfzGenerator (const juce::File& sfz);
    void assignSfz (model::Generator, const juce::File& sfz);

    // The singer's: a folder chooser that starts in the last voicebank's
    // parent, or OpenUtau's singers folder the first time.
    void launchVoicebankChooser (std::function<void (const juce::File&)> onChosen);
    void addUtauGenerator (const juce::File& folder);
    void assignVoicebank (model::Generator, const juce::File& folder);
    void assignVoicebankNow (model::Generator, const juce::File& folder);
    void assignVoicebankNow (const juce::StringArray& generatorIds, const juce::File& folder);
    void showingVoicebankLoad (const juce::File& folder, std::function<void()> work);

    // A voicebank's zip, unpacked on a thread of its own into the app's
    // folder of them (appfiles::unpackedVoicebanks) and then given to the
    // generator with this id, if it is still there. One at a time: a second
    // zip while one is unpacking is refused, and said so.
    void installVoicebankZip (const juce::File& zip, const juce::String& generatorId);
    class ZipInstall;
    std::unique_ptr<ZipInstall> zipInstall;

    // The slicer's: a loop chooser that remembers its own folder (loops are
    // a library of their own), and the load, which cuts the loop evenly and
    // gives the slicer a pattern that plays it as recorded.
    void launchBreakChooser (std::function<void (const juce::File&)> onChosen);
    void assignBreak (model::Generator, const juce::File& loop);

    // How long the selected slicer's loop is, which every edit of its cuts
    // is bounded by. Read from the file once per file.
    double getBreakLoopSeconds (const model::Generator&);

    // One edit of a slicer's cuts or bars, as one undo step, with every
    // pattern that played the loop as recorded before it rewritten to play
    // it as recorded after (see Generator::playsBreakAsRecorded).
    void editBreak (const std::function<void (model::Generator&, double loopSeconds)>& edit);
    juce::File breakLengthFile;
    juce::Time breakLengthStamp;
    double breakLengthSeconds = 0.0;

    void assignSoundFont (model::Generator, const juce::File& soundFont);
    void assignSample (model::Generator, const juce::File& sample);
    // Gives back the track it went to.
    model::Generator loadPicture (std::optional<model::Generator> selected, const juce::File& picture,
                                  std::optional<model::VisualLook::Rate> rate = std::nullopt);

    bool createFlipbook (const juce::File&);
    std::optional<model::Generator> findVideoTrack() const;

    // A flipbook's own speed, as a clip's Speed names it.
    static model::VisualLook::Rate getFlipbookRate (const juce::File&);

    // A GIF that is no flipbook made one (visual/FlipbookImport.h), saved
    // beside it as "<name> (Flipbook).gif", put in its clips' place and
    // opened. The GIF itself is never written to.
    void importGifAsFlipbook (const juce::File& gif);
    class GifImport;
    std::unique_ptr<GifImport> gifImport;
    juce::File getGifBrowseDirectory() const;

    // The Speed of the first clip that shows a file, or none.
    std::optional<model::VisualLook::Rate> findClipRate (const juce::File&) const;

    // The same in seconds a frame, the song's tempo turning a note length
    // into them. None for a clip that leaves it to the file.
    std::optional<double> getClipFrameSeconds (const juce::File&) const;

    juce::String placeFlipbookInSong (const juce::File&);

    // The drum-kit side. A kit is the same sampler with one sound per pad, so
    // all of this is addSound/removeSound with the key range pinned to the
    // pad's note -- see DrumPadGrid.h for the note layout.
    void assignPadSample (model::Generator, int pad, const juce::File& sample);
    void clearPad (model::Generator, int pad);

    std::unique_ptr<FlipbookWindow> flipbookWindow;

    // The model half of the above, without a transaction or a refresh, so a
    // multi-file drop lands as one undoable gesture.
    void setPadSound (model::Generator&, int pad, const juce::File& sample);

    void ensureValidSelection();

    // The singers of the last UST that did not get the voicebank they name,
    // but none or a stand-in, and what their notes ask of whichever they are
    // given.
    struct AwaitingVoice
    {
        juce::String generatorId, patternId;
        voice::ust::ImportedUst part;
        bool hasStandIn = false;
    };

    std::vector<AwaitingVoice> awaitingVoice;
    juce::StringArray singersAwaiting (bool withStandIns) const;

    // Whose voicebank one used from the library becomes.
    juce::StringArray voiceTargets;
    std::vector<model::Generator> liveVoiceTargets() const;

    // Adds to a kind's history; every way a file reaches an instrument
    // comes through here.
    void rememberMedia (MediaKind, const juce::File&);

    // A generator made empty is named "Sampler 3", "UTAU Singer 2"...; the
    // first file it is given names it instead, unless the user has named it
    // something else meanwhile. One still called what the sound it had is
    // called (`replacedName`) goes on being named after its sound.
    void nameAfterFirstMedia (model::Generator&, bool wasEmpty, const juce::String& newName,
                              const juce::String& replacedName = {});

    // Everything behind showPatternMenu works on (generatorId, patternId)
    // rather than on a Pattern, because the menu and the file choosers behind
    // it are asynchronous and the song may be replaced while one is open.
    void duplicatePattern (const juce::String& generatorId, const juce::String& patternId,
                           const juce::String& destinationGeneratorId);
    void renamePattern (const juce::String& generatorId, const juce::String& patternId);
    void renameGenerator (const juce::String& generatorId);
    void deleteGenerator (const juce::String& generatorId);

    // Song::duplicateGenerator, with the copy selected.
    void duplicateGenerator (const juce::String& generatorId);

    // Generator::replaceInstrument as one undo step. `stem` is what a new
    // generator of the type is named after, which an app-given name
    // follows; opensSetup takes it to its Inst tab, for a kind that is made
    // empty and filled there.
    // A singer that sings from a voicebank gets the last one used that can
    // sing the part's language, in the same step; with none, its Inst tab is
    // where one is chosen.
    void replaceInstrument (const juce::String& generatorId, const juce::String& type, const juce::String& stem,
                            const juce::PluginDescription*, bool opensSetup);
    void replaceInstrumentNow (const juce::String& generatorId, const juce::String& type, const juce::String& stem,
                               const juce::PluginDescription*, bool opensSetup, const juce::File& voicebank);
    void deletePattern (const juce::String& generatorId, const juce::String& patternId);
    void exportPatternToMidi (const juce::String& generatorId, const juce::String& patternId);
    void importMidiIntoPattern (const juce::String& generatorId, const juce::String& patternId);
    // A UTAU singer's pattern from a .ust: its notes, lyrics, timing and
    // pitch (model/UstImport.h).
    void importUstIntoPattern (const juce::String& generatorId, const juce::String& patternId);

    juce::SharedResourcePointer<model::AudioFormats> audioFormats;
    const SoundLibrary* soundLibrary = nullptr;
    model::Song song;
    juce::UndoManager& undoManager;

    // Have to outlive launchAsync, so they can't be locals. Two of them,
    // because a sample chooser and a MIDI chooser are never open at once but
    // one would otherwise cancel the other's callback on being replaced.
    std::unique_ptr<FileChooser> sampleChooser, midiChooser;

    // Same reason: the rename box is asynchronous too.
    std::unique_ptr<juce::AlertWindow> renameWindow;

    juce::String selectedGeneratorId;
    juce::String selectedPatternId;

    // Each generator's last selected pattern, by generator id, so coming back
    // to a generator lands on the pattern it was left on and Pattern mode can
    // play that one for every generator at once. Session state rather than
    // part of the song: writing it to the tree would dirty the document and
    // resync the Edit on every click of the picker. Entries can name patterns
    // that have since been deleted; readers validate against the song.
    std::map<juce::String, juce::String> lastPatternByGenerator;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GeneratorController)
};

} // namespace carve::app
