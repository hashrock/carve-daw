// The settings of a visual row's clip: one panel for every kind of row, which
// shows the controls of the kind selected. Those of the kind before must go,
// all of each: a knob's value once stayed behind, and was drawn over the
// knob now in its place.

#include <algorithm>
#include <stdexcept>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "app/VisualClipPanel.h"

using namespace carve;

namespace
{
struct Clips
{
    struct Kind
    {
        const char* type;
        model::VisualContent content;
        int knobs;
    };

    static constexpr Kind kinds[] {
        { model::Generator::visualTextType, model::VisualContent::text, 7 },
        { model::Generator::visualPortraitType, model::VisualContent::portrait, 5 },
        { model::Generator::visualPianoRollType, model::VisualContent::pianoRoll, 4 },
        { model::Generator::visualColourType, model::VisualContent::colour, 2 },
        { model::Generator::visualSamplerType, model::VisualContent::pictures, 2 }
    };

    void select (const Kind& kind)
    {
        auto row = song.addGenerator ("Row", kind.type, nullptr);
        const auto clip = song.getPlaylist().addVisualClip (row, {}, 0.0, 4.0, nullptr);
        panel.setLook (model::VisualLook (clip.state), kind.content, song, { 0.0, 4.0 });
        panel.setSize (panel.getWidth(), panel.getPreferredHeight (panel.getWidth()));
    }

    std::vector<juce::Component*> shown() const
    {
        std::vector<juce::Component*> found;

        for (auto* child : panel.getChildren())
            if (child->isVisible() && ! child->getBounds().isEmpty() && dynamic_cast<app::VisualPlaceHandle*> (child) == nullptr)
                found.push_back (child);

        return found;
    }

    int percentagesShown() const
    {
        int count = 0;

        for (auto* child : shown())
            if (auto* label = dynamic_cast<juce::Label*> (child); label != nullptr && label->getText().endsWith (" %"))
                ++count;

        return count;
    }

    model::Song song = model::Song::create ("Kinds");
    visual::MediaCache cache;
    app::VisualClipPanel panel { cache };
};
}

TEST_CASE ("A visual clip's settings leave nothing of the kind selected before", "[visual-clip-panel]")
{
    // The Mac's side panel, and a phone's width.
    for (const auto width : { 220, 375 })
        for (const auto& before : Clips::kinds)
            for (const auto& after : Clips::kinds)
            {
                INFO (before.type << ", then " << after.type << ", " << width << " wide");
                Clips c;
                c.panel.setSize (width, 600);

                // Every knob has had a value by now.
                for (const auto& kind : Clips::kinds)
                    c.select (kind);

                c.select (before);
                c.select (after);
                CHECK (c.percentagesShown() == after.knobs);

                const auto shown = c.shown();

                for (size_t i = 0; i < shown.size(); ++i)
                    for (size_t j = i + 1; j < shown.size(); ++j)
                    {
                        INFO (shown[i]->getBounds().toString() << " and " << shown[j]->getBounds().toString());
                        CHECK_FALSE (shown[i]->getBounds().intersects (shown[j]->getBounds()));
                    }
            }
}

TEST_CASE ("A visual clip's knobs show no value with no clip selected", "[visual-clip-panel]")
{
    Clips c;
    c.panel.setSize (220, 600);

    for (const auto& kind : Clips::kinds)
    {
        INFO (kind.type);
        c.select (kind);
        c.panel.setLook (std::nullopt, kind.content);
        CHECK (c.percentagesShown() == 0);
    }
}

namespace
{
// A text or a character on the panel, and a finger on its preview.
struct Placing
{
    explicit Placing (const char* type)
        : look (song.getPlaylist().addVisualClip (song.addGenerator ("Row", type, nullptr), {}, 0.0, 4.0, nullptr).state)
    {
        song.setVideoShape (model::Song::VideoShape::portrait, nullptr);
        look.setText ("Carve", nullptr);
        panel.setSize (260, 900);
        panel.setVisible (true);   // or nothing is under any point of it
        panel.onEdit = [this] (app::VisualClipPanel::Edit edit, bool newTransaction)
        {
            if (newTransaction)
                undo.beginNewTransaction();

            edit (look, &undo);
        };
    }

