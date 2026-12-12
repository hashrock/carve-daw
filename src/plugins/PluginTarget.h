#pragma once

#include <array>
#include <memory>
#include <span>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "kernels/plugin/PluginKernel.h"
#include "kernels/plugin/RustPort.h"
#include "LiveShared.h"
#include "Parameter.h"

namespace carve::plugins
{

// One plugin of the song as a window finds it: by its model id and its
// PLUGIN tree in the song, with nothing of tracktion's.
//
//   key          the plugin's model id (LiveShared::instrumentKey, effectKey):
//                where what it shares at run time is found;
//   state        its PLUGIN tree in the song, which every edit writes;
//   undoManager  the song's, through which those edits go.
//
// An invalid state (a generator that keeps no settings, a story in the
// playground) leaves the window a tree of its own, edited without undo.
struct PluginRef
{
    juce::String key;
    juce::ValueTree state;
    juce::UndoManager* undoManager = nullptr;
};

// What a window edits of one of Carve's plugins: its knobs (Parameter) and
// its other settings (ModelBound::writeSetting) on the song's PLUGIN tree,
// through the song's UndoManager -- the edits the tracktion shell's bound
// parameters made, without the shell. A kind of plugin whose window needs
// more (a named knob, a pad's values) derives from KernelTarget below.
class PluginTarget : public ModelBound
{
public:
    PluginTarget (PluginRef ref, const char* pluginType)
        : key (std::move (ref.key)), state (ref.state), undoManager (ref.undoManager),
          root (ref.state.getRoot())
    {
        if (! state.isValid())
        {
            state = juce::ValueTree ("PLUGIN");
            state.setProperty ("type", juce::String (pluginType), nullptr);
            undoManager = nullptr;
        }
    }

    const juce::String& getKey() const  { return key; }
    juce::String getPluginType() const  { return state["type"].toString(); }

    // False once the plugin has left the song (its generator or effect was
    // deleted): a window then does nothing more with it. Always true for a
    // tree of the window's own.
    bool isInSong() const  { return ! root.isValid() || state.getRoot() == root; }

    // ModelBound. The tree a target is made with is the one it edits; a
    // window made again for a new tree makes a new target.
    void bindModelState (juce::ValueTree modelState, juce::UndoManager* um, const juce::String& modelKey) override
    {
        state = std::move (modelState);
        undoManager = um;
        key = modelKey;
        for (auto& parameter : parameters)
            parameter->bindTo (state, undoManager);
    }

    juce::ValueTree getEditState() const override  { return state; }
    juce::UndoManager* getEditUndoManager() const override  { return undoManager; }

    size_t getNumParameters() const override  { return parameters.size(); }
    Parameter& getParameter (size_t index) override  { return *parameters[index]; }
    ParameterPtr getParameterPtr (size_t index) const  { return parameters[index]; }

protected:
    // The parameters of a kernel's table, on this target's tree.
    void addParameters (std::span<const kernels::ParameterInfo> infos)
    {
        for (const auto& info : infos)
        {
            auto parameter = std::make_shared<Parameter> (info, state);
            if (undoManager != nullptr)
                parameter->bindTo (state, undoManager);
            parameters.push_back (std::move (parameter));
        }
    }

private:
    juce::String key;
    juce::ValueTree state;
    juce::UndoManager* undoManager = nullptr;
    juce::ValueTree root;
    std::vector<ParameterPtr> parameters;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginTarget)
};

// A target for a plugin on one of Carve's kernels: the kernel's parameter
// table, and the Shared the sync keeps for the plugin's model id (meters,
// keys held, a string's motion), which the target holds while it lives.
// With no model id (the playground) the Shared is the target's own.
template <kernels::PluginKernel K>
class KernelTarget : public PluginTarget
{
public:
    using Kernel = kernels::DescriptionOf<K>;
    static constexpr const char* xmlTypeName = K::info.xmlTypeName;
    static constexpr size_t numParameters = kernels::numParameters<K>;

    explicit KernelTarget (PluginRef ref) : PluginTarget (std::move (ref), K::info.xmlTypeName)
    {
        addParameters (K::parameters);
    }

    // Each parameter's stored value, in the order of K::parameters.
    std::array<float, numParameters> currentValues() const
    {
        std::array<float, numParameters> current;
        for (size_t i = 0; i < numParameters; ++i)
            current[i] = getParameterPtr (i)->getCurrentValue();
        return current;
    }

    const kernels::SharedType<K>& getShared() const noexcept  { return *shared; }
    kernels::SharedType<K>& getShared() noexcept  { return *shared; }

private:
    static std::shared_ptr<kernels::SharedType<K>> sharedFor (const juce::String& key)
    {
        if constexpr (kernels::hasShared<K>)
        {
            if (key.isNotEmpty())
                return LiveShared::obtain<K> (key);
            return std::make_shared<kernels::SharedType<K>>();
        }
        else
            return std::make_shared<kernels::SharedType<K>>();
    }

    std::shared_ptr<kernels::SharedType<K>> shared { sharedFor (getKey()) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KernelTarget)
};

} // namespace carve::plugins
