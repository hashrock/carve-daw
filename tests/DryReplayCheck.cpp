#include "DryReplayCheck.h"

#include <algorithm>
#include <cmath>
#include <bit>
#include <cstdint>
#include <iostream>
#include <optional>

#ifdef CARVE_RUST_WAVETABLE
 #include "model/SongModel.h"
 #include "sync/CoreRender.h"
 #include "sync/EditSync.h"
 #include "sync/EffectChains.h"
 #include "sync/EngineIds.h"
#endif

namespace te = tracktion;

namespace carve::test
{

#ifdef CARVE_RUST_WAVETABLE
namespace
{
    constexpr double sampleRate = 44100.0;

    struct Analysed
    {
        std::vector<std::vector<float>> signals;   // per stem left, right, then the mix's
        double prepareMs = 0.0, runMs = 0.0;
        double renderMs = 0.0, measureMs = 0.0;   // runMs's parts, as carve-core timed them
        juce::StringArray ids;                      // per stem, its generator's id
        int redone = -1;                            // tracks re-rendered, from replayChanged
    };

    // Per signal, the largest difference between `a` and `b`'s samples.
    std::vector<float> largestDifferences (const Analysed& a, const Analysed& b)
    {
        std::vector<float> out;
        for (size_t s = 0; s < a.signals.size() && s < b.signals.size(); ++s)
        {
            auto most = 0.0f;
            const auto& x = a.signals[s];
            const auto& y = b.signals[s];
            for (size_t i = 0; i < x.size() && i < y.size(); ++i)
                most = std::max (most, std::abs (x[i] - y[i]));
            out.push_back (most);
        }
        return out;
    }

    juce::String decibels (float x)
    {
        return x > 0.0f ? juce::String (juce::Decibels::gainToDecibels (x), 1) + " dBFS" : juce::String ("none");
    }

    // How many samples of `a` and `b` differ, signal by signal.
    size_t differing (const Analysed& a, const Analysed& b)
    {
        if (a.signals.size() != b.signals.size())
            return SIZE_MAX;
        size_t count = 0;
        for (size_t s = 0; s < a.signals.size(); ++s)
        {
            const auto& x = a.signals[s];
            const auto& y = b.signals[s];
            if (x.size() != y.size())
                return SIZE_MAX;
            for (size_t i = 0; i < x.size(); ++i)
                count += std::bit_cast<std::uint32_t> (x[i]) != std::bit_cast<std::uint32_t> (y[i]) ? 1 : 0;
        }
        return count;
    }

