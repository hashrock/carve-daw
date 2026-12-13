#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "GabberKickDsp.h"
#include "GabberKickKernel.h"
#include "PluginType.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// A gabber/hardcore kick designer, as an internal instrument: the patch is
// rendered offline and the finished kick is what a note plays.
//
// Both are carve-core's Rust ports: renderKick renders with carve-core/src/
// instruments/gabber_kick/dsp.rs (carve_gabber.h), and the kick plays in
// GabberKickKernel's port (kernels::RustPort). GabberKickDsp.h's render and
// GabberKickKernel stay as what --check-rust-ports holds the ports against;
// the editor draws its curves with GabberKickDsp.h's helpers.
//
// The patch lives in the plugin's tree like any internal plugin's settings, so
// songs and presets carry it without knowing what it is. The rendered kick is
// derived from it, never stored.
using GabberKickPortKernel = kernels::Ported<GabberKickKernel>;

struct GabberKickPlugin : PluginType<GabberKickPortKernel>
{
    static constexpr int rootNote = GabberKickKernel::rootNote;
    using RenderedKick = GabberKickKernel::RenderedKick;

    // The patch a PLUGIN tree of this type holds: everything absent reads as
    // the first factory preset. carve-core renders the kick from it.
    static gabber::Patch readPatch (const juce::ValueTree&);

    // The properties a patch is stored as, in the order an edit writes them.
    static std::vector<std::pair<juce::Identifier, juce::var>> patchProperties (const gabber::Patch&);

    // The factory preset `patch` is, or -1.
    static int findFactoryPreset (const gabber::Patch& patch);

    // The kick `patch` renders to at `rate`, as its kernel is handed it
    // (revision: which patch it was): rendered by carve-core.
    static std::shared_ptr<const RenderedKick> renderKick (const gabber::Patch&, double rate, std::uint64_t revision);

    // The same render, by carve-core, as a gabber::Render (for
    // --check-rust-ports to hold against gabber::render).
    static gabber::Render renderWithCore (const gabber::Patch&, double rate);
};

} // namespace carve::plugins
