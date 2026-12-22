#include "CoreReferences.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <vector>

namespace carve::test::references
{
namespace
{
    constexpr int window = 4800;
    constexpr int floorCentiDb = -12000;    // -120 dB: silence
    constexpr int quietCentiDb = -8000;     // under -80 dB in both, a window is not compared
    constexpr int toleranceCentiDb = 10;    // 0.1 dB


    int centiDb (double gain)
    {
        if (gain <= 0.0)
            return floorCentiDb;
        return std::max (floorCentiDb, (int) std::lround (2000.0 * std::log10 (gain)));
    }

    struct Envelope
    {
        int length = 0;
        int peak[2] {};
        std::vector<int> rms[2];
    };

    Envelope envelopeOf (const juce::AudioBuffer<float>& audio)
    {
        Envelope e;
        e.length = audio.getNumSamples();
        for (int ch = 0; ch < 2; ++ch)
        {
            const int c = std::min (ch, audio.getNumChannels() - 1);
            e.peak[ch] = centiDb (audio.getMagnitude (c, 0, e.length));
            for (int from = 0; from < e.length; from += window)
            {
                const int n = std::min (window, e.length - from);
                double sum = 0.0;
                for (int s = 0; s < n; ++s)
                {
                    const double x = audio.getSample (c, from + s);
                    sum += x * x;
                }
                e.rms[ch].push_back (centiDb (std::sqrt (sum / n)));
            }
        }
        return e;
    }

    juce::var toVar (const Envelope& e)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("length", e.length);
        o->setProperty ("window", window);
        juce::Array<juce::var> peaks, channels;
        for (int ch = 0; ch < 2; ++ch)
        {
            peaks.add (e.peak[ch]);
            juce::Array<juce::var> values;
            for (auto v : e.rms[ch])
                values.add (v);
            channels.add (values);
        }
        o->setProperty ("peak", peaks);
        o->setProperty ("rms", channels);
        return o;
    }

    bool fromVar (const juce::var& v, Envelope& e)
    {
        if (! v.isObject() || (int) v["window"] != window)
            return false;
        e.length = v["length"];
        for (int ch = 0; ch < 2; ++ch)
        {
            e.peak[ch] = v["peak"][ch];
            if (const auto* values = v["rms"][ch].getArray())
                for (const auto& x : *values)
                    e.rms[ch].push_back ((int) x);
        }
        return true;
    }

    // One file of kept envelopes: what it holds, and what this run recorded
    // to go into it.
    struct Kept
    {
        explicit Kept (const char* path) : file (path)
        {
            all = juce::JSON::parse (file);
            if (! all.isObject())
                all = juce::var (new juce::DynamicObject());
        }

        bool has (const juce::String& key) const  { return all.hasProperty (juce::Identifier (key)); }

        juce::File file;
        juce::var all;
        std::map<juce::String, juce::var> recorded;
    };

    Kept& everywhere()
    {
        static Kept kept (CARVE_CORE_REFERENCES_FILE);
        return kept;
    }

    // The references were rendered on a Mac, and a scenario that sounds a
    // little different elsewhere has its own entry here, read in place of
    // the shared one off Apple. Back Room is the one: its Acoustic Drums
    // decode their kit with the OS's exp, pow and cos (decoder.rs), whose
    // last bits differ between Apple's libm and glibc's or the UCRT's, and a
    // ceil on a partial's length turns those bits into a different decay --
    // up to 1.92 dB in a window of its drums. Linux and Windows agree with
    // each other. Until carve-core does its own maths (carve-core/docs/
    // README.md, OS をまたいだビット一致), these keep each OS held to 0.1 dB.
    Kept* offApple()
    {
       #if defined (__APPLE__)
        return nullptr;
       #else
        static Kept kept (CARVE_CORE_REFERENCES_OTHER_OS_FILE);
        return &kept;
       #endif
    }

    // Where `key` is kept for this OS: written back to the same place, so a
    // scenario with an entry of its own off Apple is rewritten there.
    Kept& keptFor (const juce::String& key)
    {
        if (auto* other = offApple(); other != nullptr && other->has (key))
            return *other;

        return everywhere();
    }

    void write (Kept& kept)
    {
        if (kept.recorded.empty())
            return;
        for (const auto& [key, value] : kept.recorded)
            kept.all.getDynamicObject()->setProperty (juce::Identifier (key), value);
        // One scenario a line, in key order, so a change diffs as that line.
        auto names = kept.all.getDynamicObject()->getProperties();
        juce::StringArray keys;
        for (const auto& p : names)
            keys.add (p.name.toString());
        keys.sort (false);
        juce::String text = "{\n";
        for (int i = 0; i < keys.size(); ++i)
            text << "  " << juce::JSON::toString (keys[i]) << ": "
                 << juce::JSON::toString (kept.all[juce::Identifier (keys[i])], juce::JSON::FormatOptions{}.withSpacing (juce::JSON::Spacing::none))
                 << (i + 1 < keys.size() ? ",\n" : "\n");
        text << "}\n";
        kept.file.getParentDirectory().createDirectory();
        kept.file.replaceWithText (text);
    }
}

bool writingFromCore()
{
    const auto* mode = std::getenv ("CARVE_WRITE_CORE_REFERENCES");
    return mode != nullptr && juce::String (mode) == "core";
}

Verdict compare (const juce::String& key, const juce::AudioBuffer<float>& audio)
{
    Verdict verdict;
    const auto ours = envelopeOf (audio);
    if (writingFromCore())
    {
        keptFor (key).recorded[key] = toVar (ours);
        verdict.found = verdict.ok = true;
        verdict.text = "recorded";
        return verdict;
    }

    Envelope kept;
    if (! fromVar (keptFor (key).all[juce::Identifier (key)], kept))
    {
        verdict.ok = true;
        verdict.text = "no reference";
        return verdict;
    }
    verdict.found = true;
    int worst = 0;
    for (int ch = 0; ch < 2; ++ch)
    {
        const auto n = std::min (ours.rms[ch].size(), kept.rms[ch].size());
        for (size_t i = 0; i < n; ++i)
            if (ours.rms[ch][i] > quietCentiDb || kept.rms[ch][i] > quietCentiDb)
                worst = std::max (worst, std::abs (ours.rms[ch][i] - kept.rms[ch][i]));
        worst = std::max (worst, std::abs (ours.peak[ch] - kept.peak[ch]));
    }
    verdict.ok = ours.length == kept.length && worst <= toleranceCentiDb;
    const auto whose = &keptFor (key) == &everywhere() ? juce::String ("tracktion's") : juce::String ("this OS's");
    verdict.text = juce::String (ours.length) + " samples against " + whose + " " + juce::String (kept.length)
                 + ", loudness within " + juce::String (worst / 100.0, 2) + " dB";
    return verdict;
}

void save()
{
    write (everywhere());

    if (auto* other = offApple())
        write (*other);
}

} // namespace carve::test::references
