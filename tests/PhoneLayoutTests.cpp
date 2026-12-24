// A phone's one window (src/app/PhoneLayout.h): which widths get it, and that
// the view and the transport stay apart with the sheet up or down.

#include <catch2/catch_test_macros.hpp>

#include "app/PhoneLayout.h"

using namespace carve;
using app::PaneSlide;
using app::PhoneLayout;

namespace
{
const juce::Rectangle<int> screen { 0, 0, 362, 779 };   // an iPhone's 390 x 844 inside its margins

PhoneLayout layOut (const PaneSlide& details, juce::Rectangle<int> area = screen)
{
    return PhoneLayout::layOut ({ .area = area, .topBarHeight = 52, .details = details });
}
} // namespace

TEST_CASE ("Only a touch screen as narrow as a phone gets the phone's layout", "[phone]")
{
    CHECK (PhoneLayout::appliesTo (320, true));
    CHECK (PhoneLayout::appliesTo (440, true));
    CHECK (! PhoneLayout::appliesTo (716, true));    // an iPad mini upright, inside its margins
    CHECK (! PhoneLayout::appliesTo (362, false));   // a Mac's window, however small
    CHECK (! PhoneLayout::appliesTo (0, true));      // not laid out yet
}

TEST_CASE ("A phone's bars and view fill the screen without overlapping", "[phone]")
{
    const auto places = layOut (PaneSlide (false));

    CHECK (places.topBar.getY() == screen.getY());
    CHECK (places.view.getY() == places.topBar.getBottom());
    CHECK (places.transport.getY() == places.view.getBottom());
    CHECK (places.transport.getBottom() == screen.getBottom());

    for (const auto& r : { places.topBar, places.view, places.transport })
        CHECK (r.getWidth() == screen.getWidth());
}

TEST_CASE ("An open window leaves its tabs and the transport in sight", "[phone]")
{
    const PaneSlide details (false);
    const auto places = PhoneLayout::layOut ({ .area = screen, .topBarHeight = 52, .tabsHeight = 44, .details = details });

    CHECK (places.tabs == screen.withHeight (44));
    CHECK (places.window.getY() == places.tabs.getBottom());
    CHECK (places.window.getBottom() == places.transport.getY());
    CHECK (places.topBar.getY() == places.tabs.getBottom());   // the song's own, under the window
    CHECK (places.view.getY() == places.topBar.getBottom());
}

TEST_CASE ("Pattern / Song has its row on a phone whichever tab is up", "[phone]")
{
    constexpr int row = 48;
    const PaneSlide details (false);

    for (const bool windowUp : { false, true })
    {
        const auto places = PhoneLayout::layOut ({ .area = screen, .topBarHeight = 52, .tabsHeight = 44, .modeRowHeight = row,
                                                   .windowUp = windowUp, .details = details });
        CHECK (places.modeRow.getWidth() == screen.getWidth());
        CHECK (places.modeRow.getHeight() == row);
        CHECK (places.modeRow.getY() == (windowUp ? places.tabs : places.topBar).getBottom());

        // Right over what is up.
        CHECK (places.modeRow.getBottom() == (windowUp ? places.window : places.view).getY());
        CHECK (places.window.getBottom() == places.transport.getY());
    }
}

TEST_CASE ("The sheet stops above the transport and leaves some of the view in sight", "[phone]")
{
    for (const auto height : { 779, 520 })   // and a small phone's
    {
        const auto places = layOut (PaneSlide (true), screen.withHeight (height));
        CHECK (places.sheet.getBottom() == places.transport.getY());
        CHECK (places.sheet.getY() > places.view.getY());
    }

    // Put away it is all behind the transport.
    const auto away = layOut (PaneSlide (false));
    CHECK (away.sheet.getY() == away.transport.getY());

    // On its way it keeps its size, so its contents are not squeezed.
    PaneSlide slide (false);
    slide.setOpen (true, true, 0.0);
    slide.advance (PaneSlide::fullMs / 4.0);
    const auto moving = layOut (slide);
    CHECK (moving.sheet.getHeight() == layOut (PaneSlide (true)).sheet.getHeight());
    CHECK (moving.sheet.getY() < moving.transport.getY());
    CHECK (moving.sheet.getBottom() > moving.transport.getY());
}
