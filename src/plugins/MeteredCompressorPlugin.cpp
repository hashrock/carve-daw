#include "MeteredCompressorPlugin.h"

namespace carve::plugins
{

MeteredCompressorPlugin::MeteredCompressorPlugin (te::PluginCreationInfo info) : KernelPlugin (info)
{
    useSidechainTrigger.referTo (state, juce::Identifier ("sidechainTrigger"), getUndoManager());
}

void MeteredCompressorPlugin::getChannelNames (juce::StringArray* ins, juce::StringArray* outs)
{
    KernelPlugin::getChannelNames (ins, outs);

    if (ins != nullptr)
        ins->add (TRANS ("Sidechain Trigger"));
}

void MeteredCompressorPlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    // A CachedValue read, as tracktion's compressor read it each block.
    getShared().useSidechain.store (useSidechainTrigger.get(), std::memory_order_relaxed);
    KernelPlugin::applyToBuffer (fc);
}

} // namespace carve::plugins
