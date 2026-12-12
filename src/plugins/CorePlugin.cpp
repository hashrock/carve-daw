#include "CorePlugin.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>

#include "AcousticDrumsPlugin.h"
#include "BassModelPlugin.h"
#include "BitcrusherPlugin.h"
#include "BreakPlugin.h"
#include "BuiltinEffects.h"
#include "BusCompressorPlugin.h"
#include "DelayPlugin.h"
#include "DistortionPlugin.h"
#include "DrumSynthPlugin.h"
#include "DuckerPlugin.h"
#include "ElectricBassPlugin.h"
#include "LimiterPlugin.h"
#include "MeteredCompressorPlugin.h"
#include "OvertopPlugin.h"
#include "PianoPlugin.h"
#include "PitchShifterPlugin.h"
#include "SamplerPlugin.h"
#include "SaturationPlugin.h"
#include "SlatePlugin.h"
#include "StereoImagerPlugin.h"
#include "UtauPlugin.h"
#include "VocalModelPlugin.h"
#include "WavetablePlugin.h"

#ifdef CARVE_RUST_WAVETABLE
 #include "kernels/wavetable/RustWavetableEngine.h"
#endif

namespace carve::plugins
{

namespace
{
    //==========================================================================
    // What a type's Shared needs beyond the kernel's parameters, and where it
    // comes from. The default: nothing.
    template <typename K>
    struct CoreTraits
    {
        // Only its shell can fill its Shared: what it holds is made by the
        // shell's own machinery (the singers' prepared notes) or handed to
        // the shell by the sync from what the Edit holds (the break
        // slicer's audio, the ducker's trigger times).
        static constexpr bool needsShell = false;

        // The non-float state in the tree, into the kernel's Shared: on
        // creation and whenever the tree changes. `borrowed`: the shell's
        // Shared, which the shell keeps in step itself.
        static void fromState (const juce::ValueTree&, kernels::SharedType<K>&, bool /*borrowed*/) {}
    };

    template <>
    struct CoreTraits<UtauKernel>
    {
        static constexpr bool needsShell = true;
        static void fromState (const juce::ValueTree&, UtauKernel::Shared&, bool) {}
    };

    template <>
    struct CoreTraits<VocalModelKernel>
    {
        static constexpr bool needsShell = true;
        static void fromState (const juce::ValueTree&, VocalModelKernel::Shared&, bool) {}
    };

    template <>
    struct CoreTraits<kernels::breakslicer::BreakSlicer>
    {
        static constexpr bool needsShell = true;
        static void fromState (const juce::ValueTree&, kernels::breakslicer::BreakSlicer::Shared&, bool) {}
    };

    template <>
    struct CoreTraits<kernels::ducker::Ducker>
    {
        static constexpr bool needsShell = true;
        static void fromState (const juce::ValueTree&, kernels::ducker::Ducker::Shared&, bool) {}
    };

    template <>
    struct CoreTraits<ElectricBassKernel>
    {
        static constexpr bool needsShell = false;
        static void fromState (const juce::ValueTree& state, ElectricBassKernel::Shared& shared, bool borrowed)
        {
            if (! borrowed)
                ElectricBassPlugin::readSwitches (state, shared);
        }
    };

    template <>
    struct CoreTraits<AcousticDrumsKernel>
    {
        static constexpr bool needsShell = false;
        static void fromState (const juce::ValueTree& state, AcousticDrumsKernel::Shared& shared, bool borrowed)
        {
            if (! borrowed)
                AcousticDrumsPlugin::readValues (state, shared);
        }
    };

    // The trigger switch is a property MixerSync sets; the shell copies it
    // in each block, which a shell that is not playing never does.
    template <>
    struct CoreTraits<kernels::compressor::Compressor>
    {
        static constexpr bool needsShell = false;
        static void fromState (const juce::ValueTree& state, kernels::compressor::Compressor::Shared& shared, bool)
        {
            shared.useSidechain.store ((bool) state.getProperty ("sidechainTrigger", false), std::memory_order_relaxed);
        }
    };

