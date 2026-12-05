#include "FactoryPresets.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "AcousticDrumsPlugin.h"
#include "BassModelPlugin.h"
#include "DrumModelPlugin.h"
#include "DrumSynthPlugin.h"
#include "DuckerPlugin.h"
#include "ElectricBassPlugin.h"
#include "GabberKickPlugin.h"
#include "PianoPlugin.h"
#include "WavetablePlugin.h"
#include "VocalModelPlugin.h"
#include "sync/EngineIds.h"

namespace carve::plugins::presets
{

namespace
{
    // One knob, by the name of its property in the plugin's tree, at the
    // value the tree holds (the parameter's own units, not 0..1).
    struct Setting
    {
        juce::Identifier id;
        double value;
    };

    struct Preset
    {
        const char* name;
        std::vector<Setting> settings;
    };

    struct Bank
    {
        const char* pluginType;
        std::vector<const char*> keep;   // see replaceSettings
        std::vector<Preset> presets;
    };

    //==============================================================================
    // Slate (4OSC). Every sound names its oscillators, filter and envelopes
    // outright: what a preset leaves out goes back to the *engine's* default
    // (a sine through no filter with a tenth of a second of attack), not to
    // the brighter start a new Slate is given (EditSync's applyNewSynthDefaults).
    //
    // Units as the tree holds them: waveShape 0 off 1 sine 2 square 3 saw
    // 4 triangle 5 noise; level and masterLevel dB; tune semitones, fineTune
    // cents; filterType 0 off 1 low pass 2 high pass 3 band pass; filterSlope
    // dB/oct; filterFreq a note number (69 = 440 Hz); resonance, sustain,
    // velocity and key tracking 0..100; times seconds; voiceMode 0 mono
    // 1 legato 2 poly; legato (glide) ms.
    //
    // Unison is what makes a 4OSC sound wide, and each unison voice is an
    // oscillator more per note -- the CPU column in the PR measures it.
    Bank slate()
    {
        return { te::FourOscPlugin::xmlTypeName, {}, {
            { "Fat Saw Bass", {
                { "waveShape1", 3 }, { "voices1", 2 }, { "detune1", 0.08 }, { "spread1", 30 },
                { "waveShape2", 2 }, { "tune2", -12 }, { "level2", -4 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 62 }, { "filterResonance", 22 },
                { "filterAmount", 0.35 }, { "filterKey", 40 },
                { "filterAttack", 0 }, { "filterDecay", 0.28 }, { "filterSustain", 25 }, { "filterRelease", 0.15 },
                { "ampAttack", 0.001 }, { "ampDecay", 0.3 }, { "ampSustain", 100 }, { "ampRelease", 0.06 },
                { "voiceMode", 1 }, { "masterLevel", -4 } } },
            { "Sub Bass", {
                { "waveShape1", 1 },
                { "waveShape2", 4 }, { "tune2", 12 }, { "level2", -14 },
                { "filterType", 1 }, { "filterFreq", 76 }, { "filterResonance", 0 },
                { "ampAttack", 0.003 }, { "ampDecay", 0.2 }, { "ampSustain", 100 }, { "ampRelease", 0.08 },
                { "voiceMode", 1 }, { "masterLevel", -2 } } },
            { "Reese Bass", {
                { "waveShape1", 3 }, { "voices1", 3 }, { "detune1", 0.22 }, { "spread1", 60 },
                { "waveShape2", 3 }, { "tune2", -12 }, { "voices2", 2 }, { "detune2", 0.12 }, { "level2", 0 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 72 }, { "filterResonance", 15 },
                { "filterKey", 50 },
                { "ampAttack", 0.004 }, { "ampDecay", 0.3 }, { "ampSustain", 100 }, { "ampRelease", 0.12 },
                { "voiceMode", 1 }, { "legato", 30 }, { "masterLevel", 0 } } },
            { "Acid Squelch", {
                { "waveShape1", 3 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 56 }, { "filterResonance", 78 },
                { "filterAmount", 0.7 }, { "filterVelocity", 40 },
                { "filterAttack", 0 }, { "filterDecay", 0.22 }, { "filterSustain", 10 }, { "filterRelease", 0.1 },
                { "ampAttack", 0.001 }, { "ampDecay", 0.25 }, { "ampSustain", 85 }, { "ampRelease", 0.05 },
                { "voiceMode", 1 }, { "legato", 60 }, { "masterLevel", 0 } } },
            { "Supersaw Lead", {
                { "waveShape1", 3 }, { "voices1", 7 }, { "detune1", 0.28 }, { "spread1", 90 },
                { "waveShape2", 3 }, { "tune2", 12 }, { "voices2", 3 }, { "detune2", 0.18 }, { "spread2", 70 }, { "level2", -3 },
                { "filterType", 1 }, { "filterFreq", 118 }, { "filterResonance", 8 },
                { "ampAttack", 0.005 }, { "ampDecay", 0.4 }, { "ampSustain", 90 }, { "ampRelease", 0.25 },
                { "masterLevel", 0 } } },
            { "Square Lead", {
                { "waveShape1", 2 }, { "pulseWidth1", 0.38 },
                { "waveShape2", 2 }, { "tune2", 12 }, { "fineTune2", 6 }, { "level2", -10 },
                { "filterType", 1 }, { "filterFreq", 100 }, { "filterResonance", 12 }, { "filterKey", 60 },
                { "ampAttack", 0.003 }, { "ampDecay", 0.3 }, { "ampSustain", 90 }, { "ampRelease", 0.12 },
                { "voiceMode", 1 }, { "legato", 45 }, { "masterLevel", -2 } } },
            { "Chip Lead", {
                { "waveShape1", 2 }, { "pulseWidth1", 0.25 },
                { "ampAttack", 0.001 }, { "ampDecay", 0.1 }, { "ampSustain", 100 }, { "ampRelease", 0.02 },
                { "voiceMode", 0 }, { "masterLevel", -1 } } },
            { "Soft Pluck", {
                { "waveShape1", 3 }, { "voices1", 2 }, { "detune1", 0.06 }, { "spread1", 40 },
                { "waveShape2", 2 }, { "tune2", 12 }, { "level2", -12 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 58 }, { "filterResonance", 18 },
                { "filterAmount", 0.55 }, { "filterKey", 50 },
                { "filterAttack", 0 }, { "filterDecay", 0.25 }, { "filterSustain", 0 }, { "filterRelease", 0.3 },
                { "ampAttack", 0.001 }, { "ampDecay", 0.7 }, { "ampSustain", 15 }, { "ampRelease", 0.35 },
                { "masterLevel", 0 } } },
            { "Brass Stab", {
                { "waveShape1", 3 }, { "voices1", 2 }, { "detune1", 0.1 }, { "spread1", 50 },
                { "waveShape2", 3 }, { "tune2", -12 }, { "level2", -8 },
                { "filterType", 1 }, { "filterSlope", 12 }, { "filterFreq", 66 }, { "filterResonance", 10 },
                { "filterAmount", 0.45 }, { "filterKey", 50 }, { "filterVelocity", 40 },
                { "filterAttack", 0.04 }, { "filterDecay", 0.3 }, { "filterSustain", 35 }, { "filterRelease", 0.2 },
                { "ampAttack", 0.02 }, { "ampDecay", 0.3 }, { "ampSustain", 80 }, { "ampRelease", 0.15 },
                { "masterLevel", 0 } } },
            { "Warm Pad", {
                { "waveShape1", 3 }, { "voices1", 4 }, { "detune1", 0.14 }, { "spread1", 80 },
                { "waveShape2", 4 }, { "tune2", -12 }, { "voices2", 2 }, { "detune2", 0.08 }, { "spread2", 60 }, { "level2", -6 },
                { "filterType", 1 }, { "filterSlope", 24 }, { "filterFreq", 76 }, { "filterResonance", 10 },
                { "filterAmount", 0.2 }, { "filterKey", 30 },
                { "filterAttack", 0.9 }, { "filterDecay", 1.5 }, { "filterSustain", 60 }, { "filterRelease", 1.2 },
                { "ampAttack", 0.5 }, { "ampDecay", 1.0 }, { "ampSustain", 100 }, { "ampRelease", 1.2 },
                { "masterLevel", 0 } } },
            { "Organ", {
                { "waveShape1", 1 },
                { "waveShape2", 1 }, { "tune2", 12 }, { "level2", -5 },
                { "waveShape3", 1 }, { "tune3", 19 }, { "level3", -12 },
                { "waveShape4", 1 }, { "tune4", -12 }, { "level4", -6 },
                { "ampAttack", 0.004 }, { "ampDecay", 0.1 }, { "ampSustain", 100 }, { "ampRelease", 0.05 },
                { "masterLevel", -6 } } },
            { "Glass Keys", {
                { "waveShape1", 4 },
                { "waveShape2", 1 }, { "tune2", 24 }, { "level2", -14 },
                { "filterType", 1 }, { "filterFreq", 100 },
                { "ampAttack", 0.002 }, { "ampDecay", 1.2 }, { "ampSustain", 20 }, { "ampRelease", 0.6 },
                { "masterLevel", 0 } } },
        } };
    }

