#include "GeneratorTypes.h"

#include "SongModel.h"

namespace carve::model
{

namespace
{
    using Family = GeneratorFamily;

    constexpr int drumHome = 36;   // the kick, as on every drum generator
    constexpr int bassHome = 36;   // down where a bass line sits

    GeneratorTypeInfo row (const char* type, Family family = Family::instrument)
    {
        GeneratorTypeInfo info;
        info.type = type;
        info.family = family;
        return info;
    }

    // Built once; read-only after.
    const std::vector<GeneratorTypeInfo>& getTable()
    {
        static const auto table = []
        {
            std::vector<GeneratorTypeInfo> t;

            auto add = [&t] (GeneratorTypeInfo info) -> GeneratorTypeInfo&
            {
                t.push_back (info);
                return t.back();
            };

            // The instruments whose knobs are their plugin's own tree.
            {
                auto& synth = add (row (Generator::synthType));
                synth.keepsPluginState = true;
                synth.takesOtherGmPrograms = true;   // plays any line passably
                synth.readsPitchBend = true;   // no route from the mod wheel in its editor

                auto& wavetable = add (row (Generator::wavetableType));
                wavetable.keepsPluginState = true;
                wavetable.readsPitchBend = true;
                wavetable.readsModWheel = true;

                for (auto type : { Generator::drumSynthType, Generator::gabberKickType,
                                   Generator::acousticDrumsType })
                {
                    auto& drums = add (row (type));
                    drums.keepsPluginState = true;
                    drums.typingHomeNote = drumHome;

                    // Recorded, General MIDI's kit layout, and light to run
                    // for every drum part a file has.
                    drums.takesGmDrums = juce::String (type) == Generator::acousticDrumsType;
                }

                auto& bass = add (row (Generator::electricBassType));
                bass.keepsPluginState = true;
                bass.typingHomeNote = bassHome;
                bass.readsTechniques = true;
                bass.gmProgramFirst = 32;   // the basses
                bass.gmProgramLast = 39;

                auto& piano = add (row (Generator::pianoType));
                piano.keepsPluginState = true;
                piano.gmProgramFirst = 0;   // the pianos
                piano.gmProgramLast = 7;

                add (row (Generator::bassModelType)).keepsPluginState = true;

                for (auto type : { Generator::vocalModelType, Generator::vocalModelEnType })
                {
                    auto& singer = add (row (type));
                    singer.keepsPluginState = true;
                    singer.singsLyrics = true;
                    singer.drawsSungPitch = true;
                    singer.lyricReading = juce::String (type) == Generator::vocalModelEnType ? voice::lyrics::Reading::english
                                                                                             : voice::lyrics::Reading::modelled;
                }
            }

            // The instruments that play from files, named by SOUND nodes.
            add (row (Generator::samplerType)).playsSamplerSounds = true;

            {
                auto& kit = add (row (Generator::drumKitType));
                kit.playsSamplerSounds = true;
                kit.pads = true;
                kit.typingHomeNote = drumHome;
            }

            {
                auto& soundFont = add (row (Generator::soundFontType));
                soundFont.playsOneFile = true;
                soundFont.readsPitchBend = true;   // the SF2 engine ignores the mod wheel

                auto& sfz = add (row (Generator::sfzType));
                sfz.playsOneFile = true;
                sfz.keepsPluginState = true;   // its knobs, and the instrument's own
                sfz.readsPitchBend = true;   // bend_up / bend_down; the mod wheel only reaches locc1 ranges
            }

            {
                auto& singer = add (row (Generator::utauType));
                singer.playsOneFile = true;
                singer.singsLyrics = true;
                singer.drawsSungPitch = true;
                singer.readsSingDynamics = true;
                singer.readsSingParams = true;
            }

            {
                auto& slicer = add (row (Generator::breakType));
                slicer.playsOneFile = true;
                slicer.typingHomeNote = drumHome;
                slicer.readsPlayModes = true;
                slicer.readsSliceSettings = true;
            }

            // A hosted plugin: anything might read either wheel.
            {
                auto& plugin = add (row (Generator::pluginType));
                plugin.readsPitchBend = true;
                plugin.readsModWheel = true;
            }

            add (row (Generator::audioType, Family::audio));
            add (row (Generator::referenceType, Family::audio)).heardInMix = false;

            add (row (Generator::visualSamplerType, Family::visual)).visualContent = VisualContent::pictures;
            add (row (Generator::visualPianoRollType, Family::visual)).visualContent = VisualContent::pianoRoll;
            add (row (Generator::visualSpectrumType, Family::visual)).visualContent = VisualContent::spectrum;
            add (row (Generator::visualTextType, Family::visual)).visualContent = VisualContent::text;
            add (row (Generator::visualColourType, Family::visual)).visualContent = VisualContent::colour;
            add (row (Generator::visualPortraitType, Family::visual)).visualContent = VisualContent::portrait;

            return t;
        }();

        return table;
    }
} // namespace

const GeneratorTypeInfo& getGeneratorTypeInfo (const juce::String& type)
{
    for (const auto& info : getTable())
        if (type == info.type)
            return info;

    static const GeneratorTypeInfo unknown;
    return unknown;
}

const char* generatorTypeForGeneralMidi (int program, bool drums)
{
    const auto& table = getTable();

    const auto first = [&table] (auto&& takes) -> const char*
    {
        for (const auto& info : table)
            if (takes (info))
                return info.type;

        return nullptr;
    };

    if (drums)
        if (auto* type = first ([] (const GeneratorTypeInfo& i) { return i.takesGmDrums; }))
            return type;

    if (auto* type = first ([program] (const GeneratorTypeInfo& i)
                            { return program >= i.gmProgramFirst && program <= i.gmProgramLast && i.gmProgramFirst >= 0; }))
        return type;

    auto* rest = first ([] (const GeneratorTypeInfo& i) { return i.takesOtherGmPrograms; });
    jassert (rest != nullptr);
    return rest != nullptr ? rest : Generator::synthType;
}

} // namespace carve::model