    // The choices and the tables, as WavetablePlugin hands them over. Only
    // into a Shared of its own: the shell's already has them, and handing
    // it the same tables again would build them again.
    template <>
    struct CoreTraits<wt::WavetableKernel>
    {
        static constexpr bool needsShell = false;
        static void fromState (const juce::ValueTree& state, wt::WavetableKernel::Shared& shared, bool borrowed)
        {
            if (borrowed)
                return;

            shared.choices.publish (std::make_shared<const wt::Choices> (wt::readChoices (state)));

            for (int osc = 0; osc < 2; ++osc)
            {
                auto& exchange = shared.tables[(size_t) osc];
               #ifdef CARVE_RUST_WAVETABLE
                auto table = wt::rust::loadTable (state, osc).synth;
               #else
                auto table = wt::loadTable (state, osc);
               #endif
                if (table != exchange.get())
                    exchange.publish (std::move (table));
            }
        }
    };

    //==========================================================================
    template <kernels::PluginKernel K>
    class KernelCorePlugin final : public CorePlugin,
                                   private juce::ValueTree::Listener
    {
    public:
        static constexpr size_t numParameters = kernels::numParameters<K>;
        using Shared = kernels::SharedType<K>;

        // `shell`: the te::Plugin whose Shared this plays from, kept alive
        // with it; null for a Shared of its own.
        KernelCorePlugin (const juce::ValueTree& tree, KernelPlugin<K>* shell)
            : state (tree), keepAlive (shell), kernel (makeInstance (shell))
        {
            for (size_t i = 0; i < numParameters; ++i)
                ids[i] = juce::Identifier (K::parameters[i].property);

            for (size_t i = 0; i < numParameters; ++i)
                readValue (i);

            CoreTraits<K>::fromState (state, kernel->getShared(), shell != nullptr);
            state.addListener (this);
        }

        ~KernelCorePlugin() override
        {
            state.removeListener (this);
        }

        const kernels::PluginInfo& getInfo() const noexcept override  { return info; }
        size_t getNumParameters() const noexcept override  { return numParameters; }
        const kernels::ParameterInfo& getParameterInfo (size_t index) const noexcept override  { return K::parameters[index]; }

        void prepare (double sampleRate, int maxBlockSize) override
        {
            std::array<float, numParameters> now;
            getValues (now);
            kernel->prepare ({ sampleRate, maxBlockSize, {} }, now);
            prepared = true;
        }

        bool isPrepared() const noexcept override  { return prepared; }

        double getLatencySamples() const noexcept override  { return kernel->getLatencySamples(); }

        void process (const kernels::ProcessBlock& block) noexcept override
        {
            kernel->process (block);
        }

        int getMidiTranspose (std::span<const float> parameters) const noexcept override
        {
            if constexpr (requires { { K::midiTranspose (parameters) } -> std::convertible_to<int>; })
                return K::midiTranspose (parameters);
            else
                return 0;
        }

        void getValues (std::span<float> out) const noexcept override
        {
            for (size_t i = 0; i < numParameters && i < out.size(); ++i)
                out[i] = values[i].load (std::memory_order_relaxed);
        }

        Shared& getShared() noexcept  { return kernel->getShared(); }

    private:
        static constexpr kernels::PluginInfo info = K::info;

        static std::unique_ptr<kernels::Instance<K>> makeInstance (KernelPlugin<K>* shell)
        {
            if constexpr (kernels::hasShared<K>)
                if (shell != nullptr)
                    return std::make_unique<kernels::Instance<K>> (shell->getShared());

            return std::make_unique<kernels::Instance<K>>();
        }

        // As the shell's CachedValue<float> holds it (KernelPlugin): the
        // property, or the default when the tree has none.
        void readValue (size_t i)
        {
            const auto* property = state.getPropertyPointer (ids[i]);
            values[i].store (property != nullptr ? static_cast<float> (*property) : K::parameters[i].defaultValue,
                             std::memory_order_relaxed);
        }

        void valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property) override
        {
            if (tree != state)
                return;

            for (size_t i = 0; i < numParameters; ++i)
                if (ids[i] == property)
                    readValue (i);

            CoreTraits<K>::fromState (state, kernel->getShared(), keepAlive != nullptr);
        }

