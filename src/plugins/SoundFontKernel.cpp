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
// (Windows' --check-rust-ports caught it); written out, every compiler calls
// what carve-core's port does. A power of ten stays a pow of a constant 10,
// which LLVM turns into exp10 exactly where it does for the port.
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
    // Polyphony per player. Fixed and allocated up front, because a voice
    // TinySoundFont has to make on a note-on is a realloc on the audio thread;
    // with a ceiling, a note past it steals the voice furthest into its
    // release instead. A held chord under a sustain pedal with a layered
    // preset (two regions a key) is the case this has to cover.
    constexpr int maxVoices = 128;

    // Unity. Fonts already leave room for chords in their own sample levels
    // (a GM font has to play sixteen channels at once), and the generator's
    // fader and the master limiter are where the rest of the headroom is.
    constexpr float outputGainDb = 0.0f;

    // The channel this player is. A generator is one instrument, so all of
    // its MIDI lands on one channel whatever channel it came in on.
    constexpr int channel = 0;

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

    // Guards the cache and every tsf_copy / tsf_close. A font's sharing count
    // is a plain int inside TinySoundFont, so copying and closing must never
    // race -- in practice all of it happens on the message thread, and this
    // is what makes "in practice" not matter. Recursive because releasing a
    // Font closes its master, which takes the lock, and a Font can be
    // released while the cache is being swept with the lock held.
    std::recursive_mutex& fontMutex()
    {
        static std::recursive_mutex m;
        return m;
    }

    // A copy of the font's master with this player's voices and channel,
    // ready to play: everything that allocates happens here, before the
    // audio thread can see it (the voices, and the channel, which the first
    // channel call creates). Message thread; null if the copy fails.
    tsf* makeSynth (const Font& font, int bank, int program, double sampleRate)
    {
        tsf* synth = nullptr;

        {
            const std::lock_guard<std::recursive_mutex> lock (fontMutex());
            synth = tsf_copy (font.master);
        }

        if (synth == nullptr)
            return nullptr;

        tsf_set_max_voices (synth, maxVoices);
        tsf_set_output (synth, TSF_STEREO_UNWEAVED, juce::roundToInt (sampleRate), outputGainDb);
        tsf_channel_set_bank_preset (synth, channel, bank, program);
        return synth;
    }

    void closeSynth (tsf* synth)
    {
        const std::lock_guard<std::recursive_mutex> lock (fontMutex());
        tsf_close (synth);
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
    closeSynth (master);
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

Source::~Source()
{
    closeSynth (synth);
}

std::shared_ptr<const Source> makeSource (std::shared_ptr<Font> font, int bank, int program, double sampleRate,
                                          std::uint64_t serial)
{
    auto source = std::make_shared<Source>();

    if (font != nullptr)
    {
        source->synth = makeSynth (*font, bank, program, sampleRate);

        if (source->synth == nullptr)
            return nullptr;
    }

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

SoundFontKernel::~SoundFontKernel()
{
    closeSynth (own);
}

void SoundFontKernel::prepare (const kernels::ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;

    // Room for a whole block; a longer one is rendered in pieces.
    scratchSamples = juce::jmax (spec.maxBlockSize, 512);
    scratch.allocate ((size_t) scratchSamples * 2, true);

    // What is published now, with a copy of its own: the source's ready copy
    // is for the kernel that was playing when it came.
    source = shared.source.get();

    if (source != nullptr && source->font != nullptr)
        own = makeSynth (*source->font, source->bank, source->program, sampleRate);

    playing = own;
}

void SoundFontKernel::handleMidi (const juce::MidiMessage& m) noexcept
{
    auto* f = playing;

    if (m.isNoteOn())
        tsf_channel_note_on (f, channel, m.getNoteNumber(), m.getFloatVelocity());
    else if (m.isNoteOff())
        tsf_channel_note_off (f, channel, m.getNoteNumber());
    else if (m.isAllSoundOff())
        tsf_channel_sounds_off_all (f, channel);
    else if (m.isAllNotesOff())
        tsf_channel_note_off_all (f, channel);
    else if (m.isPitchWheel())
        tsf_channel_set_pitchwheel (f, channel, m.getPitchWheelValue());
    else if (m.isController())
    {
        // Bank select is left out: which preset plays is the model's to say,
        // and a stray CC 0 from a keyboard would otherwise switch it under
        // the user without the generator window knowing. Program changes are
        // ignored for the same reason.
        const int cc = m.getControllerNumber();

        if (cc != 0 && cc != 32)
            tsf_channel_midi_control (f, channel, cc, m.getControllerValue());
    }
}

void SoundFontKernel::renderSegment (float* const* channels, int numChannels, int start, int numSamples) noexcept
{
    while (numSamples > 0)
    {
        const int chunk = juce::jmin (numSamples, scratchSamples);

        // Left in the first `chunk` floats, right in the next `chunk`.
        tsf_render_float (playing, scratch.get(), chunk, 0);

        juce::FloatVectorOperations::copy (channels[0] + start, scratch.get(), chunk);

        if (numChannels > 1)
            juce::FloatVectorOperations::copy (channels[1] + start, scratch.get() + chunk, chunk);
        else
            juce::FloatVectorOperations::add (channels[0] + start, scratch.get() + chunk, chunk);

        start += chunk;
        numSamples -= chunk;
    }
}

void SoundFontKernel::process (const kernels::ProcessBlock& block) noexcept
{
    for (int c = 0; c < block.numChannels; ++c)
        juce::FloatVectorOperations::clear (block.channels[c], block.numSamples);

    if (block.numChannels <= 0)
        return;

    // A new font or preset from the message thread. The same font changes
    // only the channel's preset, and what sounds goes on; another font
    // plays from the copy that came with it, at this kernel's rate (neither
    // call allocates). The source let go of here is not the last copy: the
    // exchange keeps it until nobody else holds one.
    if (const auto& latest = shared.source.pickUpShared();
        latest != nullptr && (source == nullptr || latest->serial > source->serial))
    {
        if (source != nullptr && latest->font != nullptr && latest->font == source->font && playing != nullptr)
        {
            tsf_channel_set_bank_preset (playing, channel, latest->bank, latest->program);
        }
        else
        {
            playing = latest->synth;

            if (playing != nullptr)
                tsf_set_output (playing, TSF_STEREO_UNWEAVED, juce::roundToInt (sampleRate), outputGainDb);
        }

        source = latest;
    }

    if (playing == nullptr || scratchSamples == 0)
        return;

    if (block.allNotesOff)
        tsf_channel_sounds_off_all (playing, channel);

    // Up to each event, then the event, so a note lands on its own sample
    // rather than at the head of the block. Timestamps are seconds from the
    // start of the block.
    int pos = 0;

    for (const auto& m : block.midi)
    {
        const int at = juce::jlimit (0, block.numSamples, juce::roundToInt (m.getTimeStamp() * sampleRate));

        if (at > pos)
        {
            renderSegment (block.channels, block.numChannels, pos, at - pos);
            pos = at;
        }

        handleMidi (m);
    }

    if (pos < block.numSamples)
        renderSegment (block.channels, block.numChannels, pos, block.numSamples - pos);
}

} // namespace carve::plugins::soundfont
