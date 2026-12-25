// The Flipbook editor over a file of its own, as the app's New Flipbook opens
// it: what makes it save, and whose speed it plays at.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "ManualGestureClock.h"
#include "MessagePump.h"
#include "WindowlessPeer.h"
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
    o.editor->setPlaceInSong ([&] (const juce::File& file)
    {
        CHECK (file == o.temp.getFile());
        rateWhenPlaced = o.savedRate();
        return juce::String ("Placed");
    });

    o.editor->setFrameRate (24);
    o.editor->placeInSong();
    CHECK (rateWhenPlaced == 24);
}

TEST_CASE ("Place in Song is a button in sight, where there is a song", "[flipbook]")
{
    Opened o;
    const auto find = [&o]() -> juce::TextButton*
    {
        for (auto* child : o.editor->getChildren())
            if (auto* button = dynamic_cast<juce::TextButton*> (child); button != nullptr && button->getButtonText() == "Place in Song")
                return button;

        return nullptr;
    };

    REQUIRE (find() != nullptr);
    CHECK (! find()->isVisible());

    int placed = 0;
    o.editor->setPlaceInSong ([&placed] (const juce::File&) { ++placed; return juce::String ("Placed"); });
    CHECK (find()->isVisible());
    CHECK (o.editor->getLocalBounds().contains (find()->getBounds()));
    find()->onClick();
    CHECK (placed == 1);

    // Already in the song: not there, and asking for it another way (the
    // export's menu) does nothing.
    bool inSong = true;
    o.editor->setPlaceInSong ([&] (const juce::File&) { ++placed; inSong = true; return juce::String ("Placed"); },
                              [&] (const juce::File& file) { CHECK (file == o.temp.getFile()); return inSong; });
    CHECK (! find()->isVisible());
    o.editor->placeInSong();
    CHECK (placed == 1);

    // The clip is deleted: back, for one press.
    inSong = false;
    o.editor->updatePlaceButton();
    CHECK (find()->isVisible());
    find()->onClick();
    find()->onClick();
    CHECK (placed == 2);
    CHECK (! find()->isVisible());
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

namespace
{
using Side = FlipbookEditor::OnionSide;

// A black square on each frame, at 100, 200, 300... across, and one that
// stays at 50, on white paper.
Flipbook squares (int numFrames)
{
    Flipbook book;
    book.setHasPaper (true);
    Flipbook::Brush brush;
    brush.size = 20;

    for (int f = 0; f < numFrames; ++f)
    {
        if (f > 0)
            book.insertFrame (f);

        book.drawLine (0, f, { 50, 100 }, { 50, 100 }, brush);
        book.drawLine (0, f, { 100 * (f + 1), 100 }, { 100 * (f + 1), 100 }, brush);
    }

    return book;
}

void goTo (FlipbookEditor& editor, int frame)
{
    for (int i = 0; i < 10; ++i)
        editor.keyPressed (juce::KeyPress (juce::KeyPress::leftKey));

    for (int i = 0; i < frame; ++i)
        editor.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
}

// What is seen at a canvas pixel of a 1000 x 640 editor: the canvas is
// centred in what the 232px panel and 76px bar leave, less 16 all round.
juce::Colour seenAt (FlipbookEditor& editor, int x, int y)
{
    editor.setSize (1000, 640);
    const auto image = editor.createComponentSnapshot (editor.getLocalBounds(), true, 1.0f);
    return image.getPixelAt (248 + juce::roundToInt (x * 1.15), 75 + juce::roundToInt (y * 1.15));
}

bool isReddish (juce::Colour c)  { return c.getRed() > c.getBlue() + 40; }
bool isBluish (juce::Colour c)   { return c.getBlue() > c.getRed() + 40; }
} // namespace

TEST_CASE ("The onion skin's frames, on each side and going round", "[flipbook]")
{
    Opened o (squares (3));
    auto& editor = *o.editor;
    const auto frames = [&editor] { return std::pair (editor.getOnionFrame (Side::before).value_or (-1), editor.getOnionFrame (Side::after).value_or (-1)); };

    // As it was before there was a choice.
    CHECK (frames() == std::pair (-1, -1));
    goTo (editor, 1);
    CHECK (frames() == std::pair (0, -1));

    editor.setOnion ({ true, false, true, false });
    CHECK (frames() == std::pair (-1, 2));
    editor.setOnion ({ true, true, true, false });
    CHECK (frames() == std::pair (0, 2));

    goTo (editor, 0);
    CHECK (frames() == std::pair (-1, 1));
    goTo (editor, 2);
    CHECK (frames() == std::pair (1, -1));

    editor.setOnion ({ true, true, true, true });
    CHECK (frames() == std::pair (1, 0));
    goTo (editor, 0);
    CHECK (frames() == std::pair (2, 1));

    editor.setOnion ({ false, true, true, true });
    CHECK (frames() == std::pair (-1, -1));
    editor.setOnion ({ true, true, true, true });
    buttonWith (editor, Icon::play).onClick();
    CHECK (frames() == std::pair (-1, -1));

    Opened single (squares (1));
    single.editor->setOnion ({ true, true, true, true });
    CHECK (! single.editor->getOnionFrame (Side::before));
    CHECK (! single.editor->getOnionFrame (Side::after));
}

TEST_CASE ("The onion skin is red before, blue after, and only where a frame differs", "[flipbook]")
{
    Opened o (squares (3));
    auto& editor = *o.editor;
    editor.setOnion ({ true, true, true, false });
    goTo (editor, 1);
    CHECK (isReddish (seenAt (editor, 100, 100)));
    CHECK (isBluish (seenAt (editor, 300, 100)));
    CHECK (seenAt (editor, 50, 100) == seenAt (editor, 200, 100));   // on all three, and on this one alone
    CHECK (seenAt (editor, 400, 100) == juce::Colours::white);

    // Each side is kept apart: moving on, both are the new neighbours.
    goTo (editor, 2);
    CHECK (isReddish (seenAt (editor, 200, 100)));
    CHECK (seenAt (editor, 100, 100) == juce::Colours::white);
    editor.setOnion ({ true, true, true, true });
    CHECK (isBluish (seenAt (editor, 100, 100)));
}

TEST_CASE ("Choosing the onion skin is told to whoever keeps it, and saves nothing", "[flipbook]")
{
    Opened o (squares (2));
    std::optional<FlipbookEditor::View> kept;
    o.editor->onViewChanged = [&kept] (const FlipbookEditor::View& view) { kept = view; };

    o.editor->setOnion ({ true, false, true, true });
    REQUIRE (kept);
    CHECK (kept->onion.after);
    CHECK (! kept->onion.before);
    CHECK (kept->onion.loops);

    // The button leaves the choice as it is.
    auto& button = buttonWith (*o.editor, Icon::onionSkin);
    button.setToggleState (false, juce::sendNotificationSync);
    CHECK (! kept->onion.shown);
    CHECK (kept->onion.after);

    // Shown again as it was kept.
    Opened other (squares (2));
    other.editor->setView (*kept);
    CHECK (! buttonWith (*other.editor, Icon::onionSkin).getToggleState());
    CHECK (other.editor->getView().onion.loops);

    CHECK (o.editor->saveNow());
    CHECK (o.saves == 0);
}

TEST_CASE ("Holding the onion skin's button opens its menu and is no click", "[flipbook]")
{
    carve::test::ManualGestureClock clock;
    carve::app::HoldForMenuButton button ("", Icon::onionSkin);
    button.setSize (30, 30);
    int menus = 0;
    button.onMenu = [&menus] { ++menus; };
    button.setClickingTogglesState (true);

    const auto now = juce::Time::getCurrentTime();
    const auto event = [&] (juce::ModifierKeys mods)
    {
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), { 15.0f, 15.0f }, mods,
                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, &button, &button, now,
                                 { 15.0f, 15.0f }, now, 1, false);
    };

    button.mouseDown (event (juce::ModifierKeys::rightButtonModifier));
    button.mouseUp (event (juce::ModifierKeys::rightButtonModifier));
    CHECK (menus == 1);
    CHECK (! button.getToggleState());

    button.mouseDown (event (juce::ModifierKeys::leftButtonModifier));
    clock.pass (carve::app::PressHold::holdMs - 1);
    CHECK (menus == 1);
    clock.pass (1);
    CHECK (menus == 2);
    button.mouseUp (event (juce::ModifierKeys::leftButtonModifier));
    CHECK (! button.getToggleState());
}

