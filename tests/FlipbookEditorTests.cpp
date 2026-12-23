// The Flipbook editor over a file of its own, as the app's New Flipbook opens
// it: what makes it save, and whose speed it plays at.

#include <catch2/catch_test_macros.hpp>

#include "app/FlipbookEditor.h"

using carve::app::FlipbookEditor;
using carve::app::Icon;
using carve::app::IconButton;
using carve::visual::Flipbook;

namespace
{
struct Opened
{
    explicit Opened (const Flipbook& book = {})
    {
        REQUIRE (book.save (temp.getFile()));
        editor = std::make_unique<FlipbookEditor> (*Flipbook::load (temp.getFile()), temp.getFile());
        editor->onSaved = [this] (const juce::File&) { ++saves; };
    }

    std::optional<int> savedRate() const
    {
        const auto book = Flipbook::load (temp.getFile());
        REQUIRE (book);
        return book->getFrameRate();
    }

    juce::TemporaryFile temp { Flipbook::fileExtension };
    std::unique_ptr<FlipbookEditor> editor;
    int saves = 0;
};

IconButton& buttonWith (juce::Component& editor, Icon icon)
{
    for (auto* child : editor.getChildren())
        if (auto* button = dynamic_cast<IconButton*> (child); button != nullptr && button->getIcon() == icon)
            return *button;

    FAIL ("no such button");
    throw std::logic_error ("unreachable");
}
} // namespace

TEST_CASE ("Turning the onion skin on and off saves nothing", "[flipbook]")
{
    Opened o;
    auto& onion = buttonWith (*o.editor, Icon::onionSkin);
    onion.setToggleState (false, juce::sendNotificationSync);
    onion.setToggleState (true, juce::sendNotificationSync);
    CHECK (o.editor->saveNow());
    CHECK (o.saves == 0);

    // The same call with something changed does save: the count counts.
    o.editor->setFrameRate (8);
    CHECK (o.editor->saveNow());
    CHECK (o.saves == 1);
}

TEST_CASE ("The speed chosen in the Flipbook editor is kept in the file", "[flipbook]")
{
    Opened o;
    CHECK (o.editor->getFrameSeconds() == 1.0 / 12.0);

    o.editor->setFrameRate (24);
    CHECK (o.editor->getFrameSeconds() == 1.0 / 24.0);
    CHECK (o.editor->saveNow());
    CHECK (o.savedRate() == 24);

    // An undo step like any other.
    buttonWith (*o.editor, Icon::undo).onClick();
    CHECK (o.editor->getFrameSeconds() == 1.0 / 12.0);
    CHECK (o.editor->saveNow());
    CHECK (! o.savedRate());
}

TEST_CASE ("A clip's Speed goes before the flipbook's own", "[flipbook]")
{
    Flipbook book;
    book.setFrameRate (15);
    Opened o (book);
    std::optional<double> clip;
    o.editor->getClipFrameSeconds = [&clip] { return clip; };
    CHECK (o.editor->getFrameSeconds() == 1.0 / 15.0);

    // A clip placed while the editor is open: it decides, and the choice is
    // not there to make.
    clip = 0.25;
    CHECK (o.editor->getFrameSeconds() == 0.25);
    o.editor->setFrameRate (24);
    CHECK (o.editor->saveNow());
    CHECK (o.savedRate() == 15);

    clip.reset();
    CHECK (o.editor->getFrameSeconds() == 1.0 / 15.0);
    o.editor.reset();
}

TEST_CASE ("Placing a flipbook in the song saves it first", "[flipbook]")
{
    Opened o;
    std::optional<int> rateWhenPlaced;
    o.editor->onPlaceInSong = [&] (const juce::File& file)
    {
        CHECK (file == o.temp.getFile());
        rateWhenPlaced = o.savedRate();
        return juce::String ("Placed");
    };

    o.editor->setFrameRate (24);
    o.editor->placeInSong();
    CHECK (rateWhenPlaced == 24);
}

TEST_CASE ("What is copied keeps its colour in a flipbook with another palette", "[flipbook]")
{
    // Red is the thirtieth colour of one, and the fifth of the other.
    Flipbook::Palette colours;

    for (int i = 0; i < 30; ++i)
        colours.push_back (juce::Colour ((juce::uint8) 0, (juce::uint8) (i * 8), (juce::uint8) 255));

    const auto red = Flipbook::getDefaultColour (5);
    colours.back() = red;

    Flipbook book (colours);
    Flipbook::Brush brush;
    brush.colour = 30;
    book.drawLine (0, 0, { 100, 100 }, { 200, 100 }, brush);

    const auto command = juce::ModifierKeys::commandModifier;
    const auto press = [command] (Opened& o, int key) { REQUIRE (o.editor->keyPressed (juce::KeyPress (key, command, 0))); };
    const auto shown = [] (const Opened& o) { return Flipbook::load (o.temp.getFile())->render (0).getPixelAt (150, 100); };

    SECTION ("a frame")
    {
        Opened from (book), to;
        press (from, 'c');
        press (to, 'v');
        CHECK (to.editor->saveNow());
        CHECK (shown (to) == red);
    }

    SECTION ("a selection")
    {
        Opened from (book), to;
        press (from, 'a');
        press (from, 'c');
        press (to, 'v');
        REQUIRE (to.editor->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        CHECK (to.editor->saveNow());
        CHECK (shown (to) == red);
    }
}
