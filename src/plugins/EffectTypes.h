#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "EffectPreview.h"

namespace carve::plugins
{

// What a chain insert's sidechain input takes, if it has one.
enum class EffectSidechain
{
    none,
    audio,         // another generator's audio, post-fader (the compressor)
    kickTrigger    // a Kick Designer's note times (the Ducker; see Song::setDuckerTrigger)
};

// Which of a dynamics effect's parameters its preview's handles edit: the
// threshold as a line on the level axis, the attack and release as spans
// along the time axis. The threshold is in dB, or a linear gain where the
// effect keeps it as one (the compressor, which reads tracktion's songs).
struct PreviewHandleIndices
{
    int threshold = -1;
    bool thresholdIsGain = false;
    int attack = -1;
    int release = -1;
    int detectorGain = -1;   // in dB, on what the detector hears
};

// One picture of a multiband effect's preview: a band on its own, or the whole
// sound, and the settings dragged on it.
struct PreviewBand
{
    const char* name;        // on its button; English, as the knobs' sections are
    int band = 0;            // 1 the lowest band on, 0 the whole sound (EffectPreviewer::listenTo)
    PreviewHandleIndices handles {};
    // The switch that has the band's detector hear the sidechain; -1 for an
    // effect whose bands have none.
    int sidechainSwitch = -1;
};

// One internal insert effect: what the add menu, the slot row and the sync
// need to know about it, in one row, so adding an effect is
// adding a row. External plugins (VST3 / AU) are not in here -- they
// describe themselves.
//
// `type` is what the model stores and the menu adds: for the effects that
// were once tracktion's, its xmlTypeName, which every saved song says.
struct EffectDescriptor
{
    const char* type;
    const char* menuName;      // the add menu's item
    const char* shortName;     // what fits on a 100px slot row

    // The type a new insert's PLUGIN tree says when it differs. The
    // compressor: the model keeps tracktion's "compressor" -- what every
    // saved song says -- but its state says carveCompressor, the name of the
    // subclass with the gain-reduction reading that tracktion's registry only
    // accepted under a name of its own. Both read as one type.
    const char* engineType = nullptr;

    // A type older songs store for this effect, built as this one. The pitch
    // shifter: tracktion's needs a time-stretcher the build no longer has
    // (see PitchShifterPlugin.h); ours reads the same saved state.
    const char* legacyType = nullptr;

    EffectSidechain sidechain = EffectSidechain::none;

    // Settings a brand new insert starts from where they differ from the
    // property defaults saved songs depend on, written into its PLUGIN tree;
    // nullptr for none.
    void (*writeInsertDefaults) (juce::ValueTree&) = nullptr;

    // Brings a stored state saved by an older engine type for this effect up
    // to what the engine type reads now (tracktion's filter kept its mode as
    // text); nullptr for none.
    void (*migrateState) (juce::ValueTree&) = nullptr;

    // The gain reduction the effect is pulling now, in dB, read from the
    // Shared the sync keeps for its model id (LiveShared::effectKey): what
    // its window's meter shows. nullptr for an effect with no such meter.
    std::function<float()> (*gainReductionOf) (const juce::String& modelKey) = nullptr;

    // What its window draws from a look-ahead preview of its input
    // (EffectPreview.h), and the previewer that runs it over that input;
    // none, and nullptr, for an effect without one.
    EffectPreviewKind preview = EffectPreviewKind::none;
    std::unique_ptr<EffectPreviewer> (*makePreviewer)() = nullptr;

    // The settings a dynamics preview lets the user drag on the picture, by
    // their index in the kernel's table; all -1 for none.
    PreviewHandleIndices previewHandles {};

    // For an effect that works band by band, the pictures its window offers,
    // the one it opens on first; previewHandles is not read then.
    std::vector<PreviewBand> previewBands {};

    // An EQ's sidechain is the track shown beside it, picked on the picture
    // (app/EqualiserGraph.h): its window has no picker of its own for it.
    bool picksSidechainOnPicture() const
    {
        return sidechain == EffectSidechain::audio && preview == EffectPreviewKind::spectrum;
    }
};

// Every internal insert, in the add menu's order.
const std::vector<EffectDescriptor>& getEffectDescriptors();

// The row for a model type, its legacy type included; nullptr for an
// external plugin or a type nothing here knows.
const EffectDescriptor* findEffectDescriptor (const juce::String& type);

// The row for an effect whose PLUGIN tree says `builtType` (its engine type).
const EffectDescriptor* findBuiltEffectDescriptor (const juce::String& builtType);

// The type the engine builds for a model effect type: the row's engineType,
// the current type for a legacy one, else the type unchanged.
juce::String getEngineEffectType (const juce::String& type);

// The PLUGIN tree a new insert of model effect type `type` starts from: the
// engine's type for it and the row's new-insert settings. What carve-core
// plays until the song keeps one.
juce::ValueTree newEffectState (const juce::String& type);

// Applies the row's state migration, if any, to a stored state of `type`.
void migrateEffectState (const juce::String& type, juce::ValueTree& state);

} // namespace carve::plugins