    //==============================================================================
    // Drum Synth. Tunes in Hz, decays in seconds, levels in dB (-24..+6);
    // drive, sweep, click and snappy 0..1.
    Bank drumSynth()
    {
        return { DrumSynthPlugin::xmlTypeName, {}, {
            { "808 Classic", {
                { "kickDecay", 0.8 } } },
            { "Trap Boom", {
                { "kickTune", 44 }, { "kickDecay", 1.6 }, { "kickSweep", 0.35 }, { "kickDrive", 0.35 },
                { "kickClick", 0.15 }, { "kickLevel", 2 },
                { "snareSnappy", 0.75 }, { "snareDecay", 0.18 }, { "clapDecay", 0.25 },
                { "closedHatDecay", 0.035 }, { "closedHatLevel", -3 }, { "openHatDecay", 0.35 } } },
            { "Punchy House", {
                { "kickTune", 54 }, { "kickDecay", 0.42 }, { "kickSweep", 0.6 }, { "kickDrive", 0.35 },
                { "kickClick", 0.5 }, { "kickLevel", 1 },
                { "clapDecay", 0.3 }, { "clapLevel", 1 },
                { "closedHatDecay", 0.05 }, { "openHatDecay", 0.32 } } },
            { "Techno Rumble", {
                { "kickTune", 47 }, { "kickDecay", 1.0 }, { "kickSweep", 0.55 }, { "kickDrive", 0.7 },
                { "kickClick", 0.4 }, { "kickLevel", 1 },
                { "closedHatDecay", 0.04 }, { "openHatDecay", 0.25 }, { "clapDecay", 0.35 } } },
            { "Hard Distorted", {
                { "kickTune", 52 }, { "kickDecay", 0.7 }, { "kickSweep", 0.7 }, { "kickDrive", 1.0 },
                { "kickClick", 0.8 },
                { "snareSnappy", 0.9 }, { "snareDecay", 0.22 }, { "snareLevel", 2 } } },
            { "Lo-Fi Dusty", {
                { "kickTune", 52 }, { "kickDecay", 0.5 }, { "kickDrive", 0.5 }, { "kickClick", 0.08 },
                { "snareSnappy", 0.35 }, { "snareDecay", 0.15 },
                { "closedHatDecay", 0.05 }, { "closedHatLevel", -8 }, { "openHatLevel", -8 }, { "rimLevel", -3 } } },
            { "Tight Funk", {
                { "kickTune", 58 }, { "kickDecay", 0.3 }, { "kickClick", 0.6 },
                { "snareSnappy", 0.85 }, { "snareDecay", 0.12 }, { "snareLevel", 2 },
                { "closedHatDecay", 0.03 }, { "openHatDecay", 0.2 }, { "tomDecay", 0.25 } } },
            { "Big Room Clap", {
                { "kickTune", 50 }, { "kickDecay", 0.6 }, { "kickDrive", 0.45 }, { "kickClick", 0.45 },
                { "clapDecay", 0.55 }, { "clapLevel", 3 },
                { "snareDecay", 0.3 }, { "openHatDecay", 0.6 }, { "tomDecay", 0.6 } } },
        } };
    }

    //==============================================================================
    // Modelled Piano. The pedal is how the part is played: a preset leaves it.
    Bank piano()
    {
        return { PianoPlugin::xmlTypeName, { "pedal" }, {
            { "Concert Grand", {
                { "hardness", 0.2 }, { "brightness", 0.8 }, { "board", 1.2 }, { "reverb", 0.25 } } },
            { "Warm Felt", {
                { "hardness", -1.2 }, { "brightness", 0.25 }, { "knock", 1.6 }, { "board", 1.1 }, { "reverb", 0.2 } } },
            { "Bright Pop", {
                { "hardness", 1.0 }, { "brightness", 1.4 }, { "board", 1.1 }, { "reverb", 0.12 }, { "volume", 0.9 } } },
            { "Honky-Tonk", {
                { "hardness", 0.6 }, { "detune", 4.0 }, { "brightness", 1.0 }, { "reverb", 0.1 } } },
            { "Dry Close Mic", {
                { "brightness", 0.9 }, { "knock", 1.5 }, { "board", 0.85 }, { "reverb", 0.0 }, { "volume", 0.9 } } },
            { "Ballad Hall", {
                { "hardness", -0.3 }, { "sympathetic", 2.0 }, { "brightness", 0.5 }, { "reverb", 0.5 } } },
        } };
    }

    //==============================================================================
    // Electric Bass. The legato technique and mono switch are how the part is
    // written: a preset leaves them.
    Bank electricBass()
    {
        return { ElectricBassPlugin::xmlTypeName, { "technique", "mono" }, {
            { "Round Fingers", {
                { "attack", -3 }, { "tone", -1 }, { "body", 3 }, { "level", 5 } } },
            { "Thick Amp", {
                { "body", 4 }, { "tone", -0.5 },
                { "ampOn", 1 }, { "ampDrive", 0.4 }, { "ampBlend", 0.6 }, { "ampBass", 6 }, { "ampMid", 2 },
                { "ampMidFreq", 500 }, { "ampTreble", -2 }, { "ampLevel", 4 } } },
            { "Punchy Pick", {
                { "pick", 0.08 }, { "attack", 4 }, { "tone", 1.5 }, { "level", 1 },
                { "ampOn", 1 }, { "ampDrive", 0.3 }, { "ampMid", 4 }, { "ampMidFreq", 900 }, { "ampBass", 4 } } },
            { "Muted Motown", {
                { "pick", 0.25 }, { "mute", 0.6 }, { "tone", -3 }, { "body", 4 }, { "sustain", 0.6 }, { "level", 5 } } },
            { "Growl Drive", {
                { "buzz", 4 }, { "attack", 2 },
                { "ampOn", 1 }, { "ampDrive", 0.85 }, { "ampBlend", 0.8 }, { "ampMid", 6 }, { "ampMidFreq", 1000 },
                { "ampTreble", 3 }, { "ampLevel", 0 } } },
            { "Fretless Smooth", {
                { "fretless", 1 }, { "tone", -2 }, { "attack", -6 }, { "sustain", 1.6 }, { "slideTime", 0.2 }, { "level", 5 } } },
            { "Dub Deep", {
                { "attack", -10 }, { "tone", -5 }, { "body", 6 }, { "level", 1.5 },
                { "ampOn", 1 }, { "ampDrive", 0.15 }, { "ampBass", 8 }, { "ampTreble", -8 } } },
            { "Clanky Rock", {
                { "buzz", 6 }, { "attack", 6 }, { "tone", 1.5 },
                { "ampOn", 1 }, { "ampDrive", 0.5 }, { "ampTreble", 4 }, { "ampBass", 3 }, { "ampMid", 3 }, { "ampMidFreq", 1500 } } },
        } };
    }

