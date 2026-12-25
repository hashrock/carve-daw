#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "Fonts.h"
#include "InstrumentGraphs.h"
#include "InstrumentFxPanels.h"
#include "InstrumentEditorBase.h"
#include "PresetManager.h"
#include "plugins/InstrumentTargets.h"

#if defined (__clang__)
 #pragma clang diagnostic push
 #pragma clang diagnostic ignored "-Weverything"
#elif defined (__GNUC__)
 #pragma GCC diagnostic push
 #pragma GCC diagnostic ignored "-Wconversion"
 #pragma GCC diagnostic ignored "-Wsign-conversion"
 #pragma GCC diagnostic ignored "-Wshadow"
#elif defined(_MSC_VER)
 #pragma warning(push)
 #pragma warning(disable : 4458)   // a local named like a member, which carve_strict_warnings makes an error
#endif
#include "plugins/CtdDecoder.h"
#if defined (__clang__)
 #pragma clang diagnostic pop
#elif defined (__GNUC__)
 #pragma GCC diagnostic pop
#elif defined(_MSC_VER)
 #pragma warning(pop)
#endif

namespace carve::app
{

// The Acoustic Drums panel. The kit is on the left, a pad per drum, grouped
// as a drummer would sit at it; clicking a pad plays it and puts it on the
// right, where its seven knobs are three drawings:
//
//   Sound   the hit's envelope split into its three parts -- the recorded
//           attack, the drum's ringing body, the noise (wires, wash) -- each a
//           layer of its own colour with a handle on its peak: up and down is
//           that part's level. A fourth handle on the tail is the decay.
//   Pitch & Tone   one pad, tune across, brightness up.
//   Level   a fader.
//
// The envelope is the real thing: the decoder renders the hit part by part
// on a worker thread whenever a knob moves, so the drawing is what will be
// heard, not a sketch of it.
class AcousticDrumsEditor : public InstrumentEditorBase<plugins::AcousticDrumsTarget>
{
public:
    using Plugin = plugins::AcousticDrumsTarget;
    using Param = Plugin::Param;

    static constexpr int defaultWidth = 920, defaultHeight = 424 + 6 + CompressorPanel<plugins::AcousticDrumsTarget>::preferredHeight;

    explicit AcousticDrumsEditor (plugins::PluginRef);

    ~AcousticDrumsEditor() override;

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    int getFoldedHeight (int width) const override;

    static constexpr int margin = 6, kitWidth = 7 * 50 + 6 * 4 + 16, padHeight = 42, padGap = 4, groupLabelHeight = 16,
                         fullPadWidth = 50, foldedKitHeight = 380, foldedDrumHeight = 510;

    void play (int pad, int velocity);

    void select (int pad);

    //==========================================================================
    // Laying out the kit: a row of pads per group, toms and cymbals sharing
    // one, the percussion in two.
    void layoutKit();

    void layoutDrum();

    //==========================================================================
    void refreshFromPlugin (Plugin&) override;

    // Pulls the knobs and the drawings into line with the plugin, and asks
    // for a new envelope when what it would show has changed.
    void refresh();

    // What the knobs at their defaults hand the decoder for this pad: the
    // scale the envelope is drawn against, so a part turned up is drawn up.
    ctd::RenderOptions defaultOptions (int pad) const;

    //==========================================================================
    // The hit's three parts, each rendered alone, as RMS in short frames.
    struct Envelopes
    {
        int pad = -1;
        double frameSeconds = 0.004, attackSeconds = 0.0, axisSeconds = 1.0;
        std::array<std::vector<float>, 3> parts;   // attack, body, noise: dB against the default's peak
        std::vector<float> total;
        std::array<bool, 3> on {};
    };

    class Worker : public juce::Thread
    {
    public:
        Worker() : juce::Thread ("Carve Drum Envelope") {}

        void request (int pad, const ctd::Instrument& inst, const ctd::Hit& hit,
                      const ctd::RenderOptions& opts, const ctd::RenderOptions& defaults);

        std::shared_ptr<const Envelopes> getResult() const;

        void run() override;

    private:
        struct Job
        {
            int pad = -1;
            const ctd::Instrument* inst = nullptr;
            const ctd::Hit* hit = nullptr;
            ctd::RenderOptions opts, defaults;
            bool waiting = false;
        };

        std::vector<float> renderPart (const ctd::Kit& kit, const Job& job, ctd::RenderOptions o, int part);