TEST_CASE ("On a phone the drawing goes right across, and every button is in sight and a finger's", "[flipbook]")
{
    for (const auto size : { juce::Point<int> (390, 700), juce::Point<int> (375, 620), juce::Point<int> (320, 500) })
        for (const bool layers : { false, true })
        {
            Opened o;
            o.editor->setPlaceInSong ([] (const juce::File&) { return juce::String(); });
            o.editor->setSize (size.x, size.y);

            if (layers)
                buttonWith (*o.editor, Icon::layers).onClick();

            INFO (size.x << " wide" << (layers ? ", layers up" : ""));
            CHECK (o.editor->getCanvasBounds().getWidth() == size.x);

            juce::Array<juce::Component*> shown;

            for (auto* child : o.editor->getChildren())
                if (child->isVisible())
                    shown.add (child);

            for (auto* child : shown)
            {
                CHECK (o.editor->getLocalBounds().contains (child->getBounds()));
                CHECK (child->getWidth() >= 40);
                CHECK (child->getHeight() >= 36);
                CHECK (! child->getBounds().intersects (o.editor->getCanvasBounds()));

                for (auto* other : shown)
                    CHECK ((other == child || ! other->getBounds().intersects (child->getBounds())));
            }
        }
}

TEST_CASE ("On a phone a frame is added after the one being drawn", "[flipbook]")
{
    Flipbook book;
    book.insertFrame (1);
    book.insertFrame (2);
    Opened o (book);
    o.editor->setSize (390, 700);
    buttonWith (*o.editor, Icon::layers).onClick();
    buttonWith (*o.editor, Icon::layers).onClick();   // up and away again

    // The first is the one being drawn: a pen's dot marks it, and stays first.
    std::vector<IconButton*> adding;

    for (auto* child : o.editor->getChildren())
        if (auto* button = dynamic_cast<IconButton*> (child); button != nullptr && button->isVisible() && button->getIcon() == Icon::plus)
            adding.push_back (button);

    REQUIRE (adding.size() == 1);
    adding.front()->onClick();
    CHECK (o.editor->saveNow());
    CHECK (Flipbook::load (o.temp.getFile())->getNumFrames() == 4);
    CHECK (o.editor->getOnionFrame (FlipbookEditor::OnionSide::before) == 0);   // now on the second
}