    //==============================================================================
    // Acoustic Drums. Per drum, `<drum>_<knob>`: level, attack, body and
    // noise in dB, tune in semitones, decay as a factor, tone in dB/oct. The
    // first preset is the recording as it was.
    Bank acousticDrums()
    {
        return { AcousticDrumsPlugin::xmlTypeName, {}, {
            { "Natural Studio", {} },
            { "Tight Rock", {
                { "kick_attack", 3 }, { "kick_body", 3 }, { "kick_decay", 0.7 },
                { "snare_attack", 3 }, { "snare_body", 2 },
                { "htom_decay", 0.8 }, { "mtom_decay", 0.8 }, { "ltom_decay", 0.8 }, { "ftom_decay", 0.8 },
                { "compOn", 1 }, { "compThreshold", -20 }, { "compRatio", 4 }, { "compAttack", 10 },
                { "compRelease", 120 }, { "compMakeup", 6 }, { "compMix", 0.6 } } },
            { "Fat & Squashed", {
                { "kick_body", 4 }, { "kick_tune", -1 },
                { "snare_body", 3 }, { "snare_decay", 1.3 },
                { "compOn", 1 }, { "compThreshold", -28 }, { "compRatio", 8 }, { "compAttack", 3 },
                { "compRelease", 80 }, { "compMakeup", 12 }, { "compMix", 0.5 } } },
            { "Dry Funk", {
                { "kick_decay", 0.6 }, { "kick_attack", 2 },
                { "snare_decay", 0.7 }, { "snare_tone", 1 }, { "snare_tune", 1 },
                { "hhc_tone", 1 }, { "hho_decay", 0.7 },
                { "compOn", 1 }, { "compThreshold", -16 }, { "compRatio", 3 }, { "compAttack", 15 },
                { "compRelease", 100 }, { "compMakeup", 2 }, { "compMix", 0.8 } } },
            { "Big Toms Ballad", {
                { "kick_tune", -2 }, { "kick_body", 3 }, { "kick_decay", 1.3 },
                { "snare_decay", 1.5 }, { "snare_tune", -1 },
                { "htom_decay", 1.5 }, { "mtom_decay", 1.5 }, { "ltom_decay", 1.6 }, { "ftom_decay", 1.7 },
                { "crash_decay", 1.4 }, { "ride_decay", 1.3 } } },
            { "Lo-Fi Pitched Down", {
                { "kick_tune", -3 }, { "snare_tune", -3 }, { "rim_tune", -3 }, { "xstick_tune", -3 },
                { "hhc_tune", -3 }, { "hhp_tune", -3 }, { "hhh_tune", -3 }, { "hho_tune", -3 },
                { "htom_tune", -3 }, { "mtom_tune", -3 }, { "ltom_tune", -3 }, { "ftom_tune", -3 },
                { "crash_tune", -3 }, { "ride_tune", -3 },
                { "hhc_tone", -3 }, { "hho_tone", -3 }, { "crash_tone", -3 }, { "ride_tone", -3 },
                { "snare_tone", -2 }, { "snare_noise", -4 },
                { "compOn", 1 }, { "compThreshold", -26 }, { "compRatio", 6 }, { "compAttack", 5 },
                { "compRelease", 150 }, { "compMakeup", 9 }, { "compMix", 0.7 } } },
            { "Metal Click", {
                { "kick_attack", 8 }, { "kick_tone", 3 }, { "kick_decay", 0.5 },
                { "snare_attack", 4 }, { "snare_body", 2 },
                { "compOn", 1 }, { "compThreshold", -18 }, { "compRatio", 4 }, { "compAttack", 8 },
                { "compRelease", 90 }, { "compMakeup", 3 }, { "compMix", 0.7 } } },
        } };
    }

    //==============================================================================
    // Modelled Drums. Tunings in semitones; mute, beater and stick as log2 of
    // a factor; glide, wires, levels and mics as factors; room 0..1. The
    // first preset is the kit as modelled.
    Bank drumModel()
    {
        return { DrumModelPlugin::xmlTypeName, {}, {
            { "Studio Kit", {} },
            { "Fat Rock", {
                { "kickTune", -2 }, { "kickMute", 2.0 }, { "kickBeater", 1.0 }, { "kickLevel", 1.2 },
                { "snareTune", -2 }, { "snareMute", 0.5 }, { "snareStick", 0.8 }, { "snareRim", 1 },
                { "close", 1.3 }, { "room", 0.35 } } },
            { "Dead 70s", {
                { "kickMute", 3.2 }, { "snareMute", 1.5 }, { "snareWires", 0.7 },
                { "tom1Mute", 1.2 }, { "tom2Mute", 1.2 }, { "tom3Mute", 1.2 },
                { "overhead", 0.6 }, { "room", 0.05 }, { "volume", 1.2 } } },
            { "Big Room", {
                { "kickTune", -1 }, { "snareTune", -1 },
                { "tom1Glide", 1.5 }, { "tom2Glide", 1.5 }, { "tom3Glide", 1.5 },
                { "overhead", 1.4 }, { "room", 0.8 } } },
            { "Tight Funk", {
                { "kickTune", 2 }, { "kickMute", 2.8 },
                { "snareTune", 3 }, { "snareMute", 0.8 }, { "snareStick", 0.5 },
                { "room", 0.1 } } },
            { "Jazz Open", {
                { "kickTune", 5 }, { "kickMute", 0.8 },
                { "snareTune", 4 }, { "snareWires", 0.6 },
                { "tom1Tune", 4 }, { "tom2Tune", 4 }, { "tom3Tune", 4 },
                { "rideLevel", 1.0 }, { "close", 0.6 }, { "overhead", 1.4 }, { "room", 0.3 } } },
        } };
    }

    //==============================================================================
    // Modelled Bass: its own table (BassModel.h), which the model's tests play
    // without the engine, written out as the plugin's properties. The legato
    // setting is how the part is written, not the sound: a preset leaves it.
    Bank bassModel()
    {
        Bank bank { BassModelPlugin::xmlTypeName, { "legato" }, {} };

        for (int i = 0; i < bassmodel::numFactoryPresets; ++i)
        {
            const auto o = bassmodel::getFactoryPreset (i);
            bank.presets.push_back ({ bassmodel::getFactoryPresetName (i), {
                { "style", (double) o.style }, { "pluck", o.pluck }, { "pickup", o.pickup }, { "height", o.height },
                { "tone", o.tone }, { "action", o.action }, { "sustain", o.sustain }, { "bright", o.bright },
                { "mute", o.mute }, { "slide", o.slide }, { "fretless", o.fretless ? 1.0 : 0.0 },
                { "drive", o.drive }, { "amp", o.amp }, { "volume", o.volume } } });
        }

        return bank;
    }

