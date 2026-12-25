#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <juce_core/juce_core.h>

// The Wavetable synth as the app describes it: a table to draw, the factory
// tables' names, audio cut into a table's frames, and the synth's settings.
// WavetableParams.h says what its state is. The sound is carve-core's
// (carve-core/src/instruments/wavetable; rust::Engine in
// RustWavetableEngine.h plays it), and the settings, the enums' numbers
// among them, are laid out as it takes them (carve_wavetable.h).
//
// A table is up to 256 single-cycle frames of 2048 samples.
namespace carve::kernels::wt
{

constexpr int frameSize = 2048;
constexpr int maxFrames = 256;
constexpr int maxUnison = 16;
constexpr int maxPolyphony = 16;
constexpr int numModSlots = 8;

//==============================================================================
// A table's frames, kept by carve-core and shown here for the editor to draw.
struct Table
{
    // Shows frames kept by `owner`, which it holds on to.
    static std::shared_ptr<const Table> view (const juce::String& name, int numFrames, const float* frames,
                                              std::shared_ptr<const void> owner);

    juce::String name;
    int numFrames = 0;
    std::span<const float> raw;   // numFrames * frameSize samples, normalised
    std::shared_ptr<const void> owner;
};

//==============================================================================
// The factory tables, by number: a song refers to one so.
int getNumFactoryTables();
juce::String getFactoryTableName (int index);
juce::String getFactoryTableCategory (int index);

// An imported sound as frames: a run of single cycles (Serum's 2048, or the
// 256 of WaveEdit and the like, found by where the cycles join up), or one
// cycle of any length, resampled. At most maxFrames come back, evenly
// picked from a longer run.
std::vector<float> framesFromAudio (const float* samples, int length);

// DC off each frame and the whole table scaled to a peak of 1 (one gain for
// every frame, so a quiet frame stays quiet), as carve-core plays it: how an
// imported table is saved. One to maxFrames frames come back.
std::vector<float> normaliseFrames (std::vector<float> frames);

//==============================================================================
enum class Warp { off, sync, bend, pwm, mirror, fm, feedback, fold };
constexpr int numWarps = 8;
juce::StringArray getWarpNames();

enum class FilterType { off, lp12, lp24, hp12, hp24, bp12, notch };
constexpr int numFilterTypes = 7;
juce::StringArray getFilterTypeNames();

enum class LfoShape { sine, triangle, sawUp, sawDown, square, sampleHold, smoothRandom };
constexpr int numLfoShapes = 7;
juce::StringArray getLfoShapeNames();

enum ModSource { srcNone, srcEnv2, srcEnv3, srcLfo1, srcLfo2, srcVelocity, srcNote, srcModWheel, srcRandom, numModSources };
juce::StringArray getModSourceNames();

enum ModDest
{
    dstNone,
    dstAPosition, dstAWarp, dstAPitch, dstALevel, dstADetune,
    dstBPosition, dstBWarp, dstBPitch, dstBLevel, dstBDetune,
    dstSubLevel, dstNoiseLevel,
    dstCutoff, dstResonance, dstDrive,
    dstLfo1Rate, dstLfo2Rate, dstPan, dstAmp,
    numModDests
};
juce::StringArray getModDestNames();

//==============================================================================
struct OscSettings
{
    bool on = true;
    float position = 0.0f;     // 0..1 through the table
    float semitones = 0.0f, cents = 0.0f;
    float level = 0.75f;       // linear
    float pan = 0.0f;          // -1..1
    int voices = 1;            // unison
    float detune = 0.25f;      // 0..1
    float blend = 0.75f;       // 0 centre only .. 1 all alike
    float width = 1.0f;        // 0..1, unison stereo spread
    float phase = 0.0f;        // 0..1 start phase
    float randomPhase = 1.0f;  // 0..1
    Warp warp = Warp::off;
    float warpAmount = 0.0f;   // 0..1
};

struct EnvSettings
{
    float attack = 0.001f, decay = 0.3f, sustain = 1.0f, release = 0.1f;   // seconds; sustain 0..1
};

struct LfoSettings
{
    LfoShape shape = LfoShape::sine;
    float rateHz = 2.0f;
    bool retrigger = true;
};

struct ModSlot
{
    int source = srcNone, dest = dstNone;
    float amount = 0.0f;       // -1..1
};

struct Settings
{
    std::array<OscSettings, 2> osc;

    bool subOn = false;
    int subShape = 0;          // sine, triangle, saw, square
    int subOctave = -1;        // -2..0
    float subLevel = 0.6f;

    bool noiseOn = false;
    float noiseLevel = 0.25f, noiseColour = 0.5f;   // colour 0 dark, 0.5 white, 1 bright

    FilterType filter = FilterType::off;
    float cutoff = 20000.0f;   // Hz
    float resonance = 0.1f, drive = 0.0f, keyTrack = 0.0f;
    float envAmount = 0.0f;    // -1..1, Env 2 to cutoff, 8 octaves at full

    EnvSettings amp, env2, env3;
    std::array<LfoSettings, 2> lfo;
    std::array<ModSlot, numModSlots> mod;

    int polyphony = 8;         // 1 is mono
    bool legato = false;       // mono only: held notes slide without restarting
    float glide = 0.0f;        // seconds
    float bendRange = 2.0f;    // semitones
    float velocity = 0.5f;     // how much velocity changes the level, 0..1
    float volume = 0.5f;       // linear, applied by the plugin
};

} // namespace carve::kernels::wt
