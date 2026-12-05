// Small parts that are drawn rather than laid out: the Carve mark, the break
// slicer's play-mode glyphs, the touch bar's action pads, and the plot with
// handles the recorded instruments' editors draw with.

#include "app/ActionBar.h"
#include "app/CarveLogo.h"
#include "app/InstrumentGraphs.h"
#include "app/PlayModeGlyphs.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;
using carve::playground::Gallery;

namespace
{
    class LogoView : public juce::Component
    {
    public:
        LogoView (juce::Colour ink, int size, juce::Colour background = juce::Colours::transparentBlack)
            : logo (createCarveLogo (ink)), fill (background)
        {
            setSize (size, size);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (fill);

            if (logo != nullptr)
                logo->drawWithin (g, getLocalBounds().toFloat(), juce::RectanglePlacement::centred, 1.0f);
        }

    private:
        std::unique_ptr<juce::Drawable> logo;
        juce::Colour fill;
    };
}

CARVE_STORY ("Parts", "CarveLogo")
{
    story.add ("Sizes", []
    {
        auto gallery = std::make_unique<Gallery>();

        for (auto size : { 16, 24, 32, 64, 128 })
            gallery->add (std::make_unique<LogoView> (juce::Colour (0xffe6e6ea), size), juce::String (size));

        return gallery;
    });

    story.add ("Colours", []
    {
        auto gallery = std::make_unique<Gallery>();
        gallery->add (std::make_unique<LogoView> (juce::Colour (0xffe6e6ea), 64), "menu");
        gallery->add (std::make_unique<LogoView> (juce::Colour (0xffe0a24f), 64), "accent");
        gallery->add (std::make_unique<LogoView> (juce::Colours::black, 64, juce::Colours::white), "on white");
        return gallery;
    });
}

namespace
{
    std::unique_ptr<playmode::GlyphButton> glyph (const juce::String& name, playmode::GlyphButton::Drawer draw,
                                                 bool on, bool enabled = true)
    {
        auto b = std::make_unique<playmode::GlyphButton> (name, std::move (draw));
        b->setToggleState (on, juce::dontSendNotification);
        b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe08a3c));   // as PlayModeBar styles it
        b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        b->setEnabled (enabled);
        b->setSize (40, 28);
        return b;
    }
}

CARVE_STORY ("Parts", "PlayModeGlyphs")
{
    using Mode = model::Note::PlayMode;
    using Dynamics = model::Note::RollDynamics;

    const auto modes = [] (bool on, bool enabled, bool ramped)
    {
        return [on, enabled, ramped]
        {
            auto gallery = std::make_unique<Gallery>();
            const std::pair<Mode, const char*> all[] = {
                { Mode::forward, "forward" }, { Mode::reverse, "reverse" }, { Mode::tapeStop, "tape stop" },
                { Mode::fadeIn, "fade in" }, { Mode::fadeOut, "fade out" }, { Mode::buzz, "buzz" },
            };

            for (auto [mode, name] : all)
                gallery->add (glyph (name, [mode, ramped] (juce::Graphics& g, juce::Rectangle<float> box, juce::Colour ink)
                                     { playmode::drawGlyph (g, mode, box, ramped, ink); }, on, enabled),
                              name);

            for (auto [dynamics, name] : { std::pair (Dynamics::flat, "flat"), std::pair (Dynamics::crescendo, "cresc."),
                                           std::pair (Dynamics::decrescendo, "decresc.") })
                gallery->add (glyph (name, [dynamics] (juce::Graphics& g, juce::Rectangle<float> box, juce::Colour ink)
                                     { playmode::drawDynamicsGlyph (g, dynamics, box, ink); }, on, enabled),
                              name);

            return gallery;
        };
    };

    story.add ("Off", modes (false, true, false));
    story.add ("On", modes (true, true, false));
    story.add ("Ramped", modes (false, true, true));
    story.add ("Disabled", modes (false, false, false));
}

CARVE_STORY ("Parts", "ActionPad")
{
    using Glyph = ActionPad::Glyph;

    story.add ("Pads", []
    {
        auto gallery = std::make_unique<Gallery>();
        // In the colours the bars give them (ActionPad::editColour and the
        // rest), not a colour each: that read as a second colour scheme.
        const std::tuple<Glyph, juce::Colour, const char*> all[] = {
            { Glyph::move, ActionPad::editColour, "move" }, { Glyph::stretch, ActionPad::editColour, "stretch" },
            { Glyph::duplicate, ActionPad::editColour, "duplicate" }, { Glyph::remove, ActionPad::deleteColour, "remove" },
            { Glyph::done, ActionPad::doneColour, "done" }, { Glyph::open, ActionPad::editColour, "open" },
        };

        for (auto [g, colour, name] : all)
        {
            auto pad = std::make_unique<ActionPad> (g, colour);
            pad->setSize (44, 44);   // before it is added: the gallery lays out at its size then
            gallery->add (std::move (pad), name);
        }

        return gallery;
    });
}

