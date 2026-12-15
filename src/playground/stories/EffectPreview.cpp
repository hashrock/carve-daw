// The look-ahead preview's pictures (app/EffectPreviewGraphs.h): a
// compressor's levels and gain reduction over the half bar at the playhead
// (128 bpm in 4/4, so a kick on every beat), and its detail view compared
// with settings pinned before a knob move; the spectra an EQ is drawn over,
// and its spectrogram. The song is made up -- a bass on every beat and a
// kick under it -- and so are the effects: a plain peak compressor and a
// high-pass, standing in for the kernels the app runs (the playground does
// not link carve-core).

#include <cmath>
#include <optional>
#include <utility>

#include "app/EffectPreviewGraphs.h"
#include "app/EffectWindowLayout.h"
#include "app/LayoutPage.h"
#include "kernels/compressor/Compressor.h"
#include "app/Fonts.h"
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
        MadeUpFeed (std::shared_ptr<const plugins::PreviewSignals> s, double at, juce::String overlayId, juce::String why = {})
            : signals (std::move (s)), playhead (at), overlay (std::move (overlayId)), status (std::move (why)) {}

        std::shared_ptr<const plugins::PreviewSignals> getSignals() const override  { return signals; }
        int getGeneration() const override  { return 1; }
        double getPlayheadSeconds() const override  { return playhead; }
        std::vector<std::pair<juce::String, juce::String>> getTracks() const override
        {
            return { { "bass", "Bass" }, { "kick", "Kick" }, { "pad", "Pad" } };
        }
        juce::String getOverlay() const override  { return overlay; }
        void setOverlay (const juce::String& id) override  { overlay = id; sendChangeMessage(); }
        juce::String getSidechainSource() const override  { return {}; }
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
        juce::String overlay, status;
    };

    // Parameter 0: the threshold in dB; 1: the ratio; 2 and 3, if given,
    // the attack and the release in ms. Else a 3 ms attack, so the gain
    // reduction has a shape to show at a transient.
    class PeakCompressor final : public plugins::EffectPreviewer
    {
    public:
        void prepare (double sampleRate, int, std::span<const float>) override
        {
            rate = sampleRate;
            attack = (float) std::exp (-1.0 / (0.003 * sampleRate));
            release = (float) std::exp (-1.0 / (0.12 * sampleRate));
            envelope = 0.0f;
        }

        float process (std::span<const float> p, float* left, float* right, const float*, int n, double) override
        {
            if (p.size() >= 4)
            {
                attack = (float) std::exp (-1.0 / (std::max (0.01f, p[2]) * 0.001 * rate));
                release = (float) std::exp (-1.0 / (std::max (0.01f, p[3]) * 0.001 * rate));
            }
            float most = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const auto x = std::abs (left[i]);
                envelope = x + (x > envelope ? attack : release) * (envelope - x);
                const auto over = 20.0f * std::log10 (std::max (envelope, 1.0e-6f)) - p[0];
                const auto gainDb = over > 0.0f ? -over * (1.0f - 1.0f / p[1]) : 0.0f;
                most = std::min (most, gainDb);
                const auto gain = std::pow (10.0f, gainDb / 20.0f);
                left[i] *= gain;
                right[i] *= gain;
            }
            return most;
        }

    private:
        double rate = 44100.0;
        float attack = 0.0f, release = 0.0f, envelope = 0.0f;
    };

    // Parameter 0: the cutoff in Hz.
    class HighPass final : public plugins::EffectPreviewer
    {
    public:
        void prepare (double sampleRate, int, std::span<const float>) override  { fs = sampleRate; l = r = lx = rx = 0.0f; }

        float process (std::span<const float> p, float* left, float* right, const float*, int n, double) override
        {
            const auto a = (float) std::exp (-2.0 * juce::MathConstants<double>::pi * p[0] / fs);
            for (int i = 0; i < n; ++i)
            {
                l = a * (l + left[i] - lx);
                lx = left[i];
                left[i] = l;
                r = a * (r + right[i] - rx);
                rx = right[i];
                right[i] = r;
            }
            return 0.0f;
        }

    private:
        double fs = 44100.0;
        float l = 0.0f, r = 0.0f, lx = 0.0f, rx = 0.0f;
    };

    std::unique_ptr<juce::Component> dynamics (std::shared_ptr<EffectPreviewFeed> feed, float thresholdDb, float ratio)
    {
        auto graph = std::make_unique<DynamicsPreviewGraph> ([thresholdDb, ratio] { return std::vector<float> { thresholdDb, ratio }; },
                                                             feed, std::make_unique<PeakCompressor>());
        auto previewed = std::make_unique<PreviewedGraph> (std::move (graph), feed);
        previewed->setSize (520, previewed->getPreferredHeight (DynamicsPreviewGraph::preferredHeight));
        return previewed;
    }

    // The detail view, compared with `before` (threshold, ratio) pinned and
    // then turned to `now`; `zoom`, if set, the stretch shown (song seconds).
    std::unique_ptr<juce::Component> detailed (std::shared_ptr<EffectPreviewFeed> feed, std::vector<float> before,
                                             std::vector<float> now, std::optional<std::pair<double, double>> zoom = {})
    {
        auto values = std::make_shared<std::vector<float>> (std::move (before));
        auto graph = std::make_unique<DynamicsPreviewGraph> ([values] { return *values; }, feed, std::make_unique<PeakCompressor>());
        graph->setPreviewMode (1);
        graph->pin (true);
        *values = std::move (now);
        if (zoom)
            graph->showDetail (zoom->first, zoom->second);
        auto previewed = std::make_unique<PreviewedGraph> (std::move (graph), feed);
        previewed->setSize (520, previewed->getPreferredHeight (DynamicsPreviewGraph::detailHeight));
        return previewed;
    }

    // The EQ's picture without the EQ: its log axis and the spectra under
    // it, or the spectrogram under its plot.
    class SpectrumView : public juce::Component, public PreviewModes, private juce::Timer
    {
    public:
        SpectrumView (std::shared_ptr<EffectPreviewFeed> feed, float cutoff, SpectrumPreview::Mode mode)
            : spectrum (std::move (feed), std::make_unique<HighPass>()), values { cutoff }
        {
            spectrum.setMode (mode);
            spectrum.update (values);
            startTimerHz (10);
        }

        static constexpr int plotHeight = 168;

        std::vector<Mode> getPreviewModes() const override
        {
            return { { "spectrum", TRANS ("Spectrum"), plotHeight },
                     { "spectrogram", TRANS ("Spectrogram"), plotHeight + SpectrumPreview::spectrogramHeight } };
        }
        juce::String getPreviewModeSetting() const override  { return {}; }
        int getPreviewMode() const override  { return spectrum.getMode() == SpectrumPreview::Mode::spectrogram ? 1 : 0; }
        void setPreviewMode (int mode) override
        {
            spectrum.setMode (mode == 1 ? SpectrumPreview::Mode::spectrogram : SpectrumPreview::Mode::spectrum);
            spectrum.update (values);
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1c1c20));
            const auto area = getLocalBounds().withHeight (plotHeight).toFloat().reduced (8.0f, 6.0f).withTrimmedBottom (16.0f);
            const auto hzToX = [area] (float hz)
            { return area.getX() + area.getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f); };
            g.setColour (juce::Colour (0xff32323a));
            for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
                g.drawVerticalLine ((int) hzToX (hz), area.getY(), area.getBottom());
            if (spectrum.getMode() == SpectrumPreview::Mode::spectrum)
                spectrum.paint (g, area, hzToX);
            else
                spectrum.paintSpectrogram (g, getLocalBounds().toFloat().withTrimmedTop ((float) plotHeight - 6.0f).reduced (8.0f, 0.0f),
                                           hzToX);
            // The EQ's curve, as the high-pass's would be: flat over its cutoff.
            juce::Path curve;
            for (auto x = area.getX(); x <= area.getRight(); x += 2.0f)
            {
                const auto hz = 20.0f * std::pow (1000.0f, (x - area.getX()) / area.getWidth());
                const auto db = -10.0f * std::log10 (1.0f + std::pow (values[0] / hz, 2.0f));
                const auto y = area.getCentreY() - area.getHeight() * 0.5f * juce::jlimit (-1.0f, 1.0f, db / 18.0f);
                // A path's first point starts it (Path::isEmpty stays true
                // until a line is added).
                if (juce::exactlyEqual (x, area.getX()))
                    curve.startNewSubPath (x, y);
                else
                    curve.lineTo (x, y);
            }
            g.setColour (juce::Colour (0xffe0a24f));
            g.strokePath (curve, juce::PathStrokeType (1.6f));
            SpectrumPreview::paintFrequencyLabels (g, area, hzToX);
        }

    private:
        void timerCallback() override
        {
            if (spectrum.update (values))
                repaint();
        }

        SpectrumPreview spectrum;
        std::vector<float> values;
    };

    std::unique_ptr<juce::Component> spectra (std::shared_ptr<EffectPreviewFeed> feed, float cutoff,
                                              SpectrumPreview::Mode mode = SpectrumPreview::Mode::spectrum)
    {
        auto previewed = std::make_unique<PreviewedGraph> (std::make_unique<SpectrumView> (feed, cutoff, mode), feed);
        previewed->setSize (520, previewed->getPreferredHeight (SpectrumView::plotHeight));
        return previewed;
    }
}

