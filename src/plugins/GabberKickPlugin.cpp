#include "GabberKickPlugin.h"

#include <utility>

#include <algorithm>
#include <cmath>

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

std::shared_ptr<const GabberKickPlugin::RenderedKick> GabberKickPlugin::renderKick (const gabber::Patch& patch, double rate,
                                                                                    std::uint64_t revision)
{
    auto result = gabber::render (patch, rate);

    auto kick = std::make_shared<RenderedKick>();
    kick->samples = std::move (result.samples);
    kick->sampleRate = rate;
    kick->peak = result.peak;
    kick->limited = result.limited;
    kick->revision = revision;
    return kick;
}

} // namespace carve::plugins