    juce::String ms (double m)
    {
        return juce::String (m, 1) + " ms";
    }
}

int runDryReplayCheck (te::Engine& engine, const juce::File& songFile)
{
    auto song = model::Song::loadFromFile (songFile);
    if (! song)
    {
        std::cerr << "Could not parse project file: " << songFile.getFullPathName() << "\n";
        return 1;
    }

    // As Mix Check makes it.
    auto edit = te::Edit::createSingleTrackEdit (engine, te::Edit::forRendering);
    sync::setMasteringActive (*edit, true);
    sync::syncSongToEdit (*song, *edit);
    sync::flushSamplerLoads (*edit);

    // `changed`: re-render only those tracks from `replay`, copying the rest.
    auto analyse = [&] (std::shared_ptr<sync::CoreAnalysis::Dry> replay, std::shared_ptr<sync::CoreAnalysis::Dry>* keep,
                        const std::vector<bool>* changed = nullptr) -> std::optional<Analysed>
    {
        Analysed out;
        juce::String error;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto analysis = sync::CoreAnalysis::prepare (*edit, *song, sampleRate, error);
        if (analysis != nullptr && keep != nullptr && replay == nullptr)
            analysis->captureDry();
        if (analysis != nullptr && replay != nullptr && changed != nullptr)
        {
            out.redone = analysis->replayChanged (replay, *changed, error);
            if (out.redone < 0)
                analysis.reset();
        }
        else if (analysis != nullptr && replay != nullptr && ! analysis->replayDry (replay, error))
            analysis.reset();
        const auto t1 = juce::Time::getMillisecondCounterHiRes();
        const auto report = analysis != nullptr ? analysis->run (error) : std::nullopt;
        const auto t2 = juce::Time::getMillisecondCounterHiRes();
        if (! report)
        {
            std::cerr << "analysis failed: " << error << "\n";
            return std::nullopt;
        }
        out.prepareMs = t1 - t0;
        out.runMs = t2 - t1;
        const auto parsed = juce::JSON::parse (*report);
        out.renderMs = parsed["timing"]["render_ms"];
        out.measureMs = parsed["timing"]["analyse_ms"];

        const auto stems = (size_t) parsed["tracks"].size();
        for (int i = 0; i < (int) stems; ++i)
            out.ids.add (parsed["tracks"][i]["id"].toString());
        for (size_t i = 0; i <= stems; ++i)
        {
            const float* left = nullptr;
            const float* right = nullptr;
            size_t length = 0;
            if (! analysis->stem (i == stems ? SIZE_MAX : i, left, right, length))
                return std::nullopt;
            out.signals.emplace_back (left, left + length);
            out.signals.emplace_back (right, right + length);
        }
        if (keep != nullptr)
            *keep = analysis->takeDry();
        return out;
    };

    int failures = 0;
    auto check = [&failures] (const juce::String& what, bool ok)
    {
        std::cout << (ok ? "  ok    " : "  FAIL  ") << what << "\n";
        failures += ok ? 0 : 1;
    };

    std::shared_ptr<sync::CoreAnalysis::Dry> dry;
    const auto full = analyse (nullptr, &dry);
    if (! full || dry == nullptr)
        return 1;
    const auto replayed = analyse (dry, nullptr);
    if (! replayed)
        return 1;
    std::cout << songFile.getFileName() << ": " << (full->signals.size() / 2 - 1) << " stems\n"
              << "  full render:      prepare " << ms (full->prepareMs) << ", render " << ms (full->renderMs) << ", measure " << ms (full->measureMs) << "\n"
              << "  from dry signals: prepare " << ms (replayed->prepareMs) << ", render " << ms (replayed->renderMs) << ", measure " << ms (replayed->measureMs) << "\n";
    check ("from the dry signals, the same samples as in full", differing (*full, *replayed) == 0);

    // What keeping the dry signals costs: every track's, stereo floats over
    // the render (a stem's length and the master's latency).
    size_t dryBytes = 0, silentBytes = 0;
    for (size_t i = 0;; ++i)
    {
        const float* left = nullptr;
        const float* right = nullptr;
        size_t length = 0;
        if (! dry->track (i, left, right, length))
            break;
        dryBytes += 2 * length * sizeof (float);
        // Blocks of 512 silent in both channels: what storing only the
        // blocks that sound would leave out.
        for (size_t at = 0; at < length; at += 512)
        {
            const auto n = std::min<size_t> (512, length - at);
            const auto silent = std::all_of (left + at, left + at + n, [] (float x) { return std::abs (x) <= 0.0f; })
                             && std::all_of (right + at, right + at + n, [] (float x) { return std::abs (x) <= 0.0f; });
            silentBytes += silent ? 2 * n * sizeof (float) : 0;
        }
    }
    const auto stemBytes = (full->signals.size() - 2) * full->signals[0].size() * sizeof (float);
    const auto seconds = (double) full->signals[0].size() / sampleRate;
    std::cout << "  memory: dry signals " << juce::String ((double) dryBytes / 1048576.0, 1) << " MB, stems "
              << juce::String ((double) stemBytes / 1048576.0, 1) << " MB, for " << juce::String (seconds, 1) << " s"
              << " (stereo float: " << juce::String (2.0 * sampleRate * 60.0 * 4.0 / 1048576.0, 1) << " MB a track-minute); "
              << juce::String (juce::roundToInt (100.0 * (double) silentBytes / (double) std::max<size_t> (1, dryBytes))) << "% of the dry signals is silent blocks\n"
              << "  render speed: " << juce::String (seconds * 1000.0 / full->renderMs, 1) << "x realtime in full, "
              << juce::String (seconds * 1000.0 / replayed->renderMs, 1) << "x from dry signals\n";

    // How far two full renders differ: external plugins need not repeat
    // themselves to the bit. What a full render after a knob is turned can
    // be compared to within.
    const auto fullAgain = analyse (nullptr, nullptr);
    if (! fullAgain)
        return failures + 1;
    const auto noise = largestDifferences (*full, *fullAgain);
    std::cout << "  two full renders differ by up to " << decibels (*std::max_element (noise.begin(), noise.end())) << "\n";

    // A knob that changes what comes out: each effect's parameters in turn,
    // a third of the range on, until one does. A track's effects first: what
    // re-rendering only the changed track is for.
    te::AutomatableParameter* knob = nullptr;
    std::optional<Analysed> turned;
    int tried = 0;
    auto plugins = te::getAllPlugins (*edit, false);
    std::stable_partition (plugins.begin(), plugins.end(), [] (te::Plugin* p) { return dynamic_cast<te::AudioTrack*> (p->getOwnerTrack()) != nullptr; });
    for (auto* plugin : plugins)
    {
        if (! sync::isEffectPlugin (*plugin))
            continue;
        for (auto* param : plugin->getAutomatableParameters())
        {
            if (turned || tried >= 24)
                break;
            ++tried;
            const auto range = param->getValueRange();
            const auto was = param->getCurrentValue();
            const auto to = range.getStart() + std::fmod ((was - range.getStart()) / juce::jmax (1.0e-9f, range.getLength()) + 0.37f, 1.0f) * range.getLength();
            param->setParameter (to, juce::sendNotificationSync);
            auto result = analyse (dry, nullptr);
            if (result && differing (*result, *replayed) > 0)
            {
                std::cout << "  turned " << plugin->getName() << " / " << param->getParameterName() << ": " << was << " -> " << to << "\n";
                knob = param;
                turned = std::move (result);
            }
            else
                param->setParameter (was, juce::sendNotificationSync);
        }
    }
    if (knob == nullptr)
    {
        std::cout << "  (no effect parameter tried changed the sound: " << tried << " tried)\n";
        return failures;
    }

    const auto turnedFull = analyse (nullptr, nullptr);
    if (! turnedFull)
        return failures + 1;
    std::cout << "  knob turned: render from dry signals " << ms (turned->renderMs) << ", in full " << ms (turnedFull->renderMs) << "\n";
    // Only the signals two full renders agree on can be held to the bit;
    // the others (an external instrument's stem, and the mix it is in) are
    // listed with how far they are apart.
    const auto apart = largestDifferences (*turned, *turnedFull);
    size_t compared = 0, same = 0;
    for (size_t s = 0; s < apart.size(); ++s)
    {
        const auto name = s + 2 >= apart.size() ? juce::String ("mix") : "stem " + juce::String (s / 2);
        if (noise[s] > 0.0f)
        {
            if (s % 2 == 0)
                std::cout << "  " << name << ": not the same in two full renders (up to " << decibels (noise[s])
                          << "); from dry signals and in full " << decibels (apart[s]) << " apart\n";
            continue;
        }
        ++compared;
        same += apart[s] == 0.0f ? 1 : 0;
    }
    check ("knob turned: from the dry signals, the same samples as in full (" + juce::String (same) + " of "
               + juce::String (compared) + " signals that repeat themselves)",
           same == compared);

    // Re-rendering only the knob's track (none for a master knob: the
    // master always renders), the others copied from the full render's
    // signals after their faders: the same again.
    std::vector<bool> changed ((size_t) full->ids.size(), false);
    juce::String owner = "the master";
    if (auto* track = knob->getPlugin() != nullptr ? knob->getPlugin()->getOwnerTrack() : nullptr)
        if (const auto at = full->ids.indexOf (sync::getGeneratorTrackId (*track)); at >= 0)
        {
            changed[(size_t) at] = true;
            owner = "stem " + juce::String (at);
        }
    const auto incremental = analyse (dry, nullptr, &changed);
    if (! incremental)
        return failures + 1;
    std::cout << "  knob's track only (" << owner << "): " << incremental->redone << " of " << changed.size()
              << " tracks re-rendered, render " << ms (incremental->renderMs) << ", measure " << ms (incremental->measureMs) << "\n";
    const auto apartAgain = largestDifferences (*incremental, *turnedFull);
    size_t sameAgain = 0;
    for (size_t s = 0; s < apartAgain.size(); ++s)
        sameAgain += noise[s] <= 0.0f && apartAgain[s] == 0.0f ? 1 : 0;
    check ("knob's track only: the same samples as in full (" + juce::String (sameAgain) + " of " + juce::String (compared)
               + " signals that repeat themselves)",
           sameAgain == compared);
    return failures;
}
#else
int runDryReplayCheck (te::Engine&, const juce::File&)
{
    std::cerr << "--check-dry-replay needs a build with carve-core (CARVE_RUST_WAVETABLE)\n";
    return 1;
}
#endif

} // namespace carve::test
