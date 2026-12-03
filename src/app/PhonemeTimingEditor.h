#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "PhonemeBand.h"

namespace carve::app
{

// One note's timing, close up: what the phoneme band opens when a note's
// sound is clicked. The band shows every note at the roll's zoom, where a
// note's three edges and its neighbour's sit a few pixels apart; here it is
// the note and the sounds either side of it, a few hundred milliseconds
// across the whole width, over the note's own recording drawn as a waveform.
//
// Each edge has a row of its own, so none is ever on top of another. Two
// are what a singer means by timing, and are all that show at first:
//
//   Timing      how early the note's sound comes in (its Preutterance)
//   Consonant   how long its consonant lasts before the vowel
//
// The third, Overlap -- how far it fades in over the sound before -- is
// there to mend a join that sounds wrong; Details shows it (and it shows
// anyway once it has been changed).
//
// A handle is its offset (model::Note::SingParam), placed where the edge
// falls as the note asks for it (voice::utau::askedEdges): dragging it
// changes that offset alone, a millisecond for a millisecond, and nothing
// else moves. UTAU's at-most-half rule may then shorten the preutterance and
// overlap against a short note before -- the two together, so that moving
// one moves where the other sounds -- and where that happens, the edge as
// sung is marked on the handle's row beside it, and the header says so.
// A double-click on a handle, or Reset, puts it back where the voicebank has
// it. Each drag is one undo step.
class PhonemeTimingEditor : public juce::Component,
                            private juce::ValueTree::Listener
{
public:
    PhonemeTimingEditor (PhonemeBand& band, PianoRollComponent& roll, const juce::ValueTree& note);
    ~PhonemeTimingEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    using Edge = PhonemeBand::Edge;

    PhonemeBand& band;
    PianoRollComponent& roll;
    juce::ValueTree note;
    juce::TextButton resetButton { "Reset" }, detailsButton { "Details" };

    std::vector<Edge> shownEdges() const;
    void layOutRows();

    // The stretch of time on show, in ms from the note's start: fixed when
    // the editor opens, so the scale never moves under a drag.
    double fromMs = -300.0, toMs = 300.0;

    // The recording the note sings, as read for the waveform.
    struct Recording
    {
        juce::File file;
        double offsetMs = 0.0, endMs = 0.0;
        std::vector<float> samples;
        double sampleRate = 44100.0;
    } recording;

    std::optional<Edge> hovered, dragging;
    double grabOffsetMs = 0.0;   // where on the handle it was taken hold of, so it does not jump to the pointer

    // This note's own recording and every sound on show, placed from the
    // note's start; nothing once the note is gone or the bank cannot sing it.
    struct Placed
    {
        voice::utau::Part part;
        double offsetMs = 0.0;   // where its note starts, from this note's start
        bool own = false;        // this note's own (editable) recording
        bool lower = false;
        bool isVC = false;       // a CVVC bank's VC, in the band's colour for one
        juce::String label;
    };

    std::vector<Placed> placedSounds() const;
    const Placed* ownOf (const std::vector<Placed>&) const;

    juce::Rectangle<float> timeline() const;
    juce::Rectangle<float> soundsArea() const;
    juce::Rectangle<float> waveArea() const;
    juce::Rectangle<float> rowArea (Edge) const;
    float xForMs (double ms) const;
    double msAtX (float x) const;
    voice::utau::Timing timingOf() const;
    voice::utau::AskedEdges askedOf (const voice::utau::Part&) const;
    static double askedMs (const voice::utau::AskedEdges&, Edge);
    static double sungMs (const voice::utau::Part&, Edge);
    std::optional<Edge> edgeAt (juce::Point<float>) const;

    void readRecording (const voice::OtoEntry&);
    void edit (Edge, double targetMs);
    void reset (std::optional<Edge>);

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { layOutRows(); }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PhonemeTimingEditor)
};

} // namespace carve::app
