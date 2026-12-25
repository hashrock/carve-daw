// The export dialog where there is less room than it asks for: a small phone.
// What it is for is on screen whatever the size -- the buttons, and how the
// export went -- and the rest is scrolled to.

#include <catch2/catch_test_macros.hpp>

#include "MessagePump.h"
#include "PortraitDevice.h"
#include "app/ExportComponent.h"
#include "app/WindowHost.h"

using namespace carve;

namespace
{
template <typename Type>
Type* findIn (juce::Component& in, const std::function<bool (Type&)>& wanted)
{
    for (auto* child : in.getChildren())
    {
        if (auto* found = dynamic_cast<Type*> (child); found != nullptr && found->isVisible() && wanted (*found))
            return found;

        if (auto* found = findIn<Type> (*child, wanted))
            return found;
    }

    return nullptr;
}

juce::TextButton* button (juce::Component& in, const juce::String& words)
{
    return findIn<juce::TextButton> (in, [&words] (juce::TextButton& b) { return b.getButtonText() == words; });
}

// A phone, where the app's windows are under tabs and given their size: with
// no host the dialog goes back to the size it wants.
struct Phone final : app::WindowHost
{
    explicit Phone (juce::Point<int> size)
    {
        app::windowHost() = this;
        screen.setSize (size.x, size.y);
        screen.setVisible (true);
    }

    ~Phone() override  { app::windowHost() = before; }

    void show (juce::Component& c)
    {
        screen.addAndMakeVisible (c);
        c.setBounds (screen.getLocalBounds());
    }

    void adopt (juce::DocumentWindow&) override {}
    void show (juce::DocumentWindow*) override {}
    void setCoversScreen (juce::DocumentWindow&, bool) override {}
    bool coversScreen (const juce::DocumentWindow&) const override  { return false; }

    app::WindowHost* const before = app::windowHost();
    juce::Component screen;
};

struct Dialog
{
    model::Song song = model::Song::create ("Small");

    Dialog()
    {
        auto synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
        auto pattern = synth.createPattern (nullptr, 4.0);
        pattern.addNote (0.0, 1.0, 60, 100, nullptr);
        song.getPlaylist().addClip (synth, pattern, 0.0, nullptr);
        dialog.setOnAddPictures ([] (juce::Rectangle<int>) {});
        dialog.setOnQuickVideo ([] {});
        dialog.setSong (song);
        dialog.setVisible (true);
    }

    // On screen, not under anything, at the size it is meant to be.
    void checkInSight (juce::Component* c, int width, int height)
    {
        REQUIRE (c != nullptr);
        const auto bounds = dialog.getLocalArea (c, c->getLocalBounds());
        INFO (bounds.toString());
        CHECK (dialog.getLocalBounds().contains (bounds));
        CHECK (bounds.getWidth() >= width);
        CHECK (bounds.getHeight() >= height);
        CHECK (dialog.getComponentAt (bounds.getCentre()) == c);
    }

    void checkButtons (const juce::String& closing)
    {
        checkInSight (button (dialog, TRANS ("Export...")), 90, 24);
        checkInSight (button (dialog, closing), 70, 24);
        test::checkNothingOverlaps (dialog);
    }

    app::ExportComponent dialog { song, false };
};

const std::initializer_list<juce::Point<int>> smallScreens { { 320, 380 }, { 320, 460 }, { 375, 480 }, { 568, 240 } };
}

TEST_CASE ("Export and Close are on a small phone's screen, and the choices scroll", "[export-dialog]")
{
    for (const auto screen : smallScreens)
    {
        INFO (screen.x << " x " << screen.y);
        Phone phone (screen);
        Dialog d;
        phone.show (d.dialog);
        d.checkButtons (TRANS ("Close"));

        auto* scroll = findIn<juce::Viewport> (d.dialog, [] (juce::Viewport&) { return true; });
        REQUIRE (scroll != nullptr);
        auto& form = *scroll->getViewedComponent();
        CHECK (form.getWidth() <= scroll->getMaximumVisibleWidth());
        CHECK (form.getHeight() > scroll->getMaximumVisibleHeight());
        CHECK (scroll->getMaximumVisibleHeight() > 100);
        test::checkNothingOverlaps (form);

        // The way to a video is among them, and is reached.
        scroll->setViewPosition (0, 10000);
        auto* last = findIn<juce::Label> (form, [&form] (juce::Label& l) { return l.getBottom() > form.getHeight() - 10; });
        REQUIRE (last != nullptr);
        CHECK (d.dialog.getLocalBounds().contains (d.dialog.getLocalArea (last, last->getLocalBounds())));
        CHECK (button (form, TRANS ("Quick Video...")) != nullptr);
    }

    // In a window of its own there is nothing to scroll.
    Dialog d;
    d.dialog.setSize (app::ExportComponent::preferredWidth, d.dialog.getWantedHeight());
    d.checkButtons (TRANS ("Close"));
    auto* scroll = findIn<juce::Viewport> (d.dialog, [] (juce::Viewport&) { return true; });
    REQUIRE (scroll != nullptr);
    CHECK (scroll->getViewHeight() == scroll->getHeight());
    CHECK (scroll->getViewedComponent()->getHeight() <= scroll->getHeight());
}

TEST_CASE ("How an export went is said in full on a small phone", "[export-dialog]")
{
    for (const auto screen : smallScreens)
    {
        INFO (screen.x << " x " << screen.y);
        Phone phone (screen);
        Dialog d;
        phone.show (d.dialog);

        const juce::TemporaryFile file (".wav");
        d.dialog.renderTo (file.getFile());

        if (d.dialog.isRendering())
            d.checkButtons (TRANS ("Cancel"));

        for (const auto end = juce::Time::getMillisecondCounter() + 60000; d.dialog.isRendering() && juce::Time::getMillisecondCounter() < end;)
        {
            test::deliverMessages();
            juce::Thread::sleep (5);
        }

        REQUIRE_FALSE (d.dialog.isRendering());
        CHECK (d.dialog.getWidth() == screen.x);
        CHECK (d.dialog.getHeight() == screen.y);
        d.checkButtons (TRANS ("Close"));

        const auto name = file.getFile().getFileName();
        auto* said = findIn<juce::Label> (d.dialog, [&name] (juce::Label& l) { return l.getText().contains (name); });
        d.checkInSight (said, 150, 20);

        juce::AttributedString words (said->getText());
        words.setFont (said->getFont());
        juce::TextLayout layout;
        layout.createLayout (words, (float) said->getBorderSize().subtractedFrom (said->getLocalBounds()).getWidth());
        CHECK (layout.getHeight() <= (float) said->getHeight());
    }
}
