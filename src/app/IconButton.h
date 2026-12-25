#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "IconoirPaths.h"
#include "Palette.h"
#include "Shortcuts.h"
#include "TouchUi.h"

namespace carve::app
{

// The symbols the app's buttons carry, from Iconoir (https://iconoir.com).
// Compiled in as path data rather than loaded from files, so they take the
// button's text colour and scale with it. To add one, see
// scripts/generate-iconoir.py, then glyphFor below.
enum class Icon
{
    play, pause, stop, record, loop, rewind, fastForward,
    mixer, exportFile, undo, redo, save, open,
    instrument, pianoRoll,
    plus, clone, menu,
    pencil, select,
    zoomIn, zoomOut, rowsTaller, rowsShorter,
    folder, audioFile, star, arrowUp, speaker,
    capture, keyboard,
    trash, magnet,
    pitchCurve,
    video,
    eraser, fill, onionSkin, eye, eyeClosed,
    fullScreen, sidePanel,
    paste, settings,
    selectRectangle, lasso,
    followPlayhead,
    minus, cut, check, close,
    move, stretch, duplicate, openWindow,
    putAwayLeft, putAwayRight,
    back, noteLane, layers
};

namespace icons
{
    // What Iconoir has no picture of, drawn here to its rules: a 24 x 24 grid,
    // lines of 1.5 with round ends.
    namespace drawn
    {
        // A stretch of keyboard: the frame, two black keys, and the gaps
        // between the white ones under them.
        inline constexpr iconoir::Glyph pianoRoll
        {
            "M3.6 4H20.4C20.7314 4 21 4.26863 21 4.6V19.4C21 19.7314 20.7314 20 20.4 20H3.6"
            "C3.26863 20 3 19.7314 3 19.4V4.6C3 4.26863 3.26863 4 3.6 4Z M9 13V20 M15 13V20",
            "M8.25 4H9.75V12.5H8.25Z M14.25 4H15.75V12.5H14.25Z"
        };

        // Bars of different heights, one per note.
        inline constexpr iconoir::Glyph noteLane
        {
            "M3 20H21 M6 16V11 M10 16V5 M14 16V9 M18 16V13",
            ""
        };

        // Sheets one over another.
        inline constexpr iconoir::Glyph layers
        {
            "M12 3.5L21 8.5L12 13.5L3 8.5Z M3 12.5L12 17.5L21 12.5 M3 16.5L12 21.5L21 16.5",
            ""
        };

        // The arrow every phone app goes back by.
        inline constexpr iconoir::Glyph back
        {
            "M15 5L8 12L15 19",
            ""
        };

        // The record dot, framed by the corners of a viewfinder: what was
        // played, grabbed after the fact.
        inline constexpr iconoir::Glyph capture
        {
            "M7 3H3V7 M17 3H21V7 M7 21H3V17 M17 21H21V17",
            "M12 15.5C13.933 15.5 15.5 13.933 15.5 12C15.5 10.067 13.933 8.5 12 8.5"
            "C10.067 8.5 8.5 10.067 8.5 12C8.5 13.933 10.067 15.5 12 15.5Z"
        };

        // A computer keyboard: the case, two rows of keys and a space bar.
        inline constexpr iconoir::Glyph keyboard
        {
            "M2.6 5H21.4C21.7314 5 22 5.26863 22 5.6V18.4C22 18.7314 21.7314 19 21.4 19H2.6"
            "C2.26863 19 2 18.7314 2 18.4V5.6C2 5.26863 2.26863 5 2.6 5Z "
            "M6 8.8H6.01 M10 8.8H10.01 M14 8.8H14.01 M18 8.8H18.01 "
            "M6 12H6.01 M10 12H10.01 M14 12H14.01 M18 12H18.01 M8.5 15.3H15.5",
            ""
        };

        // A loop of rope, its knot and its tail.
        inline constexpr iconoir::Glyph lasso
        {
            "M9.2 15.7C10.1 15.9 11 16 12 16C16.97 16 21 13.31 21 9.5C21 5.69 16.97 3 12 3"
            "C7.03 3 3 5.69 3 9.5C3 11.6 4 13.4 5.4 14.6 "
            "M7 18.5C8.1 18.5 9 17.6 9 16.5C9 15.4 8.1 14.5 7 14.5C5.9 14.5 5 15.4 5 16.5C5 17.6 5.9 18.5 7 18.5Z "
            "M7 18.5C7 20 6.2 21 4.5 21.5",
            ""
        };

        // The playhead, and the arrow of the view going after it.
        inline constexpr iconoir::Glyph followPlayhead
        {
            "M4 4V20 M9 12H20.5 M15.5 7L20.5 12L15.5 17",
            ""
        };

