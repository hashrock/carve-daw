// Foresight (app/EffectPreviewGraphs.h): the windows of the four effects that
// show what is ahead, below their title bars, as EffectParameterWindow lays
// them out, and the states their pictures have. The song is made up -- a bass
// on every beat at 128 bpm and a kick under it. The effects are their C++
// kernels, the reference the app's are ports of.

#include <cmath>
#include <optional>
#include <utility>

#include "app/EffectPreviewGraphs.h"
#include "app/EffectWindowLayout.h"
#include "app/EqualiserGraph.h"
#include "app/Fonts.h"
#include "app/InstrumentFxPanels.h"
#include "app/LayoutPage.h"
#include "kernels/buscompressor/BusCompressor.h"
#include "kernels/compressor/Compressor.h"
#include "kernels/effects/Equaliser.h"
#include "kernels/limiter/Limiter.h"
#include "kernels/multiband/MultibandCompressor.h"
#include "kernels/multiband/MultibandLimiter.h"
#include "playground/StandInCompressor.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;

namespace
{
    constexpr double rate = 32000.0;
    constexpr double bpm = 128.0;

    std::shared_ptr<const plugins::PreviewSignals> madeUpSong (double seconds, bool withKick)
    {
        auto signals = std::make_shared<plugins::PreviewSignals>();
        signals->sampleRate = rate;
        const auto length = (size_t) (seconds * rate);
        signals->input.resize (length);
        signals->overlay.resize (length);
        const auto beat = 60.0 / bpm;
        double bassPhase = 0.0, kickPhase = 0.0;
        for (size_t i = 0; i < length; ++i)
        {
            const auto t = (double) i / rate;
            const auto inBeat = std::fmod (t, beat);
            // The bass plays the off-beat eighth louder, so the compressor
            // has something to even out.
            const auto offBeat = std::fmod (t, beat * 2.0) >= beat;
            bassPhase += (offBeat ? 82.4 : 55.0) / rate;
            const auto saw = 2.0 * (bassPhase - std::floor (bassPhase)) - 1.0;
            signals->input[i] = (float) (saw * (offBeat ? 0.7 : 0.35) * std::exp (-inBeat * 3.0));
            kickPhase += (45.0 + 120.0 * std::exp (-inBeat * 30.0)) / rate;
            signals->overlay[i] = (float) (std::sin (2.0 * juce::MathConstants<double>::pi * kickPhase) * 0.8
                                           * std::exp (-inBeat * 9.0));
        }
        if (! withKick)
            signals->overlay.clear();
        return signals;
    }

    // The kick alone, as what the effect hears.
    std::shared_ptr<const plugins::PreviewSignals> kickAlone (double seconds)
    {
        auto signals = std::make_shared<plugins::PreviewSignals> (*madeUpSong (seconds, true));
        signals->input = std::move (signals->overlay);
        signals->overlay.clear();
        return signals;
    }

    class MadeUpFeed : public EffectPreviewFeed
    {
    public:
        MadeUpFeed (std::shared_ptr<const plugins::PreviewSignals> s, double at, juce::String overlayId, juce::String why = {},
                    juce::String sidechainId = {})
            : signals (std::move (s)), playhead (at), overlay (std::move (overlayId)), status (std::move (why)), sidechain (std::move (sidechainId)) {}

        std::shared_ptr<const plugins::PreviewSignals> getSignals() const override  { return signals; }
        int getGeneration() const override  { return 1; }
        double getPlayheadSeconds() const override  { return playhead; }
        std::vector<std::pair<juce::String, juce::String>> getTracks() const override
        {
            return { { "bass", "Bass" }, { "kick", "Kick" }, { "pad", "Pad" }, { "voice", "Voice" } };
        }
        juce::String getOverlay() const override  { return overlay; }
        void setOverlay (const juce::String& id) override  { overlay = id; sendChangeMessage(); }
        juce::String getSidechainSource() const override  { return sidechain; }
        bool canHaveSidechain() const override  { return true; }
        bool setSidechainSource (const juce::String& id, bool) override  { sidechain = id; return true; }
        juce::String getStatus() const override  { return status; }

        double beatAt (double seconds) const override  { return seconds * bpm / 60.0; }
        double secondsAt (double beat) const override  { return beat * 60.0 / bpm; }
        Bar barAt (double beat) const override
        {
            const auto bar = std::floor (beat / 4.0);
            return { (int) bar, bar * 4.0, 4.0 };
        }

    private:
        std::shared_ptr<const plugins::PreviewSignals> signals;
        double playhead;
        juce::String overlay, status, sidechain;
    };

