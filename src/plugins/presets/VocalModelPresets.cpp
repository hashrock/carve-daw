#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../VocalModelPlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Modelled Voice. Most start from one of the singer's characters (the
    // Character menu in its editor) and change a few knobs on top; what a
    // preset leaves out reads as the plugin's default. The language and the
    // live lyric are the part's, not the voice's: a preset leaves them.
    std::vector<Setting> character (int index, std::vector<Setting> changes)
    {
        std::vector<Setting> settings;

        for (const auto& [id, value] : VocalModelPlugin::getCharacterSettings (index))
            settings.push_back ({ id, value });

        for (const auto& change : changes)
        {
            auto existing = std::find_if (settings.begin(), settings.end(),
                                          [&change] (const Setting& s) { return s.id == change.id; });

            if (existing != settings.end())
                existing->value = change.value;
            else
                settings.push_back (change);
        }

        return settings;
    }

    // vocal::getCharacter's order.
    enum Character { defaultCharacter, woman, standard, genki, sweet, anime, mature, bell };

    Bank make()
    {
        return { VocalModelPlugin::xmlTypeName, { "english", "liveLyric" }, {
            // The ring and air a lead needs to sit on top of a mix.
            { "Pop Lead", character (woman, {
                { "ring", 3 }, { "air", 3 }, { "body", 1 }, { "reverb", 0.12 } }) },
            { "Bright Idol", character (genki, {
                { "ring", 5 }, { "air", 4 }, { "reverb", 0.14 } }) },
            // More breath and a longer room.
            { "Breathy Ballad", character (sweet, {
                { "breath", 4.5 }, { "air", 5 }, { "vibrato", 1.4 }, { "reverb", 0.3 }, { "volume", 1.1 } }) },
            // Pressed and twangy: the chest voice of a rock chorus.
            { "Power Belt", {
                { "tractLength", 12.5 }, { "pharynx", 0.8 }, { "jitter", 0.8 }, { "shimmer", 2.5 },
                { "fold", 0.76 }, { "breath", 1.2 }, { "brightness", 0.6 }, { "throat", 1 }, { "nasal", 0 },
                { "press", 0.6 }, { "clarity", 1.05 }, { "body", 3 }, { "ring", 6 }, { "vibrato", 1.2 },
                { "register", 0 }, { "twang", 0.6 }, { "resonance", 1.1 }, { "strength", 1.4 },
                { "reverb", 0.15 } } },
            { "Deep Male", {
                { "tractLength", 15 }, { "pharynx", 1.0 }, { "jitter", 0.6 }, { "shimmer", 2 },
                { "fold", 0.85 }, { "breath", 1.5 }, { "brightness", 0.4 }, { "throat", 1.1 }, { "nasal", 0 },
                { "press", 0.1 }, { "clarity", 1 }, { "body", 4 }, { "ring", 2 }, { "vibrato", 1 },
                { "register", 0 }, { "twang", 0.1 }, { "resonance", 1 }, { "reverb", 0.14 }, { "volume", 1.0 } } },
            { "Whisper", {
                { "breath", 6 }, { "press", -0.8 }, { "jitter", 1.5 }, { "shimmer", 5 },
                { "vibrato", 0.3 }, { "air", 6 }, { "body", 1 }, { "reverb", 0.2 }, { "volume", 1.1 } } },
            // Steady as a machine: no vibrato, drift or roughness, and a
            // ringing, clear vowel.
            { "Synth Vox", {
                { "tractLength", 11.8 }, { "pharynx", 0.75 }, { "fold", 0.7 }, { "breath", 0.6 },
                { "brightness", 0.7 }, { "nasal", 0.2 }, { "press", 0.3 }, { "clarity", 1.2 },
                { "vibrato", 0 }, { "drift", 0 }, { "jitter", 0 }, { "shimmer", 0 },
                { "register", 0.4 }, { "twang", 0.5 }, { "resonance", 1.6 }, { "ring", 4 }, { "air", 2 },
                { "reverb", 0.1 } } },
        } };
    }
} // namespace

Bank vocalModel()  { return make(); }

} // namespace carve::plugins::presets::banks
