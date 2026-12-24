// The panes beside the playlist (src/app/SongPanes.h): how they come and go,
// where everything is while they do, and the button each has to put it away.

#include <cmath>

#include <catch2/catch_test_macros.hpp>

#include "app/AppSettings.h"
#include "app/DetailsPane.h"
#include "app/SampleBrowser.h"
#include "app/SongPanes.h"

using namespace carve;
using app::PaneSlide;
using app::SongPanes;

namespace
{
constexpr int browserWidth = app::SampleBrowser::preferredWidth;

SongPanes layOut (int width, const PaneSlide& browser, const PaneSlide& details, bool touch = false)
{
    return SongPanes::layOut ({ .area = { 0, 50, width, 600 }, .browser = browser, .details = details,
                                .stripWidth = 400, .stripHeight = 40, .touch = touch });
}

app::IconButton& buttonWith (juce::Component& parent, app::Icon icon)
{
    for (auto* child : parent.getChildren())
        if (auto* button = dynamic_cast<app::IconButton*> (child); button != nullptr && button->getIcon() == icon)
            return *button;

    FAIL ("no such button");
    throw std::logic_error ("unreachable");
}
} // namespace

TEST_CASE ("A pane slides there and back, and turns round where it is", "[panes]")
{
    PaneSlide slide (false);
    CHECK (! slide.isPresent());

    slide.setOpen (true, true, 1000.0);
    CHECK (slide.isOpen());
    CHECK (slide.isPresent());
    CHECK (slide.getAmount() == 0.0f);

    auto last = 0.0f;
    for (double t = 1010.0; t < 1000.0 + PaneSlide::fullMs; t += 10.0)
    {
        CHECK (slide.advance (t));
        CHECK (slide.getAmount() > last);
        CHECK (slide.getAmount() < 1.0f);
        last = slide.getAmount();
    }

    CHECK (! slide.advance (1000.0 + PaneSlide::fullMs));
    CHECK (slide.getAmount() == 1.0f);

    // Pressed again part of the way: from there, without a jump, and it is
    // there until it has gone.
    slide.setOpen (false, true, 2000.0);
    slide.advance (2050.0);
    const auto part = slide.getAmount();
    slide.setOpen (true, true, 2050.0);
    CHECK (std::abs (slide.getAmount() - part) < 1.0e-5f);
    slide.setOpen (false, true, 2050.0);
    CHECK (std::abs (slide.getAmount() - part) < 1.0e-5f);
    CHECK (slide.isPresent());
    CHECK (! slide.advance (2050.0 + PaneSlide::fullMs));
    CHECK (slide.getAmount() == 0.0f);
    CHECK (! slide.isPresent());

    // Without movement it is there at once, on its way or not.
    slide.setOpen (true, true, 3000.0);
    slide.setOpen (true, false, 3001.0);
    CHECK (slide.getAmount() == 1.0f);
    CHECK (! slide.isMoving());
    slide.setOpen (false, false, 3002.0);
    CHECK (slide.getAmount() == 0.0f);
}

TEST_CASE ("The playlist has what the panes leave, all the way through", "[panes]")
{
    for (const int width : { 700, 1000, 1320 })
        for (const bool closing : { false, true })
        {
            PaneSlide browser (closing), details (true);
            browser.setOpen (! closing, true, 0.0);
            const auto atStart = layOut (width, browser, details);

            for (double t = 0.0; t < PaneSlide::fullMs; t += 7.0)
            {
                browser.advance (t);
                const auto panes = layOut (width, browser, details);

                // Edge to edge: nothing between, nothing over another.
                CHECK (panes.browser.getRight() == panes.playlist.getX());
                CHECK (panes.playlist.getRight() == panes.details.getX());
                CHECK (panes.details.getRight() == width);
                CHECK (panes.browser.getWidth() == browserWidth);

                // The strip keeps to its place until the pane is there.
                CHECK (panes.stripInToolbar == atStart.stripInToolbar);
                CHECK (panes.playlist.getY() == atStart.playlist.getY());
                if (panes.stripInToolbar)
                    CHECK (panes.playlist.contains (panes.strip));
            }
        }

    // Both away: all of it.
    const PaneSlide away (false);
    CHECK (layOut (1320, away, away).playlist == juce::Rectangle<int> (0, 50, 1320, 600));
}

