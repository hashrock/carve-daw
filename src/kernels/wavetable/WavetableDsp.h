#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <juce_core/juce_core.h>

// The Wavetable synth's sound, free of the engine so the tests can render it
// on their own: tables, oscillators, filter, envelopes, LFOs and the
// modulation matrix. WavetableParams.h says what its state is and
// WavetableEngine.h drives it from MIDI; WavetablePlugin (src/plugins) wraps
// those as a te::Plugin.
//
// A table is up to 256 single-cycle frames of 2048 samples. Each frame is kept
// as a ladder of band-limited copies, an octave apart (512 harmonics, 256,
// ... 1), and an oscillator reads the copy whose top harmonic stays below
// the alias limit at the pitch it is playing. Reading is cubic, and the
// position between two frames is a crossfade, so a sweep through the table is
// smooth. The limit lets harmonics past Nyquist only as far as they fold back
// above 18 kHz: a little more top end than a strict cut, and nothing audible
// folds into the band.
namespace carve::kernels::wt
{

constexpr int frameSize = 2048;
constexpr int numLevels = 10;     // level k keeps harmonics 1 .. (512 >> k)
constexpr int maxFrames = 256;
constexpr int maxUnison = 16;
constexpr int maxPolyphony = 16;
constexpr int numModSlots = 8;

//==============================================================================
class Table
{
public:
    // `frames` holds numFrames * frameSize samples. DC is removed and the
    // whole table is scaled to a peak of 1 (one gain for every frame, so a
    // quiet frame stays quiet).
    static std::shared_ptr<const Table> build (const juce::String& name, const std::vector<float>& frames);

    // A table that only shows frames kept by `owner`, which it holds on to:
    // name, numFrames and raw, and no band-limited copies, so nothing can
    // play it. What the editor draws when the synth's own tables live
    // elsewhere (carve-core's, under CARVE_RUST_WAVETABLE), so a table is
    // not built and kept twice.
    static std::shared_ptr<const Table> view (const juce::String& name, int numFrames, const float* frames,
                                              std::shared_ptr<const void> owner);

    Table() = default;
    Table (const Table&) = delete;              // raw may point into ownedRaw
    Table& operator= (const Table&) = delete;

    juce::String name;
    int numFrames = 0;

    // The frames as they were given, normalised: for drawing and saving.
    // The table's own, or a view's borrowed ones.
    std::span<const float> raw;

    bool canPlay() const noexcept  { return ! mips.empty(); }

    // One band-limited copy of a frame. Readable from index -1 to frameSize + 2.
    const float* get (int frame, int level) const noexcept
    {
        return mips.data() + ((size_t) frame * numLevels + (size_t) level) * stride + 1;
    }

    static constexpr int stride = frameSize + 4;

private:
    std::vector<float> ownedRaw, mips;
    std::shared_ptr<const void> owner;
};

// The level to read at, for a phase increment in cycles per sample.
int levelForIncrement (double increment, double sampleRate) noexcept;

//==============================================================================
// The factory tables: computed, so they cost nothing to ship. Built on first
// use and shared between every synth that has one selected.
int getNumFactoryTables();
juce::String getFactoryTableName (int index);
juce::String getFactoryTableCategory (int index);
std::shared_ptr<const Table> getFactoryTable (int index);

// The sub oscillator's: sine, triangle, saw, square, one frame each.
std::shared_ptr<const Table> getBasicShapes();

// An imported sound as frames: a run of single cycles (Serum's 2048, or the
// 256 of WaveEdit and the like, found by where the cycles join up), or one
// cycle of any length, resampled. At most maxFrames come back, evenly
// picked from a longer run.
std::vector<float> framesFromAudio (const float* samples, int length);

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

//==============================================================================
// Not thread-safe: one audio thread drives it. Tables are borrowed; whoever
// sets them keeps them alive until the next call that replaces them.
class Synth
{
public:
    Synth();
    ~Synth();

    void prepare (double sampleRate);

    // Not on the audio thread: as a new synth, prepared. The tables and the
    // settings stay; they are set again every block.
    void reset (double sampleRate);

    void setTables (const Table* a, const Table* b) noexcept
    {
        // A view (Table::view) has frames to draw but nothing to play.
        jassert ((a == nullptr || a->canPlay()) && (b == nullptr || b->canPlay()));
        tables = { a, b };
    }
    void setSettings (const Settings& s) noexcept              { settings = s; }

    void noteOn (int note, float velocity);
    void noteOff (int note);
    void allNotesOff();
    void setPitchBend (float minusOneToOne) noexcept   { pitchBend = minusOneToOne; }
    void setModWheel (float zeroToOne) noexcept        { modWheel = zeroToOne; }

    // Adds to both outputs.
    void process (float* left, float* right, int numSamples);

    int getVoiceCount() const noexcept  { return voiceCount.load (std::memory_order_relaxed); }

    // Where the newest sounding note reads each table, after modulation; -1
    // with nothing sounding. Any thread.
    float getLivePosition (int osc) const noexcept  { return livePosition[(size_t) (osc & 1)].load (std::memory_order_relaxed); }

    struct Voice;

private:
    Voice* startVoice (int note, float velocity);
    void renderVoice (Voice&, float* left, float* right, int numSamples);

    double sampleRate = 44100.0;
    Settings settings;
    std::array<const Table*, 2> tables { nullptr, nullptr };
    std::shared_ptr<const Table> basicShapes;

    std::vector<std::unique_ptr<Voice>> voices;
    std::vector<int> heldNotes;   // mono: in the order pressed
    std::uint64_t noteCounter = 0;
    static constexpr std::uint32_t randomSeed = 0x9e3779b9u;
    std::uint32_t randomState = randomSeed;
    float lastPitch = -1.0f;
    float pitchBend = 0.0f, modWheel = 0.0f;
    std::array<double, 2> freeLfoPhase { 0.0, 0.0 };

    std::atomic<int> voiceCount { 0 };
    std::array<std::atomic<float>, 2> livePosition;
};

} // namespace carve::kernels::wt
