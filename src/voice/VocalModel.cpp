#include "VocalModel.h"

#include <algorithm>

namespace carve::voice::vocal
{

namespace
{
    const Character characters[numCharacters] = {
        //   key        name        tract pharynx jitter shimmer fold breath bright throat nasal press clarity body ring vib vibRate drift reg  twang reson air
        // Default: childlike -- a short tract with a high larynx (the pharynx shorter still against the
        // mouth), small light folds closing firmly, sharp resonance, little vibrato (tuned by ear).
        { "default",  "Default",    10.8, 0.69, 0,   0,   0.7,  2.6,  0.5,  0.5,   0.57, 0.82, 0.91,  0,  0,  0.5, 5.8,  1,   0.74, 0.21, 2.14, 0 },
        // Woman: the default's source on a grown-up body.
        { "woman",    "Woman",      13.5, 0.75, 0.8, 2.5, 0.75, 2.6,  0.5,  0.64,  0.81, 0.82, 0.84,  0,  0,  1,   5.8,  1,   0.67, 0.38, 1.22, 0 },
        { "standard", "Standard",   12,   0.75, 0.8, 2.5, 0.72, 1.5,  0.5,  1,     0,     0,    1,     0,  0,  1,   5.8,  1,   0,    0,    1,    0 },
        { "genki",    "Genki",      11.6, 0.75, 0.8, 2.5, 0.7,  1,    0.8,  0.9,   0.1,   0.5,  1.15, -1,  4,  0.8, 5.8,  1,   0,    0.3,  1.2,  2 },
        { "sweet",    "Sweet",      12,   0.75, 0.8, 2.5, 0.74, 3.5,  0.35, 1,     0.5,  -0.15, 0.9,   2,  0,  1.2, 5.8,  1,   0.3,  0,    1,    0 },
        { "anime",    "Anime",      11.4, 0.75, 0.8, 2.5, 0.69, 1.2,  0.7,  0.8,   0.5,   0.4,  1.05, -2,  3,  1,   5.8,  1,   0.1,  0.5,  1.2,  2 },
        { "mature",   "Mature",     13.2, 0.75, 0.8, 2.5, 0.78, 2.2,  0.3,  1.15,  0,    -0.2,  1,     3,  1,  1.3, 5.8,  1,   0,    0,    1,    0 },
        { "bell",     "Bell",       11.2, 0.75, 0.8, 2.5, 0.66, 0.4,  1,    0.85,  0.1,   0.2,  1.1,  -2,  2,  0.7, 6.3,  0.5, 0.45, 0.55, 1.8,  6 },
    };
}

const char* getVowelPresetName (int index)
{
    return index <= 0 ? "Original" : "Standard";
}

const Character& getCharacter (int index)
{
    return characters[std::clamp (index, 0, numCharacters - 1)];
}

Options Character::toOptions (Options base) const
{
    base.tractLength = tractLength / 100;
    base.pharynx = pharynx;
    base.jitter = jitter;
    base.shimmer = shimmer;
    base.fold = fold;
    base.breath = breath;
    base.brightness = brightness;
    base.throat = throat;
    base.nasal = nasal;
    base.press = press;
    base.clarity = clarity;
    base.body = body;
    base.ring = ring;
    base.vibrato = vibrato;
    base.vibratoRate = vibratoRate;
    base.drift = drift;
    base.registerMix = registerMix;
    base.twang = twang;
    base.resonance = resonance;
    base.air = air;
    return base;
}

} // namespace carve::voice::vocal