namespace
{
    namespace C = kernels::compressor;

    // The compressor's settings, kept here in its own table's units: the
    // knobs, the handles and the preview all read and write these.
    class CompressorValues : public LayoutParameters
    {
    public:
        CompressorValues()
        {
            for (const auto& p : C::Compressor::parameters)
                values.push_back (p.defaultValue);
        }

        bool isAvailable() const override  { return true; }
        std::shared_ptr<KnobParameter> getKnob (int index) override  { return std::make_shared<Knob> (*this, (size_t) index); }
        float getValue (int index) const override  { return values[(size_t) index]; }
        void setValue (int index, float value) override  { values[(size_t) index] = value; }

        // What PeakCompressor reads: threshold and ratio, attack, release.
        std::vector<float> forPreview() const
        {
            const auto inverse = values[C::Compressor::ratio];
            return { juce::Decibels::gainToDecibels (values[C::Compressor::threshold]),
                     inverse > 0.001f ? 1.0f / inverse : 100.0f, values[C::Compressor::attack], values[C::Compressor::release] };
        }

        // As createEffectGraph builds them on the effect's parameters.
        PreviewHandle handle (int index, bool asGain)
        {
            const auto& info = C::Compressor::parameters[(size_t) index];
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
            Knob (CompressorValues& o, size_t i) : owner (o), index (i) {}
            float getNormalisedValue() const override  { return range().convertTo0to1 (owner.values[index]); }
            void setNormalisedValue (float v) override  { owner.values[index] = range().convertFrom0to1 (v); }
            std::optional<float> getNormalisedDefault() const override  { return range().convertTo0to1 (info().defaultValue); }
            bool isBipolar() const override  { return info().start < 0.0f && info().end > 0.0f; }
            juce::String getValueText() const override  { return info().toText (owner.values[index]); }

        private:
            const kernels::ParameterInfo& info() const  { return C::Compressor::parameters[index]; }
            juce::NormalisableRange<float> range() const  { return kernels::knobRangeOf (info()); }
            CompressorValues& owner;
            size_t index;
        };
    };

