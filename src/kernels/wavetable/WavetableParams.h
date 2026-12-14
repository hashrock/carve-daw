#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "WavetableDsp.h"

// What the Wavetable synth's state is: the automatable parameters (their ids,
// ranges and value text), the plain choices (tables, warp modes, filter type,
// matrix routings...) and the imported tables, as a juce::ValueTree holds
// them. The same tree is a song's plugin state, a factory preset, and what
// the stand-alone host (src/devhost) loads and saves, so a sound made in one
// plays the same in the others.
//
// Free of the engine and of the GUI: carve-core reads it from the PLUGIN
// tree, the editor maps it onto knobs, and nothing here knows about either.
namespace carve::kernels::wt
{

//==============================================================================
// The automatable parameters, in this order (WavetablePlugin adds them in it).
enum Param
{
    aPosition, aSemitones, aCents, aLevel, aPan, aDetune, aBlend, aWidth, aPhase, aRandomPhase, aWarpAmount,
    bPosition, bSemitones, bCents, bLevel, bPan, bDetune, bBlend, bWidth, bPhase, bRandomPhase, bWarpAmount,
    subLevel, noiseLevel, noiseColour,
    cutoff, resonance, drive, keyTrack, filterEnv,
    ampAttack, ampDecay, ampSustain, ampRelease,
    env2Attack, env2Decay, env2Sustain, env2Release,
    env3Attack, env3Decay, env3Sustain, env3Release,
    lfo1Rate, lfo2Rate,
    mod1Amount, mod2Amount, mod3Amount, mod4Amount, mod5Amount, mod6Amount, mod7Amount, mod8Amount,
    glide, velocity, volume,
    numParams
};

// The osc's parameter, given A's; B's follow in the same order.
constexpr Param oscParam (int osc, Param ofA)  { return (Param) (ofA + (osc == 0 ? 0 : bPosition - aPosition)); }

enum class Unit { percent, bipolar, semitones, cents, seconds, hz, gain, pan };

struct ParamDef
{
    const char* id;          // the tree's property, and the parameter's id
    const char* name;        // English; the plugin translates it
    float minimum, maximum, defaultValue;
    Unit unit;
    float centre = 0.0f;     // a skew putting this value at the middle of the knob
    float interval = 0.0f;
};

const ParamDef& getParamDef (Param);
juce::NormalisableRange<float> getParamRange (Param);

juce::String paramValueToText (Unit, float value);
float paramValueFromText (Unit, const juce::String& text);

// One value per parameter, in Param order.
using ParamValues = std::array<float, numParams>;

ParamValues getDefaultParamValues();

// The tree's values, the defaults where it has none.
ParamValues readParamValues (const juce::ValueTree& state);

//==============================================================================
// The plain choices: tree properties, not automatable. (osc 0 = A, 1 = B.)
namespace ids
{
    inline juce::Identifier oscOn (int osc)        { return osc == 0 ? "aOn" : "bOn"; }
    inline juce::Identifier oscTable (int osc)     { return osc == 0 ? "aTable" : "bTable"; }
    inline juce::Identifier oscVoices (int osc)    { return osc == 0 ? "aVoices" : "bVoices"; }
    inline juce::Identifier oscWarp (int osc)      { return osc == 0 ? "aWarp" : "bWarp"; }
    inline juce::Identifier importedTable (int osc){ return osc == 0 ? "WAVETABLE_A" : "WAVETABLE_B"; }
    inline juce::Identifier lfoShape (int lfo)     { return lfo == 0 ? "lfo1Shape" : "lfo2Shape"; }
    inline juce::Identifier lfoSync (int lfo)      { return lfo == 0 ? "lfo1Sync" : "lfo2Sync"; }
    inline juce::Identifier lfoRetrigger (int lfo) { return lfo == 0 ? "lfo1Retrig" : "lfo2Retrig"; }
    inline juce::Identifier modSource (int slot)   { return "m" + juce::String (slot + 1) + "Src"; }
    inline juce::Identifier modDest (int slot)     { return "m" + juce::String (slot + 1) + "Dst"; }

    inline const juce::Identifier subOn { "subOn" }, subShape { "subShape" }, subOctave { "subOctave" },
                                  noiseOn { "noiseOn" }, filterType { "filterType" }, polyphony { "polyphony" },
                                  legato { "legato" }, bendRange { "bendRange" };
}

constexpr int defaultTableA = 0, defaultTableB = 1;

// The choices as plain values, with what the synth falls back to while the
// tree has none of them (a freshly made synth): the defaults the editor shows
// and the plugin's CachedValues use.
struct Choices
{
    std::array<bool, 2> oscOn { true, false };
    std::array<int, 2> table { defaultTableA, defaultTableB };
    std::array<int, 2> voices { 1, 1 };
    std::array<int, 2> warp { 0, 0 };
    std::array<int, 2> lfoShape { 0, 0 };
    std::array<int, 2> lfoSync { 0, 0 };
    std::array<bool, 2> lfoRetrigger { true, true };
    bool subOn = false;
    int subShape = 0, subOctave = -1;
    bool noiseOn = false;
    int filterType = 0;
    int polyphony = 8;
    bool legato = false;
    int bendRange = 2;
    std::array<int, numModSlots> modSource {}, modDest {};
};

Choices readChoices (const juce::ValueTree& state);

// LFO sync: 0 is free running at the rate knob; the rest are note lengths.
juce::StringArray getLfoSyncNames();
double getLfoSyncBeats (int index);

// The synth's settings for these values. `bpm` is for the synced LFOs.
Settings makeSettings (const ParamValues&, const Choices&, double bpm);

//==============================================================================
// Tables. An imported one is a child of the state (importedTable (osc)),
// holding its frames, so the song does not depend on the file; otherwise the
// osc plays a factory table by number.

// The table the state says the osc plays.
std::shared_ptr<const Table> loadTable (const juce::ValueTree& state, int osc);

// The frames of the osc's imported table as the state keeps them (before
// Table::build normalises them), or none if it plays a factory table. For a
// synth that builds its own copy of the table (carve-core's).
std::vector<float> loadImportedFrames (const juce::ValueTree& state, int osc);

// The same frames as the 16-bit samples the state keeps them as (each frame
// sample is one of these / 32767.0f), or none: for carve-core to be handed
// them exactly and in half the room.
std::vector<std::int16_t> loadImportedSamples (const juce::ValueTree& state, int osc);

// Reads a WAV (or AIFF, FLAC...) into the state as the osc's table: the
// error, translated, or empty. Through `undo` if there is one.
juce::String importTable (juce::ValueTree& state, int osc, const juce::File&, juce::UndoManager* undo);

// Back to a factory table, dropping an imported one.
void selectFactoryTable (juce::ValueTree& state, int osc, int index, juce::UndoManager* undo);

} // namespace carve::kernels::wt