    //==============================================================================
    // Modelled Voice. Most start from one of the singer's characters (the
    // Character menu in its editor) and change a few knobs on top; what a
    // preset leaves out reads as the plugin's default. The language and the
    // live lyric are the part's, not the voice's: a preset leaves them.
    std::vector<Setting> character (int index, std::vector<Setting> changes)
    {
        std::vector<Setting> settings;

        for (const auto& [id, value] : VocalModelPlugin::getCharacterSettings (index))
            settings.push_back ({ id, value });

        for (const auto& change : changes)
        {
            auto existing = std::find_if (settings.begin(), settings.end(),
                                          [&change] (const Setting& s) { return s.id == change.id; });

            if (existing != settings.end())
                existing->value = change.value;
            else
                settings.push_back (change);
        }

        return settings;
    }

    // vocal::getCharacter's order.
    enum Character { defaultCharacter, woman, standard, genki, sweet, anime, mature, bell };

    Bank vocalModel()
    {
        return { VocalModelPlugin::xmlTypeName, { "english", "liveLyric" }, {
            // The ring and air a lead needs to sit on top of a mix.
            { "Pop Lead", character (woman, {
                { "ring", 3 }, { "air", 3 }, { "body", 1 }, { "reverb", 0.12 } }) },
            { "Bright Idol", character (genki, {
                { "ring", 5 }, { "air", 4 }, { "reverb", 0.14 } }) },
            // More breath and a longer room.
            { "Breathy Ballad", character (sweet, {
                { "breath", 4.5 }, { "air", 5 }, { "vibrato", 1.4 }, { "reverb", 0.3 }, { "volume", 1.1 } }) },
            // Pressed and twangy: the chest voice of a rock chorus.
            { "Power Belt", {
                { "tractLength", 12.5 }, { "pharynx", 0.8 }, { "jitter", 0.8 }, { "shimmer", 2.5 },
                { "fold", 0.76 }, { "breath", 1.2 }, { "brightness", 0.6 }, { "throat", 1 }, { "nasal", 0 },
                { "press", 0.6 }, { "clarity", 1.05 }, { "body", 3 }, { "ring", 6 }, { "vibrato", 1.2 },
                { "register", 0 }, { "twang", 0.6 }, { "resonance", 1.1 }, { "strength", 1.4 },
                { "reverb", 0.15 } } },
            { "Deep Male", {
                { "tractLength", 15 }, { "pharynx", 1.0 }, { "jitter", 0.6 }, { "shimmer", 2 },
                { "fold", 0.85 }, { "breath", 1.5 }, { "brightness", 0.4 }, { "throat", 1.1 }, { "nasal", 0 },
                { "press", 0.1 }, { "clarity", 1 }, { "body", 4 }, { "ring", 2 }, { "vibrato", 1 },
                { "register", 0 }, { "twang", 0.1 }, { "resonance", 1 }, { "reverb", 0.14 }, { "volume", 1.0 } } },
            { "Whisper", {
                { "breath", 6 }, { "press", -0.8 }, { "jitter", 1.5 }, { "shimmer", 5 },
                { "vibrato", 0.3 }, { "air", 6 }, { "body", 1 }, { "reverb", 0.2 }, { "volume", 1.1 } } },
            // Steady as a machine: no vibrato, drift or roughness, and a
            // ringing, clear vowel.
            { "Synth Vox", {
                { "tractLength", 11.8 }, { "pharynx", 0.75 }, { "fold", 0.7 }, { "breath", 0.6 },
                { "brightness", 0.7 }, { "nasal", 0.2 }, { "press", 0.3 }, { "clarity", 1.2 },
                { "vibrato", 0 }, { "drift", 0 }, { "jitter", 0 }, { "shimmer", 0 },
                { "register", 0.4 }, { "twang", 0.5 }, { "resonance", 1.6 }, { "ring", 4 }, { "air", 2 },
                { "reverb", 0.1 } } },
        } };
    }

    //==============================================================================
    // Wavetable. Written as recipes: a few helpers below say "osc A on this
    // table, at this position" or "LFO 1 into the cutoff", and a preset is a
    // sum of them. Every one was rendered and listened to through the preset
    // audition (carve-render --audition-presets <folder> Wavetable), which
    // also measures it, and kept only if it held up.
    //
    // Units as the tree holds them: positions, levels and amounts 0..1 (mod
    // amounts -1..1), times seconds, cutoff Hz. Tables by their number in
    // WavetableDsp's list; the choices by their index there (warp, filter
    // type, LFO shape and sync, mod source and destination).
    namespace wavetable
    {
        using List = std::vector<Setting>;

        List operator+ (List a, const List& b)
        {
            a.insert (a.end(), b.begin(), b.end());
            return a;
        }

        // Tables.
        enum
        {
            basicShapes = 0, sineToSaw = 1, pulseWidth = 3, triToSaw = 4, sineOctaves = 5, oddHarmonics = 6,
            drawbars = 8, spectralTilt = 9, resonantLowPass = 10, combSweep = 13,
            fm11 = 17, fm21 = 18, fm12 = 19, fm71 = 21, fmGrowl = 22,
            foldTriangle = 25, dirtySquare = 31,
            vowels = 38, formantSweep = 39, talkBass = 40, growl = 41, choir = 42, throat = 45,
            spectraA = 46, spectraB = 47, partialClimb = 49, bell = 50, glass = 51, digitalHarsh = 53, hiss = 54, ringMod = 55,
            pluckDecay = 56, brass = 57, strings = 58, electricPiano = 61, clav = 62
        };

        // Basic Shapes' positions.
        constexpr double sine = 0.0, saw = 2.0 / 3.0, square = 1.0;

        // Choices.
        enum { warpOff, warpSync, warpBend, warpPwm, warpMirror, warpFm, warpFeedback, warpFold };
        enum { filterOff, lp12, lp24, hp12, hp24, bandPass, notch };
        enum { lfoSine, lfoTriangle, lfoSawUp, lfoSawDown, lfoSquare, lfoSampleHold, lfoSmooth };
        enum { syncOff, bars4, bars2, bar1, half, quarter, eighth, sixteenth };
        enum { env2 = 1, env3, lfo1, lfo2, velocity, note, wheel, random };
        enum { aPos = 1, aWarp, aPitch, aLevel, aDetune, bPos, bWarp, bPitch, bLevel, bDetune,
               subLevel, noiseLevel, cutoff, resonance, drive, lfo1Rate, lfo2Rate, pan, amp };

        List oscA (double table, double position, double level = 0.75)
        {
            return { { "aTable", table }, { "aPos", position }, { "aLevel", level } };
        }

        List oscB (double table, double position, double level = 0.6, double semitones = 0)
        {
            return { { "bOn", 1 }, { "bTable", table }, { "bPos", position }, { "bLevel", level }, { "bSemi", semitones } };
        }

        List offA()  { return { { "aOn", 0 } }; }

        List unison (char osc, double voices, double detune, double width = 1.0, double blend = 0.75)
        {
            const juce::String p = juce::String::charToString (osc);
            return { { p + "Voices", voices }, { p + "Detune", detune }, { p + "Width", width }, { p + "Blend", blend } };
        }

        List tight (char osc)   { return { { juce::String::charToString (osc) + "Rand", 0 } }; }   // every note starts on the same phase

        List warp (char osc, double mode, double amount)
        {
            const juce::String p = juce::String::charToString (osc);
            return { { p + "Warp", mode }, { p + "WarpAmt", amount } };
        }

