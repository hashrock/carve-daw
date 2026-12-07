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
                synth.readsPitchBend = true;   // no route from the mod wheel in its editor

                auto& wavetable = add (row (Generator::wavetableType));
                wavetable.keepsPluginState = true;
                wavetable.readsPitchBend = true;
                wavetable.readsModWheel = true;

                for (auto type : { Generator::drumSynthType, Generator::gabberKickType,
                                   Generator::acousticDrumsType, Generator::drumModelType })
                {
                    auto& drums = add (row (type));
                    drums.keepsPluginState = true;
                    drums.typingHomeNote = drumHome;
                }

                auto& bass = add (row (Generator::electricBassType));
                bass.keepsPluginState = true;
                bass.typingHomeNote = bassHome;
                bass.readsTechniques = true;

                for (auto type : { Generator::pianoType, Generator::bassModelType })
                    add (row (type)).keepsPluginState = true;

                for (auto type : { Generator::vocalModelType, Generator::vocalModelEnType })
                {
                    auto& singer = add (row (type));
                    singer.keepsPluginState = true;
                    singer.singsLyrics = true;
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

            add (row (Generator::soundFontType)).readsPitchBend = true;   // the SF2 engine ignores the mod wheel

            {
                auto& singer = add (row (Generator::utauType));
                singer.singsLyrics = true;
                singer.readsSingDynamics = true;
                singer.readsSingParams = true;
            }

            {
                auto& slicer = add (row (Generator::breakType));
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
            add (row (Generator::referenceType, Family::audio));

            add (row (Generator::visualSamplerType, Family::visual));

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

} // namespace carve::model