        void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&) override
        {
            if (parent == state)
                CoreTraits<K>::fromState (state, kernel->getShared(), keepAlive != nullptr);
        }

        void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int) override
        {
            if (parent == state)
                CoreTraits<K>::fromState (state, kernel->getShared(), keepAlive != nullptr);
        }

        juce::ValueTree state;
        te::Plugin::Ptr keepAlive;   // the shell whose Shared the kernel plays from
        std::array<juce::Identifier, numParameters> ids;
        std::array<std::atomic<float>, numParameters> values {};
        std::unique_ptr<kernels::Instance<K>> kernel;
        bool prepared = false;
    };

    //==========================================================================
    struct CoreType
    {
        bool needsShell;
        std::function<std::unique_ptr<CorePlugin> (const juce::ValueTree&, te::Plugin*)> make;
    };

    template <typename K>
    CoreType coreType()
    {
        return { CoreTraits<K>::needsShell, [] (const juce::ValueTree& state, te::Plugin* shell) -> std::unique_ptr<CorePlugin>
                 {
                     auto* typed = dynamic_cast<KernelPlugin<K>*> (shell);
                     if (shell != nullptr && typed == nullptr)
                         return nullptr;   // a shell of another type: not this tree's plugin
                     return std::make_unique<KernelCorePlugin<K>> (state, typed);
                 } };
    }

    // Every type carve-core plays itself, by the PLUGIN type its tree says.
    const std::map<juce::String, CoreType>& coreTypes()
    {
        static const auto types = []
        {
            std::map<juce::String, CoreType> t;
            auto add = [&t]<typename K> (std::type_identity<K>) { t.emplace (K::info.xmlTypeName, coreType<K>()); };

            add (std::type_identity<kernels::bitcrusher::Bitcrusher>());
            add (std::type_identity<kernels::delay::Delay>());
            add (std::type_identity<kernels::effects::Filter>());
            add (std::type_identity<kernels::effects::Chorus>());
            add (std::type_identity<kernels::effects::Phaser>());
            add (std::type_identity<kernels::effects::Reverb>());
            add (std::type_identity<kernels::effects::Equaliser>());
            add (std::type_identity<kernels::distortion::Distortion>());
            add (std::type_identity<kernels::overtop::Overtop>());
            add (std::type_identity<kernels::limiter::Limiter>());
            add (std::type_identity<kernels::pitchshifter::PitchShifter>());
            add (std::type_identity<kernels::saturation::Saturation>());
            add (std::type_identity<kernels::stereoimager::StereoImager>());
            add (std::type_identity<kernels::buscompressor::BusCompressor>());
            add (std::type_identity<kernels::compressor::Compressor>());
            add (std::type_identity<kernels::ducker::Ducker>());
            add (std::type_identity<kernels::slate::Slate>());
            add (std::type_identity<kernels::sampler::Sampler>());
            add (std::type_identity<kernels::breakslicer::BreakSlicer>());
            add (std::type_identity<wt::WavetableKernel>());
            add (std::type_identity<DrumSynthKernel>());
            add (std::type_identity<BassModelKernel>());
            add (std::type_identity<PianoKernel>());
            add (std::type_identity<ElectricBassKernel>());
            add (std::type_identity<AcousticDrumsKernel>());
            add (std::type_identity<UtauKernel>());
            add (std::type_identity<VocalModelKernel>());
            return t;
        }();
        return types;
    }
} // namespace

bool isCorePluginType (const juce::String& xmlTypeName)
{
    return coreTypes().count (xmlTypeName) > 0;
}

std::unique_ptr<CorePlugin> makeCorePlugin (const juce::ValueTree& state, te::Plugin* shell, bool ownShared)
{
    const auto found = coreTypes().find (state[te::IDs::type].toString());
    if (found == coreTypes().end())
        return nullptr;

    const auto& type = found->second;
    if (type.needsShell && shell == nullptr)
        return nullptr;

    return type.make (state, ownShared && ! type.needsShell ? nullptr : shell);
}

