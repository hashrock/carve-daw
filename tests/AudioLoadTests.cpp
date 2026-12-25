// The CPU load at the top of the window (src/app/AudioLoadView.h): what its
// figures are made of, and that it takes no room from what was there.

#include <catch2/catch_test_macros.hpp>

#include "app/AudioLoadView.h"
#include "app/TransportBar.h"
#include "ManualAudioDevice.h"

using namespace carve;
using namespace carve::app;

namespace
{
// Readings up to the next figure.
void takeFigure (AudioLoadReadout& readout, const AudioLoad& reading)
{
    while (! readout.take (reading)) {}
}

template <typename Type>
Type* childOf (juce::Component& parent)
{
    for (auto* child : parent.getChildren())
        if (auto* found = dynamic_cast<Type*> (child))
            return found;

    return nullptr;
}
} // namespace

TEST_CASE ("The load shown is the highest since the last figure", "[audio-load]")
{
    AudioLoadReadout readout;
    CHECK (readout.take ({ 0.1, 0 }));   // at once, rather than nothing for a while
    CHECK (readout.getPercent() == 10);

    CHECK_FALSE (readout.take ({ 0.75, 0 }));
    int readings = 1;
    while (! readout.take ({ 0.2, 0 }))
        ++readings;

    CHECK (readings + 1 == AudioLoadReadout::readingsPerFigure);
    CHECK (readout.getPercent() == 75);

    takeFigure (readout, { 0.2, 0 });
    CHECK (readout.getPercent() == 20);
}

TEST_CASE ("Dropouts are counted from when the load is first shown", "[audio-load]")
{
    AudioLoadReadout readout;
    takeFigure (readout, { 0.2, 7 });   // before anyone looked
    CHECK (readout.getDropouts() == 0);

    // One late block, counted by the driver and by JUCE.
    takeFigure (readout, { 1.0, 9 });
    CHECK (readout.getDropouts() == 1);
    takeFigure (readout, { 0.2, 9 });
    CHECK (readout.getDropouts() == 1);

    // Another device counts from zero.
    takeFigure (readout, { 0.2, 0 });
    CHECK (readout.getDropouts() == 1);
    takeFigure (readout, { 1.0, 1 });
    CHECK (readout.getDropouts() == 2);

    readout.clearDropouts();
    takeFigure (readout, { 0.2, 1 });
    CHECK (readout.getDropouts() == 0);
}

TEST_CASE ("With no room for both, the dropouts are shown rather than the load", "[audio-load]")
{
    AudioLoadView view;
    view.setSize (view.getIdealWidth(), AudioLoadView::preferredHeight);
    view.update ({ 0.5, 0 });
    for (int i = 0; i < AudioLoadReadout::readingsPerFigure; ++i)
        view.update ({ 0.5, 1 });

    CHECK (view.getText().contains ("50%"));
    CHECK (view.getText().contains ("1"));

    view.setSize (view.getIdealWidth() / 2, AudioLoadView::preferredHeight);
    CHECK_FALSE (view.getText().contains ("50%"));
    CHECK (view.getText().contains ("1"));
}

TEST_CASE ("What takes longer to make than to play is a dropout, on a real device manager", "[audio-load]")
{
    struct Slow : juce::AudioIODeviceCallback
    {
        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int, const juce::AudioIODeviceCallbackContext&) override
        {
            if (late)
                juce::Thread::sleep (20);
        }
        void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
        void audioDeviceStopped() override {}

        bool late = false;
    };

    test::ManualAudioDevices rig { 48000.0, 480 };   // 10 ms a block
    Slow slow;
    auto& devices = rig.getDeviceManager();
    devices.addAudioCallback (&slow);

    juce::AudioBuffer<float> block (2, 480);
    CHECK (audioLoadOf (devices).proportion < 0.01);

    AudioLoadReadout readout;
    readout.take (audioLoadOf (devices));
    slow.late = true;

    while (readout.getDropouts() == 0 && ! readout.take (audioLoadOf (devices)))
        rig.process (block);

    CHECK (readout.getDropouts() == 1);
    CHECK (readout.getPercent() == 100);
    devices.removeAudioCallback (&slow);
}

TEST_CASE ("The transport bar shows the load only while it is given one", "[audio-load]")
{
    juce::UndoManager undo;
    TransportBar bar { model::Song::create ("Untitled"), undo };

    for (const bool phone : { false, true })
        for (const int width : { 320, 362, 640, 768, 1200 })
        {
            if (phone != (width < 400))
                continue;

            INFO ("width " << width);
            bar.setAudioLoadSource ({});
            bar.setPhoneLayout (phone);
            bar.setSize (width, TransportBar::preferredHeight);
            bar.resized();

            auto* load = childOf<AudioLoadView> (bar);
            REQUIRE (load != nullptr);
            CHECK_FALSE (load->isVisible());

            bar.setAudioLoadSource ([] { return AudioLoad { 0.42, 0 }; });
            bar.update();
            CHECK (load->isVisible());
            CHECK (load->getText().contains ("42%"));
            CHECK (textFit::widthFor (load->getText(), load->getFont(), load->getWidth(), 0) == load->getWidth());
            CHECK (load->getHeight() == AudioLoadView::preferredHeight);
            CHECK (bar.getLocalBounds().contains (load->getBounds()));

            for (auto* other : bar.getChildren())
                if (other != load && other->isVisible())
                {
                    INFO ("over " << other->getTitle() << " " << other->getBounds().toString());
                    CHECK_FALSE (load->getBounds().intersects (other->getBounds()));
                }
        }
}