    using kernels::buscompressor::BusCompressor;
    using kernels::compressor::Compressor;
    using kernels::effects::Equaliser;
    using kernels::limiter::Limiter;

    // An effect's settings, in its own table's units: the knobs, the handles
    // and the preview all read and write these.
    class TableValues : public LayoutParameters
    {
    public:
        explicit TableValues (std::span<const kernels::ParameterInfo> table) : infos (table)
        {
            for (const auto& p : infos)
                values.push_back (p.defaultValue);
        }

        bool isAvailable() const override  { return true; }
        std::shared_ptr<KnobParameter> getKnob (int index) override  { return std::make_shared<Knob> (*this, (size_t) index); }
        float getValue (int index) const override  { return values[(size_t) index]; }
        void setValue (int index, float value) override  { values[(size_t) index] = value; }

        // As createEffectGraph builds them on the effect's parameters.
        PreviewHandle handle (int index, bool asGain = false)
        {
            const auto& info = infos[(size_t) index];
            const auto toShown = [asGain] (float v) { return asGain ? juce::Decibels::gainToDecibels (v) : v; };
            PreviewHandle h;
            h.minimum = toShown (info.start);
            h.maximum = toShown (info.end);
            h.value = [this, index, toShown] { return toShown (values[(size_t) index]); };
            h.setValue = [this, index, asGain, &info] (float v)
            { values[(size_t) index] = juce::jlimit (info.start, info.end, asGain ? juce::Decibels::decibelsToGain (v) : v); };
            h.defaultValue = [&info, toShown]() -> std::optional<float> { return toShown (info.defaultValue); };
            h.valueText = [this, index, &info] { return info.toText (values[(size_t) index]); };
            return h;
        }

        std::vector<float> values;

    private:
        class Knob : public KnobParameter
        {
        public:
            Knob (TableValues& o, size_t i) : owner (o), index (i) {}
            float getNormalisedValue() const override  { return range().convertTo0to1 (owner.values[index]); }
            void setNormalisedValue (float v) override  { owner.values[index] = range().convertFrom0to1 (v); }
            std::optional<float> getNormalisedDefault() const override  { return range().convertTo0to1 (info().defaultValue); }
            bool isBipolar() const override  { return info().start < 0.0f && info().end > 0.0f; }
            juce::String getValueText() const override  { return info().toText (owner.values[index]); }

        private:
            const kernels::ParameterInfo& info() const  { return owner.infos[index]; }
            juce::NormalisableRange<float> range() const  { return kernels::knobRangeOf (info()); }
            TableValues& owner;
            size_t index;
        };

        std::span<const kernels::ParameterInfo> infos;
    };

    // An effect's window below its title bar, as EffectParameterWindow lays
    // it out: the preset strip and the rows over and under the picture
    // (stand-ins), the picture, the knobs. `screen` smaller than it wants is
    // a window the screen cut short.
    class WindowBody : public juce::Component
    {
    public:
        struct Rows
        {
            bool sidechain = false, meter = false;
            juce::String heard {};   // the track picked for the sidechain
        };

        // The settings turned, then the pictures top to bottom, each with its
        // height; what they hold on to lives as long as the window.
        using Pictures = std::vector<std::pair<std::unique_ptr<juce::Component>, int>>;

        WindowBody (std::shared_ptr<TableValues> v, const kernels::layout::EditorLayout& layout, Pictures p, Rows r,
                    juce::Point<int> screen = {}, std::shared_ptr<void> held = {}, std::unique_ptr<juce::Component> left = {})
            : owned (std::move (held)), beside (std::move (left)), values (std::move (v)), page (layout, values), pictures (std::move (p)), rows (r)
        {
            for (auto& [picture, height] : pictures)
            {
                addAndMakeVisible (*picture);
                pictureHeight += height;
            }
            addAndMakeVisible (page);
            if (beside != nullptr)
                addAndMakeVisible (*beside);
            if (rows.sidechain)
            {
                sidechain.addItem (rows.heard.isEmpty() ? TRANS ("Sidechain: none") : TRANS ("Sidechain: ") + rows.heard, 1);
                sidechain.setSelectedId (1);
                addAndMakeVisible (sidechain);
            }

            const auto width = previewWindowWidth (std::max (320, page.getPreferredWidth()));
            const auto height = rowsHeight() + pictureHeight + page.getPreferredHeight();
            setSize (screen.x > 0 ? std::min (screen.x, width) : width, screen.y > 0 ? std::min (screen.y, height) : height);
        }