        List sub (double level, double octave = -1, double shape = 0)
        {
            return { { "subOn", 1 }, { "subLevel", level }, { "subOctave", octave }, { "subShape", shape } };
        }

        List noise (double level, double colour = 0.5)
        {
            return { { "noiseOn", 1 }, { "noiseLevel", level }, { "noiseColour", colour } };
        }

        List filter (double type, double cutoffHz, double res, double envAmount = 0.0, double key = 0.0, double driveAmount = 0.0)
        {
            return { { "filterType", type }, { "cutoff", cutoffHz }, { "resonance", res },
                     { "filterEnv", envAmount }, { "keyTrack", key }, { "drive", driveAmount } };
        }

        List envelope (const char* prefix, double a, double d, double s, double r)
        {
            const juce::String p (prefix);
            return { { p + "A", a }, { p + "D", d }, { p + "S", s }, { p + "R", r } };
        }

        List ampEnv (double a, double d, double s, double r)   { return envelope ("amp", a, d, s, r); }
        List modEnv (double a, double d, double s, double r)   { return envelope ("env2", a, d, s, r); }
        List modEnv3 (double a, double d, double s, double r)  { return envelope ("env3", a, d, s, r); }

        List lfo (int which, double shape, double hz, double sync = 0.0, bool retrigger = true)
        {
            const juce::String p ("lfo" + juce::String (which));
            List list { { p + "Shape", shape }, { p + "Sync", sync }, { p + "Retrig", retrigger ? 1.0 : 0.0 } };

            if (sync <= 0.0)
                list.push_back ({ p + "Rate", hz });

            return list;
        }

        List mod (int slot, double source, double dest, double amount)
        {
            const juce::String p ("m" + juce::String (slot));
            return { { p + "Src", source }, { p + "Dst", dest }, { p + "Amt", amount } };
        }

        List mono (double glideSeconds = 0.0, bool legato = true)
        {
            return { { "polyphony", 1 }, { "legato", legato ? 1.0 : 0.0 }, { "glide", glideSeconds } };
        }

        List volume (double v)  { return { { "volume", v } }; }