    // The compressor's window below its title bar, as EffectParameterWindow
    // lays it out: the preset strip and the sidechain picker (stand-ins),
    // the preview with its handles, the reduction row, the knobs. `height`
    // less than it wants is a window the iPad's screen cut short.
    class CompressorWindowBody : public juce::Component
    {
    public:
        CompressorWindowBody (std::shared_ptr<EffectPreviewFeed> feed, float thresholdDb, int height,
                              DynamicsPreviewGraph::Grab held, float levelZoom = 1.0f)
            : values (std::make_shared<CompressorValues>()),
              page (C::Compressor::editorLayout, values)
        {
            values->values[C::Compressor::threshold] = juce::Decibels::decibelsToGain (thresholdDb);
            values->values[C::Compressor::ratio] = 0.25f;
            values->values[C::Compressor::attack] = 10.0f;

            auto graph = std::make_unique<DynamicsPreviewGraph> ([v = values] { return v->forPreview(); }, feed,
                                                                 std::make_unique<PeakCompressor>());
            DynamicsHandles handles;
            handles.threshold = values->handle (C::Compressor::threshold, true);
            handles.attack = values->handle (C::Compressor::attack, false);
            handles.release = values->handle (C::Compressor::release, false);
            graph->setHandles (std::move (handles));
            graph->showHover (held);
            graph->zoomLevels (levelZoom);
            preview = std::make_unique<PreviewedGraph> (std::move (graph), feed);
            graphHeight = preview->getPreferredHeight (DynamicsPreviewGraph::preferredHeight);

            addAndMakeVisible (*preview);
            addAndMakeVisible (page);
            sidechain.addItem ("Sidechain: none", 1);
            sidechain.setSelectedId (1);
            addAndMakeVisible (sidechain);

            // Without the transfer curve, as the window has it (the preview
            // is its picture): the page's first band comes out empty.
            const auto width = std::max (320, page.getPreferredWidth());
            setSize (width, height > 0 ? height : wantedHeight());
        }