        // Foresight turned off: the window as small as that leaves it.
        void turnOff()
        {
            pictureHeight = 0;
            for (auto& [picture, height] : pictures)
            {
                auto& strip = dynamic_cast<PreviewedGraph&> (*picture);
                strip.setOn (false);
                height = strip.getWantedHeight();
                pictureHeight += height;
            }
            setSize (std::max (320, page.getPreferredWidth()) + (beside != nullptr ? compressorCurveWidth : 0),
                     rowsHeight() + pictureHeight + page.getPreferredHeight());
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff232327));
            g.setColour (juce::Colour (0xff2c2c32));
            g.fillRect (getLocalBounds().removeFromTop (presetHeight));
            g.setColour (juce::Colour (0xffd8d8dc));
            g.setFont (uiFont (fonts::small));
            if (rows.meter)
                g.drawText (TRANS ("Reduction"), meterRow.reduced (6, 0), juce::Justification::centredLeft);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            area.removeFromTop (presetHeight);
            if (rows.sidechain)
                sidechain.setBounds (area.removeFromTop (sidechainHeight).reduced (6, 3));
            const auto room = area.getHeight() - (rows.meter ? meterHeight : 0) - page.getPreferredHeight();
            auto shown = area.removeFromTop (fittedGraphHeight (pictureHeight, room, 120));
            const auto scale = (float) shown.getHeight() / (float) pictureHeight;
            for (auto& [picture, height] : pictures)
                picture->setBounds (shown.removeFromTop (juce::roundToInt ((float) height * scale)));
            if (rows.meter)
                meterRow = area.removeFromTop (meterHeight);
            if (beside != nullptr)
                beside->setBounds (besideBounds (area.removeFromLeft (compressorCurveWidth), page.getPreferredHeight()));
            page.setBounds (area.withHeight (page.getPreferredHeight()));
        }

    private:
        static constexpr int presetHeight = 24, sidechainHeight = 28, meterHeight = 26;

        int rowsHeight() const  { return presetHeight + (rows.sidechain ? sidechainHeight : 0) + (rows.meter ? meterHeight : 0); }

        std::shared_ptr<void> owned;
        std::unique_ptr<juce::Component> beside;
        std::shared_ptr<TableValues> values;
        // Without graphs: getGraph says no, so the table's own are left out,
        // as the window leaves them.
        LayoutPage page;
        Pictures pictures;
        Rows rows;
        juce::ComboBox sidechain;
        juce::Rectangle<int> meterRow;
        int pictureHeight = 0;
    };

    using Feed = std::shared_ptr<EffectPreviewFeed>;
    using plugins::EffectPreviewKind;

    std::pair<std::unique_ptr<juce::Component>, int> previewed (std::unique_ptr<juce::Component> picture, int height, Feed feed,
                                                                EffectPreviewKind kind)
    {
        auto* eq = dynamic_cast<EqualiserGraph*> (picture.get());
        auto strip = std::make_unique<PreviewedGraph> (std::move (picture), std::move (feed), kind);
        if (eq != nullptr)
        {
            strip->setHeights (height, EqualiserGraph::curveHeight, [eq] (bool on) { eq->showSpectrogram (on); });
            strip->needsTrack = [eq] { return eq->anyDucks(); };
        }
        else
        {
            strip->setHeights (height, 0);
        }
        return { std::move (strip), PreviewedGraph::headerHeight + height };
    }

    std::unique_ptr<juce::Component> off (std::unique_ptr<juce::Component> window)
    {
        dynamic_cast<WindowBody&> (*window).turnOff();
        return window;
    }

    using Held = DynamicsPreviewGraph::Grab;

    // A dynamics effect's picture, over kernel K.
    template <typename K, auto reduction>
    std::unique_ptr<DynamicsPreviewGraph> dynamics (std::shared_ptr<TableValues> values, Feed feed, Held held = Held::none)
    {
        auto graph = std::make_unique<DynamicsPreviewGraph> ([values] { return values->values; }, std::move (feed),
                                                             std::make_unique<plugins::KernelPreviewer<kernels::Ported<K>, reduction>>());
        graph->showHover (held);
        return graph;
    }

    struct CompressorLook
    {
        float thresholdDb = -24.0f, ratio = 4.0f;
        Held held = Held::none;
        float levelZoom = 1.0f;
        float sidechainDb = 0.0f;
        juce::Point<int> screen {};
    };

    std::unique_ptr<juce::Component> compressor (Feed feed, CompressorLook look = {})
    {
        auto values = std::make_shared<TableValues> (Compressor::parameters);
        values->values[Compressor::threshold] = juce::Decibels::decibelsToGain (look.thresholdDb);
        values->values[Compressor::ratio] = 1.0f / look.ratio;
        values->values[Compressor::attack] = 10.0f;
        values->values[Compressor::detectorGain] = look.sidechainDb;

        auto graph = dynamics<Compressor, &kernels::SharedType<Compressor>::reductionDb> (values, feed, look.held);
        graph->setHandles ({ values->handle (Compressor::threshold, true), values->handle (Compressor::attack),
                             values->handle (Compressor::release), nullptr,
                             [values] { return values->values[Compressor::detectorGain]; } });
        graph->zoomLevels (look.levelZoom);
        WindowBody::Pictures pictures;
        pictures.push_back (previewed (std::move (graph), DynamicsPreviewGraph::preferredHeight, feed, EffectPreviewKind::dynamics));
        return std::make_unique<WindowBody> (values, Compressor::editorLayout, std::move (pictures),
                                             WindowBody::Rows { true, true, feed->getSidechainSource().isNotEmpty() ? "Kick" : "" }, look.screen);
    }

    std::unique_ptr<juce::Component> busCompressor (Feed feed, juce::Point<int> screen = {})
    {
        auto values = std::make_shared<TableValues> (BusCompressor::parameters);
        values->values[BusCompressor::threshold] = -18.0f;

        auto graph = dynamics<BusCompressor, &kernels::SharedType<BusCompressor>::reductionDb> (values, feed);
        graph->setHandles ({ values->handle (BusCompressor::threshold), values->handle (BusCompressor::attack),
                             values->handle (BusCompressor::release), nullptr, nullptr });
        // Its curve beside the knobs, as createEffectGraph puts it.
        auto bus = std::make_shared<playground::FakeCompressor> (true, -18.0f, 4.0f, -6.0f);
        WindowBody::Pictures pictures;
        pictures.push_back (previewed (std::move (graph), DynamicsPreviewGraph::preferredHeight, feed, EffectPreviewKind::dynamics));
        return std::make_unique<WindowBody> (values, BusCompressor::editorLayout, std::move (pictures),
                                             WindowBody::Rows { false, true }, screen, bus,
                                             std::make_unique<CompressorCurve<playground::FakeCompressor>> (*bus, [] { return true; }));
    }

    std::unique_ptr<juce::Component> limiter (Feed feed, float inputDb, juce::Point<int> screen = {})
    {
        auto values = std::make_shared<TableValues> (Limiter::parameters);
        values->values[Limiter::inputDb] = inputDb;
        WindowBody::Pictures pictures;
        pictures.push_back (previewed (dynamics<Limiter, &kernels::SharedType<Limiter>::gainReductionDb> (values, feed),
                                       DynamicsPreviewGraph::preferredHeight, feed, EffectPreviewKind::dynamics));
        return std::make_unique<WindowBody> (values, Limiter::editorLayout, std::move (pictures),
                                             WindowBody::Rows { false, true }, screen);
    }

    // A multiband effect's, a band at a time: `band` is the one picked.
    template <typename K, auto reduction>
    std::unique_ptr<juce::Component> multiband (Feed feed, std::shared_ptr<TableValues> values, std::vector<DynamicsBand> bands,
                                                int band, bool hasSidechain, juce::Point<int> screen = {})
    {
        auto graph = dynamics<K, reduction> (values, feed);
        graph->setBands (std::move (bands));
        graph->showBand (band);
        WindowBody::Pictures pictures;
        pictures.push_back (previewed (std::move (graph), DynamicsPreviewGraph::preferredHeight + DynamicsPreviewGraph::bandRowHeight,
                                       feed, EffectPreviewKind::dynamics));
        return std::make_unique<WindowBody> (values, K::editorLayout, std::move (pictures),
                                             WindowBody::Rows { hasSidechain, true, feed->getSidechainSource().isNotEmpty() ? "Kick" : "" },
                                             screen);
    }

    std::unique_ptr<juce::Component> multibandCompressor (Feed feed, int band = 0, juce::Point<int> screen = {})
    {
        using K = kernels::multiband::MultibandCompressor;
        auto values = std::make_shared<TableValues> (K::parameters);
        std::vector<DynamicsBand> bands;
        for (int i = 0; i < K::previewBands; ++i)
        {
            values->values[(size_t) K::parameterOf (i, K::ratio)] = 4.0f;
            bands.push_back ({ juce::StringArray ("Low", "Mid", "High")[i], i + 1,
                               { values->handle (K::parameterOf (i, K::thresholdDb)), values->handle (K::parameterOf (i, K::attackMs)),
                                 values->handle (K::parameterOf (i, K::releaseMs)), nullptr,
                                 [values] { return values->values[K::sidechainDb]; } },
                               [values, i] { return values->values[(size_t) K::parameterOf (i, K::sidechainOn)] >= 0.5f; } });
        }
        return multiband<K, &K::Shared::reductionDb> (feed, values, std::move (bands), band, true, screen);
    }

    std::unique_ptr<juce::Component> multibandLimiter (Feed feed, int band)
    {
        using K = kernels::multiband::MultibandLimiter;
        auto values = std::make_shared<TableValues> (K::parameters);
        values->values[K::inputDb] = 9.0f;
        std::vector<DynamicsBand> bands;
        for (int i = 0; i < 4; ++i)
            bands.push_back ({ juce::StringArray ("Low", "Mid", "High", "Output")[i], i < 3 ? i + 1 : 0,
                               { values->handle (i < 3 ? K::lowThresholdDb + i : (int) K::ceilingDb), {},
                                 values->handle (K::releaseMs), nullptr, nullptr }, nullptr });
        return multiband<K, &K::Shared::gainReductionDb> (feed, values, std::move (bands), band, false);
    }

    std::unique_ptr<juce::Component> equaliserWith (Feed feed, std::shared_ptr<TableValues> values, EqualiserGraph::Grab held = {},
                                                    juce::Point<int> screen = {});

    std::unique_ptr<juce::Component> equaliser (Feed feed, EqualiserGraph::Grab held = {}, juce::Point<int> screen = {})
    {
        auto values = std::make_shared<TableValues> (Equaliser::parameters);
        auto& v = values->values;
        v[Equaliser::lowGain] = -9.0f;
        v[Equaliser::midFreq1] = 330.0f;
        v[Equaliser::midGain1] = 6.0f;
        v[Equaliser::midQ1] = 1.4f;
        v[Equaliser::midFreq2] = 3000.0f;
        v[Equaliser::midGain2] = -4.0f;
        v[Equaliser::highFreq] = 9000.0f;
        return equaliserWith (std::move (feed), std::move (values), held, screen);
    }

    std::unique_ptr<juce::Component> equaliserWith (Feed feed, std::shared_ptr<TableValues> values, EqualiserGraph::Grab held,
                                                    juce::Point<int> screen)
    {
        EqualiserSettings settings;
        for (size_t i = 0; i < settings.bands.size(); ++i)
        {
            const auto first = (int) i * 3;
            settings.bands[i] = { values->handle (first), values->handle (first + 1), values->handle (first + 2),
                                  values->handle (Equaliser::duckParameter ((int) i, Equaliser::duckOn)),
                                  values->handle (Equaliser::duckParameter ((int) i, Equaliser::duckRange)) };
        }
        settings.values = [values] { return values->values; };
        settings.sampleRate = [] { return 48000.0; };
        settings.feed = feed;

        auto graph = std::make_unique<EqualiserGraph> (std::move (settings));
        graph->setSpectrogram (std::make_unique<SpectrogramPreview> (feed, std::make_unique<plugins::KernelPreviewer<kernels::Ported<Equaliser>>>()));
        graph->showHover (held);
        WindowBody::Pictures pictures;
        pictures.push_back (previewed (std::move (graph), EqualiserGraph::preferredHeight, feed, EffectPreviewKind::spectrum));
        return std::make_unique<WindowBody> (values, Equaliser::editorLayout, std::move (pictures), WindowBody::Rows {}, screen);
    }

    // A flat EQ but for what is set here, by the parameter's index.
    std::unique_ptr<juce::Component> flatEqualiser (Feed feed, std::initializer_list<std::pair<int, float>> settings = {},
                                                    EqualiserGraph::Grab held = {})
    {
        auto values = std::make_shared<TableValues> (Equaliser::parameters);
        for (const auto& [index, value] : settings)
            values->values[(size_t) index] = value;
        return equaliserWith (std::move (feed), std::move (values), held);
    }

    // The bass with the kick beside it, which is what it ducks under.
    Feed bassAndKick()
    {
        auto signals = std::make_shared<plugins::PreviewSignals> (*madeUpSong (12.0, true));
        signals->sidechain = signals->overlay;
        for (auto& x : signals->sidechain)
            x *= 2.0f;
        return std::make_shared<MadeUpFeed> (signals, 2.0, "kick", juce::String(), "kick");
    }

    // A pad held through the bar under a voice: syllables of a buzz through
    // two formants that move, with a breath between them.
    Feed padAndVoice()
    {
        auto signals = std::make_shared<plugins::PreviewSignals>();
        signals->sampleRate = rate;
        const auto length = (size_t) (6.0 * rate);
        signals->input.resize (length);
        signals->overlay.resize (length);
        const double chord[] { 220.0, 261.63, 329.63, 440.0 };
        double padPhase[4] {}, voicePhase = 0.0;
        struct Resonator
        {
            double a = 0.0, b = 0.0;
            double run (double x, double hz, double width)
            {
                const auto g = std::tan (juce::MathConstants<double>::pi * hz / rate), k = width / hz;
                const auto v1 = (a + g * (x - b)) / (1.0 + g * (g + k)), v2 = b + g * v1;
                a = 2.0 * v1 - a;
                b = 2.0 * v2 - b;
                return k * v1;
            }
        } first, second;
        double padLow = 0.0;
        const auto beat = 60.0 / bpm;
        for (size_t i = 0; i < length; ++i)
        {
            const auto t = (double) i / rate;
            double pad = 0.0;
            for (int n = 0; n < 4; ++n)
            {
                padPhase[n] += chord[n] / rate;
                pad += 2.0 * (padPhase[n] - std::floor (padPhase[n])) - 1.0;
            }
            padLow += 0.45 * (pad * 0.1 - padLow);
            signals->input[i] = (float) padLow;

            const auto syllable = std::floor (t / beat);
            const auto into = std::fmod (t, beat) / beat;
            const auto loud = std::min (1.0, into * 12.0) * std::min (1.0, std::max (0.0, 0.72 - into) * 10.0);
            const double notes[] { 329.63, 392.0, 440.0, 392.0 };
            voicePhase += notes[(int) syllable % 4] * (1.0 + 0.008 * std::sin (t * 34.0)) / rate;
            const auto buzz = 2.0 * (voicePhase - std::floor (voicePhase)) - 1.0;
            const auto open = (int) syllable % 2 == 0;
            const auto voice = first.run (buzz, open ? 800.0 : 450.0, 120.0) + 0.6 * second.run (buzz, open ? 1400.0 : 2200.0, 180.0);
            signals->overlay[i] = (float) (voice * loud * 0.9);
        }
        signals->sidechain = signals->overlay;
        for (auto& x : signals->sidechain)
            x *= 2.0f;
        return std::make_shared<MadeUpFeed> (signals, 2.3, "voice", juce::String(), "voice");
    }

    // A sketch: the clash map over a multiband effect's bands, its crossovers
    // laid over the spectrogram, and over each how much it clashes there.
    class BandsOverSpectrogram : public juce::Component
    {
    public:
        BandsOverSpectrogram (std::shared_ptr<TableValues> v, Feed feed)
            : values (std::move (v)),
              spectrogram (std::move (feed), std::make_unique<plugins::KernelPreviewer<kernels::Ported<kernels::multiband::MultibandCompressor>>>())
        {
            spectrogram.update (values->values);
        }

        static constexpr int preferredHeight = 330;

        void paint (juce::Graphics& g) override
        {
            using K = kernels::multiband::MultibandCompressor;
            g.fillAll (juce::Colour (0xff1c1c20));
            const auto panel = getLocalBounds().toFloat().reduced (8.0f, 4.0f).withTrimmedTop (24.0f).withTrimmedBottom (16.0f);
            const auto xOf = [panel] (float hz) { return panel.getX() + panel.getWidth() * std::log (hz / 20.0f) / std::log (1000.0f); };
            spectrogram.paint (g, panel, xOf);
            SpectrogramPreview::paintFrequencyLabels (g, panel, xOf);

            const float edges[] { 20.0f, values->values[K::lowMidHz], values->values[K::midHighHz], 20000.0f };
            for (int band = 0; band < 3; ++band)
            {
                const auto over = juce::Rectangle<float>::leftTopRightBottom (xOf (edges[band]), panel.getY() - 24.0f, xOf (edges[band + 1]), panel.getY() - 3.0f)
                                      .reduced (1.0f, 0.0f);
                const auto clash = spectrogram.clashBetween (edges[band], edges[band + 1]);
                g.setColour (juce::Colour (0xff32323a));
                g.fillRoundedRectangle (over, 3.0f);
                auto bar = over.reduced (4.0f, 0.0f).removeFromBottom (3.0f);
                g.setColour (SpectrogramPreview::clashColour);
                g.fillRect (bar.withWidth (bar.getWidth() * clash));
                g.setColour (juce::Colour (0xffd8d8dc));
                g.setFont (uiFont (fonts::small, juce::Font::bold));
                g.drawText (juce::StringArray ("Low", "Mid", "High")[band], over, juce::Justification::centred);
                if (band == 0)
                    continue;
                const auto x = xOf (edges[band]);
                g.setColour (juce::Colours::white.withAlpha (0.8f));
                g.fillRect (juce::Rectangle<float> (1.5f, panel.getHeight()).withCentre ({ x, panel.getCentreY() }));
                g.fillRoundedRectangle (juce::Rectangle<float> (7.0f, 34.0f).withCentre ({ x, panel.getCentreY() }), 3.0f);
            }
        }

    private:
        std::shared_ptr<TableValues> values;
        SpectrogramPreview spectrogram;
    };

    std::unique_ptr<juce::Component> multibandOverSpectrogram (Feed feed)
    {
        using K = kernels::multiband::MultibandCompressor;
        auto values = std::make_shared<TableValues> (K::parameters);
        values->values[(size_t) K::parameterOf (0, K::ratio)] = 1.0f;
        WindowBody::Pictures pictures;
        pictures.push_back (previewed (std::make_unique<BandsOverSpectrogram> (values, feed), BandsOverSpectrogram::preferredHeight,
                                       feed, EffectPreviewKind::spectrum));
        return std::make_unique<WindowBody> (values, K::editorLayout, std::move (pictures), WindowBody::Rows { true, true, "Kick" });
    }

    // With the badge's call-out open, as a press on it leaves the window.
    std::unique_ptr<juce::Component> explained (std::unique_ptr<juce::Component> window)
    {
        for (auto* child : window->getChildren())
            if (auto* picture = dynamic_cast<PreviewedGraph*> (child))
            {
                picture->explainBadge();
                break;
            }
        return window;
    }

    // The song with the playhead in its second bar, the kick beside it or not.
    Feed song (bool withKick = true, double at = 2.0)
    {
        static const auto with = madeUpSong (12.0, true), without = madeUpSong (12.0, false);
        return std::make_shared<MadeUpFeed> (withKick ? with : without, at, withKick ? "kick" : "");
    }

    // The bass under a compressor the kick sets off, a track beside it or none.
    Feed duckedByKick (bool padBeside = false)
    {
        auto signals = std::make_shared<plugins::PreviewSignals> (*madeUpSong (12.0, true));
        signals->sidechain = signals->overlay;
        for (auto& x : signals->sidechain)
            x *= 2.0f;   // both its channels, as the wires sum them
        signals->overlay.clear();
        if (padBeside)
            for (size_t i = 0; i < signals->input.size(); ++i)
                signals->overlay.push_back (0.12f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * (double) i / rate));
        return std::make_shared<MadeUpFeed> (signals, 2.0, padBeside ? "pad" : "", juce::String(), "kick");
    }

    Feed nothing (const juce::String& why)  { return std::make_shared<MadeUpFeed> (nullptr, 0.0, "", why); }
    Feed silence()
    {
        auto signals = std::make_shared<plugins::PreviewSignals>();
        signals->sampleRate = rate;
        signals->input.resize ((size_t) (12.0 * rate));
        return std::make_shared<MadeUpFeed> (signals, 2.0, "");
    }
}