    void show (model::VisualContent content)  { panel.setLook (look, content, song, { 0.0, 4.0 }); }

    app::VisualPlaceHandle& handle()
    {
        for (auto* child : panel.getChildren())
            if (auto* found = dynamic_cast<app::VisualPlaceHandle*> (child))
                return *found;

        throw std::runtime_error ("no handle");
    }

    void drag (juce::Point<float> by, int steps = 4)
    {
        auto& h = handle();
        const auto from = h.getThingArea().getCentre();
        h.mouseDown (event (from, from));

        for (int i = 1; i <= steps; ++i)
            h.mouseDrag (event (from + by * ((float) i / (float) steps), from));
    }

    void lift()
    {
        const auto at = handle().getThingArea().getCentre();
        handle().mouseUp (event (at, at));
    }

    juce::MouseEvent event (juce::Point<float> at, juce::Point<float> from)
    {
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                 &handle(), &handle(), now, from, now, 1, at != from };
    }

    float down (model::VisualContent content = model::VisualContent::text) const  { return look.getPlace (content, song.getVideoShape()).position; }

    model::Song song = model::Song::create ("Placing");
    model::VisualLook look;
    juce::UndoManager undo;
    visual::MediaCache cache;
    app::VisualClipPanel panel { cache };
};
}

TEST_CASE ("A text is dragged over the preview to where it goes, in one undo step", "[visual-clip-panel]")
{
    Placing p (model::Generator::visualTextType);
    p.show (model::VisualContent::text);
    auto& handle = p.handle();
    const auto before = handle.getThingArea();
    const auto was = p.down();
    REQUIRE (! before.isEmpty());

    // On the words the mouse is the handle's; beside them, the panel's.
    const auto on = [&p, &handle] (juce::Point<float> at) { return p.panel.getComponentAt ((at + handle.getPosition().toFloat()).toInt()); };
    CHECK (on (before.getCentre()) == &handle);
    CHECK (on ({ before.getCentreX(), before.getBottom() + 40.0f }) == &p.panel);

    p.drag ({ 1.0f, 0.0f }, 1);
    p.lift();
    CHECK_FALSE (p.undo.canUndo());

    // As far as the finger went, while it is still down.
    const juce::Point<float> by (30.0f, 60.0f);
    p.drag (by);
    const auto moved = handle.getThingArea().getCentre() - before.getCentre();
    CHECK (std::abs (moved.x - by.x) < 0.5f);
    CHECK (std::abs (moved.y - by.y) < 0.5f);
    CHECK (p.look.getAcross() > 0.55f);
    CHECK (p.down() > was + 0.1f);
    p.lift();

    REQUIRE (p.undo.undo());
    CHECK (p.look.getAcross() == 0.5f);
    CHECK (p.down() == was);
    CHECK_FALSE (p.undo.canUndo());
}

TEST_CASE ("What is dragged is drawn to the middle, and never all the way out", "[visual-clip-panel]")
{
    const auto align = GENERATE (model::VisualLook::Align::left, model::VisualLook::Align::centre, model::VisualLook::Align::right);
    Placing p (model::Generator::visualTextType);
    p.look.setAlign (align, nullptr);
    p.look.setAcross (0.6f, nullptr);
    p.show (model::VisualContent::text);
    auto& handle = p.handle();
    const auto middle = (float) handle.getWidth() * 0.5f;

    // Two pixels short of it.
    p.drag ({ middle - handle.getThingArea().getCentreX() + 2.0f, 30.0f });
    CHECK (handle.isCentred());
    CHECK (std::abs (handle.getThingArea().getCentreX() - middle) < 0.1f);
    p.lift();
    CHECK_FALSE (handle.isCentred());

    for (const auto by : { juce::Point<float> (-900.0f, -900.0f), juce::Point<float> (900.0f, 900.0f) })
    {
        p.drag (by);
        p.lift();
        CHECK (handle.getLocalBounds().toFloat().reduced (8.0f).intersects (handle.getThingArea()));
    }
}

