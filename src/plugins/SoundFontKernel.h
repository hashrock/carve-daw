#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "kernels/plugin/Exchange.h"
#include "kernels/plugin/PluginKernel.h"

struct tsf;

namespace carve::plugins::soundfont
{

// One entry of a font's preset list.
struct Preset
{
    juce::String name;
    int bank = 0, program = 0;
};

// A read file, shared between every player playing it: its samples and
// presets live in `master`, and each player plays a copy of it that shares
// them and keeps only its own voices and channel (TinySoundFont's tsf_copy).
struct Font
{
    juce::File file;
    juce::Time stamp;
    tsf* master = nullptr;
    std::vector<Preset> presets;   // bank, then program

    ~Font();

    // The file's font, read now or shared from whoever read it already. A
    // file rewritten since it was read is read again; the old copy lives on
    // for as long as a player still plays it. Null if it cannot be read.
    // Message thread.
    static std::shared_ptr<Font> load (const juce::File&);
};

// What a player plays: a font and one of its presets, as the message thread
// resolved them (a preset the font lacks has already fallen back to its
// first). It carries a copy of the font made ready for the audio thread --
// voices allocated, channel set -- for a kernel that was playing another
// font when this one came, since making one there would allocate. A
// kernel made after it was published makes its own instead, so no two
// kernels ever play the same copy.
struct Source
{
    std::shared_ptr<Font> font;   // null: silence
    int bank = 0, program = 0;
    tsf* synth = nullptr;         // owned; null with no font

    // Counts up with every publish. A kernel prepared from one source may
    // still be handed an older one for a block or so (the exchange keeps
    // what it had while a publish is under way), and must not go back to it.
    std::uint64_t serial = 0;

    Source() = default;
    ~Source();
    JUCE_DECLARE_NON_COPYABLE (Source)
};

// Builds a Source for a font and resolved preset at a rate, with its synth
// ready. Message thread. Null if the font is null or the copy fails.
std::shared_ptr<const Source> makeSource (std::shared_ptr<Font>, int bank, int program, double sampleRate,
                                          std::uint64_t serial);

// An SF2 player, as an internal instrument. The synthesis is TinySoundFont's
// (one header, MIT; see NOTICE.md): sample playback per SF2 region, the
// volume and modulation envelopes, the per-voice low-pass, and the channel
// side of MIDI -- pitch bend, sustain, volume, pan, expression.
//
// What it plays comes from outside, through Shared (plugins/SoundFontPlugin,
// from the song): nothing of it is a parameter.
class SoundFontKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveSoundFont", .name = "SF2 Player", .shortName = "SF2",
                                                .instrument = true, .takesMidi = true };

    static const std::array<kernels::ParameterInfo, 0> parameters;

    struct Shared
    {
        kernels::Exchange<Source> source;
    };

    explicit SoundFontKernel (Shared& s) noexcept : shared (s) {}
    ~SoundFontKernel();

    // Makes this kernel's own copy of what is published now: a new kernel
    // starts from fresh voices and a fresh channel, as a new player would.
    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    void handleMidi (const juce::MidiMessage&) noexcept;
    void renderSegment (float* const* channels, int numChannels, int start, int numSamples) noexcept;

    Shared& shared;
    double sampleRate = 44100.0;

    // What it plays now: its own copy (made in prepare), or a source's ready
    // copy once a source with another font came.
    std::shared_ptr<const Source> source;
    tsf* own = nullptr;
    tsf* playing = nullptr;

    // One render's worth of output, left then right: TinySoundFont's
    // "unweaved" layout, which wants the two halves contiguous.
    juce::HeapBlock<float> scratch;
    int scratchSamples = 0;

    JUCE_DECLARE_NON_COPYABLE (SoundFontKernel)
};

} // namespace carve::plugins::soundfont