namespace
{
    // An ADSR-ish envelope with three handles, as an instrument editor would
    // subclass HandleGraph: enough to show the plot, the guides and the
    // handles in their states.
    class EnvelopeGraph : public graphs::HandleGraph
    {
    public:
        EnvelopeGraph (float attackIn, float bodyIn, float noiseIn, bool hollowIn)
            : attack (attackIn), body (bodyIn), noise (noiseIn), hollow (hollowIn)
        {
        }

        void paintPlot (juce::Graphics& g, juce::Rectangle<float> plot) override
        {
            g.setColour (juce::Colour (graphs::colours::plot));
            g.fillRect (plot);
            graphs::drawGuide (g, { plot.getX(), plot.getY() + plot.getHeight() * 0.25f,
                                    plot.getRight(), plot.getY() + plot.getHeight() * 0.25f }, "0 dB");
            graphs::drawGuide (g, { plot.getX() + plot.getWidth() * 0.5f, plot.getY(),
                                    plot.getX() + plot.getWidth() * 0.5f, plot.getBottom() }, "200 ms");

            juce::Path p;
            p.startNewSubPath (plot.getBottomLeft());

            for (auto& h : getHandles())
                p.lineTo (h.position);

            p.lineTo (plot.getBottomRight());
            g.setColour (juce::Colour (graphs::colours::accent).withAlpha (0.25f));
            g.fillPath (p);
            g.setColour (juce::Colour (graphs::colours::accent));
            g.strokePath (p, juce::PathStrokeType (1.5f));
        }

        std::vector<Handle> getHandles() override
        {
            const auto plot = getPlotArea().reduced (8.0f);
            const auto at = [plot] (float x, float y) { return juce::Point<float> (plot.getX() + plot.getWidth() * x,
                                                                                  plot.getBottom() - plot.getHeight() * y); };
            return {
                { at (0.1f, attack), juce::Colour (graphs::colours::accent), "Attack", graphs::signedValue (attack * 12 - 6, 1, " dB"), hollow },
                { at (0.4f, body), juce::Colour (graphs::colours::teal), "Body", graphs::signedValue (body * 12 - 6, 1, " dB"), hollow },
                { at (0.8f, noise), juce::Colour (graphs::colours::rose), "Noise", graphs::signedValue (noise * 12 - 6, 1, " dB"), false },
            };
        }

        void dragHandle (int, juce::Point<float>, juce::Point<float>) override {}

    private:
        float attack, body, noise;
        bool hollow;
    };

    class GraphPanel : public juce::Component
    {
    public:
        GraphPanel (const juce::String& titleIn, std::unique_ptr<graphs::HandleGraph> g, int w, int h)
            : title (titleIn), graph (std::move (g))
        {
            addAndMakeVisible (*graph);
            setSize (w, h);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (graphs::colours::background));
            graphs::drawPanel (g, getLocalBounds().reduced (4), title);
        }

        void resized() override
        {
            graph->setBounds (getLocalBounds().reduced (4).withTrimmedTop (graphs::panelTitleHeight).reduced (8, 4));
        }

    private:
        juce::String title;
        std::unique_ptr<graphs::HandleGraph> graph;
    };
}

CARVE_STORY ("Parts", "HandleGraph")
{
    story.add ("Envelope", [] { return std::make_unique<GraphPanel> ("Kick", std::make_unique<EnvelopeGraph> (0.9f, 0.6f, 0.2f, false), 360, 200); });
    story.add ("As recorded (hollow)", [] { return std::make_unique<GraphPanel> ("Snare", std::make_unique<EnvelopeGraph> (0.75f, 0.75f, 0.5f, true), 360, 200); });
    story.add ("Extremes", [] { return std::make_unique<GraphPanel> ("Tom", std::make_unique<EnvelopeGraph> (1.0f, 0.0f, 1.0f, false), 360, 200); });
    story.add ("Tiny", [] { return std::make_unique<GraphPanel> ("Hat", std::make_unique<EnvelopeGraph> (0.9f, 0.6f, 0.2f, false), 160, 90); });
    story.add ("Wide", [] { return std::make_unique<GraphPanel> ("A very long panel title that does not fit", std::make_unique<EnvelopeGraph> (0.9f, 0.6f, 0.2f, false), 900, 160); });
}
