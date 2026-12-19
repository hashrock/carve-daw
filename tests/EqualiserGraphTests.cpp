// The EQ's picture held and dragged (app/EqualiserGraph.h), on parameters
// bound to a song's tree and its UndoManager as the window's are: what a
// drag on the curve and on the spectrogram changes, and that it is one undo.

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <vector>

#include "app/EffectWindowLayout.h"
#include "app/EqualiserGraph.h"
#include "kernels/effects/Equaliser.h"
#include "plugins/Parameter.h"

using namespace carve;
using Kernel = kernels::effects::Equaliser;

namespace
{
    // Tracks to show beside it; the one it hears kept as the song keeps it.
    class Feed : public app::EffectPreviewFeed
    {
    public:
        Feed (juce::ValueTree s, juce::UndoManager& um) : state (std::move (s)), undo (um) {}

        std::shared_ptr<const plugins::PreviewSignals> getSignals() const override  { return nullptr; }
        int getGeneration() const override  { return 0; }
        double getPlayheadSeconds() const override  { return 0.0; }
        std::vector<std::pair<juce::String, juce::String>> getTracks() const override  { return { { "kick", "Kick" }, { "pad", "Pad" }, { "self", "Self" } }; }
        juce::String getOverlay() const override  { return overlay; }
        void setOverlay (const juce::String& id) override  { overlay = id; }
        juce::String getSidechainSource() const override  { return state["source"].toString(); }
        bool canHaveSidechain() const override  { return true; }
        bool setSidechainSource (const juce::String& id, bool ownUndoStep) override
        {
            if (id == "self")
                return false;
            if (ownUndoStep)
                undo.beginNewTransaction();
            if (id.isEmpty())
                state.removeProperty ("source", &undo);
            else
                state.setProperty ("source", id, &undo);
            return true;
        }
        juce::String getStatus() const override  { return {}; }
        double beatAt (double s) const override  { return s * 2.0; }
        double secondsAt (double b) const override  { return b * 0.5; }
        Bar barAt (double b) const override  { return { (int) (b / 4.0), std::floor (b / 4.0) * 4.0, 4.0 }; }

    private:
        juce::ValueTree state;
        juce::UndoManager& undo;
        juce::String overlay;
    };

    struct Window
    {
        juce::ValueTree state { "PLUGIN" };
        juce::UndoManager undo;
        std::vector<std::shared_ptr<plugins::Parameter>> parameters;
        std::shared_ptr<Feed> feed = std::make_shared<Feed> (state, undo);
        std::unique_ptr<app::EqualiserGraph> graph;

        // `ducking`: opened on a song where Mid 1 already ducks, under
        // nothing, beside the kick.
        explicit Window (bool ducking = false)
        {
            app::EqualiserSettings settings;
            for (const auto& info : Kernel::parameters)
            {
                auto p = std::make_shared<plugins::Parameter> (info, juce::ValueTree ("PLUGIN"));
                p->bindTo (state, &undo);
                parameters.push_back (std::move (p));
            }
            const auto handle = [this] (size_t i)
            {
                auto p = parameters[i];
                app::PreviewHandle h;
                h.minimum = p->getValueRange().getStart();
                h.maximum = p->getValueRange().getEnd();
                h.value = [p] { return p->getCurrentValue(); };
                h.setValue = [p] (float v) { p->setParameter (v); };
                h.beginGesture = [p] { p->parameterChangeGestureBegin(); };
                h.endGesture = [p] { p->parameterChangeGestureEnd(); };
                h.valueText = [p] { return p->getCurrentValueAsString(); };
                return h;
            };
            for (size_t i = 0; i < settings.bands.size(); ++i)
                settings.bands[i] = { handle (i * 3), handle (i * 3 + 1), handle (i * 3 + 2),
                                      handle ((size_t) Kernel::duckParameter ((int) i, Kernel::duckOn)),
                                      handle ((size_t) Kernel::duckParameter ((int) i, Kernel::duckRange)) };
            settings.feed = feed;
            settings.values = [this]
            {
                std::vector<float> values;
                for (const auto& p : parameters)
                    values.push_back (p->getCurrentValue());
                return values;
            };
            settings.sampleRate = [] { return 48000.0; };

            if (ducking)
            {
                parameters[(size_t) Kernel::duckParameter (1, Kernel::duckOn)]->setParameter (1.0f);
                undo.clearUndoHistory();
                feed->setOverlay ("kick");
            }
            graph = std::make_unique<app::EqualiserGraph> (std::move (settings));
            // A spectrogram of nothing: its place, with the strips over it.
            graph->setSpectrogram (std::make_unique<app::SpectrogramPreview> (nullptr, nullptr));
            graph->setSize (650, app::EqualiserGraph::preferredHeight);
        }

        float get (int i) const  { return parameters[(size_t) i]->getCurrentValue(); }