TEST_CASE ("On a narrow touch screen the details slide over the playlist", "[panes]")
{
    const PaneSlide away (false), out (true);

    // Held sideways: a column beside the browser. Upright: a drawer, which
    // takes nothing from the playlist and leaves its toolbar clear.
    CHECK (! layOut (1180, out, out, true).detailsAreDrawer);

    const auto drawer = layOut (760, away, out, true);
    CHECK (drawer.detailsAreDrawer);
    CHECK (drawer.playlist == layOut (760, away, away, true).playlist);
    CHECK (drawer.details.getRight() == 760);
    CHECK (drawer.details.getY() == drawer.playlist.getY() + app::toolStrip::height);
    CHECK (layOut (760, away, away, true).details.getX() == 760);

    // The desktop has no drawer: its window is as wide as its user likes.
    CHECK (! layOut (760, out, out, false).detailsAreDrawer);
}

TEST_CASE ("Each pane's button puts it away", "[panes][browser]")
{
    juce::Component clip, track;
    app::DetailsPane details (clip, track);
    details.setSize (SongPanes::detailsWidth, 400);
    int put = 0;
    details.onPutAway = [&put] { ++put; };

    auto& button = buttonWith (details, app::Icon::putAwayRight);
    button.onClick();
    CHECK (put == 1);

    // Where it is whichever is shown, and over neither.
    details.show (app::DetailsPane::Shows::track);
    CHECK (track.isVisible());
    CHECK (! clip.isVisible());
    CHECK (track.getY() >= button.getBottom());
    details.show (app::DetailsPane::Shows::clip);
    CHECK (clip.isVisible());
    CHECK (! track.isVisible());
    CHECK (clip.getBounds() == track.getBounds());

    const auto before = app::AppSettings::getFolder();
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("carve-panes-test", {});
    REQUIRE (folder.createDirectory());
    app::AppSettings::useFolder (folder);
    {
        juce::AudioDeviceManager devices;
        app::SampleBrowser browser (devices);
        browser.setSize (browserWidth, 400);
        browser.onPutAway = [&put] { ++put; };
        buttonWith (browser, app::Icon::putAwayLeft).onClick();
        CHECK (put == 2);
    }
    app::AppSettings::useFolder (before);
    folder.deleteRecursively();
}

TEST_CASE ("An open window has the playlist's place and leaves the transport in sight", "[panes]")
{
    for (const auto width : { 1180, 820 })   // an iPad held sideways, and upright
        for (const bool open : { false, true })
        {
            const auto panes = layOut (width, PaneSlide (open), PaneSlide (open), true);
            CHECK (panes.window.getWidth() == panes.playlist.getWidth());
            CHECK (panes.window.getBottom() == panes.playlist.getBottom());
            CHECK (panes.window.getY() >= panes.strip.getBottom());
            CHECK (! panes.window.intersects (panes.strip));
            CHECK (! panes.window.intersects (panes.browser));
        }
}

TEST_CASE ("Pattern / Song has its row between the transport and what is up", "[panes]")
{
    constexpr int row = 48;
    bool inToolbar = false, onItsOwn = false;

    for (const auto width : { 1348, 1180, 820, 716 })
        for (const bool open : { false, true })
        {
            const PaneSlide browser (open), details (open);
            const auto panes = SongPanes::layOut ({ .area = { 0, 50, width, 600 }, .browser = browser, .details = details,
                                                    .stripWidth = 800, .stripHeight = 48, .modeRowHeight = row, .touch = true });
            (panes.stripInToolbar ? inToolbar : onItsOwn) = true;

            CHECK (panes.modeRow.getHeight() == row);
            CHECK (panes.modeRow.getY() == panes.strip.getBottom());
            CHECK (panes.window.getY() >= panes.modeRow.getBottom());
            CHECK (panes.modeRow.getWidth() == (panes.stripInToolbar ? panes.playlist.getWidth() : width));

            if (! panes.stripInToolbar)
                CHECK (panes.playlist.getY() == panes.modeRow.getBottom());
        }

    CHECK (inToolbar);
    CHECK (onItsOwn);
}