CARVE_STORY ("Effects", "Compressor window")
{
    story.add ("As tall as it wants", [] { return compressor (song()); });
    story.add ("Threshold held", [] { return compressor (song(), { .held = Held::threshold }); });
    story.add ("Attack held", [] { return compressor (song(), { .held = Held::attack }); });
    story.add ("Release held", [] { return compressor (song(), { .held = Held::release }); });
    story.add ("Levels zoomed in", [] { return compressor (song(), { .levelZoom = 0.4f }); });
    story.add ("Evening out the bass", [] { return compressor (song (false), { .thresholdDb = -18.0f }); });
    story.add ("The kick ducking it by sidechain", [] { return compressor (duckedByKick(), { .thresholdDb = -20.0f }); });
    story.add ("The kick ducking it, Sidechain turned down", []
               { return compressor (duckedByKick(), { .thresholdDb = -20.0f, .sidechainDb = -12.0f }); });
    story.add ("The kick ducking it, another track beside", []
               { return compressor (duckedByKick (true), { .thresholdDb = -20.0f }); });
    story.add ("On the kick, the attack letting the click through", []
               { return compressor (std::make_shared<MadeUpFeed> (kickAlone (12.0), 2.0, ""), { .thresholdDb = -20.0f, .ratio = 6.0f }); });
    story.add ("Rendering, nothing to show yet", [] { return compressor (nothing (TRANS ("Rendering the preview..."))); });
    story.add ("Rendering again", []
               { return compressor (std::make_shared<MadeUpFeed> (madeUpSong (12.0, true), 2.0, "kick", TRANS ("Rendering the preview..."))); });
    story.add ("Silence", [] { return compressor (silence()); });
    // Windows the screen cut short: the preview gives way, not the knobs.
    story.add ("Cut short, the knobs whole", [] { return compressor (song(), { .screen = { 0, 420 } }); });
}