        juce::MouseEvent event (juce::Point<float> at, juce::Point<float> down, int clicks = 1) const
        {
            return { juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                     0.0f, 0.0f, 0.0f, 0.0f, 0.0f, graph.get(), graph.get(), {}, down, {}, clicks, at != down };
        }

        // In several moves, as a hand's is.
        void drag (juce::Point<float> from, juce::Point<float> by)
        {
            graph->mouseDown (event (from, from));
            for (int i = 1; i <= 5; ++i)
                graph->mouseDrag (event (from + by * ((float) i / 5.0f), from));
            graph->mouseUp (event (from + by, from));
        }

        // As the picture lays its axis out: 8 pixels in from either side.
        float xOf (double hz) const  { return 8.0f + 634.0f * (float) (std::log (hz / 20.0) / std::log (1000.0)); }
        static constexpr float onSpectrogram = 400.0f, onZeroLine = 89.0f;
    };
}

TEST_CASE ("A drag on an EQ band's strip turns its frequency and gain as one undo", "[eq-graph]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    Window w;
    const auto before = w.state.createCopy();

    // Taken hold of off its centre, it goes by as much as the pointer does.
    const auto hz = w.get (Kernel::midFreq1);
    w.drag ({ w.xOf (hz) - 20.0f, Window::onSpectrogram }, { w.xOf (500.0) - w.xOf (hz), -30.0f });
    CHECK (std::abs (w.get (Kernel::midFreq1) - 500.0f) < 5.0f);
    CHECK (w.get (Kernel::midGain1) > 3.0f);
    CHECK (juce::exactlyEqual (w.get (Kernel::midQ1), 0.5f));
    CHECK (juce::exactlyEqual (w.get (Kernel::lowFreq), 80.0f));

    CHECK (w.undo.undo());
    CHECK (w.state.isEquivalentTo (before));
    CHECK_FALSE (w.undo.canUndo());
}

TEST_CASE ("A drag on the EQ's handle does the same as one on its strip", "[eq-graph]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    Window onCurve, onStrip;
    const auto x = onCurve.xOf (3000.0);
    onCurve.drag ({ x, Window::onZeroLine }, { -60.0f, 25.0f });
    onStrip.drag ({ x, Window::onSpectrogram }, { -60.0f, 25.0f });
    CHECK (onCurve.get (Kernel::midGain1) < -2.0f);
    CHECK (onCurve.state.isEquivalentTo (onStrip.state));
    CHECK (onCurve.undo.undo());
    CHECK_FALSE (onCurve.undo.canUndo());
}

TEST_CASE ("A strip's edge dragged is the band's Q, and nothing else", "[eq-graph]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    Window w;
    // Mid 1 alone, away from the others, narrow enough for both its edges to
    // be on the plot.
    w.parameters[Kernel::midFreq1]->setParameter (600.0f);
    w.parameters[Kernel::midQ1]->setParameter (1.0f);
    w.undo.clearUndoHistory();

    const auto edge = app::eqBandEdges (600.0, 1.0, 48000.0).second;
    const auto wider = app::eqBandEdges (600.0, 0.6, 48000.0).second;
    w.drag ({ w.xOf (edge), Window::onSpectrogram }, { w.xOf (wider) - w.xOf (edge), 40.0f });
    CHECK (std::abs (w.get (Kernel::midQ1) - 0.6f) < 0.01f);
    CHECK (std::abs (w.get (Kernel::midFreq1) - 600.0f) < 0.01f);
    CHECK (juce::exactlyEqual (w.get (Kernel::midGain1), 0.0f));
    CHECK (w.undo.undo());
    CHECK (std::abs (w.get (Kernel::midQ1) - 1.0f) < 0.001f);
    CHECK_FALSE (w.undo.canUndo());

    // Past the centre is as narrow as it goes.
    w.drag ({ w.xOf (edge), Window::onSpectrogram }, { -200.0f, 0.0f });
    CHECK (juce::exactlyEqual (w.get (Kernel::midQ1), Kernel::maxQ));
}

TEST_CASE ("A double-click flattens an EQ band, and the hand still down does not bring it back", "[eq-graph]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    Window w;
    w.parameters[Kernel::midGain1]->setParameter (9.0f);
    w.parameters[Kernel::midQ1]->setParameter (2.0f);
    w.undo.clearUndoHistory();

    const juce::Point<float> at { w.xOf (3000.0), Window::onSpectrogram };
    w.graph->mouseDown (w.event (at, at, 2));
    w.graph->mouseDoubleClick (w.event (at, at, 2));
    w.graph->mouseDrag (w.event (at.translated (1.0f, 1.0f), at, 2));
    w.graph->mouseUp (w.event (at, at, 2));
    CHECK (juce::exactlyEqual (w.get (Kernel::midGain1), 0.0f));
    CHECK (w.undo.undo());
    CHECK (juce::exactlyEqual (w.get (Kernel::midGain1), 9.0f));
}