        int wantedHeight() const  { return presetHeight + sidechainHeight + graphHeight + meterHeight + page.getPreferredHeight(); }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff232327));
            g.setColour (juce::Colour (0xff2c2c32));
            g.fillRect (getLocalBounds().removeFromTop (presetHeight));
            g.setColour (juce::Colour (0xffd8d8dc));
            g.setFont (uiFont (fonts::small));
            g.drawText ("Reduction", meterRow.reduced (6, 0), juce::Justification::centredLeft);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            area.removeFromTop (presetHeight);
            sidechain.setBounds (area.removeFromTop (sidechainHeight).reduced (6, 3));
            const auto room = area.getHeight() - meterHeight - page.getPreferredHeight();
            preview->setBounds (area.removeFromTop (fittedGraphHeight (graphHeight, room, 120)));
            meterRow = area.removeFromTop (meterHeight);
            page.setBounds (area.withHeight (page.getPreferredHeight()));
        }

    private:
        static constexpr int presetHeight = 24, sidechainHeight = 28, meterHeight = 26;

        std::shared_ptr<CompressorValues> values;
        // Without graphs: getGraph says no, so the transfer curve's box is left out.
        LayoutPage page;
        std::unique_ptr<PreviewedGraph> preview;
        juce::ComboBox sidechain;
        juce::Rectangle<int> meterRow;
        int graphHeight = 0;
    };
}

CARVE_STORY ("Effects", "Compressor window")
{
    using G = DynamicsPreviewGraph::Grab;
    const auto withKick = madeUpSong (12.0, true);
    const auto feed = [withKick] { return std::make_shared<MadeUpFeed> (withKick, 2.0, "kick"); };
    story.add ("As tall as it wants", [feed] { return std::make_unique<CompressorWindowBody> (feed(), -24.0f, 0, G::none); });
    story.add ("Threshold held", [feed] { return std::make_unique<CompressorWindowBody> (feed(), -24.0f, 0, G::threshold); });
    story.add ("Attack held", [feed] { return std::make_unique<CompressorWindowBody> (feed(), -24.0f, 0, G::attack); });
    story.add ("Release held", [feed] { return std::make_unique<CompressorWindowBody> (feed(), -24.0f, 0, G::release); });
    story.add ("Levels zoomed in", [feed] { return std::make_unique<CompressorWindowBody> (feed(), -24.0f, 0, G::none, 0.4f); });
    // A window the iPad's screen cut 120 px short: the preview gives way.
    story.add ("Cut short, the knobs whole", [feed] { return std::make_unique<CompressorWindowBody> (feed(), -24.0f, 330, G::none); });
}

CARVE_STORY ("Effects", "Look-ahead preview")
{
    const auto song = madeUpSong (12.0, false);
    const auto withKick = madeUpSong (12.0, true);
    story.add ("Compressor, evening out the bass", [song]
               { return dynamics (std::make_shared<MadeUpFeed> (song, 2.0, ""), -18.0f, 4.0f); });
    story.add ("Compressor, the kick beside it", [withKick]
               { return dynamics (std::make_shared<MadeUpFeed> (withKick, 2.0, "kick"), -24.0f, 8.0f); });
    story.add ("Compressor on the kick, the attack letting the click through", []
               { return dynamics (std::make_shared<MadeUpFeed> (kickAlone (12.0), 2.0, ""), -20.0f, 6.0f); });
    story.add ("Limiter-like, hardly touching", [song]
               { return dynamics (std::make_shared<MadeUpFeed> (song, 2.0, ""), -3.0f, 20.0f); });
    story.add ("Rendering", []
               { return dynamics (std::make_shared<MadeUpFeed> (nullptr, 0.0, "", TRANS ("Rendering the preview...")),
                                  -18.0f, 4.0f); });
    story.add ("EQ spectra, the kick under the bass", [withKick]
               { return spectra (std::make_shared<MadeUpFeed> (withKick, 2.0, "kick"), 90.0f); });
    story.add ("EQ spectrum on the off-beat's louder note", [withKick]
               { return spectra (std::make_shared<MadeUpFeed> (withKick, 2.7, "kick"), 90.0f); });
    story.add ("EQ spectrogram, a high-pass at 200 Hz on the bass", [song]
               { return spectra (std::make_shared<MadeUpFeed> (song, 2.3, ""), 200.0f, SpectrumPreview::Mode::spectrogram); });
    story.add ("EQ spectrogram, the kick over the bass", [withKick]
               { return spectra (std::make_shared<MadeUpFeed> (withKick, 2.3, "kick"), 60.0f, SpectrumPreview::Mode::spectrogram); });
    story.add ("Compressor detail, harder than the pinned settings", [song]
               { return detailed (std::make_shared<MadeUpFeed> (song, 2.0, ""), { -12.0f, 2.0f }, { -24.0f, 8.0f }); });
    story.add ("Compressor detail, zoomed in on a kick", []
               {
                   return detailed (std::make_shared<MadeUpFeed> (kickAlone (12.0), 2.0, ""), { -20.0f, 2.0f }, { -20.0f, 6.0f },
                                  std::pair { 1.86, 2.06 });
               });
}