std::vector<SidechainWire> sidechainWiresOf (const juce::ValueTree& state)
{
    std::vector<SidechainWire> wires;
    for (const auto& wire : state.getChildWithName (te::IDs::SIDECHAINCONNECTIONS))
        wires.push_back ({ (int) wire[te::IDs::srcChan], (int) wire[te::IDs::dstChan] });
    return wires;
}

bool setSamplerSounds (CorePlugin& plugin, const std::vector<SamplerSoundSpec>& specs)
{
    if (auto* sampler = dynamic_cast<KernelCorePlugin<kernels::sampler::Sampler>*> (&plugin))
    {
        setSamplerSounds (sampler->getShared(), specs);
        return true;
    }
    return false;
}

//==============================================================================
namespace
{
    // AutomationCurve's own, on its points (getBezierPoint, getBezierEnds).
    struct CurvePoints
    {
        const std::vector<AutomationStream::Point>& points;

        te::TimePosition time (int i) const  { return te::TimePosition::fromSeconds (points[(size_t) i].seconds); }
        float value (int i) const            { return points[(size_t) i].value; }
        float curve (int i) const            { return points[(size_t) i].curve; }
        int size() const                     { return (int) points.size(); }

        std::pair<te::TimePosition, float> bezierPoint (int index) const
        {
            auto x1 = time (index);
            auto y1 = value (index);
            auto x2 = time (index + 1);
            auto y2 = value (index + 1);
            auto c = juce::jlimit (-1.0f, 1.0f, curve (index) * 2.0f);

            if (y2 > y1)
            {
                auto run = x2 - x1;
                auto rise = y2 - y1;
                auto xc = x1 + run / 2;
                auto yc = y1 + rise / 2;
                return { xc - run / 2 * -c, yc + rise / 2 * -c };
            }

            auto run = x2 - x1;
            auto rise = y1 - y2;
            auto xc = x1 + run / 2;
            auto yc = y2 + rise / 2;
            return { xc - run / 2 * -c, yc - rise / 2 * -c };
        }

        void bezierEnds (int index, double& x1out, float& y1out, double& x2out, float& y2out) const
        {
            auto x1 = time (index).inSeconds();
            auto y1 = value (index);
            auto c = curve (index);
            auto x2 = time (index + 1).inSeconds();
            auto y2 = value (index + 1);

            auto minic = (std::abs (c) - 0.5f) * 2.0f;
            auto run = (minic) * (x2 - x1);
            auto rise = (minic) * ((y2 > y1) ? (y2 - y1) : (y1 - y2));

            if (c > 0.0f)
            {
                x1out = x1 + run;
                y1out = y1;
                x2out = x2;
                y2out = (y1 < y2) ? (y2 - rise) : (y2 + rise);
            }
            else
            {
                x1out = x1;
                y1out = (y1 < y2) ? (y1 + rise) : (y1 - rise);
                x2out = x2 - run;
                y2out = y2;
            }
        }

        // getValueAt (0): every point is at or after the start.
        float valueAtStart() const  { return value (0); }
    };
}

