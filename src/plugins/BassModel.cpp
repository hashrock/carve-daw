#include "BassModel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins::bassmodel
{

namespace
{
    struct PresetRow { const char* name; Options o; };

    Options make (int style, double pluck, double pickup, double height, double tone, double action,
                  double sustain, double bright, double mute, double slide, double drive, double amp, double volume)
    {
        Options o;
        o.style = style; o.pluck = pluck; o.pickup = pickup; o.height = height; o.tone = tone; o.action = action;
        o.sustain = sustain; o.bright = bright; o.mute = mute; o.slide = slide; o.drive = drive; o.amp = amp; o.volume = volume;
        return o;
    }

    // style, pluck, pickup, height, tone, action, sustain, bright, mute, slide, drive, amp, volume
    const PresetRow presets[numFactoryPresets]
    {
        { "Jazz Bass, Fingers",      make (0, 0.2,  0.5,  0.5,  0.7,  0.5,  1.0, 0.5,  0.0,  0.09, 0.2,  0.4, 1.0)  },
        { "Vintage Flats",           make (0, 0.3,  0.1,  0.45, 0.35, 0.6,  0.8, 0.1,  0.35, 0.09, 0.25, 0.7, 0.42) },
        { "Bridge Growl",            make (0, 0.09, 1.0,  0.85, 0.75, 0.4,  1.2, 0.6,  0.0,  0.09, 0.3,  0.5, 0.37) },
        { "Pick Rock",               make (1, 0.12, 0.7,  0.6,  0.8,  0.45, 1.0, 0.7,  0.1,  0.09, 0.55, 0.8, 0.32) },
        { "Pick, Palm Muted",        make (1, 0.1,  0.6,  0.55, 0.6,  0.5,  0.9, 0.5,  0.7,  0.09, 0.4,  0.7, 0.47) },
        { "Slap & Pop",              make (4, 0.2,  0.45, 0.55, 0.8,  0.3,  1.1, 0.85, 0.0,  0.09, 0.1,  0.4, 0.78) },
        { "Dub",                     make (0, 0.45, 0.0,  0.5,  0.08, 0.75, 1.4, 0.05, 0.08, 0.09, 0.2,  1.0, 0.6)  },
        { "Ballad, Slow Slides",     make (0, 0.28, 0.25, 0.5,  0.55, 0.55, 1.6, 0.4,  0.0,  0.22, 0.1,  0.5, 0.85) },
        { "Fuzz",                    make (1, 0.14, 0.6,  0.7,  0.7,  0.45, 1.0, 0.6,  0.0,  0.09, 0.95, 1.0, 0.26) },
        // Added later, for weight under a full mix: neck pickup close to the
        // strings, the amp doing more of the work.
        { "Thick Round",             make (0, 0.25, 0.25, 0.7,  0.55, 0.55, 1.3, 0.35, 0.05, 0.09, 0.3,  0.7, 0.55) },
        { "Muted Pick Punch",        make (1, 0.1,  0.5,  0.65, 0.7,  0.5,  0.8, 0.5,  0.55, 0.09, 0.45, 0.85, 0.5) },
        { "Thumb, Deep",             make (2, 0.35, 0.15, 0.6,  0.4,  0.6,  1.2, 0.3,  0.2,  0.09, 0.25, 0.7, 0.5)  },
    };
}

const char* getFactoryPresetName (int index)
{
    return index >= 0 && index < numFactoryPresets ? presets[index].name : "";
}

Options getFactoryPreset (int index)
{
    return index >= 0 && index < numFactoryPresets ? presets[index].o : Options {};
}

} // namespace carve::plugins::bassmodel
