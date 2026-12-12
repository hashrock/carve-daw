#pragma once

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::distortion
{

// A drive stage into a soft-clipping waveshaper, with a tone control and a
// dry/wet mix. Deliberately small: the point is to have a distortion that
// travels with the song rather than to compete with a dedicated plugin.
class Distortion
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveDistortion", .name = "Distortion", .shortName = "Dist" };

    enum Parameter { driveDb, tone, mix, outputDb };
    static const std::array<ParameterInfo, 4> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    // One-pole low pass, so the tone control can take the fizz off the top of
    // the clipped signal without pulling in a whole filter.
    struct OnePole
    {
        float process (float x) noexcept
        {
            z += a * (x - z);
            return z;
        }

        float a = 1.0f, z = 0.0f;
    };

    OnePole toneFilter[2];
    double sampleRate = 44100.0;
};

} // namespace carve::kernels::distortion
