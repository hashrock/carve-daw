#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "../plugin/EditorLayout.h"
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

// A Program as its Rust port reads it (carve-core/src/instruments/
// break_slicer.rs): flat, laid out as carve_effects.h's CarveFxLoop,
// pointing into the audio and cuts the Program keeps alive. `audio` is the
// file's identity, null when it did not load.
struct LoopView
{
    const float* left = nullptr;
    const float* right = nullptr;
    const void* audio = nullptr;
    double sampleRate = 44100.0;
    int frames = 0;
    int numSlices = 0;
    const double* slices = nullptr;
    double rate = 1.0;

    static LoopView of (const Program& program) noexcept
    {
        LoopView view;
        view.rate = program.rate;
        view.slices = program.sliceStartFrames.data();
        view.numSlices = (int) program.sliceStartFrames.size();
        if (program.audio != nullptr)
        {
            const auto& buffer = program.audio->buffer;
            view.left = buffer.getReadPointer (0);
            view.right = buffer.getReadPointer (1);
            view.audio = program.audio.get();
            view.sampleRate = program.audio->sampleRate;
            view.frames = buffer.getNumSamples();
        }
        return view;
    }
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

    // No knobs: the table only names its help page, for the generator
    // window's "?" and the web playground. What the app shows (the loop's
    // waveform, its cuts, the playhead) is its own view.
    static const layout::EditorLayout editorLayout;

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

    // For the port (kernels/plugin/RustPort.h). What it reports after a
    // block is the editor's playhead: the slice sounding (or -1) and how far
    // into the loop it is, in seconds; nothing after a block without a loop,
    // which leaves the playhead where it was, as process() does.
    static constexpr size_t numMeters = 2;

    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < numMeters)
            return;
        s.playingSlice.store ((int) meters[0], std::memory_order_relaxed);
        s.playingSeconds.store ((double) meters[1], std::memory_order_relaxed);
    }

    // The same, read back for --check-rust-ports: the seconds as the port
    // can carry them, a float.
    static std::array<float, numMeters> meterValues (const Shared& s) noexcept
    {
        return { (float) s.playingSlice.load (std::memory_order_relaxed),
                 (float) s.playingSeconds.load (std::memory_order_relaxed) };
    }

    // What the port is handed besides MIDI: the loop, when another Program
    // is published (or after a prepare), as a view into the Program this
    // bridge holds until it hands the next. Holding it is what the kernel's
    // own `program` does: the exchange frees a Program only once nobody else
    // holds it, so letting go here never frees on the audio thread.
    struct PortBridge
    {
        static constexpr size_t numInputs = 0;
        static constexpr bool handsLoop = true;

        explicit PortBridge (Shared& s) noexcept : shared (s) {}

        void prepare (const ProcessSpec&)  { fresh = true; }

        void before (const ProcessBlock&, std::span<float>, std::span<const double>&) noexcept
        {
            const auto& latest = shared.program.pickUpShared();
            if (latest != current)
            {
                current = latest;
                pending = true;
            }
            pending = pending || fresh;
            fresh = false;
        }

        void after (const ProcessBlock&) noexcept {}

        // Calls hand (const LoopView* or null) before the block, if the loop
        // changed.
        template <typename Hand>
        void changedLoop (Hand&& hand) noexcept
        {
            if (! pending)
                return;
            pending = false;

            if (current == nullptr)
            {
                hand (static_cast<const LoopView*> (nullptr));
                return;
            }

            view = LoopView::of (*current);
            hand (&view);
        }

        Shared& shared;
        std::shared_ptr<const Program> current;
        LoopView view;
        bool pending = false, fresh = true;
    };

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
