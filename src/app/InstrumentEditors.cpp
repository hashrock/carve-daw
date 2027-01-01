#include "InstrumentEditors.h"
#include "MessageBoxes.h"

#include "AcousticDrumsEditor.h"
#include "BassModelEditor.h"
#include "BreakEditor.h"
#include "DrumSynthEditor.h"
#include "EditorHost.h"
#include "ElectricBassEditor.h"
#include "GabberKickEditor.h"
#include "PianoEditor.h"
#include "SfzEditor.h"
#include "SlateEditor.h"
#include "SoundFontEditor.h"
#include "UtauEditor.h"
#include "VocalModelEditor.h"
#include "WavetableEditor.h"
#include "WavetablePluginControls.h"
#include "model/SongModel.h"
#include "plugins/LiveShared.h"
#include "sync/InstrumentTypes.h"

namespace carve::app
{

namespace
{
    // One row of the table: the editor for a plugin of its type.
    using Make = std::function<std::unique_ptr<InstrumentEditor> (plugins::PluginRef, const model::Generator&, EditorHost&)>;

    struct Row
    {
        const char* pluginType;
        Make make;
    };

    template <typename TargetT, typename Make>
    Row editorFor (Make make)
    {
        return { TargetT::xmlTypeName, make };
    }

    // An editor that is all knobs and previews: nothing to wire but the
    // preview, which the Inst tab does for every editor.
    template <typename EditorT, typename TargetT>
    Row plainEditorFor()
    {
        return editorFor<TargetT> ([] (plugins::PluginRef ref, const model::Generator&, EditorHost&)
        {
            return std::make_unique<EditorT> (std::move (ref));
        });
    }

    std::unique_ptr<InstrumentEditor> createSoundFontEditor (plugins::PluginRef ref,
                                                             const model::Generator&, EditorHost& host)
    {
        auto editor = std::make_unique<SoundFontEditor> (std::move (ref));
        editor->onLoadSoundFont = [&host] { host.chooseSoundFontForSelected(); };
        editor->onSoundFontDropped = [&host] (const juce::File& file) { host.soundFontDroppedOnSelected (file); };
        editor->onPresetChosen = [&host] (int bank, int program) { host.setSoundFontPresetForSelected (bank, program); };
        editor->onRecentChosen = [&host] (const juce::File& file) { host.recentMediaChosen (MediaKind::soundFont, file); };
        editor->onOpenSoundLibrary = [&host] { host.openSoundLibrary(); };
        editor->getSoundFonts = [&host] { return host.getRecentMedia (MediaKind::soundFont); };
        return editor;
    }

    std::unique_ptr<InstrumentEditor> createSfzEditor (plugins::PluginRef ref,
                                                       const model::Generator&, EditorHost& host)
    {
        auto editor = std::make_unique<SfzEditor> (std::move (ref));
        editor->onLoadSfz = [&host] { host.chooseSfzForSelected(); };
        editor->onSfzDropped = [&host] (const juce::File& file) { host.sfzDroppedOnSelected (file); };
        editor->onRecentChosen = [&host] (const juce::File& file) { host.recentMediaChosen (MediaKind::sfz, file); };
        editor->getInstruments = [&host] { return host.getRecentMedia (MediaKind::sfz); };
        editor->onOpenSoundLibrary = [&host] { host.openSoundLibrary(); };
        return editor;
    }

    std::unique_ptr<InstrumentEditor> createBreakEditor (plugins::PluginRef ref,
                                                         const model::Generator& generator, EditorHost& host)
    {
        auto editor = std::make_unique<BreakEditor> (std::move (ref));
        editor->onLoadBreak = [&host] { host.chooseBreakForSelected(); };
        editor->onBreakDropped = [&host] (const juce::File& file) { host.breakDroppedOnSelected (file); };
        editor->isInterestedInAudioFiles = [&host] (const juce::StringArray& files) { return host.canImportAudioFiles (files); };
        editor->onRecentChosen = [&host] (const juce::File& file) { host.recentMediaChosen (MediaKind::breakLoop, file); };
        editor->onCutsReplaced = [&host] (const std::vector<double>& cuts) { host.setBreakCutsForSelected (cuts); };
        editor->onCutMoved = [&host] (int index, double seconds) { host.moveBreakCutForSelected (index, seconds); };
        editor->onCutAdded = [&host] (double seconds) { host.addBreakCutForSelected (seconds); };
        editor->onCutRemoved = [&host] (int index) { host.removeBreakCutForSelected (index); };
        editor->onBarsChanged = [&host] (int bars) { host.setBreakBarsForSelected (bars); };
        editor->onRepitchChanged = [&host] (bool on) { host.setBreakRepitchForSelected (on); };
        editor->getDrumKits = [&host] { return host.getDrumKits(); };

        // A kit with too few empty pads takes what it can; saying how many
        // did not fit is this view's part of it.
        editor->onSendSlicesToKit = [&host] (const std::vector<int>& slices, const juce::String& kitId)
        {
            const auto sent = host.sendBreakSlicesToKit (slices, kitId);

            if (sent < (int) slices.size())
                showNativeMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Send to Drum Kit"),
                    sent == 0 ? TRANS ("The kit has no empty pads.")
                              : TRANS ("<sent> of <total> slices sent - the kit ran out of empty pads.")
                                    .replace ("<sent>", juce::String (sent))
                                    .replace ("<total>", juce::String ((int) slices.size())));
        };

