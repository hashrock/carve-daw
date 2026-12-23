#pragma once

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <utility>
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
// choke groups, the amplitude envelope, velocity curves and loops) plus the
// parts of v2 that the libraries Carve offers lean on (sw_label, note and
// octave offsets, #define and #include) and the controls their authors give
// them: a named controller (label_ccN) that moves pitch, level, pan, width
// or the envelope (*_onccN), through a curve (*_curveccN, <curve>). Anything else is listed in `unsupported` so the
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

// What a controller can move (<target>_onccN), and in what unit its depth is:
// cents; dB; percent, multiplied onto the level; percent of the pan and the
// width; seconds, and percent for the sustain.
enum class ModTarget
{
    pitch, volume, amplitude, pan, width,
    ampDelay, ampAttack, ampHold, ampDecay, ampSustain, ampRelease
};

// A controller moving something of a region: at full, by `depth`, through the
// curve of index `curve` (Instrument::curves, or one of the format's own).
struct Modulation
{
    ModTarget target = ModTarget::pitch;
    int cc = 0;
    float depth = 0.0f;
    int curve = 0;
};

// A curve over 0 to 127, of a controller or a velocity.
using CurveTable = std::array<float, 128>;

// The format's own curves, by index: 0 up from 0 to 1, 1 from -1 to 1, 2 and 3
// those two down, 4 the square, 5 and 6 the two sides of an equal-power
// crossfade. The instrument's (<curve>) usually go on from 7.
constexpr int numBuiltInCurves = 7;
CurveTable builtInCurve (int index);

// Straight lines between the points given, which are in any order; 0 at 0 and
// 1 at 127 unless a point says otherwise.
CurveTable curveThrough (const std::vector<std::pair<int, float>>& points);

struct Region
{
    // The sample, relative to the .sfz's folder (default_path already in
    // front, backslashes turned to slashes); empty for none. "*silence" is
    // no file: it sounds nothing, and is there for what its group stops.
    juce::String sample;
    bool isSilence() const  { return sample == "*silence"; }

    int loKey = 0, hiKey = 127;
    int loVel = 1, hiVel = 127;

    // Pitch: the key the sample sounds at its own pitch, how far a key moves
    // it (cents), and fixed offsets.
    int keyCenter = 60;
    float keyTrack = 100.0f;
    int transpose = 0;
    float tune = 0.0f;
    float bendUp = 200.0f, bendDown = -200.0f;

    // Level: dB, a percentage of full, -100 (left) to 100 (right), how wide a
    // stereo sample is (0 mono, -100 its sides swapped), and how much
    // velocity moves the level (percent, negative inverts).
    float volume = 0.0f, amplitude = 100.0f, pan = 0.0f, width = 100.0f, ampVelTrack = 100.0f;

    // The level at a velocity (amp_velcurve_N), as points of a curve; none
    // for the format's default, the square.
    std::vector<std::pair<int, float>> velocityCurve;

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
    std::vector<Modulation> modulations;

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

// A controller the instrument's author made a control of: its number, the
// name they gave it (label_ccN) and where it starts (0 to 127, set_ccN).
struct Control
{
    int cc = 0;
    juce::String label;
    float initial = 0.0f;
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

    // Each controller's value before the song moves it (set_ccN, which may
    // be between two steps: 63.5 is the middle); 0 unless the file sets it.
    std::array<float, 128> initialControllers {};

    // The controllers named (label_ccN) that something the player reads
    // listens to, by number. A named one that would do nothing here is left
    // out.
    std::vector<Control> controls;

    // The curves the file writes (<curve>), by the index they are named by.
    std::map<int, CurveTable> curves;

    // Opcodes and headers the file uses that this reader does not act on,
    // each named once, in the order first met.
    juce::StringArray unsupported;

    // Every sample file the regions name, each once, in the order first met.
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