AutomationStream::AutomationStream (std::vector<Point> curvePoints, juce::Range<float> valueRange)
    : range (valueRange)
{
    if (curvePoints.empty())
        return;

    // AutomationCurve::addPoint keeps them in time order, a point after
    // those at its time.
    std::stable_sort (curvePoints.begin(), curvePoints.end(),
                      [] (const Point& a, const Point& b) { return a.seconds < b.seconds; });

    // AutomationIterator::interpolate, line for line.
    const CurvePoints curve { curvePoints };
    firstValue = curve.valueAtStart();
    const auto timeDelta = te::TimeDuration::fromSeconds (1.0 / 100.0);
    const double minValueDelta = (range.getLength()) / 256.0;

    int curveIndex = 0;
    int lastCurveIndex = -1;
    te::TimePosition t;
    float lastValue = 1.0e10;
    auto lastTime = curve.time (curve.size() - 1) + te::TimeDuration::fromSeconds (1.0);
    te::TimePosition t1;
    auto t2 = curve.time (0);
    float v1 = curve.valueAtStart();
    float v2 = v1;
    float vp = v2;
    float c = 0;
    std::pair<te::TimePosition, float> bp;
    double x1end = 0;
    double x2end = 0;
    float y1end = 0;
    float y2end = 0;

    while (t < lastTime)
    {
        while (t >= t2)
        {
            if (curveIndex >= curve.size() - 1)
            {
                t1 = t2;
                v1 = v2;
                t2 = lastTime;
                break;
            }

            t1 = t2;
            v1 = v2;
            c = curve.curve (curveIndex);

            if (c != 0.0f)
            {
                bp = curve.bezierPoint (curveIndex);

                if (c < -0.5 || c > 0.5)
                    curve.bezierEnds (curveIndex, x1end, y1end, x2end, y2end);
            }

            t2 = curve.time (++curveIndex);
            v2 = curve.value (curveIndex);
        }

        float v = v2;

        if (t2 != t1)
        {
            if (c == 0.0f)
            {
                v = v1 + (v2 - v1) * (float) ((t - t1) / (t2 - t1));
            }
            else if (c >= -0.5 && c <= 0.5)
            {
                v = te::AutomationCurve::getBezierYFromX (t.inSeconds(), t1.inSeconds(), v1, bp.first.inSeconds(), bp.second, t2.inSeconds(), v2);
            }
            else
            {
                if (t >= t1 && t <= te::TimePosition::fromSeconds (x1end))
                    v = v1;
                else if (t >= te::TimePosition::fromSeconds (x2end) && t <= t2)
                    v = v2;
                else
                    v = te::AutomationCurve::getBezierYFromX (t.inSeconds(), x1end, y1end, bp.first.inSeconds(), bp.second, x2end, y2end);
            }
        }

        if (std::abs (v - lastValue) >= minValueDelta || curveIndex != lastCurveIndex)
        {
            if (points.size() >= 1 && t - points.back().time > timeDelta * 10)
                points.push_back ({ t - timeDelta, vp });

            points.push_back ({ t, v });
            lastValue = v;
            lastCurveIndex = curveIndex;
        }

        vp = v;
        t = t + timeDelta;
    }

}

int AutomationStream::updateIndex (te::TimePosition newTime) const noexcept
{
    auto newIndex = currentIndex;

    if (! juce::isPositiveAndBelow (newIndex, (int) points.size()))
        newIndex = 0;

    if (newIndex > 0 && points[(size_t) newIndex].time >= newTime)
    {
        --newIndex;

        while (newIndex > 0 && points[(size_t) newIndex].time >= newTime)
            --newIndex;
    }
    else
    {
        while (newIndex < (int) points.size() - 1 && points[(size_t) newIndex + 1].time < newTime)
            ++newIndex;
    }
    return newIndex;
}

float AutomationStream::valueAt (double seconds) noexcept
{
    if (points.empty())
        return 0.0f;

    // AutomationIterator::setPositionInterpolated.
    const auto newTime = te::TimePosition::fromSeconds (seconds);
    const auto newIndex = updateIndex (newTime);

    if (currentIndex != newIndex)
    {
        currentIndex = newIndex;
        currentValue = points[(size_t) newIndex].value;
    }

    if (newTime >= points[0].time && newIndex < (int) points.size() - 1)
    {
        const auto& p1 = points[(size_t) newIndex];
        const auto& p2 = points[(size_t) newIndex + 1];

        const auto t = newTime.inSeconds();
        const auto t1 = p1.time.inSeconds();
        const auto t2 = p2.time.inSeconds();

        currentValue = std::lerp (p1.value, p2.value, float ((t - t1) / (t2 - t1)));
    }

    return range.clipValue (currentValue);
}

} // namespace carve::plugins
