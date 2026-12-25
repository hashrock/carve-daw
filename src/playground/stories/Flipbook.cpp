// The Flipbook editor (a visual sampler's pad drawn frame by frame): the
// whole editor, with a book made up here.

#include <tuple>

#include "app/FlipbookEditor.h"
#include "playground/Story.h"

using carve::app::FlipbookEditor;
using carve::app::Icon;
using carve::app::IconButton;
using carve::visual::Flipbook;

namespace
{
    // Where the editor saves: it only writes once something is drawn, but it
    // needs a file to have one.
    juce::File scratchFile()
    {
        return juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("carve-playground-flipbook.gif");
    }

    std::unique_ptr<FlipbookEditor> editorFor (Flipbook book)
    {
        auto editor = std::make_unique<FlipbookEditor> (std::move (book), scratchFile());
        editor->setSize (1000, 640);
        return editor;
    }

    Flipbook::Brush brush (Flipbook::Index colour, int size, Flipbook::Tone tone = Flipbook::Tone::solid)
    {
        Flipbook::Brush b;
        b.colour = colour;
        b.size = size;
        b.tone = tone;
        return b;
    }

    void circle (Flipbook& book, int layer, int frame, juce::Point<int> centre, int radius, const Flipbook::Brush& b)
    {
        juce::Point<int> previous;

        for (int i = 0; i <= 48; ++i)
        {
            const auto a = juce::MathConstants<float>::twoPi * (float) i / 48.0f;
            const juce::Point<int> p (centre.x + juce::roundToInt ((float) radius * std::cos (a)),
                                      centre.y + juce::roundToInt ((float) radius * std::sin (a)));

            if (i > 0)
                book.drawLine (layer, frame, previous, p, b);

            previous = p;
        }
    }

    // A ball bouncing across a ground line, over a few frames, on two layers:
    // the ground and sky on layer 0, the ball on layer 1, shading in each tone.
    Flipbook bouncingBall (int frames, bool paper = true)
    {
        Flipbook book;
        book.setHasPaper (paper);
        book.insertLayer (1);

        for (int f = 0; f < frames; ++f)
        {
            if (f > 0)
                book.insertFrame (f);

            // Ground, a toned hill, and a sun.
            book.drawLine (0, f, { 0, 300 }, { 639, 300 }, brush (3, 5));
            book.fill (0, f, { 320, 340 }, brush (8, 2, Flipbook::Tone::dots25));
            circle (book, 0, f, { 560, 70 }, 30, brush (6, 5));
            book.fill (0, f, { 560, 70 }, brush (6, 2, Flipbook::Tone::dots10));

            // The ball, higher the further from the middle of its bounce.
            const auto t = frames > 1 ? (float) f / (float) (frames - 1) : 0.5f;
            const auto x = 80 + juce::roundToInt (t * 440.0f);
            const auto y = 270 - juce::roundToInt (200.0f * (1.0f - std::pow (2.0f * t - 1.0f, 2.0f)));
            circle (book, 1, f, { x, y }, 26, brush (2, 5));
            book.fill (1, f, { x, y }, brush (2, 2, Flipbook::Tone::dots50));
        }

        return book;
    }

    // The same on an upright canvas, the ball going up and down it.
    Flipbook uprightBall (int frames, bool paper = true)
    {
        Flipbook book (Flipbook::Shape::portrait);
        book.setHasPaper (paper);
        book.insertLayer (1);

        for (int f = 0; f < frames; ++f)
        {
            if (f > 0)
                book.insertFrame (f);

            book.drawLine (0, f, { 0, 560 }, { 359, 560 }, brush (3, 5));
            book.fill (0, f, { 180, 600 }, brush (8, 2, Flipbook::Tone::dots25));
            circle (book, 0, f, { 290, 80 }, 34, brush (6, 5));
            book.fill (0, f, { 290, 80 }, brush (6, 2, Flipbook::Tone::dots10));

            const auto t = frames > 1 ? (float) f / (float) (frames - 1) : 0.5f;
            const juce::Point<int> at (70 + juce::roundToInt (t * 220.0f),
                                       520 - juce::roundToInt (380.0f * (1.0f - std::pow (2.0f * t - 1.0f, 2.0f))));
            circle (book, 1, f, at, 36, brush (2, 5));
            book.fill (1, f, at, brush (2, 2, Flipbook::Tone::dots50));
        }

        return book;
    }

