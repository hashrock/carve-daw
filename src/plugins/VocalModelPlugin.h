#pragma once

#include <map>
#include <memory>
#include <vector>

#include "KernelPlugin.h"
#include "VocalModelKernel.h"

namespace carve::plugins
{

// A singer computed rather than recorded: the physically modelled voice of
// src/voice/VocalModel.h, sung from the Japanese lyrics on a part's notes.
//
// A sung note starts before its beat (the consonant goes ahead of the vowel,
// and a phrase opens with a breath in), and how it is sung depends on the
// whole phrase around it: the scoops, the accents and the swell are chosen
// from the shape of the melody (autoExpress), and each mora carries on from
// the one before. None of that fits in a MIDI note-on. So, as with the voicebank
// Singer, EditSync hands the plugin a part's notes ahead of time and gets
// back, per note, an id and how far ahead of the note its first movement
// is; it puts a trigger -- a SysEx carrying the id -- into the clip that far
// ahead. The plugin works out the note's movements when it is prepared, on
// the message thread, and the trigger only copies them into the voice's
// fixed-length queue. A part is keyed by its clip and repeat and a note by
// its place in it, so an edit keeps the ids and replaces what they sing.
//
// The voice itself runs live, a sample at a time, on the audio thread, in
// VocalModelKernel: stopping, seeking or looping (an all-notes-off) lets it go
// quiet, and the next trigger takes it from there.
//
// Live notes -- a keyboard, the piano roll's previews -- are planned on the
// spot the way the prototype's keyboard is: the consonant delays the vowel
// (nothing can be planned ahead), a key held into the next joins them, and
// letting go fades the voice out. They sing the editor's live lyric, a mora
// per key, "あ" when there is none.
class VocalModelPlugin final : public KernelPlugin<VocalModelKernel>,
                               private juce::Timer
{
public:
    using K = VocalModelKernel;
    using Plan = K::Plan;

    explicit VocalModelPlugin (te::PluginCreationInfo);
    ~VocalModelPlugin() override;

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    //==========================================================================
    const te::AutomatableParameter::Ptr tractLength = getParameterPtr (K::tractLength), fold = getParameterPtr (K::fold),
        resonance = getParameterPtr (K::resonance), breath = getParameterPtr (K::breath), press = getParameterPtr (K::press),
        registerMix = getParameterPtr (K::registerMix), jitter = getParameterPtr (K::jitter), shimmer = getParameterPtr (K::shimmer),
        throat = getParameterPtr (K::throat), pharynx = getParameterPtr (K::pharynx), twang = getParameterPtr (K::twang),
        nasal = getParameterPtr (K::nasal), clarity = getParameterPtr (K::clarity), vowelPreset = getParameterPtr (K::vowelPreset),
        vibrato = getParameterPtr (K::vibrato), vibratoRate = getParameterPtr (K::vibratoRate), drift = getParameterPtr (K::drift),
        brightness = getParameterPtr (K::brightness), body = getParameterPtr (K::body), ring = getParameterPtr (K::ring),
        air = getParameterPtr (K::air), reverb = getParameterPtr (K::reverb), volume = getParameterPtr (K::volume),
        strength = getParameterPtr (K::strength), speed = getParameterPtr (K::speed);

    // What a live key sings (not automatable: text).
    juce::CachedValue<juce::String> liveLyric;

    // Modelled Voice (EN): the lyrics are English (words, "+" carrying on the
    // word before) rather than Japanese. Set by the sync as the plugin is
    // made, from the generator's type; not an undoable edit.
    bool isEnglish() const   { return englishValue.get(); }
    void setEnglish (bool);

    // A character's knob positions, by property (and parameter) id -- the one
    // list applyCharacter, findCurrentCharacter and the factory presets that
    // start from a character all read.
    static std::vector<std::pair<juce::Identifier, double>> getCharacterSettings (int index);

    // Sets every knob a character has, as one undoable change (message thread).
    void applyCharacter (int index);

    // Which character the knobs are at, or -1 when they are at none.
    int findCurrentCharacter() const;

    //==========================================================================
    // The sync's side (message thread).

    // How far ahead of each note its trigger goes, and the trigger itself.
    struct Prepared
    {
        int id = -1;            // -1: nothing to sing (the lyric reads as nothing)
        double leadSec = 0.0;
    };

    // One pass of EditSync over this generator's parts: begin, prepare each
    // part (a clip's notes, or one repeat of them), end. Parts not prepared in
    // a pass are let go of a little later.
    void beginPreparing();
    std::vector<Prepared> preparePart (const juce::String& partKey, const std::vector<voice::vocal::PartNote>& notes);
    void endPreparing();

    static juce::MidiMessage createTrigger (int id, double skipSec)                        { return K::createTrigger (id, skipSec); }
    static bool parseTrigger (const juce::MidiMessage& m, int& id, double& skipSec)        { return K::parseTrigger (m, id, skipSec); }

    // For the editor.
    bool isVoiced() const       { return getShared().voiced.load (std::memory_order_relaxed); }
    float getSungHz() const     { return getShared().sungHz.load (std::memory_order_relaxed); }

private:
    static constexpr int maxPlans = K::maxPlans;

    void timerCallback() override;
    void replanAll();
    double currentCenter() const;
    void retire (std::shared_ptr<const Plan>);
    void markUnwanted (int id, double now);
    void setLiveLyric (const juce::String&);

    juce::CachedValue<bool> englishValue;

    struct Slot
    {
        juce::String key;                  // partKey:index
        std::shared_ptr<const Plan> plan;
        double unwantedSinceMs = 0.0;      // 0 while in the song
    };

    struct Part
    {
        std::vector<voice::vocal::PartNote> notes;
        std::vector<int> ids;
        juce::uint32 generation = 0;
    };

    std::map<juce::String, int> idsByKey;
    std::map<int, Slot> slots;
    std::map<juce::String, Part> parts;
    int nextId = 0;
    juce::uint32 generation = 0;
    double plannedCenter = 0.0, plannedStrength = 1.0, plannedSpeed = 1.0;
    std::vector<std::pair<std::shared_ptr<const Plan>, double>> retired;
    juce::String parsedLiveLyric;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalModelPlugin)
};

} // namespace carve::plugins