        // An arrow each way. Iconoir's own four arrows point at the corners,
        // which is the picture on the full screen button.
        inline constexpr iconoir::Glyph move
        {
            "M12 2.5V21.5 M2.5 12H21.5 M9 5.5L12 2.5L15 5.5 M9 18.5L12 21.5L15 18.5 "
            "M5.5 9L2.5 12L5.5 15 M18.5 9L21.5 12L18.5 15",
            ""
        };
    } // namespace drawn

    inline const iconoir::Glyph& glyphFor (Icon icon)
    {
        switch (icon)
        {
            case Icon::play:             return iconoir::play;
            case Icon::pause:            return iconoir::pause;
            case Icon::stop:             return iconoir::square;
            case Icon::record:           return iconoir::circle;
            case Icon::loop:             return iconoir::repeat;
            case Icon::rewind:           return iconoir::rewind;
            case Icon::fastForward:      return iconoir::forward;
            case Icon::mixer:            return iconoir::candlestickChart;
            case Icon::exportFile:       return iconoir::shareIos;
            case Icon::undo:             return iconoir::undo;
            case Icon::redo:             return iconoir::redo;
            case Icon::save:             return iconoir::floppyDisk;
            case Icon::open:             return iconoir::folder;
            case Icon::instrument:       return iconoir::sineWave;
            case Icon::pianoRoll:        return drawn::pianoRoll;
            case Icon::plus:             return iconoir::plus;
            case Icon::clone:            return iconoir::copy;
            case Icon::menu:             return iconoir::moreHoriz;
            case Icon::pencil:           return iconoir::editPencil;
            case Icon::select:           return iconoir::cursorPointer;
            case Icon::zoomIn:           return iconoir::zoomIn;
            case Icon::zoomOut:          return iconoir::zoomOut;
            case Icon::rowsTaller:       return iconoir::expandLines;
            case Icon::rowsShorter:      return iconoir::compressLines;
            case Icon::folder:           return iconoir::folder;
            case Icon::audioFile:        return iconoir::voice;
            case Icon::star:             return iconoir::star;
            case Icon::arrowUp:          return iconoir::arrowUp;
            case Icon::speaker:          return iconoir::soundHigh;
            case Icon::capture:          return drawn::capture;
            case Icon::keyboard:         return drawn::keyboard;
            case Icon::trash:            return iconoir::trash;
            case Icon::magnet:           return iconoir::magnet;
            case Icon::pitchCurve:       return iconoir::easeCurveControlPoints;
            case Icon::video:            return iconoir::mediaVideo;
            case Icon::eraser:           return iconoir::erase;
            case Icon::fill:             return iconoir::fillColor;
            case Icon::onionSkin:        return iconoir::intersect;
            case Icon::eye:              return iconoir::eye;
            case Icon::eyeClosed:        return iconoir::eyeClosed;
            case Icon::fullScreen:       return iconoir::expand;
            case Icon::sidePanel:        return iconoir::layoutRight;
            case Icon::paste:            return iconoir::pasteClipboard;
            case Icon::settings:         return iconoir::settings;
            case Icon::selectRectangle:  return iconoir::squareDashed;
            case Icon::lasso:            return drawn::lasso;
            case Icon::followPlayhead:   return drawn::followPlayhead;
            case Icon::minus:            return iconoir::minus;
            case Icon::cut:              return iconoir::scissor;
            case Icon::check:            return iconoir::check;
            case Icon::close:            return iconoir::xmark;
            case Icon::move:             return drawn::move;
            case Icon::stretch:          return iconoir::horizontalSplit;
            case Icon::duplicate:        return iconoir::multiplePagesPlus;
            case Icon::openWindow:       return iconoir::openNewWindow;
            case Icon::back:             return drawn::back;
            case Icon::noteLane:         return drawn::noteLane;
            case Icon::layers:           return drawn::layers;
            case Icon::putAwayLeft:
            case Icon::putAwayRight:     return iconoir::sidebarCollapse;   // the right one turned round (make)
        }

        jassertfalse;
        return iconoir::square;
    }