    // As made from a GIF of `count` colours: hues across, light to dark down.
    Flipbook manyColours (int count)
    {
        Flipbook::Palette colours;

        for (int i = 0; i < count; ++i)
            colours.push_back (juce::Colour::fromHSV ((float) (i % 16) / 16.0f, 0.75f,
                                                      1.0f - 0.8f * (float) (i / 16) / (float) (count / 16 + 1), 1.0f));

        Flipbook book (colours);

        for (int i = 0; i < count; ++i)
        {
            const juce::Point<int> at (150 + (i % 16) * 22, 20 + (i / 16) * 20);
            book.drawLine (0, 0, at, at, brush ((Flipbook::Index) (i + 1), 14));
        }

        return book;
    }

    // The tool button with this icon, among the editor's children.
    void pressTool (juce::Component& editor, Icon icon)
    {
        for (auto* child : editor.getChildren())
            if (auto* button = dynamic_cast<IconButton*> (child); button != nullptr && button->getIcon() == icon)
                if (button->onClick)
                    button->onClick();
    }

    // A tone, in the brush rows' second row as FlipbookEditor::brushRowCell
    // lays it out: the 184px column beside the 48px rail, less its 10px
    // margins, under the size's row (taller on a touch screen) and a 6px
    // gap. Follow it if that moves.
    void chooseTone (FlipbookEditor& editor, Flipbook::Tone tone)
    {
        constexpr int railWidth = 48, columnWidth = 184, margin = 10, rowHeight = 24, rowGap = 6;
        constexpr int sizeRow = carve::app::isTouchUi ? 40 : 28;
        const auto cellWidth = (columnWidth - 2 * margin) / Flipbook::numTones;
        const auto y = margin + sizeRow + rowGap + rowHeight / 2;
        carve::playground::clickAt (editor, { railWidth + margin + (int) tone * cellWidth + cellWidth / 2, y });
    }

    // The brush `steps` sizes thicker (or thinner), as ] and [ do.
    void stepSize (FlipbookEditor& editor, int steps)
    {
        for (int i = 0; i < std::abs (steps); ++i)
            editor.keyPressed (juce::KeyPress (steps > 0 ? ']' : '['));
    }

    // A mouse pressed at `from` and dragged to `to`, not let go: for the
    // state a drag is in half way. Sent to the editor itself, as its lists
    // are painted, not children.
    void dragWithoutRelease (juce::Component& editor, juce::Point<int> from, juce::Point<int> to)
    {
        auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now = juce::Time::getCurrentTime();
        const auto mods = juce::ModifierKeys::leftButtonModifier;

        auto event = [&] (juce::Point<int> at)
        {
            return juce::MouseEvent (source, at.toFloat(), mods, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f,
                                     0.0f, 0.0f, &editor, &editor, now, from.toFloat(), now, 1, false);
        };

        editor.mouseDown (event (from));
        editor.mouseDrag (event (to));
    }

    // A mouse pressed at the first point, dragged through the rest and let
    // go at the last (or not, to show the drag half way).
    void gesture (juce::Component& editor, const std::vector<juce::Point<int>>& points, bool release = true,
                  juce::ModifierKeys extra = {})
    {
        auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now = juce::Time::getCurrentTime();
        const auto mods = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | extra.getRawFlags());
        const auto from = points.front().toFloat();

        auto event = [&] (juce::Point<int> at, juce::ModifierKeys m, bool dragged)
        {
            return juce::MouseEvent (source, at.toFloat(), m, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f,
                                     0.0f, 0.0f, &editor, &editor, now, from, now, 1, dragged);
        };

        editor.mouseDown (event (points.front(), mods, false));

        for (size_t i = 1; i < points.size(); ++i)
            editor.mouseDrag (event (points[i], mods, true));