        editor->setModel (generator.getBreakSlices(), generator.getBreakBars(),
                          generator.isBreakRepitched(), host.getBeatsPerBar());

        return editor;
    }

    std::unique_ptr<InstrumentEditor> createUtauEditor (plugins::PluginRef ref,
                                                        const model::Generator& generator, EditorHost& host)
    {
        auto editor = std::make_unique<UtauEditor> (std::move (ref));
        editor->onLoadVoicebank = [&host] { host.chooseVoicebankForSelected(); };
        editor->onLoadVoicebankZip = [&host] { host.chooseVoicebankZipForSelected(); };
        editor->onGetSinger = [&host] { host.getVoiceForSelected(); };
        editor->getSingers = [&host] { return host.getRecentMedia (MediaKind::voicebank); };
        editor->onVoicebankDropped = [&host] (const juce::File& folder) { host.voicebankDroppedOnSelected (folder); };
        editor->onVoiceStyleChanged = [&host] (const juce::Identifier& id, double value) { host.setVoiceStyleValueForSelected (id, value); };
        editor->onVoiceColourChosen = [&host] (const juce::String& name) { host.setVoiceColourForSelected (name); };
        editor->onRecentChosen = [&host] (const juce::File& folder) { host.recentMediaChosen (MediaKind::voicebank, folder); };

        editor->setVoiceStyle (generator.getVoiceStyle());
        editor->setVoiceColour (generator.getVoiceColour());

        return editor;
    }

    // One row per plugin type.
    const std::vector<Row>& getEditorTable()
    {
        static const std::vector<Row> table
        {
            plainEditorFor<SlateEditor, plugins::SlateTarget>(),
            plainEditorFor<VocalModelEditor, plugins::VocalModelTarget>(),
            plainEditorFor<DrumSynthEditor, plugins::DrumSynthTarget>(),
            plainEditorFor<AcousticDrumsEditor, plugins::AcousticDrumsTarget>(),
            plainEditorFor<ElectricBassEditor, plugins::ElectricBassTarget>(),
            editorFor<plugins::WavetableTarget> ([] (plugins::PluginRef ref, const model::Generator&, EditorHost&)
            {
                return std::make_unique<WavetableEditor> (std::make_unique<WavetablePluginControls> (std::move (ref)));
            }),
            plainEditorFor<PianoEditor, plugins::PianoTarget>(),
            plainEditorFor<BassModelEditor, plugins::BassModelTarget>(),
            plainEditorFor<GabberKickEditor, plugins::GabberKickTarget>(),
            editorFor<plugins::SoundFontTarget> (createSoundFontEditor),
            editorFor<plugins::SfzTarget> (createSfzEditor),
            editorFor<plugins::BreakTarget> (createBreakEditor),
            editorFor<plugins::UtauTarget> (createUtauEditor),
        };

        return table;
    }

    const Row* findRow (const model::Generator& generator)
    {
        const juce::String type (sync::findInstrumentPluginType (generator.getType()));

        if (type.isNotEmpty())
            for (const auto& row : getEditorTable())
                if (type == row.pluginType)
                    return &row;

        return nullptr;
    }
}

juce::String getInstrumentEditorType (const model::Generator& generator)
{
    const auto* row = findRow (generator);
    return row != nullptr ? juce::String (row->pluginType) : juce::String();
}

std::unique_ptr<InstrumentEditor> createInstrumentEditor (const model::Generator& generator,
                                                          juce::UndoManager* undoManager,
                                                          EditorHost& host)
{
    const auto* row = findRow (generator);

    if (row == nullptr)
        return nullptr;

    // The settings the song keeps for the instrument; a generator that keeps
    // none (a SoundFont, a singer of a voicebank) has its editor show what
    // plays, and edit the generator through the host.
    plugins::PluginRef ref { plugins::LiveShared::instrumentKey (generator.getId()),
                             generator.keepsPluginState() ? generator.getInternalState (row->pluginType)
                                                          : juce::ValueTree(),
                             undoManager };

    return row->make (std::move (ref), generator, host);
}

} // namespace carve::app