CARVE_STORY ("Effects", "Bus Compressor window")
{
    story.add ("As tall as it wants", [] { return busCompressor (song()); });
    story.add ("Foresight off", [] { return off (busCompressor (song())); });
    story.add ("The badge explained", [] { return explained (busCompressor (song())); });
    story.add ("The badge explained, nothing to show yet", []
               { return explained (busCompressor (nothing (TRANS ("Rendering the preview...")))); });
    story.add ("Cut short, the knobs whole", [] { return busCompressor (song(), { 0, 400 }); });
}

CARVE_STORY ("Effects", "Limiter window")
{
    story.add ("As tall as it wants", [] { return limiter (song(), 9.0f); });
    story.add ("Hardly touching", [] { return limiter (song (false), 0.0f); });
    story.add ("Foresight off", [] { return off (limiter (song(), 9.0f)); });
    story.add ("Cut short, the knobs whole", [] { return limiter (song(), 9.0f, { 0, 360 }); });
}

CARVE_STORY ("Effects", "Multiband Compressor window")
{
    story.add ("Foresight off", [] { return off (multibandCompressor (song())); });
    story.add ("The kick ducking the low band", [] { return multibandCompressor (duckedByKick()); });
    story.add ("The mid band, hearing itself", [] { return multibandCompressor (duckedByKick(), 1); });
    story.add ("The high band, no sidechain", [] { return multibandCompressor (song (false), 2); });
    story.add ("Cut short, the knobs whole", [] { return multibandCompressor (duckedByKick(), 0, { 0, 560 }); });
    story.add ("Sketch: the bands over where they clash", [] { return multibandOverSpectrogram (bassAndKick()); });
}

