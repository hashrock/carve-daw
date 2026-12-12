#pragma once

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::stereoimager
{

// The stereo image, for the master and the mastering chain: Width scales the
// side signal (0% mono, 100% as it is, 200% twice as wide), and below Mono
// Below the side is taken out altogether -- the low end in the middle, where
// a club's subs and a vinyl cutter both want it, and where a wide bass is
// mostly phase trouble.
//
// The side is split with a Linkwitz-Riley crossover (fourth order) and only
// its high band kept; the mid passes untouched, so a mono fold-down of the
// output is the mono fold-down of the input whatever the settings.
class StereoImager
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveStereoImager", .name = "Stereo Imager", .shortName = "Imager" };

    enum Parameter { width, monoBelow };
    static const std::array<ParameterInfo, 2> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;

    // Mono Below at its bottom: off, the side kept all the way down.
    static constexpr float monoOff = 20.0f;

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

        double process (double x)
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    void design (float hz);

    std::array<Biquad, 2> highPass;   // two Butterworths: Linkwitz-Riley
    float designedHz = -1.0f;
    double fs = 48000.0;

    // The width the last block ended on; the first block starts where it is
    // set rather than gliding there.
    float widthNow = 1.0f;
    bool started = false;
};

} // namespace carve::kernels::stereoimager
