#pragma once

#include <map>
#include <memory>
#include <vector>

#include "PluginType.h"
#include "VocalModelKernel.h"
#include "VocalModelSinger.h"

namespace carve::plugins
{

// The voice as carve-core plays it: VocalModelKernel's description, with the
// sound from its Rust port, whichever path plays it.
using VocalModelPortKernel = kernels::Ported<VocalModelKernel>;

// A singer computed rather than recorded: the physically modelled voice of
// src/voice/VocalModel.h, sung from the Japanese lyrics on a part's notes.
//
// A sung note starts before its beat (the consonant goes ahead of the vowel,
// and a phrase opens with a breath in), and how it is sung depends on the
// whole phrase around it: the scoops, the accents and the swell are chosen
// from the shape of the melody (autoExpress), and each mora carries on from
// the one before. None of that fits in a MIDI note-on. So, as with the voicebank
// Singer, the sync hands its VocalModelSinger a part's notes ahead of time
// and gets back, per note, an id and how far ahead of the note its first
// movement is; it puts a trigger -- a SysEx carrying the id -- into the clip
// that far ahead. The singer works out the note's movements when it is
// prepared, on the message thread, and the trigger only copies them into the voice's
// fixed-length queue. A part is keyed by its clip and repeat and a note by
// its place in it, so an edit keeps the ids and replaces what they sing.
//
// The voice itself runs live, a sample at a time, on the audio thread, in
// carve-core: stopping, seeking or looping (an all-notes-off) lets it go
// quiet, and the next trigger takes it from there.
//
// Live notes -- a keyboard, the piano roll's previews -- are planned on the
// spot the way the prototype's keyboard is: the consonant delays the vowel
// (nothing can be planned ahead), a key held into the next joins them, and
// letting go fades the voice out. They sing the editor's live lyric, a mora
// per key, "あ" when there is none.
struct VocalModelPlugin : PluginType<VocalModelPortKernel>
{
    using K = VocalModelKernel;
    using Plan = K::Plan;
    using Prepared = VocalModelSinger::Prepared;

    // A character's knob positions, by property (and parameter) id -- the one
    // list applyCharacter, findCurrentCharacter and the factory presets that
    // start from a character all read.
    static std::vector<std::pair<juce::Identifier, double>> getCharacterSettings (int index);

    static juce::MidiMessage createTrigger (int id, double skipSec)                        { return K::createTrigger (id, skipSec); }
    static bool parseTrigger (const juce::MidiMessage& m, int& id, double& skipSec)        { return K::parseTrigger (m, id, skipSec); }
};

} // namespace carve::plugins
