#pragma once

#include <memory>
#include <span>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "kernels/plugin/PluginKernel.h"

namespace te = tracktion;

namespace carve::plugins
{

// One of Carve's own plugins as carve-core plays it: its kernel
// (kernels::Instance), with each parameter's value read from the PLUGIN tree
// -- the state a song keeps, and what the plugin's window turns -- rather
// than from a te::Plugin. KernelPlugin is the same kernel shown to tracktion;
// this is the kernel without it (sync/CoreRender.cpp hosts it).
//
// Where its Shared (K::Shared: the meters a window reads, the non-float state
// the message thread hands the kernel) lives is the one thing that differs by
// type and by use. See makeCorePlugin.
class CorePlugin
{
public:
    virtual ~CorePlugin() = default;

    virtual const kernels::PluginInfo& getInfo() const noexcept = 0;
    virtual size_t getNumParameters() const noexcept = 0;
    virtual const kernels::ParameterInfo& getParameterInfo (size_t index) const noexcept = 0;

    // Message thread. A new kernel, prepared for this rate and block size,
    // as a new instance would be (kernels::Instance).
    virtual void prepare (double sampleRate, int maxBlockSize) = 0;
    virtual bool isPrepared() const noexcept = 0;

    // Fixed by prepare.
    virtual double getLatencySamples() const noexcept = 0;

    // Audio thread. `block.parameters` holds one value per parameter: the
    // tree's (getValues) or an automation curve's.
    virtual void process (const kernels::ProcessBlock& block) noexcept = 0;

    // The MIDI transpose a kernel applies to what passes through it (the
    // pitch shifter), for these parameter values; 0 for the rest.
    virtual int getMidiTranspose (std::span<const float>) const noexcept  { return 0; }

    // Each parameter's value as the tree holds it now, in the order of the
    // kernel's table: written on the message thread as the tree changes,
    // read anywhere.
    virtual void getValues (std::span<float> out) const noexcept = 0;
};

// Where a sidechained effect's input channels come from: each wire takes a
// source channel (the track's left and right, then the sidechain's) into one
// of the plugin's. The tree's SIDECHAINCONNECTIONS, as tracktion's wires keep
// them (MixerSync has them guessed when a source is set).
struct SidechainWire
{
    int source, dest;
};
std::vector<SidechainWire> sidechainWiresOf (const juce::ValueTree& state);

// Whether carve-core plays a plugin of this PLUGIN type itself (a
// CorePlugin); the rest -- external plugins, and the few of Carve's whose
// state only their te::Plugin makes at its own rate (Kick Designer's
// rendered kick, the SF2 player's source, the reference player) -- go through
// their te::Plugin still.
bool isCorePluginType (const juce::String& xmlTypeName);

// The plugin of type state[type], its knobs read from `state` (and kept in
// step with it, on the message thread). `shell` is the Edit's plugin of the
// same type, if there is one.
//
// `ownShared`: a Shared of its own, its non-float state read from the tree,
// so nothing the shell holds is touched (an export, run while playback is
// suspended, cannot leave a voice or a tail in it). Otherwise, and for the
// types whose Shared only their shell can fill (the singers' prepared notes,
// the break slicer's audio, the ducker's triggers), it plays from the
// shell's Shared: the window's meters keep moving, and what the sync hands
// the shell reaches the kernel. Null when the type is not a core one, or it
// needs a shell and there is none.
std::unique_ptr<CorePlugin> makeCorePlugin (const juce::ValueTree& state, te::Plugin* shell, bool ownShared);

//==============================================================================
// One automated parameter's curve, read as tracktion's AutomatableParameter
// reads it while playing (AutomationIterator, interpolating as Carve's
// engine has it): the curve sampled every 10 ms, a point kept where the value
// has moved by a 256th of the range, and linear in between. Built on the
// message thread; valueAt on the audio thread. Like tracktion's, it keeps
// its place between calls.
class AutomationStream
{
public:
    struct Point
    {
        double seconds;
        float value, curve;
    };

    // `points` in the order AutomationSync adds them to a curve; `range` is
    // the parameter's.
    AutomationStream (std::vector<Point> points, juce::Range<float> range);

    // Too few points to follow (AutomationIterator::isEmpty: one, or none):
    // tracktion then leaves the parameter unautomated, at the curve's value
    // (updateToFollowCurve), which is fixedValue.
    bool isEmpty() const noexcept  { return points.size() <= 1; }
    float fixedValue() const noexcept  { return range.clipValue (firstValue); }

    // The parameter's value at `seconds`, clipped to its range as
    // AutomatableParameter::setParameterValue clips it.
    float valueAt (double seconds) noexcept;

private:
    struct AutoPoint
    {
        te::TimePosition time;
        float value;
    };

    int updateIndex (te::TimePosition) const noexcept;

    std::vector<AutoPoint> points;
    juce::Range<float> range;
    int currentIndex = -1;
    float currentValue = 0.0f;
    float firstValue = 0.0f;   // the curve's value before its first point
};

} // namespace carve::plugins