TEST_CASE ("The desktop's Flipbook editor keeps its side panel", "[flipbook]")
{
    Opened o;
    o.editor->setSize (720, 560);
    CHECK (! buttonWith (*o.editor, Icon::layers).isVisible());
    CHECK (buttonWith (*o.editor, Icon::settings).isVisible());
}

namespace
{
// The editor in a phone's window, pressed through its peer. JUCE has no touch
// on a Mac; the phone's layout takes a mouse as a finger.
struct OnPhone
{
    explicit OnPhone (juce::Point<int> size)
    {
        for (int i = 1; i < 6; ++i)
            book.insertFrame (i);

        opened.emplace (book);
        window.setBounds (0, 0, size.x, size.y);
        look.window = &window;
        juce::LookAndFeel::setDefaultLookAndFeel (&look);   // a menu asks this one
        window.addAndMakeVisible (*opened->editor);
        opened->editor->setBounds (window.getLocalBounds());
        window.setVisible (true);
        window.addToDesktop (0);
    }

    ~OnPhone()
    {
        juce::PopupMenu::dismissAllActiveMenus();
        carve::test::deliverMessages();
        window.removeChildComponent (opened->editor.get());
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    void touch (juce::Point<float> at, bool down)
    {
        window.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, at,
                                            down ? juce::ModifierKeys::leftButtonModifier : 0, 0.5f, 0.0f,
                                            juce::Time::currentTimeMillis());
    }

    void tap (juce::Point<float> at)  { touch (at, true); touch (at, false); }