    // `shape` with every outline running clockwise. The stroke of a closed
    // shape is two outlines, one inside the other and running opposite ways,
    // which is what leaves the middle empty; running the same way, they fill
    // it (by the non-zero rule).
    inline juce::Path clockwise (const juce::Path& shape)
    {
        juce::Path out;
        std::vector<juce::Point<float>> points;

        const auto addOutline = [&]
        {
            if (points.empty())
                return;

            auto area = 0.0f;

            for (size_t i = 0; i < points.size(); ++i)
            {
                const auto a = points[i], b = points[(i + 1) % points.size()];
                area += a.x * b.y - b.x * a.y;
            }

            if (area < 0.0f)
                std::reverse (points.begin(), points.end());

            for (size_t i = 0; i < points.size(); ++i)
                i == 0 ? out.startNewSubPath (points[i]) : out.lineTo (points[i]);

            out.closeSubPath();
            points.clear();
        };

        for (juce::PathFlatteningIterator it (shape, {}, 0.02f); it.next();)
        {
            if (it.subPathIndex == 0)   // a line's place in its outline: the first
            {
                addOutline();
                points.push_back ({ it.x1, it.y1 });
            }

            points.push_back ({ it.x2, it.y2 });
        }

        addOutline();
        return out;
    }

    // The icon to fill, in the largest square that fits in the middle of
    // `bounds`.
    inline juce::Path make (Icon icon, juce::Rectangle<float> bounds)
    {
        struct Shape { juce::Path stroke, fill; };

        // Parsed once each. Only ever drawn from the message thread.
        static std::map<Icon, Shape> parsed;
        auto found = parsed.find (icon);

        if (found == parsed.end())
        {
            const auto& glyph = glyphFor (icon);
            found = parsed.emplace (icon, Shape { juce::Drawable::parseSVGPath (glyph.stroke),
                                                  juce::Drawable::parseSVGPath (glyph.fill) }).first;
        }

        // Iconoir leaves a margin round every icon, for setting them in text.
        // Here the layout leaves its own, so that one is cut off: the widest
        // icons reach 1.25 to 22.75.
        constexpr float grid = 24.0f, used = 21.5f;
        const auto scale = juce::jmin (bounds.getWidth(), bounds.getHeight()) / used;
        const auto transform = juce::AffineTransform::translation (-grid * 0.5f, -grid * 0.5f)
                                   .scaled (icon == Icon::putAwayRight ? -scale : scale, scale)
                                   .translated (bounds.getCentre());

        // Iconoir's own weight, but never so thin that a small one fades.
        const auto lineWidth = juce::jmax (1.5f * scale, 1.2f);

        const juce::PathStrokeType pen (lineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

        juce::Path p, solid;
        pen.createStrokedPath (p, found->second.stroke, transform, 4.0f);
        pen.createStrokedPath (solid, found->second.fill, transform, 4.0f);
        p.addPath (clockwise (solid));
        return p;
    }
} // namespace icons

//==============================================================================
// A TextButton that carries a symbol beside its word, or a symbol alone when
// the word is empty. Buttons are found by shape long before they are read,
// which is what a row of same-looking word-buttons was missing.
//
// The background is still the look and feel's, so these sit among plain
// TextButtons without looking like a different kind of thing, and toggle
// colours, connected edges, radio groups and tooltips all work as before --
// only what is painted on top is ours.
class IconButton : public juce::TextButton
{
public:
    IconButton (const juce::String& buttonText, Icon initialIcon)
        : juce::TextButton (buttonText), icon (initialIcon)
    {
    }

    void setIcon (Icon newIcon)
    {
        if (icon == newIcon)
            return;

        icon = newIcon;
        repaint();
    }

    Icon getIcon() const  { return icon; }

    // Names the key as it is now (Shortcuts.h), not as it was when it was set.
    juce::String getTooltip() override  { return shortcuts::fill (juce::TextButton::getTooltip()); }

    // No background at all: the symbol sits straight on the bar, and only
    // lights up under the pointer or when toggled on. For the controls that
    // are glanced at rather than read -- loop, undo, redo -- where a row of
    // bordered boxes was more frame than content.
    void setFlat (bool shouldBeFlat)
    {
        flat = shouldBeFlat;
        repaint();
    }

    // For a flat button that is a switch -- a panel shown or hidden -- the
    // on colour behind it while on, as a bordered button has. Flat buttons
    // whose symbol already says it (play turning to pause) leave it off.
    void setFilledWhenOn (bool shouldFill)
    {
        filledWhenOn = shouldFill;
        repaint();
    }

    // A symbol this big rather than one sized from the button: for buttons
    // that are only their symbol and are aimed at all the time -- play, stop.
    void setIconSize (float size)
    {
        fixedIconSize = size;
        repaint();
    }

