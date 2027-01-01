#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "PianoRollComponent.h"
#include "voice/UtauLayout.h"

namespace carve::app
{

// A UTAU singer's recordings, as they sit around its notes: a strip under
// the roll with each note's sound drawn from where it starts (its consonant,
// ahead of the note) to where it gives way to the next, its overlap with the
// sound before as a ramp, and its consonant shaded apart from its vowel. A
// CVVC bank's VC parts show in a colour of their own. The placing is
// voice::utau's, the singer's own, so what is drawn is what is sung.
//
// A click on a note's sound selects the note, and the sing bar over the roll
// (SingBar) then has its Timing (Preutterance), Consonant and Overlap on
// knobs. At the roll's zoom the edges sit a few pixels apart, too close to
// take hold of one and not another; the band itself only shows, and moves
// as a knob turns.
//
// An English (ARPAsing) bank sings a word as several recordings, a step from
// one sound into the next; they alternate between the rows, and only a
// note's first one is the note's to adjust (the note's offsets are its).
//
// The modelled English singer (Modelled Voice (EN)) has no recordings: the
// band shows its sounds instead, as voice::vocal::describePart places them
// -- the vowels above, on the notes, and the consonants below, ahead of the
// beat and at the ends of the notes, in the second colour. There is nothing
// of the note's to adjust (no sing bar); a click selects the note.
class PhonemeBand : public juce::Component,
                   public juce::SettableTooltipClient
{
public:
    explicit PhonemeBand (PianoRollComponent& rollToEdit);

    static constexpr int preferredHeight = 48;

    // The singer's voicebank, read as the band paints; null for a generator
    // that is not a UTAU singer.
    // The second is the voice colour of the notes with none of their own.
    void setBankSource (std::function<std::shared_ptr<const voice::Voicebank>()>, std::function<juce::String()> voiceColour = {});
    // What the source gives now: nothing without one.
    std::shared_ptr<const voice::Voicebank> bankNow() const  { return getBank ? getBank() : nullptr; }
    juce::String voiceColourNow() const                      { return getVoiceColour ? getVoiceColour() : juce::String(); }
    bool hasBankSource() const  { return getBank != nullptr; }

    // The modelled English singer's settings that move its sounds, read as
    // the band paints; null for any other generator. The band shows for
    // either source, and neither hides it.
    struct ModelledVoice
    {
        double speed = 1.0;   // VocalModelPlugin's speed: how quickly it moves into a note
    };

    void setModelledSource (std::function<std::optional<ModelledVoice>()>);
    bool hasModelledSource() const  { return getModelled != nullptr; }

    // x coordinate of the roll that sits at this component's left edge
    void setScrollOffset (int offsetX);

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    // One sound around one note, placed: a UTAU singer's recording, or one
    // of the modelled singer's sounds. In ms from the note's start.
    struct Shown
    {
        model::Note note;
        double noteStartBeat = 0.0;
        bool isVC = false;               // in the second colour: a CVVC bank's VC, a modelled consonant
        bool lower = false;              // in the lower row: a VC, every other step of an English word, a modelled consonant
        bool editable = true;            // a note's own sound: its first recording, whose edges move the note's offsets
        std::optional<voice::utau::Part> part;   // a UTAU singer's: the recording, as placed
        juce::String label;              // what it sings: its alias, an English one without its pitch's suffix

        double startMs = 0.0, endMs = 0.0;
        double overlapMs = 0.0, fadeOutMs = 0.0;   // its ramps in and out
        double consonantEndMs = 0.0;               // shaded as consonant up to here
        double labelMs = 0.0;                      // where its label starts
    };

    // Every note's sounds, in singing order.
    std::vector<Shown> layOut() const;

private:
    PianoRollComponent& roll;
    std::function<std::shared_ptr<const voice::Voicebank>()> getBank;
    std::function<juce::String()> getVoiceColour;
    std::function<std::optional<ModelledVoice>()> getModelled;
    int scrollOffset = 0;

    juce::ValueTree hovered;   // the note whose sound is under the pointer

    float xForMs (double noteStartBeat, double ms) const;
    float originX() const;
    // The note whose sound is at a point, and where that sound is drawn.
    std::optional<std::pair<juce::ValueTree, juce::Rectangle<float>>> soundAt (juce::Point<float>) const;
    // An English or Korean bank's recordings for every note (voice::utau::phonesFor), as
    // the sync places them; empty for any other bank.
    std::vector<voice::arpasing::NotePhones> phonesFor (const voice::Voicebank&, const std::vector<model::Note>& ordered,
                                                        const std::vector<model::singing::Link>& links) const;
    std::vector<Shown> layOutModelled (const ModelledVoice&) const;
    voice::utau::NoteInput inputFor (const voice::Voicebank& bank, const std::vector<model::Note>& ordered, const std::vector<model::singing::Link>& links,
                                     size_t index, const std::vector<voice::arpasing::NotePhones>& phones) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PhonemeBand)
};

} // namespace carve::app
