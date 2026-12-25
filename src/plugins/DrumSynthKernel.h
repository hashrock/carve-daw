#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>

#include "kernels/plugin/EditorLayout.h"
#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// An 808-style drum machine, as an internal instrument: the kernel
// (kernels/plugin/PluginKernel.h). DrumSynthPlugin is its type.
//
// Deliberately small. Anyone who wants a deep drum synth will reach for a
// plugin; this is here so a song can have a kick, snare, clap, hats, toms and
// a cowbell that travel with it, sound like *the* drum machine, and never need
// a sample folder or a plugin scan. So: one voice per drum, the way the
// original had one circuit per drum, every voice a one-shot, and the knobs
// kept to what changes the feel -- the kick gets five, most drums get one, a
// few get none.
//
// The hi-hat is the one place accuracy was worth the code. Its metallic tone
// comes from six square waves at the 808's own frequencies, summed, band-
// passed high and high-passed again, which is what gives it that sizzle a
// filtered-noise hat never has. Closed and open are the same voice with two
// decay times, so the closed hat chokes the open one exactly as on the
// machine.
//
// Notes follow the General MIDI kit where it has the drum, so a pattern drawn
// against this generator reads the same anywhere else:
//
//   36 kick   37 rim   38/40 snare   39 clap   41/43 low tom   42/44 closed hat
//   45/47 mid tom   46 open hat   48/50 high tom   56 cowbell
class DrumSynthKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveDrumSynth", .name = "Drum Synth", .shortName = "Drum Synth",
                                                .instrument = true, .takesMidi = true };

    // Kick: pitch, length, how far the pitch falls in, how hard it is pushed,
    // and how much click sits on the front of it. Everything else gets a decay
    // at most -- and every drum gets a level, because balancing the kit
    // against itself is the one adjustment nobody should have to leave the
    // instrument for.
    enum Parameter { kickTune, kickDecay, kickSweep, kickDrive, kickClick,
                     snareSnappy, snareDecay, clapDecay,
                     closedHatDecay, openHatDecay, tomDecay,
                     kickLevel, rimLevel, snareLevel, clapLevel,
                     closedHatLevel, openHatLevel, tomLevel, cowbellLevel };
    static const std::array<kernels::ParameterInfo, 19> parameters;

    // The drums, in the order the editor lists them and the pads trigger them.
    enum class Drum { kick, rim, snare, clap, closedHat, openHat, lowTom, midTom, highTom, cowbell };
    static constexpr int numDrums = 10;

    static constexpr int getNoteForDrum (Drum drum)
    {
        switch (drum)
        {
            case Drum::kick:      return 36;
            case Drum::rim:       return 37;
            case Drum::snare:     return 38;
            case Drum::clap:      return 39;
            case Drum::lowTom:    return 41;
            case Drum::closedHat: return 42;
            case Drum::midTom:    return 45;
            case Drum::openHat:   return 46;
            case Drum::highTom:   return 48;
            case Drum::cowbell:   return 56;
        }

        return 36;
    }

    static const char* getDrumName (Drum);

    // The editor, as data (kernels/plugin/EditorLayout.h): one column per
    // drum, laid out like the machine's own front panel -- the pad at the top
    // and its knobs under it, so the pad just hit is over the knobs that
    // change it. The level knobs line up across the top of every column and
    // read as the kit's mixer; what else a drum has sits below, smaller. The
    // three toms share a column, as they share their decay and level.
    static const kernels::layout::EditorLayout editorLayout;

    // What a drum is doing, for the editor's pads to light from. The synth is
    // the only thing that knows: its voices are where a hit turns into sound,
    // whether the note came from a clip or from a pad being clicked.
    //
    // A hit count as well as the flag, for the same reason the note monitor in
    // front of a drum kit keeps one: a closed hat is over between two timer
    // ticks, and a counter that moved says there was a hit where the flag has
    // already cleared. Written on the audio thread, read from the message
    // thread, nothing locked.
    struct DrumActivity
    {
        uint32_t hits = 0;       // triggers so far; wraps, compare for change only
        bool sounding = false;   // a voice is still ringing this drum
    };

    // Written on the audio thread, read by the editor.
    struct Shared
    {
        std::array<std::atomic<uint32_t>, numDrums> hitCounts {};
        std::array<std::atomic<bool>, numDrums> soundingDrums {};
    };

    // For the port (kernels/plugin/RustPort.h), as carve-core/src/
    // instruments/drum_synth.rs numbers them, after every block: each drum's
    // hits in the block, then whether a voice still rings it (1 or 0), in
    // Drum's order.
    static constexpr size_t numMeters = 2 * numDrums;

    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < numMeters)
            return;

        for (size_t i = 0; i < (size_t) numDrums; ++i)
        {
            s.hitCounts[i].fetch_add ((uint32_t) meters[i], std::memory_order_relaxed);
            s.soundingDrums[i].store (meters[(size_t) numDrums + i] >= 0.5f, std::memory_order_relaxed);
        }
    }
};

} // namespace carve::plugins