    void drag (juce::Point<float> from, juce::Point<float> by)
    {
        touch (from, true);
        for (int i = 1; i <= 10; ++i)
            touch (from + by * ((float) i / 10.0f), true);
        touch (from + by, false);
    }

    int currentFrame() const
    {
        // The one after the frame before it.
        FlipbookEditor::Onion loops { .shown = true, .before = true, .after = true, .loops = true };
        opened->editor->setOnion (loops);
        const auto after = opened->editor->getOnionFrame (FlipbookEditor::OnionSide::after);
        return (after.value_or (0) + 5) % 6;
    }

    // Asked where a menu goes as one opens. JUCE takes it down again as soon
    // as the finger is up, the tests never being the app in front.
    struct Look : juce::LookAndFeel_V4
    {
        juce::Component* getParentComponentForMenuOptions (const juce::PopupMenu::Options&) override  { menuOpened = true; return window; }
        juce::Component* window = nullptr;
        bool menuOpened = false;
    };

    Look look;
    Flipbook book;
    std::optional<Opened> opened;
    carve::test::WindowlessComponent window;
};
}

TEST_CASE ("On a phone a tap goes to a frame, and another tap opens its menu", "[flipbook]")
{
    OnPhone phone ({ 390, 700 });
    const auto strip = (float) buttonWith (*phone.opened->editor, Icon::play).getY() - 30.0f;

    // The second frame: a thumbnail and its gap are 102 across.
    phone.tap ({ 160.0f, strip });
    CHECK (phone.currentFrame() == 1);
    CHECK (! phone.look.menuOpened);

    // Dragged from, it scrolls the strip and is no tap.
    phone.drag ({ 160.0f, strip }, { 40.0f, 0.0f });
    CHECK (! phone.look.menuOpened);

    phone.tap ({ 160.0f, strip });
    CHECK (phone.currentFrame() == 1);
    CHECK (phone.look.menuOpened);
}

TEST_CASE ("An upright canvas is drawn on, undone and saved upright", "[flipbook][upright]")
{
    using Shape = Flipbook::Shape;
    const auto [width, height] = GENERATE (std::pair { 1000, 640 }, std::pair { 390, 700 });
    Opened o { Flipbook (Shape::portrait) };
    auto& editor = *o.editor;
    editor.setSize (width, height);

    editor.setFrameRate (8);   // something to save
    CHECK (editor.saveNow());
    auto saved = Flipbook::load (o.temp.getFile());
    REQUIRE (saved);
    CHECK (saved->getShape() == Shape::portrait);

    // A frame from a canvas that is across comes in whole; an undo step.
    Opened from (squares (2));
    goTo (*from.editor, 1);
    from.editor->keyPressed (juce::KeyPress ('c', juce::ModifierKeys::commandModifier, 0));
    editor.keyPressed (juce::KeyPress ('v', juce::ModifierKeys::commandModifier, 0));
    CHECK (editor.saveNow());
    saved = Flipbook::load (o.temp.getFile());
    REQUIRE (saved);
    CHECK (saved->getShape() == Shape::portrait);
    CHECK (! saved->isFrameEmpty (0));

    buttonWith (editor, Icon::undo).onClick();
    CHECK (editor.saveNow());
    saved = Flipbook::load (o.temp.getFile());
    REQUIRE (saved);
    CHECK (saved->getShape() == Shape::portrait);
    CHECK (saved->isFrameEmpty (0));

    // A selection of all of one is put down pixel for pixel, its middle on
    // the canvas's: the square at 200, 100 is 140 to the left and lower.
    from.editor->keyPressed (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0));
    from.editor->keyPressed (juce::KeyPress ('c', juce::ModifierKeys::commandModifier, 0));
    editor.keyPressed (juce::KeyPress ('v', juce::ModifierKeys::commandModifier, 0));
    editor.keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
    CHECK (editor.saveNow());
    saved = Flipbook::load (o.temp.getFile());
    REQUIRE (saved);
    CHECK (saved->render (0).getPixelAt (60, 240) == Flipbook::getDefaultColour (1));
    CHECK (saved->render (0).getPixelAt (200, 100).isTransparent());
}
