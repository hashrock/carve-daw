#include "VocalModelPlugin.h"
#include "InstrumentData.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace vocal = voice::vocal;

//==============================================================================
// Characters

std::vector<std::pair<juce::Identifier, double>> VocalModelPlugin::getCharacterSettings (int index)
{
    const auto& c = vocal::getCharacter (index);

    return { { "tractLength", c.tractLength }, { "fold", c.fold }, { "resonance", c.resonance },
             { "breath", c.breath }, { "press", c.press }, { "register", c.registerMix },
             { "jitter", c.jitter }, { "shimmer", c.shimmer }, { "throat", c.throat },
             { "pharynx", c.pharynx }, { "twang", c.twang }, { "nasal", c.nasal },
             { "clarity", c.clarity }, { "vibrato", c.vibrato }, { "vibratoRate", c.vibratoRate },
             { "drift", c.drift }, { "brightness", c.brightness }, { "body", c.body },
             { "ring", c.ring }, { "air", c.air } };
}

} // namespace carve::plugins