        if (release)
            editor.mouseUp (event (points.back(), mods.withoutMouseButtons(), points.size() > 1));
    }

    // A canvas pixel's place in a 1000 x 640 editor at its fitted zoom: the
    // view is what the 232px panel and 76px bar leave, less 16 all round,
    // and the 640 x 360 canvas fills its width (x 1.15), centred down it.
    // Follow FlipbookEditor::resized and placeCanvas if they move.
    juce::Point<int> onCanvas (int x, int y)
    {
        return { 248 + juce::roundToInt ((float) x * 1.15f), 75 + juce::roundToInt ((float) y * 1.15f) };
    }

    // A layer's row, of two, in a 1000 x 640 editor: the layer list starts
    // 222 down the column (brush and palette above it), its header 32
    // tall, then rows of 40, the top layer first. Follow
    // FlipbookEditor::resized and layerRowBounds if they move.
    void chooseLayer (juce::Component& editor, int layer)
    {
        constexpr int numLayers = 2;
        carve::playground::clickAt (editor, { 190, 222 + 32 + (numLayers - 1 - layer) * 40 + 20 });
    }

    // The centre of frame `index` in the strip of a 1000 x 640 editor, as
    // FlipbookEditor::frameCellBounds lays it out while nothing is scrolled:
    // the bar's 8px margin, the 40px play button, another 8, then 96px
    // thumbnails 6px apart, the bar's centre at 602. Follow it if that moves.
    juce::Point<int> frameCentre (int index)
    {
        return { 8 + 40 + 8 + index * (96 + 6) + 48, 602 };
    }
}

