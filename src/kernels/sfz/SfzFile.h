#pragma once

#include <array>
#include <functional>
#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

namespace carve::kernels::sfz
{

// An SFZ instrument as text describes it: the regions it plays, each a
// sample and the conditions under which it sounds, and the keyswitches that
// choose between its articulations. Nothing here reads a sample: the plugin
// layer (plugins/SfzPlugin) decodes what `Region::sample` names.
//
// The opcodes read are the SFZ v1 set that sample libraries are built from
// (key and velocity ranges, round robins, keyswitches, release triggers,
// choke groups, the amplitude envelope and loops) plus the parts of v2 that
// the libraries Carve offers lean on (sw_label, note and octave offsets,
// #define and #include). Anything else is listed in `unsupported` so the
// editor can say what an instrument asked for and did not get.

enum class Trigger { attack, release, first, legato };

enum class LoopMode { unset, noLoop, oneShot, loopContinuous, loopSustain };

enum class OffMode { fast, normal };

// The amplitude envelope (ampeg_*): seconds, and sustain as a percentage.
struct Envelope
{
    float delay = 0.0f, attack = 0.0f, hold = 0.0f, decay = 0.0f, sustain = 100.0f, release = 0.001f;
};

// A region sounds only while a controller sits inside [lo, hi] (locc/hicc).
struct ControllerRange
{
    int cc = 0, lo = 0, hi = 127;
};

struct Region
{
    // The sample, relative to the .sfz's folder (default_path already in
    // front, backslashes turned to slashes); empty for none.
    juce::String sample;

    int loKey = 0, hiKey = 127;
    int loVel = 1, hiVel = 127;

    // Pitch: the key the sample sounds at its own pitch, how far a key moves
    // it (cents), and fixed offsets.
    int keyCenter = 60;
    float keyTrack = 100.0f;
    int transpose = 0;
    float tune = 0.0f;
    float bendUp = 200.0f, bendDown = -200.0f;

    // Level: dB, a percentage of full, -100 (left) to 100 (right), and how
    // much velocity moves the level (percent, negative inverts).
    float volume = 0.0f, amplitude = 100.0f, pan = 0.0f, ampVelTrack = 100.0f;

    // In the sample's frames. `end` is the last frame played, inclusive as in
    // the format; -1 for the end of the file.
    juce::int64 offset = 0, end = -1;
    LoopMode loopMode = LoopMode::unset;
    juce::int64 loopStart = -1, loopEnd = -1;

    Envelope amp;

    Trigger trigger = Trigger::attack;

    // Round robins: the region plays on every seqLength-th note of its key,
    // the seqPosition-th of them; and only when the note's random number
    // (0 to 1) lands in [loRand, hiRand).
    int seqLength = 1, seqPosition = 1;
    float loRand = 0.0f, hiRand = 1.0f;

    // Keyswitches: the last switch key pressed must be swLast; swDown must be
    // held, swUp must not be, swPrevious must be the note before this one.
    // -1 for no condition.
    int swLast = -1, swDown = -1, swUp = -1, swPrevious = -1;

    // Choke groups: starting a region of group G stops every voice whose
    // region has offBy == G (a closed hi-hat cutting an open one).
    int group = 0, offBy = 0;
    OffMode offMode = OffMode::fast;

    std::vector<ControllerRange> controllers;

    // Whether a note at this key and velocity is in range (no other
    // condition).
    bool covers (int key, int velocity) const noexcept
    {
        return key >= loKey && key <= hiKey && velocity >= loVel && velocity <= hiVel;
    }
};

// One articulation a keyswitch chooses: the switch key and the name the
// instrument gives it (sw_label), or empty when it gives none.
struct Articulation
{
    int key = 60;
    juce::String label;
};

struct Instrument
{
    std::vector<Region> regions;

    // The keys that switch articulation rather than play (sw_lokey,
    // sw_hikey), or -1 when the file does not say: then every key some
    // region names in sw_last switches.
    int swLoKey = -1, swHiKey = -1;

    // The switch in force before any switch key is pressed (sw_default), or
    // -1 when the file names none.
    int swDefault = -1;

    // Every key a region's sw_last names, low to high, with its label.
    std::vector<Articulation> articulations;

    // Each controller's value before the song moves it (set_ccN); 0 unless
    // the file sets it.
    std::array<int, 128> initialControllers {};

    // Opcodes and headers the file uses that this reader does not act on,
    // each named once, in the order first met.
    juce::StringArray unsupported;

    // Every sample the regions name, each once, in the order first met.
    juce::StringArray samplePaths() const;

    // Whether `key` is a switch key rather than one that plays.
    bool isSwitchKey (int key) const noexcept;

    // The switch in force before any switch key is pressed: sw_default, or
    // else the lowest articulation's key (so an instrument that names no
    // default still sounds), or -1 for an instrument without keyswitches.
    int initialSwitch() const noexcept;
};

// The text of an #include, by its path as written (relative to the .sfz's
// folder); nothing when it cannot be read.
using IncludeReader = std::function<std::optional<juce::String> (const juce::String& path)>;

// Reads SFZ text. Never fails: what cannot be read is skipped, and an
// instrument with no regions plays nothing.
Instrument parse (const juce::String& text, const IncludeReader& readInclude = {});

// A key as SFZ writes it: a MIDI number ("61") or a note name ("c#4", "Db3";
// middle C is c4 = 60). -1 for neither. `noteOffset` is added to a name, as
// <control>'s note_offset and octave_offset say.
int parseKey (const juce::String& text, int noteOffset = 0);

} // namespace carve::kernels::sfz