        std::shared_ptr<const Envelopes> compute (const ctd::Kit& kit, const Job& job);

        // dB per 4ms frame against `reference`, and the loudest frame.
        static std::pair<std::vector<float>, float> rmsFrames (const std::vector<float>& y, double fs, float reference);

        juce::CriticalSection lock;
        Job pending;
        std::shared_ptr<const Envelopes> result;
        ctd::HitVoice voice;
        std::map<int, std::pair<float, double>> peaks;
    };

    //==========================================================================
    // One drum on the kit: its name and note, lit when it plays, outlined when
    // it is the one being edited, and with a thin bar along the bottom for its
    // level -- the kit's mixer at a glance.
    class PadButton : public juce::Button
    {
    public:
        PadButton (AcousticDrumsEditor& e, int padIndex);

        void clicked() override;

        void poll (const Plugin& p, double nowMs);

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override;

    private:
        AcousticDrumsEditor& editor;
        int pad;
        std::uint32_t seenHits = 0;
        double lastHitMs = 0.0;
        bool lit = false, edited = false;
        float shownLevel = 0.0f;
    };

    //==========================================================================
    // The envelope. Time runs on a square-root axis, so the attack gets room
    // and the tail still fits; level is dB against the drum's own peak as
    // recorded.
    class SoundGraph : public graphs::HandleGraph
    {
    public:
        explicit SoundGraph (AcousticDrumsEditor& e) : editor (e) {}

    protected:
        static constexpr float topDb = 12.0f, bottomDb = -60.0f;

        juce::Rectangle<float> getPlotArea() const override;

        float xFor (double seconds, juce::Rectangle<float> plot) const;

        double secondsFor (float x, juce::Rectangle<float> plot) const;

        float yFor (float db, juce::Rectangle<float> plot) const;

        float dbPerPixel (juce::Rectangle<float> plot) const;

        static juce::Colour partColour (int part);

        void paintPlot (juce::Graphics& g, juce::Rectangle<float> plot) override;

        void paintOverlay (juce::Graphics& g, juce::Rectangle<float> plot) override;

        // 0..2 the parts' levels, 3 the decay.
        std::vector<Handle> getHandles() override;

        void beginDrag (int handle) override;
        void endDrag (int handle) override;

        void dragHandle (int handle, juce::Point<float> position, juce::Point<float> delta) override;

        void resetHandle (int handle) override;

    private:
        static Param handleParam (int handle);

        AcousticDrumsEditor& editor;
        float startValue = 0.0f;
        double startSeconds = 1.0, decayHandleSeconds = 1.0;
    };

    //==========================================================================
    // Tune across, brightness up: one dot for the two knobs that decide what
    // pitch and colour a drum is. Behind it, the tilt the Tone knob puts on
    // the spectrum, so "brighter" is a line leaning up to the right.
    class PitchToneGraph : public graphs::HandleGraph
    {
    public:
        explicit PitchToneGraph (AcousticDrumsEditor& e);

    protected:
        juce::Rectangle<float> getPlotArea() const override;

        juce::Point<float> toScreen (float tune, float tone) const;

        void paintPlot (juce::Graphics& g, juce::Rectangle<float> plot) override;

        std::vector<Handle> getHandles() override;

        int handleForEmptyClick (juce::Point<float>) override  { return 0; }

        void beginDrag (int) override;
        void endDrag (int) override;
        void dragHandle (int, juce::Point<float> position, juce::Point<float>) override;

        void resetHandle (int) override;

    private:
        AcousticDrumsEditor& editor;
    };

    //==========================================================================
    std::vector<std::unique_ptr<PadButton>> pads;
    juce::Label drumName, drumNote, legend, kitHint;
    juce::TextButton resetButton { "Reset" }, playButton { "Play" };
    SoundGraph sound;
    PitchToneGraph pitchTone;
    CompressorPanel<Plugin> compressor;
    juce::Slider level;

    juce::Rectangle<int> kitArea, drumArea;
    std::vector<std::pair<juce::String, juce::Rectangle<float>>> groupLabels, panelLabels;

    int selected = 0;
    bool refreshing = false;

    struct Request
    {
        int pad = -1;
        std::array<float, Plugin::numParams> values {};
    };

    Request lastRequest;
    Worker worker;
    std::shared_ptr<const Envelopes> envelopes;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AcousticDrumsEditor)
};

} // namespace carve::app
