// The mastering analyzer, on readings made up for the picture: as its window
// has it, and as a phone's tab does, where its panels go one under another.

#include <cmath>

#include "app/AnalyzerWindow.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;

namespace
{
    class AnalyzerHarness : public juce::Component
    {
    public:
        // `top`: how far a phone's is scrolled down.
        AnalyzerHarness (int width, int height, int top = 0) : scrolledTo (top)
        {
            auto& s = *shared;
            s.momentary = -13.1;
            s.shortTerm = -14.4;
            s.integrated = -15.2;
            s.range = 6.3;
            s.truePeak = -0.6;
            s.correlation = 0.62;
            s.balance = -0.08;
            s.samplePeak[0] = -3.2;
            s.samplePeak[1] = -4.1;

            for (size_t i = 0; i < s.ring[0].size(); ++i)
            {
                const auto t = (float) i / 48000.0f;
                const auto low = 0.4f * std::sin (t * 2.0f * juce::MathConstants<float>::pi * 80.0f);
                const auto high = 0.15f * std::sin (t * 2.0f * juce::MathConstants<float>::pi * 1300.0f);
                s.ring[0][i] = low + high;
                s.ring[1][i] = low - 0.6f * high;
            }

            for (size_t i = 0; i < s.history[0].size(); ++i)
            {
                s.history[0][i] = -15.0f + 4.0f * std::sin ((float) i * 0.09f);
                s.history[1][i] = -15.0f + 2.0f * std::sin ((float) i * 0.05f);
            }

            addAndMakeVisible (scroller);
            setSize (width, height);
        }

        void resized() override
        {
            scroller.setBounds (getLocalBounds());
            scroller.setViewPosition (0, scrolledTo);
        }

    private:
        const int scrolledTo;
        static constexpr const char* key = "playground analyzer";
        std::shared_ptr<plugins::MasterAnalyzerKernel::Shared> shared = plugins::LiveShared::obtain<plugins::MasterAnalyzerKernel> (key);
        plugins::MasterAnalyzer analyzer { key };
        AnalyzerComponent component { analyzer, nullptr };
        AnalyzerScroller scroller { component };
    };
}

CARVE_STORY ("Windows", "Analyzer")
{
    story.add ("Window", [] { return std::make_unique<AnalyzerHarness> (980, 620); });
    story.add ("Phone", [] { return std::make_unique<AnalyzerHarness> (375, 620); });
    story.add ("Phone, scrolled", [] { return std::make_unique<AnalyzerHarness> (375, 620, 10000); });
}