    // How wide the button has to be, at this height, to show its symbol and
    // its word whole with `padding` either side -- for a layout that measures
    // rather than guessing (a translation is often longer than the English).
    int getWidthForText (int height, int padding)
    {
        const auto font = getLookAndFeel().getTextButtonFont (*this, height);
        const auto label = getButtonText();
        const auto iconSize = fixedIconSize > 0.0f ? fixedIconSize : sizeFor (height);
        const auto textWidth = label.isEmpty() ? 0.0f : juce::GlyphArrangement::getStringWidth (font, label) + iconGap;
        return (int) std::ceil (iconSize + textWidth) + 2 * padding;
    }

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        auto& lf = getLookAndFeel();

        if (flat)
        {
            const auto box = getLocalBounds().toFloat().reduced (1.0f);

            // A switch that is on keeps its colour, as a bordered one does.
            if (filledWhenOn && getToggleState())
            {
                g.setColour (findColour (buttonOnColourId).withMultipliedAlpha (isEnabled() ? 1.0f : palette::disabledAlpha));
                g.fillRoundedRectangle (box, 4.0f);
            }

            if (isEnabled() && (highlighted || down))
            {
                g.setColour (juce::Colours::white.withAlpha (down ? 0.16f : 0.08f));
                g.fillRoundedRectangle (box, 4.0f);
            }
        }
        else
        {
            lf.drawButtonBackground (g, *this,
                                     findColour (getToggleState() ? buttonOnColourId : buttonColourId),
                                     highlighted, down);
        }

        const auto font = lf.getTextButtonFont (*this, getHeight());
        const auto label = getButtonText();
        const auto textWidth = label.isEmpty() ? 0.0f
                                               : (float) juce::GlyphArrangement::getStringWidthInt (font, label);

        // The symbol is sized from the button, so a toolbar button and a
        // transport button each get one in proportion.
        const auto iconSize = fixedIconSize > 0.0f ? fixedIconSize
                                                   : sizeFor (getHeight());
        const auto gap = label.isEmpty() ? 0.0f : iconGap;

        // Icon and word are centred as one block, so a button whose word
        // changes -- Play to Pause -- does not shuffle its symbol about.
        const auto area = getLocalBounds().toFloat().reduced (5.0f, 0.0f);
        const auto blockWidth = iconSize + gap + textWidth;
        const auto x = area.getX() + juce::jmax (0.0f, (area.getWidth() - blockWidth) * 0.5f);

        // The look and feel's on-ink is dark, for a symbol on an amber box.
        // A flat switch that is on with no box behind it lights its symbol
        // amber instead, unless it was given a colour of its own.
        const bool on = getToggleState();
        const auto ink = (on && flat && ! filledWhenOn && ! isColourSpecified (textColourOnId))
                             ? palette::accent()
                             : findColour (on ? textColourOnId : textColourOffId);
        g.setColour (ink.withMultipliedAlpha (isEnabled() ? 1.0f : palette::disabledAlpha));

        g.fillPath (icons::make (icon, { x, area.getCentreY() - iconSize * 0.5f, iconSize, iconSize }));

        if (! label.isEmpty())
        {
            g.setFont (font);
            g.drawText (label, juce::Rectangle<float> (x + iconSize + gap, area.getY(),
                                                       textWidth, area.getHeight()),
                        juce::Justification::centredLeft, false);
        }
    }

private:
    static constexpr float iconGap = 5.0f;

    // An outline needs more room than a solid shape did to be read.
    static float sizeFor (int buttonHeight)  { return juce::jlimit (11.0f, 16.0f, (float) buttonHeight * 0.54f); }

    Icon icon;
    bool flat = false;
    bool filledWhenOn = false;
    float fixedIconSize = 0.0f;   // 0: sized from the button

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (IconButton)
};

//==============================================================================
// The strip of tools above a view that shows time running left to right. The
// playlist has one and the piano roll has one, and to anyone using them they
// are the same strip: the same pencil, the same rubber band, the same pair of
// zoom buttons.
//
// They were laid out separately, each with its own hand-written pixel widths,
// and came out 18px tall in the playlist against 24px in the piano roll --
// which IconButton then turned into two different icon sizes and two different
// font sizes, since it takes both from the button's height. Nobody chose that;
// it is what two sets of numbers do when they are written a month apart. So
// the numbers live here, once.
namespace toolStrip
{
    // On a touch screen the strip is the height of a finger's target, and
    // its buttons as near to that as the padding allows.
    constexpr int height = forTouch (34, touchTarget::minimum + 4);  // the strip itself
    constexpr int verticalPadding = 5; // above and below the buttons
    constexpr int buttonHeight = height - verticalPadding * 2;

    constexpr int toolWidth = 70;      // "Paint" / "Draw", "Select"
    constexpr int zoomWidth = forTouch (24, touchTarget::button);  // the two magnifiers, which carry no word
} // namespace toolStrip

} // namespace carve::app
