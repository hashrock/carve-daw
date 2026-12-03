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
// Each edge has a row of its own, so none is ever on top of another:
//
//   Preutterance   where the note's sound starts, ahead of the note
//   Overlap        how far it fades in over the sound before
//   Consonant      where its consonant gives way to its vowel
//
// Dragging a handle writes the note's own offset (model::Note::SingParam)
// that puts the edge under the pointer, as the band's placing has it
// (PhonemeBand::valueFor); a double-click on a handle, or Reset, puts it back
// where the voicebank has it. Each drag is one undo step.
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
    juce::TextButton resetButton { "Reset" };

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
    double edgeMs (const voice::utau::Part&, Edge) const;
    std::optional<Edge> edgeAt (juce::Point<float>) const;

    void readRecording (const voice::OtoEntry&);
    void edit (Edge, double targetMs);
    void reset (std::optional<Edge>);

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { repaint(); }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PhonemeTimingEditor)
};

} // namespace carve::app
