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
// Three edges can be dragged, each writing the note's own offset
// (model::Note::SingParam) that puts the edge under the pointer:
//
//   - the start of the sound: Preutterance
//   - the top of the ramp: Overlap
//   - the line between consonant and vowel: Consonant Length
//
// An English (ARPAsing) bank sings a word as several recordings, a step from
// one sound into the next; they alternate between the rows, and only a
// note's first one has edges to drag (the note's offsets are its).
//
// A double-click on one puts it back where the voicebank has it.
class PhonemeBand : public juce::Component
{
public:
    explicit PhonemeBand (PianoRollComponent& rollToEdit);

    static constexpr int preferredHeight = 48;

    // The singer's voicebank, read as the band paints; null for a generator
    // that is not a UTAU singer, which hides the band.
    void setBankSource (std::function<std::shared_ptr<const voice::Voicebank>()>);
    bool hasBankSource() const  { return getBank != nullptr; }

    // x coordinate of the roll that sits at this component's left edge
    void setScrollOffset (int offsetX);

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    // One recording around one note, placed.
    struct Shown
    {
        model::Note note;
        double noteStartBeat = 0.0;
        bool isVC = false;               // a CVVC bank's VC: drawn in its own colour
        bool lower = false;              // in the lower row: a VC, or every other step of an English word
        bool editable = true;            // a note's first recording, whose edges move the note's offsets
        voice::utau::Part part;
        juce::String label;              // what it sings: its alias, an English one without its pitch's suffix
    };

    // Every note's recordings, in singing order.
    std::vector<Shown> layOut() const;

    enum class Edge { start, overlap, consonant };

    // The offset that puts `edge` of `note`'s own recording nearest
    // `targetMs` (from the note's start), or nothing for a note the bank
    // cannot sing. Ties go to the value nearest `current`.
    std::optional<int> valueFor (const model::Note& note, Edge edge, double targetMs, int current) const;

private:
    PianoRollComponent& roll;
    std::function<std::shared_ptr<const voice::Voicebank>()> getBank;
    int scrollOffset = 0;

    struct Grab
    {
        juce::ValueTree note;
        Edge edge;
    };

    std::optional<Grab> hovered, dragging;

    float xForMs (double noteStartBeat, double ms) const;
    double msAtX (double noteStartBeat, float x) const;
    float originX() const;
    std::optional<Grab> grabAt (juce::Point<float>) const;
    static model::Note::SingParam paramOf (Edge);
    // An English bank's recordings for every note (voice::arpasing), as
    // EditSync places them; empty for any other bank.
    std::vector<voice::arpasing::NotePhones> phonesFor (const voice::Voicebank&, const std::vector<model::Note>& ordered) const;
    voice::utau::NoteInput inputFor (const std::vector<model::Note>& ordered, size_t index,
                                     const std::vector<voice::arpasing::NotePhones>& phones) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PhonemeBand)
};

} // namespace carve::app
