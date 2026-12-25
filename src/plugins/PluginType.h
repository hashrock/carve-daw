#pragma once

#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// A built-in plugin type, by its kernel: the name a song stores its state
// under. The types that need more (their own state, helpers for the editors)
// derive from this and add static members; nothing of a type is ever an
// instance -- what plays is CorePlugin's kernels::Instance (CorePlugin.h).
template <kernels::KernelDescription K>
struct PluginType
{
    using Kernel = K;

    static constexpr const char* xmlTypeName = K::info.xmlTypeName;
};

} // namespace carve::plugins
