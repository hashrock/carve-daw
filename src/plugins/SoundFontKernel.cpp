#include "SoundFontKernel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <mutex>
#include <type_traits>
#include <utility>

#include <carve_effects.h>

// TinySoundFont's pow calls, with a power of two written out as exp2.
// clang and rustc (both LLVM) rewrite pow (2, x) into exp2 by themselves,
// MSVC and GCC call pow, and the two differ in the last bit now and then
// (Windows caught it). Reading a font works out its envelopes' times with
// them, which carve-core plays; written out, a font reads the same whichever
// compiler built the app.
namespace
{
    double tsfPow (double base, double exponent)
    {
        return juce::exactlyEqual (base, 2.0) ? std::exp2 (exponent) : juce::exactlyEqual (base, 10.0) ? std::pow (10.0, exponent) : std::pow (base, exponent);
    }

    float tsfPowf (float base, float exponent)
    {
        return juce::exactlyEqual (base, 2.0f) ? std::exp2 (exponent) : juce::exactlyEqual (base, 10.0f) ? std::pow (10.0f, exponent) : std::pow (base, exponent);
    }
} // namespace

// tsf.h takes all of its maths from these when every one is defined, and
// otherwise from math.h; the rest are what it would pick itself.
#include <math.h>
#define TSF_POW   tsfPow
#define TSF_POWF  tsfPowf
#define TSF_EXPF  expf
#define TSF_LOG   log
#define TSF_TAN   tan
#define TSF_LOG10 log10
#define TSF_SQRT  sqrt
#define TSF_SQRTF sqrtf

// The one translation unit that compiles TinySoundFont's implementation.
#if defined (__clang__)
 #pragma clang diagnostic push
 #pragma clang diagnostic ignored "-Wconversion"
 #pragma clang diagnostic ignored "-Wsign-conversion"
 #pragma clang diagnostic ignored "-Wshorten-64-to-32"
 #pragma clang diagnostic ignored "-Wimplicit-float-conversion"
 #pragma clang diagnostic ignored "-Wimplicit-int-conversion"
 #pragma clang diagnostic ignored "-Wfloat-conversion"
 #pragma clang diagnostic ignored "-Wcast-align"
 #pragma clang diagnostic ignored "-Wunused-parameter"
 #pragma clang diagnostic ignored "-Wmissing-prototypes"
 #pragma clang diagnostic ignored "-Wzero-as-null-pointer-constant"
 #pragma clang diagnostic ignored "-Wold-style-cast"
 #pragma clang diagnostic ignored "-Wdouble-promotion"
 #pragma clang diagnostic ignored "-Wshadow"
#elif defined (__GNUC__)
 #pragma GCC diagnostic push
 #pragma GCC diagnostic ignored "-Wconversion"
 #pragma GCC diagnostic ignored "-Wsign-conversion"
 #pragma GCC diagnostic ignored "-Wfloat-conversion"
 #pragma GCC diagnostic ignored "-Wunused-parameter"
 #pragma GCC diagnostic ignored "-Wshadow"
#endif

#define TSF_IMPLEMENTATION
#include <tsf.h>

#if defined (__clang__)
 #pragma clang diagnostic pop
#elif defined (__GNUC__)
 #pragma GCC diagnostic pop
#endif

namespace carve::plugins::soundfont
{

namespace
{
    // TinySoundFont's stream interface, over a JUCE stream, so a path with
    // characters fopen would choke on (or a Windows wide path) still opens.
    struct StreamAdapter
    {
        static int read (void* data, void* ptr, unsigned int size)
        {
            return (int) static_cast<juce::InputStream*> (data)->read (ptr, (size_t) size);
        }

        static int skip (void* data, unsigned int count)
        {
            auto* in = static_cast<juce::InputStream*> (data);
            const auto target = in->getPosition() + (juce::int64) count;
            return in->setPosition (target) && in->getPosition() == target ? 1 : 0;
        }
    };

    // Guards the cache. In practice all of it happens on the message thread,
    // and this is what makes "in practice" not matter. Recursive because
    // releasing a Font closes its master, which takes the lock, and a Font
    // can be released while the cache is being swept with the lock held.
    std::recursive_mutex& fontMutex()
    {
        static std::recursive_mutex m;
        return m;
    }