CARVE_STORY ("Effects", "Multiband Limiter window")
{
    story.add ("The low band", [] { return multibandLimiter (song (false), 0); });
    story.add ("What comes out", [] { return multibandLimiter (song (false), 3); });
}

CARVE_STORY ("Effects", "EQ window")
{
    using P = EqualiserGraph::Part;
    story.add ("As tall as it wants", [] { return equaliser (song (false)); });
    story.add ("The kick over the bass", [] { return equaliser (song()); });
    story.add ("Band held", [] { return equaliser (song (false), { 1, P::strip }); });
    story.add ("Edge held for Q", [] { return equaliser (song (false), { 1, P::highEdge }); });
    story.add ("Low shelf held", [] { return equaliser (song (false), { 0, P::strip }); });
    story.add ("High shelf's edge held", [] { return equaliser (song (false), { 3, P::lowEdge }); });
    story.add ("Foresight off", [] { return off (equaliser (song())); });
    story.add ("The badge explained", [] { return explained (equaliser (song (false))); });
    story.add ("Handle on the curve held", [] { return equaliser (song (false), { 2, P::handle }); });
    story.add ("Rendering, nothing to show yet", [] { return equaliser (nothing (TRANS ("Rendering the preview..."))); });
    story.add ("Cut short, the knobs whole", [] { return equaliser (song(), {}, { 0, 480 }); });

    using E = Equaliser;
    const auto on = [] (int band) { return E::duckParameter (band, E::duckOn); };
    const auto range = [] (int band) { return E::duckParameter (band, E::duckRange); };
    story.add ("Clash, the kick and the bass", [] { return flatEqualiser (bassAndKick()); });
    story.add ("Clash, the low shelf ducks under the kick", [=]
               { return flatEqualiser (bassAndKick(), { { E::lowFreq, 100.0f }, { on (0), 1.0f }, { range (0), -12.0f } }, { 0, P::range }); });
    story.add ("Foresight off, a band ducks", [=]
               { return off (flatEqualiser (bassAndKick(), { { E::midFreq1, 58.0f }, { E::midQ1, 1.2f }, { on (1), 1.0f }, { range (1), -12.0f } })); });
    story.add ("Clash, a narrow band ducks under the kick", [=]
               { return flatEqualiser (bassAndKick(), { { E::midFreq1, 58.0f }, { E::midQ1, 1.2f }, { on (1), 1.0f }, { range (1), -12.0f } }, { 1, P::strip }); });
    story.add ("Clash, a voice over a pad", [] { return flatEqualiser (padAndVoice()); });
    story.add ("Clash, the pad ducks under the voice", [=]
               { return flatEqualiser (padAndVoice(), { { E::midFreq1, 440.0f }, { E::midQ1, 1.4f }, { on (1), 1.0f }, { range (1), -12.0f } }); });
    story.add ("Duck on, no track to duck under", [=] { return flatEqualiser (song (false), { { on (0), 1.0f } }); });
}