        Bank bank()
        {
            Bank b { WavetablePlugin::xmlTypeName, {}, {} };
            auto add = [&b] (const char* name, List settings) { b.presets.push_back ({ name, std::move (settings) }); };

            add ("Init: Init Saw", volume (0.436));

            //================================================================== Bass
            add ("Bass: Reese", oscA (basicShapes, saw, 0.7) + unison ('a', 2, 0.32, 0.3) + oscB (basicShapes, saw, 0.6, -12)
                 + unison ('b', 2, 0.22, 0.2) + filter (lp24, 900, 0.15, 0.0, 0.3, 0.3) + lfo (1, lfoSine, 0.2)
                 + mod (1, lfo1, cutoff, 0.08) + sub (0.45) + ampEnv (0.003, 0.3, 1.0, 0.12) + mono (0.05) + volume (0.55));
            add ("Bass: Sub", oscA (basicShapes, sine, 0.9) + tight ('a') + warp ('a', warpFold, 0.08)
                 + ampEnv (0.002, 0.3, 1.0, 0.08) + mono (0.03) + volume (0.721));
            add ("Bass: Wobble", oscA (growl, 0.2) + unison ('a', 3, 0.15, 0.5) + filter (lp24, 300, 0.45, 0.0, 0.0, 0.4)
                 + lfo (1, lfoSine, 2.0, eighth) + mod (1, lfo1, cutoff, 0.45) + mod (2, lfo1, aPos, 0.35)
                 + sub (0.55) + mono (0.04) + volume (0.58));
            add ("Bass: Growl", oscA (fmGrowl, 0.4) + warp ('a', warpFeedback, 0.2) + oscB (talkBass, 0.3, 0.5)
                 + filter (lp24, 1500, 0.3, 0.35, 0.0, 0.5) + modEnv (0.001, 0.25, 0.3, 0.2)
                 + lfo (1, lfoTriangle, 2.0, sixteenth) + mod (1, lfo1, aPos, 0.25) + mod (2, lfo1, bPos, 0.4)
                 + sub (0.5) + mono (0.03) + volume (0.603));
            add ("Bass: Acid", oscA (basicShapes, saw, 0.75) + tight ('a') + filter (lp24, 280, 0.78, 0.55, 0.0, 0.35)
                 + modEnv (0.001, 0.18, 0.0, 0.1) + ampEnv (0.001, 0.2, 0.8, 0.05) + mod (1, velocity, cutoff, 0.2)
                 + mono (0.06) + volume (0.697));
            add ("Bass: Pluck", oscA (pluckDecay, 0.0) + tight ('a') + modEnv3 (0.0, 0.35, 0.0, 0.3) + mod (1, env3, aPos, 0.8)
                 + filter (lp12, 1200, 0.1, 0.3) + modEnv (0.0, 0.2, 0.0, 0.1) + ampEnv (0.001, 0.45, 0.15, 0.1)
                 + sub (0.5) + volume (2.399));
            add ("Bass: FM", oscA (fm11, 0.25) + tight ('a') + modEnv (0.001, 0.15, 0.0, 0.1) + mod (1, env2, aPos, 0.5)
                 + oscB (basicShapes, sine, 0.5, -12) + tight ('b') + ampEnv (0.001, 0.4, 0.6, 0.08) + mono() + volume (1.374));
            add ("Bass: Talking", oscA (talkBass, 0.0) + lfo (1, lfoTriangle, 2.0, quarter) + mod (1, lfo1, aPos, 0.9)
                 + filter (lp24, 2500, 0.2) + sub (0.5) + mono (0.03) + volume (1.422));
            add ("Bass: Hoover", oscA (basicShapes, saw, 0.7) + unison ('a', 7, 0.45, 0.8) + warp ('a', warpPwm, 0.5)
                 + modEnv (0.0, 0.3, 0.0, 0.2) + mod (1, env2, aPitch, -0.08)
                 + oscB (basicShapes, saw, 0.55, -12) + unison ('b', 3, 0.3, 0.6) + filter (lp12, 3000, 0.1)
                 + mono (0.12) + volume (0.838));
            add ("Bass: Neuro", oscA (dirtySquare, 0.3) + warp ('a', warpFold, 0.25) + oscB (combSweep, 0.5, 0.4)
                 + lfo (1, lfoSmooth, 4.0, sixteenth) + mod (1, lfo1, aPos, 0.5) + mod (2, lfo1, aWarp, 0.3) + mod (3, lfo1, bPos, 0.6)
                 + filter (lp24, 1800, 0.35, 0.0, 0.0, 0.6) + sub (0.55) + mono (0.02) + volume (0.518));
            add ("Bass: Deep Square", oscA (basicShapes, square, 0.7) + tight ('a') + filter (lp24, 600, 0.2, 0.25)
                 + modEnv (0.001, 0.3, 0.2, 0.2) + sub (0.5) + mono() + volume (0.7));
            add ("Bass: Wide Saw", oscA (sineToSaw, 0.8) + unison ('a', 5, 0.2, 0.6) + filter (lp24, 1400, 0.2, 0.2, 0.2)
                 + sub (0.6) + mono() + volume (0.828));
            add ("Bass: Sync", oscA (basicShapes, saw, 0.75) + tight ('a') + warp ('a', warpSync, 0.3)
                 + modEnv (0.0, 0.25, 0.0, 0.1) + mod (1, env2, aWarp, 0.5) + filter (lp24, 3000, 0.1) + sub (0.5)
                 + mono() + volume (1.183));

            //================================================================== Lead
            add ("Lead: Supersaw", oscA (basicShapes, saw, 0.75) + unison ('a', 9, 0.38, 1.0, 0.85)
                 + oscB (basicShapes, saw, 0.4, 12) + unison ('b', 5, 0.3) + filter (lp12, 9000, 0.05)
                 + ampEnv (0.005, 0.5, 0.9, 0.25) + volume (0.962));
            add ("Lead: Sync", oscA (basicShapes, saw, 0.75) + warp ('a', warpSync, 0.25) + modEnv (0.0, 0.4, 0.2, 0.3)
                 + mod (1, env2, aWarp, 0.5) + lfo (1, lfoSine, 5.5) + mod (2, lfo1, aPitch, 0.006)
                 + filter (lp12, 7000, 0.1) + ampEnv (0.002, 0.3, 0.85, 0.15) + mono (0.06) + volume (1.821));
            add ("Lead: Square", oscA (pulseWidth, 0.3) + lfo (1, lfoTriangle, 0.4) + mod (1, lfo1, aPos, 0.3)
                 + oscB (basicShapes, square, 0.25, 12) + filter (lp24, 4500, 0.15) + mono (0.04) + volume (0.832));
            add ("Lead: FM", oscA (fm21, 0.35) + modEnv3 (0.0, 0.6, 0.3, 0.3) + mod (1, env3, aPos, 0.4)
                 + lfo (1, lfoSine, 5.0) + mod (2, lfo1, aPitch, 0.005) + ampEnv (0.003, 0.4, 0.8, 0.2)
                 + std::vector<Setting> { { "polyphony", 4 } } + volume (0.919));
            add ("Lead: Vocal", oscA (vowels, 0.1) + unison ('a', 3, 0.12) + lfo (1, lfoTriangle, 1.0, half)
                 + mod (1, lfo1, aPos, 0.6) + filter (lp12, 6000, 0.1) + mono (0.08) + volume (2.178));
            add ("Lead: Chip", oscA (basicShapes, square, 0.6) + tight ('a') + oscB (pulseWidth, 0.7, 0.3, 12) + tight ('b')
                 + ampEnv (0.0, 0.1, 1.0, 0.02) + mono (0.0, false) + volume (0.689));
            add ("Lead: Screamer", oscA (foldTriangle, 0.4) + unison ('a', 3, 0.2) + modEnv (0.0, 0.5, 0.4, 0.3)
                 + mod (1, env2, aPos, 0.4) + filter (lp24, 5000, 0.35, 0.0, 0.0, 0.5) + mono (0.05) + volume (0.535));
            add ("Lead: Glide", oscA (sineToSaw, 0.55) + unison ('a', 3, 0.15) + oscB (oddHarmonics, 0.6, 0.5, -12)
                 + filter (lp24, 3500, 0.25, 0.2) + modEnv (0.0, 0.4, 0.5, 0.3) + lfo (1, lfoSine, 5.0)
                 + mod (1, lfo1, aPitch, 0.005) + mono (0.15) + volume (0.692));
            add ("Lead: Resonant", oscA (resonantLowPass, 0.3) + unison ('a', 2, 0.1) + lfo (1, lfoSine, 0.3)
                 + mod (1, lfo1, aPos, 0.35) + mono (0.05) + volume (1.328));
            add ("Lead: Bell", oscA (bell, 0.7) + oscB (fm71, 0.3, 0.3, 12) + ampEnv (0.001, 1.2, 0.3, 0.6)
                 + std::vector<Setting> { { "polyphony", 6 } } + volume (1.13));

            //================================================================== Pluck
            add ("Pluck: Basic", oscA (basicShapes, saw, 0.75) + unison ('a', 3, 0.15, 0.7) + filter (lp24, 900, 0.2, 0.55, 0.5)
                 + modEnv (0.0, 0.22, 0.0, 0.2) + ampEnv (0.0, 0.35, 0.0, 0.3) + volume (1.68));
            add ("Pluck: Wavetable", oscA (pluckDecay, 0.0) + modEnv (0.0, 0.5, 0.0, 0.3) + mod (1, env2, aPos, 1.0)
                 + oscB (glass, 0.5, 0.3, 12) + ampEnv (0.0, 0.6, 0.0, 0.4) + volume (1.67));
            add ("Pluck: Bell", oscA (bell, 0.9) + modEnv (0.0, 0.8, 0.0, 0.5) + mod (1, env2, aPos, -0.8)
                 + ampEnv (0.0, 1.0, 0.0, 0.8) + volume (1.253));
            add ("Pluck: FM", oscA (fm12, 0.7) + modEnv (0.0, 0.25, 0.0, 0.2) + mod (1, env2, aPos, -0.7)
                 + ampEnv (0.0, 0.4, 0.0, 0.3) + volume (1.373));
            add ("Pluck: Marimba", oscA (sineOctaves, 0.3) + tight ('a') + modEnv (0.0, 0.08, 0.0, 0.1) + mod (1, env2, aPos, -0.3)
                 + ampEnv (0.0, 0.3, 0.0, 0.25) + volume (2.214));
            add ("Pluck: Clav", oscA (clav, 0.3) + mod (1, velocity, aPos, 0.5) + filter (hp12, 200, 0.1)
                 + ampEnv (0.0, 0.4, 0.1, 0.15) + volume (3.295));
            add ("Pluck: Stab", oscA (basicShapes, saw, 0.7) + unison ('a', 5, 0.25) + oscB (basicShapes, square, 0.4, -12)
                 + filter (lp24, 2200, 0.25, 0.4) + modEnv (0.0, 0.15, 0.0, 0.1) + ampEnv (0.0, 0.25, 0.0, 0.15) + volume (1.929));
            add ("Pluck: Pizzicato", oscA (strings, 0.5) + filter (lp12, 3000, 0.1, 0.3, 0.5) + modEnv (0.0, 0.15, 0.0, 0.1)
                 + ampEnv (0.0, 0.25, 0.0, 0.2) + volume (2.755));

            //================================================================== Pad
            add ("Pad: Warm", oscA (basicShapes, saw, 0.7) + unison ('a', 7, 0.25) + oscB (spectralTilt, 0.3, 0.5, -12)
                 + unison ('b', 3, 0.2) + filter (lp24, 1800, 0.1, 0.0, 0.3) + lfo (1, lfoSine, 0.2) + mod (1, lfo1, cutoff, 0.08)
                 + ampEnv (0.6, 1.0, 1.0, 1.5) + volume (0.493));
            add ("Pad: Evolving", oscA (spectraA, 0.2) + unison ('a', 4, 0.2) + lfo (1, lfoTriangle, 0.07) + mod (1, lfo1, aPos, 0.6)
                 + oscB (spectraB, 0.6, 0.5) + unison ('b', 3, 0.2) + lfo (2, lfoSine, 0.11) + mod (2, lfo2, bPos, -0.5)
                 + filter (lp12, 5000, 0.1) + ampEnv (1.2, 1.0, 1.0, 2.5) + volume (0.621));
            add ("Pad: Choir", oscA (choir, 0.3) + unison ('a', 5, 0.15) + lfo (1, lfoSine, 0.1) + mod (1, lfo1, aPos, 0.5)
                 + oscB (vowels, 0.4, 0.35, 12) + unison ('b', 3, 0.15) + filter (lp12, 6000, 0.1)
                 + ampEnv (0.8, 1.0, 1.0, 2.0) + volume (0.435));
            add ("Pad: Glass", oscA (glass, 0.6) + unison ('a', 3, 0.1) + oscB (sineOctaves, 0.5, 0.4, 12) + noise (0.05, 0.8)
                 + ampEnv (0.5, 1.0, 1.0, 2.0) + volume (0.677));
            add ("Pad: Dark Drone", oscA (throat, 0.3) + unison ('a', 5, 0.3) + lfo (1, lfoSine, 0.05) + mod (1, lfo1, aPos, 0.5)
                 + oscB (hiss, 0.5, 0.15) + sub (0.4) + filter (lp24, 800, 0.3) + ampEnv (2.0, 1.0, 1.0, 3.0) + volume (0.7));
            add ("Pad: Strings", oscA (strings, 0.3) + unison ('a', 7, 0.22) + oscB (brass, 0.4, 0.4) + unison ('b', 3, 0.2)
                 + filter (lp24, 4000, 0.1, 0.15) + modEnv (0.8, 1.5, 0.6, 1.5) + lfo (1, lfoSine, 5.0)
                 + mod (1, lfo1, aPitch, 0.002) + ampEnv (0.4, 1.0, 1.0, 1.2) + volume (0.472));
            add ("Pad: Sweep", oscA (resonantLowPass, 0.0) + unison ('a', 5, 0.2) + modEnv (4.0, 2.0, 0.6, 3.0)
                 + mod (1, env2, aPos, 1.0) + ampEnv (0.8, 1.0, 1.0, 2.5) + volume (0.5));
            add ("Pad: Shimmer", oscA (partialClimb, 0.3) + unison ('a', 4, 0.15) + lfo (1, lfoTriangle, 0.13)
                 + mod (1, lfo1, aPos, 0.5) + oscB (basicShapes, sine, 0.2, 24) + noise (0.04, 1.0)
                 + ampEnv (0.3, 1.0, 1.0, 2.5) + volume (0.91));

            //================================================================== Keys
            add ("Keys: E-Piano", oscA (electricPiano, 0.0) + tight ('a') + modEnv (0.0, 1.0, 0.0, 0.5) + mod (1, env2, aPos, 1.0)
                 + lfo (1, lfoSine, 4.0) + mod (2, lfo1, amp, 0.12) + ampEnv (0.001, 2.5, 0.0, 0.4) + volume (0.628));
            add ("Keys: Organ", oscA (drawbars, 0.6) + tight ('a') + lfo (1, lfoSine, 6.5) + mod (1, lfo1, aPitch, 0.002)
                 + ampEnv (0.003, 0.1, 1.0, 0.05) + volume (0.483));
            add ("Keys: Clav", oscA (clav, 0.5) + filter (lp12, 4500, 0.1, 0.2) + modEnv (0.0, 0.2, 0.0, 0.1)
                 + ampEnv (0.0, 0.8, 0.2, 0.1) + volume (1.963));
            add ("Keys: Soft", oscA (triToSaw, 0.3) + unison ('a', 2, 0.08) + filter (lp12, 2500, 0.1, 0.15, 0.4)
                 + modEnv (0.0, 0.5, 0.2, 0.4) + ampEnv (0.005, 1.2, 0.4, 0.5) + volume (0.665));
            add ("Keys: Digital Piano", oscA (fm11, 0.3) + modEnv (0.0, 0.6, 0.0, 0.4) + mod (1, env2, aPos, -0.3)
                 + oscB (sineOctaves, 0.5, 0.3) + ampEnv (0.0, 1.8, 0.0, 0.5) + volume (0.529));
            add ("Keys: Mallet", oscA (bell, 0.4) + oscB (sineOctaves, 0.5, 0.25, 12) + ampEnv (0.0, 0.6, 0.0, 0.4) + volume (1.342));

            //================================================================== FX
            add ("FX: Riser", oscA (hiss, 0.0, 1.0) + unison ('a', 4, 0.5) + noise (0.6, 0.7) + filter (bandPass, 300, 0.4)
                 + modEnv (3.5, 0.1, 1.0, 1.0) + mod (1, env2, cutoff, 0.9) + mod (2, env2, aPitch, 0.5)
                 + ampEnv (1.5, 1.0, 1.0, 1.0) + volume (2.36));
            add ("FX: Laser", oscA (basicShapes, sine, 0.8) + tight ('a') + modEnv (0.0, 0.15, 0.0, 0.1) + mod (1, env2, aPitch, 1.0)
                 + ampEnv (0.0, 0.25, 0.0, 0.1) + volume (1.359));
            add ("FX: Gated Saw", oscA (basicShapes, saw, 0.7) + unison ('a', 5, 0.2) + lfo (1, lfoSquare, 4.0, sixteenth)
                 + mod (1, lfo1, amp, -1.0) + filter (lp24, 4000, 0.15) + volume (0.35));
            add ("FX: Formant Wobble", oscA (formantSweep, 0.0) + lfo (1, lfoSine, 2.0, eighth) + mod (1, lfo1, aPos, 0.8)
                 + filter (lp24, 2000, 0.3) + mono() + volume (2.806));
            add ("FX: Noise Sweep", offA() + noise (1.0, 0.5) + filter (bandPass, 500, 0.6) + lfo (1, lfoTriangle, 0.25)
                 + mod (1, lfo1, cutoff, 0.5) + ampEnv (0.5, 1.0, 1.0, 1.0) + volume (1.672));
            add ("FX: Metallic", oscA (ringMod, 0.5) + oscB (digitalHarsh, 0.5, 0.4) + lfo (1, lfoSampleHold, 8.0, sixteenth)
                 + mod (1, lfo1, aPos, 0.4) + filter (hp12, 400, 0.1) + ampEnv (0.0, 0.4, 0.3, 0.3) + volume (1.26));

            return b;
        }
    } // namespace wavetable

