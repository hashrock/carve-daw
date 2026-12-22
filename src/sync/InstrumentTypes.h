#pragma once

#include "plugins/DrumSynthPlugin.h"
#include "plugins/GabberKickPlugin.h"
#include "plugins/AcousticDrumsPlugin.h"
#include "plugins/ElectricBassPlugin.h"
#include "plugins/PianoPlugin.h"
#include "plugins/WavetablePlugin.h"
#include "plugins/BassModelPlugin.h"
#include "plugins/SoundFontPlugin.h"
#include "plugins/BreakPlugin.h"
#include "plugins/HostedInstance.h"
#include "plugins/UtauPlugin.h"
#include "plugins/VocalModelPlugin.h"
#include "plugins/SlatePlugin.h"
#include "plugins/SamplerPlugin.h"
#include "plugins/SfzPlugin.h"
#include "plugins/EffectId.h"
#include "model/SongModel.h"

namespace carve::sync
{

// The instrument plugin each generator type is played by, as the type name
// its PLUGIN tree stores. The engine's half of the type table
// (model/GeneratorTypes.h); a type with no instrument -- an audio row, a
// visual sampler -- has no row here.
//
// Each row also says what a pattern's clip holds for the instrument: plain
// notes for most, or notes plus the triggers (sysex) a particular plugin
// reads. Each kind is one compiler in ClipContent.h. A switch over the kind,
// not a list of types, picks it, so a kind added here is a compile warning at
// every place that has to handle it.
enum class NoteContent
{
    notes,               // the pattern's notes as they are
    voicebankTriggers,   // UtauPlugin: a trigger per sung note, no notes
    modelledTriggers,    // VocalModelPlugin: the same, planned by the model
    breakTriggers,       // BreakPlugin: notes, and a trigger per play mode
    bassTriggers         // ElectricBassPlugin: notes, and a trigger per technique
};

struct InstrumentPlugin
{
    const char* generatorType;
    const char* pluginType;
    NoteContent content = NoteContent::notes;

    // What a new one starts as where it differs from its parameters'
    // defaults, written into its PLUGIN tree (newInstrumentState); nullptr
    // for nothing.
    void (*writeNewState) (juce::ValueTree&) = nullptr;

    // A singer whose lyrics are English words rather than kana.
    bool englishLyrics = false;
};

// A new synth starts as a square through a wide-open low pass, both ends of
// its envelope at the bottom of their range: switched on and out of the way,
// so reaching for Cutoff does something, and a note stops when it stops.
inline void writeNewSynthState (juce::ValueTree& state)
{
    using S = kernels::slate::Slate;
    auto set = [&state] (int index, float value)
    {
        state.setProperty (S::parameters[(size_t) index].property, value, nullptr);
    };
    set (S::oscillator (0, S::waveShape), (float) S::waveSquare);
    set (S::ampAttack, S::parameters[S::ampAttack].start);
    set (S::ampRelease, S::parameters[S::ampRelease].start);
    set (S::filterType, (float) S::lowPass);
    set (S::filterFreq, S::parameters[S::filterFreq].end);
}

inline const std::vector<InstrumentPlugin>& getInstrumentPlugins()
{
    using G = model::Generator;

    static const std::vector<InstrumentPlugin> table
    {
        { G::synthType,         plugins::SlatePlugin::xmlTypeName,         NoteContent::notes, &writeNewSynthState },
        { G::wavetableType,     plugins::WavetablePlugin::xmlTypeName },
        { G::drumSynthType,     plugins::DrumSynthPlugin::xmlTypeName },
        { G::gabberKickType,    plugins::GabberKickPlugin::xmlTypeName },
        { G::acousticDrumsType, plugins::AcousticDrumsPlugin::xmlTypeName },
        { G::electricBassType,  plugins::ElectricBassPlugin::xmlTypeName,  NoteContent::bassTriggers },
        { G::pianoType,         plugins::PianoPlugin::xmlTypeName },
        { G::bassModelType,     plugins::BassModelPlugin::xmlTypeName },
        { G::vocalModelType,    plugins::VocalModelPlugin::xmlTypeName,    NoteContent::modelledTriggers },
        { G::vocalModelEnType,  plugins::VocalModelPlugin::xmlTypeName,    NoteContent::modelledTriggers, nullptr, true },   // one plugin, told the language
        { G::samplerType,       plugins::SamplerPlugin::xmlTypeName },
        { G::drumKitType,       plugins::SamplerPlugin::xmlTypeName },
        { G::soundFontType,     plugins::SoundFontPlugin::xmlTypeName },
        { G::sfzType,           plugins::SfzPlugin::xmlTypeName },
        { G::utauType,          plugins::UtauPlugin::xmlTypeName,          NoteContent::voicebankTriggers },
        { G::breakType,         plugins::BreakPlugin::xmlTypeName,         NoteContent::breakTriggers },
        { G::pluginType,        plugins::hostedTypeName },
    };

    return table;
}

// Whether `generatorType`'s singer sings English words (the row's englishLyrics).
inline bool singsEnglish (const juce::String& generatorType)
{
    for (const auto& row : getInstrumentPlugins())
        if (generatorType == row.generatorType)
            return row.englishLyrics;
    return false;
}

// The plugin type `generatorType` is played by, or null for a type with no
// instrument (or one this build does not know).
inline const char* findInstrumentPluginType (const juce::String& generatorType)
{
    for (const auto& row : getInstrumentPlugins())
        if (generatorType == row.generatorType)
            return row.pluginType;

    return nullptr;
}

// What a clip holds for `generatorType`'s instrument: plain notes for
// a type with nothing more particular in the table (or none at all).
inline NoteContent findNoteContent (const juce::String& generatorType)
{
    for (const auto& row : getInstrumentPlugins())
        if (generatorType == row.generatorType)
            return row.content;

    return NoteContent::notes;
}

} // namespace carve::sync