    // The Rust port reads TinySoundFont's presets and regions as they lie
    // (carve-core/src/instruments/soundfont/font.rs, field for field).
    static_assert (sizeof (tsf_region) == 168 && alignof (tsf_region) == 4);
    static_assert (offsetof (tsf_region, ampenv) == 56 && offsetof (tsf_region, initialFilterQ) == 120);
    static_assert (offsetof (tsf_preset, regions) == 24 && offsetof (tsf_preset, regionNum) == 24 + sizeof (void*));
    static_assert (std::is_standard_layout_v<FontView> && offsetof (FontView, samples) == 2 * sizeof (void*)
                   && offsetof (FontView, sampleCount) == 3 * sizeof (void*));
    static_assert (offsetof (FontView, presets) == offsetof (CarveFxFont, presets)
                   && offsetof (FontView, presetCount) == offsetof (CarveFxFont, preset_count)
                   && offsetof (FontView, samples) == offsetof (CarveFxFont, samples)
                   && offsetof (FontView, sampleCount) == offsetof (CarveFxFont, sample_count)
                   && sizeof (FontView) == sizeof (CarveFxFont));

    // How many samples TinySoundFont read, which it does not keep: its own
    // walk over the file's chunks to the first it would take them from (an
    // sdta list's first smpl chunk of two bytes or more), every other chunk
    // passed over as its reading leaves the stream.
    std::size_t sampleCountOf (const juce::File& file)
    {
        juce::FileInputStream in (file);
        if (! in.openedOk())
            return 0;

        tsf_stream stream { &in, &StreamAdapter::read, &StreamAdapter::skip };
        tsf_riffchunk head {}, list {}, chunk {};
        if (! tsf_riffchunk_read (nullptr, &head, &stream))
            return 0;

        while (tsf_riffchunk_read (&head, &list, &stream))
        {
            const bool samples = TSF_FourCCEquals (list.id, "sdta");
            if (! samples && ! TSF_FourCCEquals (list.id, "pdta"))
            {
                stream.skip (stream.data, list.size);
                continue;
            }

            while (tsf_riffchunk_read (&list, &chunk, &stream))
            {
                if (samples && TSF_FourCCEquals (chunk.id, "smpl") && chunk.size >= sizeof (short))
                    return chunk.size / sizeof (short);
                stream.skip (stream.data, chunk.size);
            }
        }
        return 0;
    }
}

Font::~Font()
{
    const std::lock_guard<std::recursive_mutex> lock (fontMutex());
    tsf_close (master);
}

// The file's font, read now or shared from whoever read it already. A
// file rewritten since it was read is read again; the old copy lives on
// for as long as a plugin still plays it.
std::shared_ptr<Font> Font::load (const juce::File& file)
{
    // The mutex before the cache, so it is destroyed after it at exit.
    const std::lock_guard<std::recursive_mutex> lock (fontMutex());
    static std::map<juce::String, std::weak_ptr<Font>> cache;

    const auto key = file.getFullPathName();
    const auto stamp = file.getLastModificationTime();

    for (auto it = cache.begin(); it != cache.end();)
        it = it->second.expired() ? cache.erase (it) : std::next (it);

    if (auto it = cache.find (key); it != cache.end())
        if (auto existing = it->second.lock(); existing != nullptr && existing->stamp == stamp)
            return existing;

    juce::FileInputStream in (file);

    if (! in.openedOk())
        return {};

    tsf_stream stream { &in, &StreamAdapter::read, &StreamAdapter::skip };
    auto* loaded = tsf_load (&stream);

    if (loaded == nullptr)
        return {};

    if (tsf_get_presetcount (loaded) <= 0)
    {
        tsf_close (loaded);
        return {};
    }

    auto font = std::make_shared<Font>();
    font->file = file;
    font->stamp = stamp;
    font->master = loaded;
    font->view = { loaded->presets, loaded->presetNum, loaded->fontSamples, sampleCountOf (file) };

    for (int i = 0; i < loaded->presetNum; ++i)
    {
        const auto& preset = loaded->presets[i];
        font->presets.push_back ({ juce::String (juce::CharPointer_UTF8 (preset.presetName)).trim(),
                                   (int) preset.bank, (int) preset.preset });
    }

    // Bank, then program: the order a GM font is laid out in, and the
    // order a General MIDI chart lists it.
    std::stable_sort (font->presets.begin(), font->presets.end(), [] (const Preset& a, const Preset& b)
    {
        return a.bank != b.bank ? a.bank < b.bank : a.program < b.program;
    });

    cache[key] = font;
    return font;
}

std::shared_ptr<const Source> makeSource (std::shared_ptr<Font> font, int bank, int program, std::uint64_t serial)
{
    auto source = std::make_shared<Source>();

    source->font = std::move (font);
    source->bank = bank;
    source->program = program;
    source->serial = serial;
    return source;
}

//==============================================================================
const std::array<kernels::ParameterInfo, 0> SoundFontKernel::parameters {};

const kernels::layout::EditorLayout SoundFontKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "soundfont", .parameters = parameters, .items = {}
};

} // namespace carve::plugins::soundfont