CARVE_STORY ("Flipbook", "FlipbookEditor")
{
    story.add ("Empty", [] { return editorFor (Flipbook()); });

    story.add ("Drawn", [] { return editorFor (bouncingBall (6)); });

    story.add ("Place in Song", []
    {
        auto editor = editorFor (bouncingBall (6));
        editor->setPlaceInSong ([] (const juce::File&) { return TRANS ("Placed on <track>").replace ("<track>", "Video 1"); });
        editor->placeInSong();
        return editor;
    });

    // Opened from a clip of the song: no button to place it again.
    story.add ("In the song already", []
    {
        auto editor = editorFor (bouncingBall (6));
        editor->setPlaceInSong ([] (const juce::File&) { return juce::String(); }, [] (const juce::File&) { return true; });
        return editor;
    });

    story.add ("Many frames and layers", []
    {
        auto book = bouncingBall (40);

        for (int i = 2; i < Flipbook::maxLayers; ++i)
            book.insertLayer (i);

        book.setLayerVisible (3, false);
        return editorFor (std::move (book));
    });

    story.add ("Eraser thick", []
    {
        auto editor = editorFor (bouncingBall (6));
        pressTool (*editor, Icon::eraser);
        stepSize (*editor, 3);   // medium to the thickest
        return editor;
    });

    // The eraser keeps its own size: back on the pen, the pen's is thin
    // as it was.
    story.add ("Pen after a thick eraser", []
    {
        auto editor = editorFor (bouncingBall (6));
        pressTool (*editor, Icon::eraser);
        stepSize (*editor, 3);
        pressTool (*editor, Icon::pencil);
        return editor;
    });

    story.add ("Fill 50% tone", []
    {
        auto editor = editorFor (bouncingBall (6));
        pressTool (*editor, Icon::fill);
        chooseTone (*editor, Flipbook::Tone::dots50);
        return editor;
    });

    // A pen at the thinnest, a single pixel, its size in the panel.
    story.add ("Pen at one pixel", []
    {
        auto editor = editorFor (bouncingBall (6));
        stepSize (*editor, -1);
        return editor;
    });

    story.add ("Small window", []
    {
        auto editor = editorFor (bouncingBall (6));
        editor->setSize (720, 480);
        return editor;
    });
    story.add ("Place in Song, small window", []
    {
        auto editor = editorFor (bouncingBall (6));
        editor->setSize (720, 480);
        editor->setPlaceInSong ([] (const juce::File&) { return juce::String(); });
        return editor;
    });

    // The window's resize limit is 720 x 560 (FlipbookEditor.h); below it
    // is what a smaller limit would give.
    story.add ("Below the limit", []
    {
        auto editor = editorFor (bouncingBall (6));
        editor->setSize (480, 360);
        return editor;
    });

    // What a phone and an upright iPad mini give it.
    for (const auto& [name, width, height] : { std::tuple { "Phone", 390, 700 }, std::tuple { "Small phone", 320, 500 },
                                              std::tuple { "Upright iPad mini", 744, 1040 } })
        story.add (name, [w = width, h = height]
        {
            auto editor = editorFor (bouncingBall (6));
            editor->setSize (w, h);
            editor->setPlaceInSong ([] (const juce::File&) { return juce::String(); });
            return editor;
        });

    // An upright canvas in every layout, on its third frame with the onion
    // skin on both sides, and with the phone's layers up.
    for (const auto& [name, width, height] : { std::tuple { "Upright canvas", 1000, 640 }, std::tuple { "Upright canvas, phone", 390, 700 },
                                              std::tuple { "Upright canvas, small phone", 320, 500 },
                                              std::tuple { "Upright canvas, upright iPad mini", 744, 1040 } })
        story.add (name, [w = width, h = height]
        {
            auto editor = editorFor (uprightBall (12));
            editor->setSize (w, h);
            editor->setOnion ({ true, true, true, true });
            editor->keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
            editor->keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
            return editor;
        });

    for (const int layers : { 2, 8 })
        story.add ("Upright canvas, phone, " + juce::String (layers) + " layers", [layers]
        {
            auto book = uprightBall (6);
            while (book.getNumLayers() < layers)
                book.insertLayer (book.getNumLayers());

            auto editor = editorFor (std::move (book));
            editor->setSize (390, 700);
            pressTool (*editor, Icon::layers);
            return editor;
        });

    // The phone's two sheets: the brush's, and the layers'.
    for (const int width : { 390, 320 })
    {
        const auto height = width == 390 ? 700 : 500;
        const auto name = juce::String (width == 390 ? "Phone" : "Small phone");

        story.add (name + ", brush", [width, height]
        {
            auto editor = editorFor (bouncingBall (6));
            editor->setSize (width, height);
            const juce::Point<float> size ((float) width * 5.5f / 7.0f, (float) height - 26.0f);
            const auto now = juce::Time::getCurrentTime();
            editor->mouseDown ({ juce::Desktop::getInstance().getMainMouseSource(), size, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                 editor.get(), editor.get(), now, size, now, 1, false });
            return editor;
        });

        for (const int layers : { 2, 8 })
            story.add (name + ", " + juce::String (layers) + " layers", [width, height, layers]
            {
                auto book = bouncingBall (6);
                while (book.getNumLayers() < layers)
                    book.insertLayer (book.getNumLayers());

                auto editor = editorFor (std::move (book));
                editor->setSize (width, height);

                for (auto* child : editor->getChildren())
                    if (auto* button = dynamic_cast<IconButton*> (child); button != nullptr && button->getIcon() == Icon::layers)
                        button->onClick();

                return editor;
            });
    }

    // From a GIF: 21 colours, the fewest with the small swatches, some, and
    // all there can be.
    for (const int count : { 21, 64, 256 })
        story.add (juce::String (count) + " colours", [count] { return editorFor (manyColours (count)); });

    // No paper (a new flipbook's), over each backdrop its row offers.
    for (auto [name, backdrop] : { std::pair { "Backdrop checker", FlipbookEditor::Backdrop::checker },
                                   std::pair { "Backdrop black", FlipbookEditor::Backdrop::black },
                                   std::pair { "Backdrop white", FlipbookEditor::Backdrop::white },
                                   std::pair { "Backdrop grey 10%", FlipbookEditor::Backdrop::grey10 },
                                   std::pair { "Backdrop grey 50%", FlipbookEditor::Backdrop::grey50 } })
    {
        story.add (name, [backdrop]
        {
            auto editor = editorFor (bouncingBall (6, false));
            editor->setView ({ backdrop, false });
            return editor;
        });
    }

    story.add ("Paper and palette recoloured", []
    {
        auto book = bouncingBall (6);
        book.setPaperColour (juce::Colour (0xfff3e7c9));
        book.setColour (2, juce::Colour (0xffc0392b));   // the ball
        book.setColour (8, juce::Colour (0xff6c4f9e));   // the hill
        return editorFor (std::move (book));
    });

    // Frame 1 picked up and carried to the fourth place, still held: lifted
    // off the strip, the others closed up behind it.
    story.add ("Moving a frame", []
    {
        auto editor = editorFor (bouncingBall (6));
        dragWithoutRelease (*editor, frameCentre (0), frameCentre (3));
        return editor;
    });

    // The ball on the first frame (centred at 80, 270, 26 across, on the
    // second layer) picked out.
    story.add ("Rectangle selection", []
    {
        auto editor = editorFor (bouncingBall (6));
        chooseLayer (*editor, 1);
        pressTool (*editor, Icon::selectRectangle);
        gesture (*editor, { onCanvas (48, 238), onCanvas (80, 270), onCanvas (112, 302) });
        return editor;
    });

    story.add ("Lasso selection", []
    {
        auto editor = editorFor (bouncingBall (6));
        chooseLayer (*editor, 1);
        pressTool (*editor, Icon::lasso);
        std::vector<juce::Point<int>> loop;

        for (int i = 0; i <= 24; ++i)
        {
            const auto a = juce::MathConstants<float>::twoPi * (float) i / 24.0f;
            loop.push_back (onCanvas (80 + juce::roundToInt (40.0f * std::cos (a)),
                                      262 + juce::roundToInt (30.0f * std::sin (a))));
        }

        gesture (*editor, loop);
        return editor;
    });

    // Lifted, made twice as big by its bottom right handle, and moved up:
    // floating, with Done and Cancel to put it down or back.
    story.add ("Floating, scaled and moved", []
    {
        auto editor = editorFor (bouncingBall (6));
        chooseLayer (*editor, 1);
        pressTool (*editor, Icon::selectRectangle);
        gesture (*editor, { onCanvas (48, 238), onCanvas (112, 302) });
        gesture (*editor, { onCanvas (112, 302), onCanvas (150, 340), onCanvas (176, 366) });
        gesture (*editor, { onCanvas (100, 280), onCanvas (200, 150), onCanvas (250, 120) });
        return editor;
    });

    // The buttons over the layers and beside the frames: the current one of
    // each twice over, and undo with something to take back.
    story.add ("Layer and frame duplicated", []
    {
        auto editor = editorFor (bouncingBall (3));
        pressTool (*editor, Icon::duplicate);
        return editor;
    });

    // The frame before in red and the one after in blue, in the middle and at
    // the ends, where they are each other's neighbours only if it loops.
    for (auto [name, frame, before, after, loops] : { std::tuple { "Onion before", 2, true, false, false },
                                                      std::tuple { "Onion after", 2, false, true, false },
                                                      std::tuple { "Onion both", 2, true, true, false },
                                                      std::tuple { "Onion both, first frame", 0, true, true, false },
                                                      std::tuple { "Onion both, first frame, loop", 0, true, true, true },
                                                      std::tuple { "Onion both, last frame, loop", 5, true, true, true } })
        for (const bool paper : { true, false })
            story.add (juce::String (name) + (paper ? "" : ", no paper"), [=]
            {
                auto editor = editorFor (bouncingBall (6, paper));
                editor->setOnion ({ true, before, after, loops });

                for (int i = 0; i < frame; ++i)
                    editor->keyPressed (juce::KeyPress (juce::KeyPress::rightKey));

                return editor;
            });

    story.add ("Panel on the right", []
    {
        auto editor = editorFor (bouncingBall (6));
        editor->setView ({ FlipbookEditor::Backdrop::checker, true });
        return editor;
    });

    // A speed of the file's own, and one that a clip in the song decides.
    story.add ("Speed 24 fps", []
    {
        auto book = bouncingBall (6);
        book.setFrameRate (24);
        return editorFor (std::move (book));
    });

    story.add ("Speed from its clip", []
    {
        auto editor = editorFor (bouncingBall (6));
        editor->getClipFrameSeconds = [] { return std::optional<double> (0.25); };
        editor->updateSpeed();
        return editor;
    });

    story.add ("Large window", []
    {
        auto editor = editorFor (bouncingBall (24));
        editor->setSize (1600, 1000);
        return editor;
    });
}

// The sizes the brush's size opens, on its own: in the editor it is a
// call-out under it.
CARVE_STORY ("Flipbook", "FlipbookSizePicker")
{
    story.add ("Pen's size", []
    {
        return std::make_unique<carve::app::FlipbookSizePicker> (Flipbook::thinBrush);
    });

    story.add ("Thickest", []
    {
        return std::make_unique<carve::app::FlipbookSizePicker> (Flipbook::brushSizes.back());
    });
}

// The picker a swatch opens (double-clicked, or held), on its own: in the
// editor it is a call-out over the panel.
CARVE_STORY ("Flipbook", "FlipbookColourPicker")
{
    story.add ("Palette colour", []
    {
        return std::make_unique<carve::app::FlipbookColourPicker> (juce::Colour (0xff2f5ed8),
                                                                   Flipbook::getDefaultColour (12));
    });
}
