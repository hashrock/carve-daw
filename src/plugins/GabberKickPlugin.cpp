#include "GabberKickPlugin.h"

#include <cstddef>
#include <type_traits>
#include <utility>
#include <vector>

#include <carve_effects.h>
#include <carve_gabber.h>

// The port reads a KickView as carve_effects.h's CarveFxKick.
static_assert (offsetof (carve::plugins::GabberKickKernel::KickView, samples) == offsetof (CarveFxKick, samples)
               && offsetof (carve::plugins::GabberKickKernel::KickView, frames) == offsetof (CarveFxKick, frames)
               && offsetof (carve::plugins::GabberKickKernel::KickView, sampleRate) == offsetof (CarveFxKick, sample_rate)
               && offsetof (carve::plugins::GabberKickKernel::KickView, handle) == offsetof (CarveFxKick, handle));

namespace carve::plugins
{

namespace
{
    const juce::Identifier baseId ("base"), sweepId ("sweep"), pitchDecayId ("pitchDecay"),
                           attackId ("attack"), durationId ("duration"), clickId ("click"),
                           noiseId ("noise"), gainId ("gain"), normalizeId ("normalize"),
                           stagesId ("stages");
} // namespace

//==============================================================================
gabber::Patch GabberKickPlugin::readPatch (const juce::ValueTree& tree)
{
    // Everything absent reads as the first factory preset, which is what a
    // new generator starts as -- nothing has to be written to make one.
    auto patch = gabber::getFactoryPreset (0);

    patch.base = tree.getProperty (baseId, patch.base);
    patch.sweep = tree.getProperty (sweepId, patch.sweep);
    patch.pitchDecay = tree.getProperty (pitchDecayId, patch.pitchDecay);
    patch.attack = tree.getProperty (attackId, patch.attack);
    patch.duration = tree.getProperty (durationId, patch.duration);
    patch.click = tree.getProperty (clickId, patch.click);
    patch.noise = tree.getProperty (noiseId, patch.noise);
    patch.gain = tree.getProperty (gainId, patch.gain);
    patch.normalize = tree.getProperty (normalizeId, patch.normalize);

    if (tree.hasProperty (stagesId))
        patch.stages = gabber::stagesFromJson (tree[stagesId].toString());

    return patch;
}

int GabberKickPlugin::findFactoryPreset (const gabber::Patch& patch)
{
    // The stages compared as stored text: a curve that has been through the
    // tree once differs from the factory's in its last few bits.
    auto withoutStages = [] (gabber::Patch p) { p.stages.clear(); return p; };

    for (int i = 0; i < gabber::numFactoryPresets; ++i)
        if (const auto factory = gabber::getFactoryPreset (i);
            withoutStages (patch) == withoutStages (factory)
             && gabber::stagesToJson (patch.stages) == gabber::stagesToJson (factory.stages))
            return i;

    return -1;
}

std::vector<std::pair<juce::Identifier, juce::var>> GabberKickPlugin::patchProperties (const gabber::Patch& patch)
{
    return { { baseId, patch.base }, { sweepId, patch.sweep }, { pitchDecayId, patch.pitchDecay },
             { attackId, patch.attack }, { durationId, patch.duration }, { clickId, patch.click },
             { noiseId, patch.noise }, { gainId, patch.gain }, { normalizeId, patch.normalize },
             { stagesId, gabber::stagesToJson (patch.stages) } };
}

gabber::Render GabberKickPlugin::renderWithCore (const gabber::Patch& patch, double rate)
{
    // The points go over as they are: the same two doubles.
    static_assert (std::is_standard_layout_v<gabber::Point> && sizeof (gabber::Point) == sizeof (CarveGabberPoint)
                   && alignof (gabber::Point) == alignof (CarveGabberPoint));

    std::vector<CarveGabberStage> stages;
    stages.reserve (patch.stages.size());

    for (const auto& s : patch.stages)
        stages.push_back ({ .enabled = s.enabled, .start_freq = s.startFreq, .end_freq = s.endFreq,
                            .start_gain = s.startGain, .end_gain = s.endGain, .q = s.q, .drive = s.drive,
                            .mix = s.mix, .output = s.output, .shape = (int) s.shape,
                            .points = reinterpret_cast<const CarveGabberPoint*> (s.points.data()),
                            .num_points = s.points.size() });

    const CarveGabberPatch p { .base = patch.base, .sweep = patch.sweep, .pitch_decay = patch.pitchDecay,
                               .attack = patch.attack, .duration = patch.duration, .click = patch.click,
                               .noise = patch.noise, .stages = stages.data(), .num_stages = stages.size(),
                               .gain = patch.gain, .normalize = patch.normalize };

    gabber::Render result;
    result.samples.resize (carve_gabber_kick_frames (&p, rate));
    const auto frames = carve_gabber_render (&p, rate, result.samples.data(), result.samples.size(),
                                             &result.peak, &result.limited);
    // As counted, unless the render failed: then nothing to play.
    if (frames != result.samples.size())
        result.samples.clear();
    return result;
}

std::shared_ptr<const GabberKickPlugin::RenderedKick> GabberKickPlugin::renderKick (const gabber::Patch& patch, double rate,
                                                                                    std::uint64_t revision)
{
    auto result = renderWithCore (patch, rate);

    auto kick = std::make_shared<RenderedKick>();
    kick->samples = std::move (result.samples);
    kick->sampleRate = rate;
    kick->peak = result.peak;
    kick->limited = result.limited;
    kick->revision = revision;
    return kick;
}

} // namespace carve::plugins