namespace
{
    // The switch under the band's number, at the top of the spectrogram.
    juce::Point<float> duckSwitchOf (const Window& w, int band)
    {
        return { w.xOf (w.get (band * 3)), 226.0f };
    }

    void press (Window& w, juce::Point<float> at)
    {
        w.graph->mouseDown (w.event (at, at));
        w.graph->mouseUp (w.event (at, at));
    }

    // As the window's timer would.
    void tick (Window& w)  { juce::ignoreUnused (w); juce::Thread::sleep (60); juce::Timer::callPendingTimersSynchronously(); }
}

TEST_CASE ("Duck pressed on an EQ band has it duck under the track beside it, as one undo", "[eq-graph]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    Window w;
    const auto before = w.state.createCopy();
    const auto on = Kernel::duckParameter (1, Kernel::duckOn);

    // Only looking: the song is not touched.
    w.feed->setOverlay ("kick");
    tick (w);
    CHECK (w.state.isEquivalentTo (before));
    CHECK_FALSE (w.undo.canUndo());

    press (w, duckSwitchOf (w, 1));
    CHECK (w.get (on) >= 0.5f);
    CHECK (w.feed->getSidechainSource() == "kick");
    CHECK (juce::exactlyEqual (w.get (Kernel::midFreq1), 3000.0f));

    CHECK (w.undo.undo());
    CHECK (w.state.isEquivalentTo (before));
    CHECK_FALSE (w.undo.canUndo());
    CHECK (w.undo.redo());
    CHECK (w.feed->getSidechainSource() == "kick");
}

TEST_CASE ("While an EQ band ducks, the track beside it and the one it hears are one", "[eq-graph]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    Window w;
    w.feed->setOverlay ("kick");
    press (w, duckSwitchOf (w, 1));
    const auto tickUntil = [&w] (auto&& done) { for (int i = 0; i < 100 && ! done(); ++i) tick (w); return done(); };

    w.feed->setOverlay ("pad");
    CHECK (tickUntil ([&] { return w.feed->getSidechainSource() == "pad"; }));

    // Undone, the picture goes back with the song rather than the other way.
    CHECK (w.undo.undo());
    CHECK (tickUntil ([&] { return w.feed->getOverlay() == "kick"; }));
    CHECK (w.feed->getSidechainSource() == "kick");
    CHECK (w.undo.canRedo());

    // One it may not hear does not stay picked.
    w.feed->setOverlay ("self");
    CHECK (tickUntil ([&] { return w.feed->getOverlay() == "kick"; }));
    CHECK (w.feed->getSidechainSource() == "kick");
}

TEST_CASE ("The handle under a ducking EQ band is how far down it goes", "[eq-graph]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    Window w;
    press (w, duckSwitchOf (w, 1));
    const auto range = Kernel::duckParameter (1, Kernel::duckRange);
    const auto perDb = (Window::onZeroLine - 6.0f) / Kernel::maxGain;
    const auto was = w.get (range);
    w.drag ({ w.xOf (3000.0), Window::onZeroLine - was * perDb }, { 30.0f, 6.0f * perDb });
    CHECK (std::abs (w.get (range) - (was - 6.0f)) < 0.6f);
    CHECK (juce::exactlyEqual (w.get (Kernel::midFreq1), 3000.0f));
    CHECK (juce::exactlyEqual (w.get (Kernel::midGain1), 0.0f));
    CHECK (w.undo.undo());
    CHECK (juce::exactlyEqual (w.get (range), was));
}

TEST_CASE ("A track picked for an EQ band to duck under stays undone, and a window opened changes nothing", "[eq-graph]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    const auto ticks = [] (Window& w) { for (int i = 0; i < 10; ++i) tick (w); };
    {
        // Ducking first, the track after: two steps.
        Window w;
        press (w, duckSwitchOf (w, 1));
        ticks (w);
        w.feed->setOverlay ("kick");
        ticks (w);
        CHECK (w.feed->getSidechainSource() == "kick");
        CHECK (w.undo.undo());
        ticks (w);
        CHECK (w.feed->getSidechainSource().isEmpty());
        CHECK (w.feed->getOverlay().isEmpty());
        CHECK (w.undo.canRedo());
    }
    {
        // Opened beside a track on a band that ducks under none.
        Window w (true);
        ticks (w);
        CHECK (w.feed->getSidechainSource().isEmpty());
        CHECK_FALSE (w.undo.canUndo());
    }
    {
        // Switched on from the knobs' side, with a track beside it.
        Window w;
        w.feed->setOverlay ("kick");
        ticks (w);
        w.parameters[(size_t) Kernel::duckParameter (1, Kernel::duckOn)]->setParameter (1.0f);
        ticks (w);
        CHECK (w.feed->getSidechainSource() == "kick");
    }
}
