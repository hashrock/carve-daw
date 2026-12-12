#pragma once

#include <memory>

#include <tracktion_engine/tracktion_engine.h>

#include "BackgroundLoad.h"
#include "KernelPlugin.h"
#include "UtauKernel.h"
#include "UtauSinger.h"

namespace te = tracktion;

namespace carve::plugins
{

// A UTAU singer, as an internal instrument: UtauKernel shown to tracktion.
// What it sings is prepared by its UtauSinger, the one kept for the
// generator's model id when the sync makes this (LiveShared), so carve-core
// and this shell's window share it; a shell made outside the sync has one of
// its own.
class UtauPlugin final : public KernelPlugin<UtauKernel>,
                         public BackgroundWorker
{
public:
    explicit UtauPlugin (te::PluginCreationInfo);
    ~UtauPlugin() override;

    static const char* getPluginName()  { return NEEDS_TRANS ("UTAU Singer"); }

    int getNumOutputChannelsGivenInputs (int) override  { return 2; }
    bool takesAudioInput() override                   { return false; }

    UtauSinger& getSinger() const noexcept  { return *singer; }

    // The window's.
    std::shared_ptr<const voice::Voicebank> getVoicebank() const  { return singer->getVoicebank(); }
    juce::String getLoadError() const                            { return singer->getLoadError(); }
    juce::String getLastRenderError() const                      { return singer->getLastRenderError(); }
    int getNumPending() const                                    { return singer->getNumPending(); }
    int getNumFailed() const                                     { return singer->getNumFailed(); }
    void setOutputGainDb (double db)                             { singer->setOutputGainDb (db); }
    double getBackgroundSeconds() const noexcept override        { return singer->getBackgroundSeconds(); }

private:
    std::shared_ptr<UtauSinger> singer;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UtauPlugin)
};

} // namespace carve::plugins
