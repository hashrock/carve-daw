// The Bus Compressor's curve beside its knobs, and the Foresight badge's
// call-out. See src/app/InstrumentFxPanels.h and src/app/EffectPreviewGraphs.h.

#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "app/EffectPreviewGraphs.h"
#include "app/EffectWindowLayout.h"
#include "app/InstrumentFxPanels.h"
#include "playground/StandInCompressor.h"

using namespace carve;

namespace
{
    juce::MouseEvent eventOn (juce::Component& on, juce::Point<float> at, juce::Point<float> down)
    {
        return { juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &on, &on, {}, down, {}, 1, at != down };
    }

    void drag (juce::Component& on, juce::Point<float> from, juce::Point<float> to)
    {
        on.mouseDown (eventOn (on, from, from));
        on.mouseDrag (eventOn (on, to, from));
        on.mouseUp (eventOn (on, to, from));
    }

    juce::CallOutBox* callOutIn (juce::Component& window)
    {
        for (auto* child : window.getChildren())
            if (auto* box = dynamic_cast<juce::CallOutBox*> (child); box != nullptr && box->isVisible())
                return box;
        return nullptr;
    }

    void pump()  { juce::MessageManager::getInstance()->runDispatchLoopUntil (30); }
}

TEST_CASE ("The curve beside the Bus Compressor's knobs sets the threshold and the ratio", "[bus-compressor-window]")
{
    playground::FakeCompressor bus (true, -24.0f, 4.0f, -6.0f);
    app::CompressorCurve<playground::FakeCompressor> curve (bus, [] { return true; });
    const auto bounds = app::besideBounds ({ 0, 0, app::compressorCurveWidth, 130 }, 130);
    curve.setSize (bounds.getWidth(), bounds.getHeight());

    // As the curve lays its axes out: 6 pixels in, 48 dB each way.
    const auto plot = curve.getLocalBounds().toFloat().reduced (6.0f);
    const auto at = [&] (float in, float out)
    {
        return juce::Point<float> (plot.getRight() + plot.getWidth() * in / 48.0f,
                                   plot.getY() - plot.getHeight() * out / 48.0f);
    };

    drag (curve, at (-24.0f, -24.0f), at (-12.0f, -12.0f));
    CHECK (std::abs (bus.compThreshold->getCurrentValue() + 12.0f) < 0.6f);
    CHECK (std::abs (bus.compRatio->getCurrentValue() - 4.0f) < 0.01f);

    // At 0 dB in: 12 dB over, let out as 6, is 2:1.
    const auto out = plugins::fx::BusCompressor::outputDb (0.0f, bus.compThreshold->getCurrentValue(), 4.0f);
    drag (curve, at (0.0f, out), at (0.0f, -6.0f));
    CHECK (std::abs (bus.compRatio->getCurrentValue() - 2.0f) < 0.15f);
    CHECK (std::abs (bus.compThreshold->getCurrentValue() + 12.0f) < 0.6f);
}

TEST_CASE ("A press on the Foresight badge explains it, and closing it by the badge leaves it closed", "[bus-compressor-window]")
{
    juce::Component window;
    window.setSize (540, 400);
    app::ForesightBadge badge (plugins::EffectPreviewKind::dynamics);
    window.addAndMakeVisible (badge);
    badge.setBounds (440, 4, 92, 20);
    const juce::Point<float> middle (40.0f, 10.0f);

    // Grey, with nothing to show: it still says why.
    badge.mouseDown (eventOn (badge, middle, middle));
    badge.mouseUp (eventOn (badge, middle, middle));
    auto* box = callOutIn (window);
    REQUIRE (box != nullptr);
    CHECK (window.getLocalBounds().contains (box->getBounds()));
    const auto words = [&] { return box->getChildComponent (0)->getTitle(); };
    CHECK (words() == badge.getTooltip());

    // A render that ends under it: the words follow.
    const auto before = words();
    badge.setShowing (true);
    CHECK (words() != before);
    CHECK (words() == badge.getTooltip());

    // A press anywhere else goes to the modal box, which closes.
    box->dismiss();
    pump();
    CHECK (callOutIn (window) == nullptr);

    // The release of the press that closed it, with no press of its own.
    badge.mouseUp (eventOn (badge, middle, middle));
    CHECK (callOutIn (window) == nullptr);
}