    //==============================================================================
    // Ducker. depth %, attack / hold / release ms, sync an index into
    // ducker::releaseDivisions (0 off, 3 1/8, 4 1/8., 5 1/4), curve -1..1.
    Bank ducker()
    {
        auto pump = [] (double depth, double attack, double hold, double release, int sync, double curve)
        {
            return std::vector<Setting> { { "depth", depth }, { "attack", attack }, { "hold", hold },
                                          { "release", release }, { "sync", (double) sync }, { "curve", curve } };
        };

        return { DuckerPlugin::xmlTypeName, {}, {
            // The plugin's defaults, so a new ducker reads as this preset.
            { "Pump: Classic", {} },
            { "Pump: Quarter Swell", pump (90, 2, 10, 200, 5, 0.5) },
            { "Pump: Eighth", pump (75, 2, 0, 200, 3, 0.3) },
            { "Pump: Hardcore", pump (100, 1, 30, 120, 0, 0.6) },
            { "Pump: Gentle", pump (40, 10, 0, 300, 0, -0.4) },
            { "Clear the Kick Only", pump (60, 1, 20, 60, 0, -0.5) },
        } };
    }

    const std::vector<Bank>& getBanks()
    {
        static const std::vector<Bank> banks { slate(), drumSynth(), piano(), electricBass(), bassModel(),
                                               acousticDrums(), drumModel(), vocalModel(), wavetable::bank(),
                                               ducker() };
        return banks;
    }

    const Bank* findBank (te::Plugin& plugin)
    {
        if (dynamic_cast<te::ExternalPlugin*> (&plugin) != nullptr)
            return nullptr;

        const auto type = plugin.getPluginType();

        for (const auto& bank : getBanks())
            if (type == bank.pluginType)
                return &bank;

        return nullptr;
    }

    juce::Array<juce::Identifier> keepList (const Bank& bank)
    {
        juce::Array<juce::Identifier> keep;

        for (auto* id : bank.keep)
            keep.add (id);

        return keep;
    }