TEST_CASE ("A font the device lacks is said to be missing, and its name kept", "[visual-clip-panel]")
{
    Placing p (model::Generator::visualTextType);
    const auto says = [&p] (const juce::String& words)
    {
        for (auto* child : p.panel.getChildren())
            if (auto* button = dynamic_cast<juce::TextButton*> (child); button != nullptr && button->isVisible() && button->getButtonText().contains (words))
                return true;

        return false;
    };

    p.show (model::VisualContent::text);
    CHECK (says ("Default"));
    const auto height = p.panel.getPreferredHeight (260);

    p.look.setFont ("No Such Font 4711", nullptr);
    p.show (model::VisualContent::text);
    CHECK (says ("No Such Font 4711"));
    CHECK (p.panel.getPreferredHeight (260) > height);   // for the line that says so
    const auto& children = p.panel.getChildren();
    CHECK (std::any_of (children.begin(), children.end(), [] (const juce::Component* child)
    {
        const auto* label = dynamic_cast<const juce::Label*> (child);
        return label != nullptr && label->isVisible() && label->getText().startsWith ("Not on this device");
    }));
    CHECK (p.look.getFont() == "No Such Font 4711");
}

TEST_CASE ("A text's weights are those of its font, and one is picked in one step", "[visual-clip-panel]")
{
    Placing p (model::Generator::visualTextType);
    p.show (model::VisualContent::text);
    juce::ComboBox* weights = nullptr;

    for (auto* child : p.panel.getChildren())
        if (auto* box = dynamic_cast<juce::ComboBox*> (child); box != nullptr && box->isVisible() && box->getTitle() == "Weight")
            weights = box;

    REQUIRE (weights != nullptr);
    CHECK (weights->getNumItems() == 2);
    CHECK (weights->getText() == "Bold");

    weights->setSelectedItemIndex (0, juce::sendNotificationSync);
    CHECK (p.look.getWeight() == 400);

    // The nearest the font has is what is shown, and what was asked for stays.
    p.look.setWeight (900, nullptr);
    p.show (model::VisualContent::text);
    CHECK (weights->getText() == "Bold");
    CHECK (p.look.getWeight() == 900);

    for (const auto& name : visual::getTextFonts())
        if (const auto styles = visual::getTextStyles (name); styles.size() > 2)
        {
            INFO (name);
            p.look.setFont (name, nullptr);
            p.show (model::VisualContent::text);
            CHECK (weights->getNumItems() == (int) styles.size());
            break;
        }
}

TEST_CASE ("The list of fonts reports what is picked, and nothing as it is filtered", "[visual-clip-panel]")
{
    const auto fonts = visual::getTextFonts();

    if (fonts.size() < 2)
        SKIP ("no fonts to choose from here");

    app::FontList list (fonts[1], "Carve");
    juce::StringArray picked;
    list.onPick = [&picked] (const juce::String& name) { picked.add (name); };
    juce::ListBox* rows = nullptr;
    juce::TextEditor* filter = nullptr;

    for (auto* child : list.getChildren())
    {
        if (auto* found = dynamic_cast<juce::ListBox*> (child))
            rows = found;

        if (auto* found = dynamic_cast<juce::TextEditor*> (child))
            filter = found;
    }

    REQUIRE (rows != nullptr);
    REQUIRE (filter != nullptr);
    CHECK (rows->getSelectedRow() == 2);   // under the usual one

    const auto type = [filter] (const juce::String& text)
    {
        filter->setText (text, false);
        filter->onTextChange();
    };
    type (fonts[0]);
    type ("no such font");
    CHECK (rows->getListBoxModel()->getNumRows() == 0);
    type ({});
    CHECK (rows->getSelectedRow() == 2);
    CHECK (picked.isEmpty());

    rows->selectRow (1);
    rows->selectRow (0);
    CHECK (picked == juce::StringArray (fonts[0], juce::String()));
}

TEST_CASE ("Only what can go anywhere in the frame has a handle", "[visual-clip-panel]")
{
    for (const auto& kind : Clips::kinds)
    {
        INFO (kind.type);
        Placing p (kind.type);
        p.show (kind.content);
        CHECK (p.handle().isVisible() == (kind.content == model::VisualContent::text || kind.content == model::VisualContent::portrait));

        // Nobody chosen yet: nothing to take hold of.
        CHECK (p.handle().getThingArea().isEmpty() == (kind.content != model::VisualContent::text));
        p.panel.setLook (std::nullopt, kind.content);
        CHECK_FALSE (p.handle().isVisible());
    }
}
