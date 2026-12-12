#include "InstrumentEditors.h"
#include "MessageBoxes.h"

#include "AcousticDrumsEditor.h"
#include "BassModelEditor.h"
#include "BreakEditor.h"
#include "DrumModelEditor.h"
#include "DrumSynthEditor.h"
#include "EditorHost.h"
#include "ElectricBassEditor.h"
#include "GabberKickEditor.h"
#include "PianoEditor.h"
#include "SlateEditor.h"
#include "SoundFontEditor.h"
#include "UtauEditor.h"
#include "VocalModelEditor.h"
#include "WavetableEditor.h"
#include "WavetablePluginControls.h"
#include "model/SongModel.h"

namespace carve::app
{

namespace
{
    // One row of the table: the editor for a plugin of its type, or null
    // for a plugin of any other.
    using Factory = std::function<std::unique_ptr<InstrumentEditor> (te::Plugin&, const model::Generator*, EditorHost&)>;

    template <typename PluginT, typename Make>
    Factory editorFor (Make make)
    {
        return [make] (te::Plugin& plugin, const model::Generator* generator,
                       EditorHost& host) -> std::unique_ptr<InstrumentEditor>
        {
            if (auto* typed = dynamic_cast<PluginT*> (&plugin))
                return make (*typed, generator, host);

            return nullptr;
        };
    }

    // An editor that is all knobs and previews: nothing to wire but the
    // preview, which the Inst tab does for every editor.
    template <typename EditorT, typename PluginT>
    Factory plainEditorFor()
    {
        return editorFor<PluginT> ([] (PluginT& plugin, const model::Generator*, EditorHost&)
        {
            return std::make_unique<EditorT> (plugin);
        });
    }

    std::unique_ptr<InstrumentEditor> createSoundFontEditor (plugins::SoundFontPlugin& player,
                                                             const model::Generator*, EditorHost& host)
    {
        auto editor = std::make_unique<SoundFontEditor> (player);
        editor->onLoadSoundFont = [&host] { host.chooseSoundFontForSelected(); };
        editor->onSoundFontDropped = [&host] (const juce::File& file) { host.soundFontDroppedOnSelected (file); };
        editor->onPresetChosen = [&host] (int bank, int program) { host.setSoundFontPresetForSelected (bank, program); };
        editor->onRecentChosen = [&host] (const juce::File& file) { host.recentMediaChosen (MediaKind::soundFont, file); };
        return editor;
    }

    std::unique_ptr<InstrumentEditor> createBreakEditor (plugins::BreakPlugin& slicer,
                                                         const model::Generator* generator, EditorHost& host)
    {
        auto editor = std::make_unique<BreakEditor> (slicer);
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

        if (generator != nullptr)
            editor->setModel (generator->getBreakSlices(), generator->getBreakBars(),
                              generator->isBreakRepitched(), host.getBeatsPerBar());

        return editor;
    }

    std::unique_ptr<InstrumentEditor> createUtauEditor (plugins::UtauPlugin& singer,
                                                        const model::Generator* generator, EditorHost& host)
    {
        auto editor = std::make_unique<UtauEditor> (singer);
        editor->onLoadVoicebank = [&host] { host.chooseVoicebankForSelected(); };
        editor->onLoadVoicebankZip = [&host] { host.chooseVoicebankZipForSelected(); };
        editor->onOpenSoundLibrary = [&host] { host.openSoundLibrary(); };
        editor->getSingers = [&host] { return host.getRecentMedia (MediaKind::voicebank); };
        editor->onVoicebankDropped = [&host] (const juce::File& folder) { host.voicebankDroppedOnSelected (folder); };
        editor->onVoiceStyleChanged = [&host] (const juce::Identifier& id, double value) { host.setVoiceStyleValueForSelected (id, value); };
        editor->onRecentChosen = [&host] (const juce::File& folder) { host.recentMediaChosen (MediaKind::voicebank, folder); };

        if (generator != nullptr)
            editor->setVoiceStyle (generator->getVoiceStyle());

        return editor;
    }

    // Asked in order; the first row whose plugin type matches makes the
    // editor.
    const std::vector<Factory>& getEditorTable()
    {
        static const std::vector<Factory> table
        {
            plainEditorFor<SlateEditor, plugins::SlatePlugin>(),
            plainEditorFor<VocalModelEditor, plugins::VocalModelPlugin>(),
            plainEditorFor<DrumSynthEditor, plugins::DrumSynthPlugin>(),
            plainEditorFor<AcousticDrumsEditor, plugins::AcousticDrumsPlugin>(),
            plainEditorFor<ElectricBassEditor, plugins::ElectricBassPlugin>(),
            editorFor<plugins::WavetablePlugin> ([] (plugins::WavetablePlugin& synth, const model::Generator*, EditorHost&)
            {
                return std::make_unique<WavetableEditor> (std::make_unique<WavetablePluginControls> (synth));
            }),
            plainEditorFor<PianoEditor, plugins::PianoPlugin>(),
            plainEditorFor<BassModelEditor, plugins::BassModelPlugin>(),
            plainEditorFor<DrumModelEditor, plugins::DrumModelPlugin>(),
            plainEditorFor<GabberKickEditor, plugins::GabberKickPlugin>(),
            editorFor<plugins::SoundFontPlugin> (createSoundFontEditor),
            editorFor<plugins::BreakPlugin> (createBreakEditor),
            editorFor<plugins::UtauPlugin> (createUtauEditor),
        };

        return table;
    }
}

std::unique_ptr<InstrumentEditor> createInstrumentEditor (te::Plugin& instrument,
                                                          const model::Generator* generator,
                                                          EditorHost& host)
{
    for (const auto& factory : getEditorTable())
        if (auto editor = factory (instrument, generator, host))
            return editor;

    return nullptr;
}

} // namespace carve::app