    // Close enough to be the same knob position: a value that has been through
    // a float parameter and back is not bit-identical to the table's double,
    // and one that has been through a file is text.
    bool sameValue (const juce::var& a, double b)
    {
        // A tree read back from a saved song holds its numbers as text.
        if (a.isString() && ! a.toString().trim().containsOnly ("0123456789.-+eE"))
            return false;

        const auto v = a.isString() ? a.toString().getDoubleValue() : (double) a;
        return std::abs (v - b) <= 1.0e-4 * std::max (1.0, std::abs (b));
    }

    // Whether a property holds what its parameter reads while the property is
    // absent. Only automatable parameters know their default; a plain
    // property (a 4OSC wave shape, a switch) is never written back once
    // removed, so one that is present has been set.
    bool isAtDefault (te::Plugin& plugin, const juce::Identifier& property)
    {
        for (auto* parameter : plugin.getAutomatableParameters())
            if (parameter != nullptr && parameter->paramID == property.toString())
                if (const auto value = parameter->getDefaultValue())
                    return sameValue (plugin.state[property], (double) *value);

        return false;
    }
} // namespace

//==============================================================================
// None of this may travel in a preset: `id` is the EditItemID, the window
// properties are where the editor was last opened, `enabled` is the bypass
// switch the user set on this slot, and carveEffectId is what EditSync
// reconciles the chain by -- copying that onto another plugin would leave two
// slots claiming the same effect.
bool isStructuralProperty (const juce::Identifier& property)
{
    return property == te::IDs::type
            || property == te::IDs::id
            || property == te::IDs::enabled
            || property == te::IDs::process
            || property == te::IDs::windowX
            || property == te::IDs::windowY
            || property == te::IDs::windowLocked
            || property == te::IDs::quickParamName
            || property == sync::effectIdProperty;
}

// Automation belongs to the song, not to the sound: a preset load should
// leave a curve the user drew exactly where it was.
bool isStructuralChild (const juce::Identifier& type)
{
    return type == te::IDs::AUTOMATIONCURVE
            || type == te::IDs::MACROPARAMETERS
            || type == te::IDs::MODIFIERASSIGNMENTS;
}

void stripStructuralParts (juce::ValueTree& state)
{
    for (int i = state.getNumProperties(); --i >= 0;)
        if (const auto name = state.getPropertyName (i); isStructuralProperty (name))
            state.removeProperty (name, nullptr);

    for (int i = state.getNumChildren(); --i >= 0;)
        if (isStructuralChild (state.getChild (i).getType()))
            state.removeChild (i, nullptr);
}

void replaceSettings (te::Plugin& plugin, const juce::ValueTree& stored,
                      const juce::Array<juce::Identifier>& keep)
{
    // Deliberately not Plugin::restorePluginStateFromValueTree(): the base
    // implementation is a jassertfalse, and several of the internal effects the
    // app offers -- lowpass among them -- never override it. Writing the
    // properties is what the ones that do override it do anyway, because the
    // tree is the store.
    auto state = plugin.state;

    auto leftAlone = [&keep] (const juce::Identifier& name)
    {
        return isStructuralProperty (name) || keep.contains (name);
    };

    // A CachedValue returns its default while its property is absent, so a
    // plugin's tree only ever holds what has been moved away from the defaults
    // -- and a preset is exactly that much. Clearing the settings the preset
    // does not mention is therefore what puts them back to default; without
    // it, loading a second preset would leave the first one's stray values
    // behind.
    for (int i = state.getNumProperties(); --i >= 0;)
        if (const auto name = state.getPropertyName (i); ! leftAlone (name) && ! stored.hasProperty (name))
            state.removeProperty (name, nullptr);

    for (int i = 0; i < stored.getNumProperties(); ++i)
        if (const auto name = stored.getPropertyName (i); ! leftAlone (name))
            state.setProperty (name, stored[name], nullptr);

    // 4OSC keeps its modulation matrix in a child tree, and the same rule
    // applies to it: the preset's children replace the plugin's, and one the
    // preset does not carry goes away. Automation curves and the rest are
    // structural, so they stay where they were.
    for (int i = state.getNumChildren(); --i >= 0;)
        if (const auto type = state.getChild (i).getType();
            ! isStructuralChild (type) && ! stored.getChildWithName (type).isValid())
            state.removeChild (i, nullptr);

    for (const auto& child : stored)
    {
        if (isStructuralChild (child.getType()))
            continue;

        state.removeChild (state.getChildWithName (child.getType()), nullptr);
        state.appendChild (child.createCopy(), nullptr);
    }

    // The parameters cache their value alongside the tree, and a property write
    // is not enough to move the cached one.
    for (auto* parameter : plugin.getAutomatableParameters())
        if (parameter != nullptr)
            parameter->updateFromAttachedValue();
}

//==============================================================================
juce::StringArray getFactoryPresetNames (te::Plugin& plugin)
{
    juce::StringArray names;

    if (dynamic_cast<GabberKickPlugin*> (&plugin) != nullptr)
    {
        for (int i = 0; i < gabber::numFactoryPresets; ++i)
            names.add (gabber::getFactoryPresetName (i));
    }
    else if (auto* bank = findBank (plugin))
    {
        for (const auto& preset : bank->presets)
            names.add (preset.name);
    }

    return names;
}

bool hasFactoryPresets (te::Plugin& plugin)
{
    return ! getFactoryPresetNames (plugin).isEmpty();
}

bool applyFactoryPreset (te::Plugin& plugin, int index)
{
    if (auto* kick = dynamic_cast<GabberKickPlugin*> (&plugin))
    {
        if (! juce::isPositiveAndBelow (index, gabber::numFactoryPresets))
            return false;

        kick->setPatch (gabber::getFactoryPreset (index));
        return true;
    }

    auto* bank = findBank (plugin);

    if (bank == nullptr || ! juce::isPositiveAndBelow (index, (int) bank->presets.size()))
        return false;

    juce::ValueTree stored (te::IDs::PLUGIN);

    for (const auto& setting : bank->presets[(size_t) index].settings)
        stored.setProperty (setting.id, setting.value, nullptr);

    replaceSettings (plugin, stored, keepList (*bank));
    return true;
}

int findMatchingFactoryPreset (te::Plugin& plugin)
{
    if (auto* kick = dynamic_cast<GabberKickPlugin*> (&plugin))
        return kick->getMatchingFactoryPreset();

    auto* bank = findBank (plugin);

    if (bank == nullptr)
        return -1;

    const auto keep = keepList (*bank);
    const auto& state = plugin.state;

    for (int i = 0; i < (int) bank->presets.size(); ++i)
    {
        const auto& settings = bank->presets[(size_t) i].settings;
        bool matches = true;

        // Every setting the preset makes is in the tree, at its value...
        for (const auto& setting : settings)
            if (! state.hasProperty (setting.id) || ! sameValue (state[setting.id], setting.value))
                matches = false;

        // ...and nothing else has been moved. A setting the preset leaves out
        // can still be in the tree, at its default: clearing it makes its
        // parameter write the default straight back.
        for (int p = 0; matches && p < state.getNumProperties(); ++p)
        {
            const auto name = state.getPropertyName (p);

            if (isStructuralProperty (name) || keep.contains (name)
                 || std::any_of (settings.begin(), settings.end(),
                                 [&name] (const Setting& s) { return name == s.id; }))
                continue;

            if (! isAtDefault (plugin, name))
                matches = false;
        }

        if (matches)
            return i;
    }

    return -1;
}

} // namespace carve::plugins::presets
