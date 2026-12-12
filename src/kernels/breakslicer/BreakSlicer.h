#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "../plugin/Exchange.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::breakslicer
{

// A read loop, shared between the slicers playing it.
struct Audio
{
    juce::File file;
    juce::Time stamp;
    juce::AudioBuffer<float> buffer;   // always two channels
    double sampleRate = 44100.0;

    double getLengthSeconds() const  { return buffer.getNumSamples() / sampleRate; }
};

// What the audio thread plays from: one loop and its cuts, handed over whole
// so a block sees one consistent loop and one set of cuts.
struct Program
{
    std::shared_ptr<const Audio> audio;
    std::vector<double> sliceStartFrames;   // in the file's own frames
    double rate = 1.0;                      // how fast the loop plays: 1 as recorded
};

// The break slicer's instrument: one loop, cut into slices, slice i on note
// firstNote + i.
//
// It plays the way a slicer for breakcore has to:
//
//   * one slice at a time. A new note chokes the one sounding, with a short
//     fade, so a fast roll of the same slice is a stutter rather than a pile
//     of overlapping tails.
//   * as long as the note. Note-off fades the slice out, so a sixteenth on a
//     long slice plays a sixteenth of it -- which is what a chop is.
//   * up to the next cut and no further. A note longer than its slice stops
//     at the slice's end rather than running on into the next hit.
//
// A note can also play its slice backwards, slow it to a halt like a tape
// machine losing power, fade it in or out over the note, buzz it at a pitch,
// or play it tuned up or down (model::Note::PlayMode). A note-on cannot say
// any of that, so the sync puts a SysEx trigger beside such a note naming the
// mode and how long the note lasts; a roll needs nothing here, since the sync
// writes it out as the notes it plays.
//
// What it plays is set from outside (plugins/BreakPlugin, from the song) and
// handed over through Shared; nothing of it is a parameter.
class BreakSlicer
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveBreak", .name = "Break Slicer", .shortName = "Break",
                                       .instrument = true, .takesMidi = true };

    static const std::array<ParameterInfo, 0> parameters;

    static constexpr int firstNote = 36;   // Generator::breakFirstNote

    // The start of every SysEx this plugin reads: the non-commercial
    // manufacturer id, then "CB". After it come the mode (the number of a
    // model::Note::PlayMode), the note it is for, and the note's length in
    // milliseconds as three 7-bit bytes, most significant first, then the
    // tune in semitones plus 64. A buzz adds the MIDI note it sounds and the
    // rate it starts from, in tenths of a hertz, three bytes the same way.
    static constexpr uint8_t sysexId[3] = { 0x7d, 0x43, 0x42 };

    // The furthest a trigger tunes a slice, either way: a note's own tune
    // is at most an octave, but a roll that climbs (model::Note::getRollStep)
    // goes on up to model::Note::maxRolledTune.
    static constexpr int maxTune = 36;

    enum class Mode { forward = 0, reverse = 1, tapeStop = 2, fadeIn = 4, fadeOut = 5, buzz = 6 };

    struct Shared
    {
        // The loop and its cuts, from the message thread.
        Exchange<Program> program;

        // The slice sounding now and how far into the loop it is, for the
        // editor's playhead; -1 when nothing is. Written by the audio thread.
        std::atomic<int> playingSlice { -1 };
        std::atomic<double> playingSeconds { 0.0 };
    };

    explicit BreakSlicer (Shared& s) noexcept : shared (s) {}

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    struct Voice
    {
        bool active = false;
        int note = -1;
        int slice = -1;
        Mode mode = Mode::forward;
        double position = 0.0;   // file frames
        double start = 0.0;      // file frames: this slice's cut
        double end = 0.0;        // file frames: the next cut
        double elapsed = 0.0;    // output samples since the note-on
        double duration = 0.0;   // output samples the note lasts, when a trigger said
        double buzzFrom = 0.0, buzzTo = 0.0;   // restarts a second, at the start and the end
        double cycle = 0.0;      // output samples into the current restart
        double tuneRate = 1.0;   // the note's tune, as a playback speed
        float gain = 1.0f;
        float envelope = 0.0f;
        float envelopeStep = 0.0f;   // per output sample; negative while fading out

        // Fading in or sustaining, rather than fading out. Zero is held: the
        // step drops to it when the attack is done, so "> 0" would be true
        // only for the first half millisecond of a note.
        bool isHeld() const  { return envelopeStep >= 0.0f; }
    };

    // A trigger read before its note-on: the two are written at the same
    // beat but can arrive in either order, a few samples apart, so whichever
    // comes second finds the first. Only good for a moment -- a trigger is
    // for a note at its own beat, never a later one.
    struct PendingTrigger
    {
        bool set = false;
        Mode mode = Mode::forward;
        double seconds = 0.0;
        double buzzFrom = 0.0, buzzTo = 0.0;
        int tune = 0;
        double age = 0.0;   // output samples since it arrived
    };

    void handleMidi (const juce::MidiMessage&) noexcept;
    void handleTrigger (const juce::MidiMessage&) noexcept;
    void applyMode (Voice&, const PendingTrigger&) noexcept;
    void startSlice (int note, float velocity) noexcept;
    void releaseNote (int note) noexcept;
    void releaseAll() noexcept;
    void renderSegment (float* left, float* right, int numSamples) noexcept;

    Shared& shared;

    // Held for as long as a block reads it: the exchange keeps every program
    // it replaced until nobody else holds one, so letting go here never frees.
    std::shared_ptr<const Program> program;

    double sampleRate = 44100.0;
    float attackStep = 1.0f, releaseStep = 1.0f;

    // One sounding, the rest fading out from being choked. More than two
    // because a roll at 1/64 can choke faster than a fade finishes.
    std::array<Voice, 4> voices {};
    std::array<PendingTrigger, 128> pending {};
    bool anyPending = false;
};

} // namespace carve::kernels::breakslicer
