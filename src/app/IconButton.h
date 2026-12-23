#pragma once

#include <cmath>
#include <tuple>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Palette.h"
#include "Shortcuts.h"
#include "TouchUi.h"

namespace carve::app
{

// The symbols the app's buttons carry. Drawn from geometry rather than loaded
// from files, so they take the button's text colour, scale with it, and cost
// nothing to add to a new button.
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
    followPlayhead
};

namespace icons
{
    // Every shape is drawn in a unit square and scaled to `bounds` at the end,
    // so the proportions below are the whole design.
    namespace detail
    {
        inline juce::Path stroked (const juce::Path& centreLine, float width)
        {
            juce::Path out;
            juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
                .createStrokedPath (out, centreLine);
            return out;
        }

        // Degrees clockwise from twelve o'clock, either direction, as a
        // polyline: Path::addCentredArc is fine but this keeps the end points
        // in hand for the arrowheads.
        inline juce::Path arc (juce::Point<float> centre, float radius, float fromDeg, float toDeg,
                               juce::Point<float>* endPoint = nullptr,
                               juce::Point<float>* endDirection = nullptr)
        {
            juce::Path p;
            constexpr int steps = 28;
            juce::Point<float> previous;

            for (int i = 0; i <= steps; ++i)
            {
                const auto a = juce::degreesToRadians (fromDeg + (toDeg - fromDeg) * (float) i / (float) steps);
                const juce::Point<float> pt (centre.x + radius * std::sin (a), centre.y - radius * std::cos (a));

                if (i == 0)
                    p.startNewSubPath (pt);
                else
                    p.lineTo (pt);

                if (i == steps)
                {
                    if (endPoint != nullptr)
                        *endPoint = pt;

                    if (endDirection != nullptr)
                        *endDirection = (pt - previous) / (pt - previous).getDistanceFromOrigin();
                }

                previous = pt;
            }

            return p;
        }

        inline void addArrowHead (juce::Path& into, juce::Point<float> at, juce::Point<float> dir, float size)
        {
            const juce::Point<float> n (-dir.y, dir.x);
            const auto tip = at + dir * (size * 0.6f);
            const auto base = at - dir * (size * 0.4f);
            into.addTriangle (tip, base + n * (size * 0.5f), base - n * (size * 0.5f));
        }
    } // namespace detail

    inline juce::Path make (Icon icon, juce::Rectangle<float> bounds)
    {
        using namespace detail;
        juce::Path p;

        switch (icon)
        {
            case Icon::play:
                p.addTriangle (0.08f, 0.0f, 0.08f, 1.0f, 0.98f, 0.5f);
                break;

            case Icon::pause:
                p.addRectangle (0.06f, 0.0f, 0.32f, 1.0f);
                p.addRectangle (0.62f, 0.0f, 0.32f, 1.0f);
                break;

            case Icon::stop:
                p.addRectangle (0.08f, 0.08f, 0.84f, 0.84f);
                break;

            case Icon::record:
                p.addEllipse (0.06f, 0.06f, 0.88f, 0.88f);
                break;

            case Icon::fastForward:
            case Icon::rewind:
                // Two triangles nose to tail; rewind is the mirror image.
                p.addTriangle (0.0f, 0.12f, 0.0f, 0.88f, 0.5f, 0.5f);
                p.addTriangle (0.5f, 0.12f, 0.5f, 0.88f, 1.0f, 0.5f);
                if (icon == Icon::rewind)
                    p.applyTransform (juce::AffineTransform::scale (-1.0f, 1.0f).translated (1.0f, 0.0f));
                break;

            case Icon::loop:
            {
                juce::Point<float> end, dir;
                p = stroked (arc ({ 0.5f, 0.5f }, 0.36f, 45.0f, 335.0f, &end, &dir), 0.14f);
                addArrowHead (p, end, dir, 0.42f);
                break;
            }

            case Icon::mixer:
            {
                // Three faders: the lines are the slots, the blocks the caps.
                juce::Path slots;
                for (float x : { 0.18f, 0.5f, 0.82f })
                {
                    slots.startNewSubPath (x, 0.06f);
                    slots.lineTo (x, 0.94f);
                }
                p = stroked (slots, 0.1f);
                p.addRoundedRectangle (0.02f, 0.5f, 0.32f, 0.2f, 0.04f);
                p.addRoundedRectangle (0.34f, 0.22f, 0.32f, 0.2f, 0.04f);
                p.addRoundedRectangle (0.66f, 0.6f, 0.32f, 0.2f, 0.04f);
                break;
            }

            case Icon::eraser:
            {
                // A block tipped on its corner, its rubbing end marked off.
                p.addRoundedRectangle (0.12f, 0.32f, 0.76f, 0.36f, 0.06f);
                p.applyTransform (juce::AffineTransform::rotation (-juce::MathConstants<float>::pi / 4.0f, 0.5f, 0.5f));
                juce::Path band;
                band.startNewSubPath (0.38f, 0.38f);
                band.lineTo (0.62f, 0.62f);
                band.applyTransform (juce::AffineTransform::translation (-0.12f, 0.12f));
                p = stroked (p, 0.09f);
                p.addPath (stroked (band, 0.09f));
                break;
            }

            case Icon::fill:
            {
                // A tipped bucket and the drop leaving it.
                juce::Path bucket;
                bucket.startNewSubPath (0.18f, 0.36f);
                bucket.lineTo (0.5f, 0.08f);
                bucket.lineTo (0.82f, 0.4f);
                bucket.lineTo (0.5f, 0.72f);
                bucket.closeSubPath();
                p = stroked (bucket, 0.09f);
                p.addEllipse (0.72f, 0.62f, 0.2f, 0.28f);
                break;
            }

            case Icon::onionSkin:
            {
                // Two sheets, the one behind shown through the one in front
                // as a dashed ghost -- the previous frame. Solid, the pair was
                // the same picture as the action bar's Duplicate.
                juce::Path behind, front;
                behind.addRoundedRectangle (0.06f, 0.1f, 0.58f, 0.58f, 0.06f);
                front.addRoundedRectangle (0.36f, 0.32f, 0.58f, 0.58f, 0.06f);

                const float dashes[] = { 0.09f, 0.07f };
                juce::PathStrokeType (0.08f, juce::PathStrokeType::mitered, juce::PathStrokeType::butt)
                    .createDashedStroke (p, behind, dashes, 2);
                p.addPath (stroked (front, 0.1f));
                break;
            }

            case Icon::eye:
            case Icon::eyeClosed:
            {
                juce::Path lid;
                lid.startNewSubPath (0.04f, 0.5f);
                lid.quadraticTo (0.5f, 0.06f, 0.96f, 0.5f);
                lid.quadraticTo (0.5f, 0.94f, 0.04f, 0.5f);
                p = stroked (lid, 0.08f);

                if (icon == Icon::eye)
                {
                    p.addEllipse (0.36f, 0.36f, 0.28f, 0.28f);
                }
                else
                {
                    juce::Path slash;
                    slash.startNewSubPath (0.12f, 0.88f);
                    slash.lineTo (0.88f, 0.12f);
                    p.addPath (stroked (slash, 0.08f));
                }
                break;
            }

            case Icon::fullScreen:
            {
                // Four corners, pointing out.
                juce::Path corners;
                for (const auto& [x, y, dx, dy] : { std::array<float, 4> { 0.1f, 0.1f, 1.0f, 1.0f },
                                                    std::array<float, 4> { 0.9f, 0.1f, -1.0f, 1.0f },
                                                    std::array<float, 4> { 0.1f, 0.9f, 1.0f, -1.0f },
                                                    std::array<float, 4> { 0.9f, 0.9f, -1.0f, -1.0f } })
                {
                    corners.startNewSubPath (x, y + dy * 0.3f);
                    corners.lineTo (x, y);
                    corners.lineTo (x + dx * 0.3f, y);
                }
                p = stroked (corners, 0.1f);
                break;
            }

            case Icon::video:
            {
                // A screen with a play triangle on it.
                juce::Path frame;
                frame.addRoundedRectangle (0.06f, 0.16f, 0.88f, 0.68f, 0.1f);
                p = stroked (frame, 0.1f);
                p.addTriangle (0.4f, 0.34f, 0.4f, 0.66f, 0.68f, 0.5f);
                break;
            }

            case Icon::exportFile:
            {
                // An arrow up and out of a tray.
                juce::Path tray;
                tray.startNewSubPath (0.1f, 0.56f);
                tray.lineTo (0.1f, 0.94f);
                tray.lineTo (0.9f, 0.94f);
                tray.lineTo (0.9f, 0.56f);
                p = stroked (tray, 0.13f);
                p.addRectangle (0.42f, 0.24f, 0.16f, 0.46f);
                p.addTriangle (0.5f, 0.0f, 0.2f, 0.34f, 0.8f, 0.34f);
                break;
            }

            case Icon::undo:
            case Icon::redo:
            {
                // A curl over the top, ending on the left with the head
                // pointing down; redo is the same thing mirrored.
                juce::Point<float> end, dir;
                p = stroked (arc ({ 0.5f, 0.54f }, 0.34f, 118.0f, -98.0f, &end, &dir), 0.14f);
                addArrowHead (p, end, dir, 0.44f);

                if (icon == Icon::redo)
                    p.applyTransform (juce::AffineTransform::scale (-1.0f, 1.0f).translated (1.0f, 0.0f));
                break;
            }

            case Icon::save:
                // The floppy, with the label slot and the shutter cut out of
                // it -- even-odd winding makes the inner rectangles holes.
                p.addRoundedRectangle (0.04f, 0.04f, 0.92f, 0.92f, 0.12f);
                p.addRectangle (0.26f, 0.04f, 0.42f, 0.28f);
                p.addRectangle (0.22f, 0.58f, 0.56f, 0.38f);
                p.setUsingNonZeroWinding (false);
                break;

            case Icon::open:
                // A folder, tab and all, as one silhouette.
                p.startNewSubPath (0.04f, 0.14f);
                p.lineTo (0.4f, 0.14f);
                p.lineTo (0.5f, 0.28f);
                p.lineTo (0.96f, 0.28f);
                p.lineTo (0.96f, 0.86f);
                p.lineTo (0.04f, 0.86f);
                p.closeSubPath();
                break;

            case Icon::instrument:
            {
                // One cycle of a sine: the signal a synth makes.
                juce::Path wave;
                constexpr int steps = 32;
                for (int i = 0; i <= steps; ++i)
                {
                    const auto x = (float) i / (float) steps;
                    const auto y = 0.5f - 0.34f * std::sin (x * juce::MathConstants<float>::twoPi);
                    if (i == 0) wave.startNewSubPath (0.02f + x * 0.96f, y);
                    else        wave.lineTo (0.02f + x * 0.96f, y);
                }
                p = stroked (wave, 0.14f);
                break;
            }

            case Icon::pianoRoll:
            {
                // A stretch of keyboard: the frame, and three black keys.
                juce::Path frame;
                frame.addRectangle (0.06f, 0.1f, 0.88f, 0.8f);
                p = stroked (frame, 0.1f);
                for (float x : { 0.22f, 0.44f, 0.66f })
                    p.addRectangle (x, 0.1f, 0.12f, 0.44f);
                break;
            }

            case Icon::plus:
                p.addRectangle (0.42f, 0.04f, 0.16f, 0.92f);
                p.addRectangle (0.04f, 0.42f, 0.92f, 0.16f);
                break;

            case Icon::clone:
            {
                // Two cards: the one behind is an outline, the one in front is
                // solid, which is what says "and now there are two".
                juce::Path back;
                back.addRectangle (0.34f, 0.04f, 0.62f, 0.62f);
                p = stroked (back, 0.1f);
                p.addRectangle (0.04f, 0.34f, 0.62f, 0.62f);
                break;
            }

            case Icon::settings:
            {
                // A gear: eight square-cut teeth round a ring, the hole in
                // the middle left by even-odd winding.
                const juce::Point<float> c (0.5f, 0.5f);
                constexpr float inner = 0.33f, outer = 0.47f;
                const auto at = [c] (float degrees, float radius)
                {
                    const auto a = juce::degreesToRadians (degrees);
                    return juce::Point<float> (c.x + radius * std::sin (a), c.y - radius * std::cos (a));
                };

                for (int tooth = 0; tooth < 8; ++tooth)
                {
                    const auto mid = 45.0f * (float) tooth;

                    if (tooth == 0)
                        p.startNewSubPath (at (mid - 14.0f, inner));
                    else
                        p.lineTo (at (mid - 14.0f, inner));

                    p.lineTo (at (mid - 9.0f, outer));
                    p.lineTo (at (mid + 9.0f, outer));
                    p.lineTo (at (mid + 14.0f, inner));
                }

                p.closeSubPath();
                p.addEllipse (c.x - 0.14f, c.y - 0.14f, 0.28f, 0.28f);
                p.setUsingNonZeroWinding (false);
                break;
            }

            case Icon::selectRectangle:
            {
                // A dashed square: the marching ants round a selection.
                juce::Path square;
                square.addRectangle (0.1f, 0.1f, 0.8f, 0.8f);
                const float dashes[] { 0.16f, 0.1f };
                juce::PathStrokeType (0.1f).createDashedStroke (p, square, dashes, 2);
                break;
            }

            case Icon::lasso:
            {
                // A loop of rope, dashed like a selection, its tail hanging
                // down to the left.
                juce::Path loop;
                loop.addEllipse (0.12f, 0.08f, 0.8f, 0.56f);
                const float dashes[] { 0.14f, 0.09f };
                juce::PathStrokeType (0.1f).createDashedStroke (p, loop, dashes, 2);

                juce::Path tail;
                tail.startNewSubPath (0.3f, 0.6f);
                tail.quadraticTo (0.36f, 0.82f, 0.16f, 0.94f);
                p.addPath (stroked (tail, 0.1f));
                break;
            }

            case Icon::paste:
            {
                // A clipboard: the board outlined, the clip across its top
                // solid, and a sheet's lines on it.
                juce::Path board;
                board.addRoundedRectangle (0.14f, 0.12f, 0.72f, 0.84f, 0.08f);
                juce::Path lines;
                lines.startNewSubPath (0.32f, 0.48f);   lines.lineTo (0.68f, 0.48f);
                lines.startNewSubPath (0.32f, 0.68f);   lines.lineTo (0.6f, 0.68f);
                p = stroked (board, 0.1f);
                p.addPath (stroked (lines, 0.09f));
                p.addRoundedRectangle (0.32f, 0.02f, 0.36f, 0.2f, 0.05f);
                break;
            }

            case Icon::sidePanel:
            {
                // A window with its right-hand column filled: the panel that
                // slides out from that side.
                juce::Path frame;
                frame.addRoundedRectangle (0.06f, 0.14f, 0.88f, 0.72f, 0.08f);
                p = stroked (frame, 0.1f);
                p.addRectangle (0.58f, 0.14f, 0.36f, 0.72f);
                break;
            }

            case Icon::menu:
                for (float x : { 0.16f, 0.5f, 0.84f })
                    p.addEllipse (x - 0.11f, 0.39f, 0.22f, 0.22f);
                break;

            case Icon::pencil:
                // Built lying flat, then tipped to point down-left.
                p.addRectangle (0.16f, 0.39f, 0.58f, 0.22f);       // body
                p.addTriangle (0.16f, 0.39f, 0.16f, 0.61f, 0.0f, 0.5f);   // tip
                p.addRectangle (0.8f, 0.39f, 0.16f, 0.22f);        // cap
                p.applyTransform (juce::AffineTransform::rotation (-juce::MathConstants<float>::pi / 4.0f, 0.5f, 0.5f));
                break;

            case Icon::select:
                // The pointer itself.
                p.startNewSubPath (0.18f, 0.04f);
                p.lineTo (0.18f, 0.8f);
                p.lineTo (0.38f, 0.62f);
                p.lineTo (0.52f, 0.96f);
                p.lineTo (0.66f, 0.9f);
                p.lineTo (0.52f, 0.58f);
                p.lineTo (0.78f, 0.58f);
                p.closeSubPath();
                break;

            case Icon::folder:
                // The same silhouette as `open`, kept as its own name so the
                // browser's rows and the file menu can part ways later.
                p = make (Icon::open, { 0.0f, 0.0f, 1.0f, 1.0f });
                break;

            case Icon::audioFile:
                // A handful of waveform bars: the shape a sample has in every
                // editor, at a size where a real waveform would be noise.
                for (auto [x, h] : { std::pair { 0.08f, 0.36f }, std::pair { 0.3f, 0.86f },
                                     std::pair { 0.52f, 0.6f }, std::pair { 0.74f, 0.96f } })
                    p.addRoundedRectangle (x, 0.5f - h * 0.5f, 0.18f, h, 0.05f);
                break;

            case Icon::star:
            {
                // Five points, the outer radius on the unit square's edge.
                constexpr float outer = 0.5f, inner = 0.2f;
                for (int i = 0; i < 10; ++i)
                {
                    const auto a = juce::MathConstants<float>::pi * (float) i / 5.0f;
                    const auto r = (i % 2 == 0) ? outer : inner;
                    const juce::Point<float> pt (0.5f + r * std::sin (a), 0.52f - r * std::cos (a));
                    if (i == 0) p.startNewSubPath (pt);
                    else        p.lineTo (pt);
                }
                p.closeSubPath();
                break;
            }

            case Icon::arrowUp:
                // Out of the folder and up a level: a stem with a head on top.
                p.addRectangle (0.42f, 0.36f, 0.16f, 0.6f);
                p.addTriangle (0.5f, 0.02f, 0.14f, 0.44f, 0.86f, 0.44f);
                break;

            case Icon::speaker:
            {
                // A cone, and one sound wave in front of it.
                p.addRectangle (0.04f, 0.34f, 0.2f, 0.32f);
                p.addQuadrilateral (0.2f, 0.34f, 0.5f, 0.08f, 0.5f, 0.92f, 0.2f, 0.66f);
                p.addPath (stroked (arc ({ 0.5f, 0.5f }, 0.34f, 40.0f, 140.0f), 0.12f));
                break;
            }

            case Icon::capture:
            {
                // The record dot, framed by the corners of a viewfinder: what
                // was played, grabbed after the fact.
                juce::Path corners;
                for (auto [x, y, dx, dy] : { std::tuple (0.06f, 0.06f, 1.0f, 1.0f), std::tuple (0.94f, 0.06f, -1.0f, 1.0f),
                                             std::tuple (0.06f, 0.94f, 1.0f, -1.0f), std::tuple (0.94f, 0.94f, -1.0f, -1.0f) })
                {
                    corners.startNewSubPath (x, y + dy * 0.26f);
                    corners.lineTo (x, y);
                    corners.lineTo (x + dx * 0.26f, y);
                }
                p = stroked (corners, 0.1f);
                p.addEllipse (0.3f, 0.3f, 0.4f, 0.4f);
                break;
            }

            case Icon::followPlayhead:
            {
                // The playhead, and the arrow of the view going after it.
                p.addRectangle (0.1f, 0.04f, 0.11f, 0.92f);
                juce::Path shaft;
                shaft.startNewSubPath (0.36f, 0.5f);
                shaft.lineTo (0.7f, 0.5f);
                p.addPath (stroked (shaft, 0.11f));
                p.addTriangle (0.64f, 0.24f, 0.98f, 0.5f, 0.64f, 0.76f);
                break;
            }

            case Icon::keyboard:
            {
                // A computer keyboard: the case, two rows of keys and a space bar.
                juce::Path frame;
                frame.addRoundedRectangle (0.04f, 0.2f, 0.92f, 0.6f, 0.08f);
                p = stroked (frame, 0.08f);

                for (int row = 0; row < 2; ++row)
                    for (int key = 0; key < 5; ++key)
                        p.addRectangle (0.17f + (float) key * 0.14f, 0.32f + (float) row * 0.14f, 0.09f, 0.08f);

                p.addRectangle (0.3f, 0.62f, 0.4f, 0.07f);
                break;
            }

            case Icon::trash:
                // A bin with its lid lifted a little, the handle on the lid,
                // and two slots down the can so it reads as a can and not a
                // box. Even-odd makes the slots holes.
                p.addRectangle (0.36f, 0.02f, 0.28f, 0.1f);                // handle
                p.addRoundedRectangle (0.06f, 0.1f, 0.88f, 0.12f, 0.04f);   // lid
                p.startNewSubPath (0.14f, 0.28f);                          // can, narrowing down
                p.lineTo (0.86f, 0.28f);
                p.lineTo (0.79f, 0.98f);
                p.lineTo (0.21f, 0.98f);
                p.closeSubPath();
                p.addRectangle (0.34f, 0.40f, 0.09f, 0.46f);
                p.addRectangle (0.57f, 0.40f, 0.09f, 0.46f);
                p.setUsingNonZeroWinding (false);
                break;

            case Icon::rowsTaller:
            case Icon::rowsShorter:
                // Vertical zoom: two rules, and arrows pushing them apart or
                // drawing them together -- the magnifier is the other axis.
                p.addRectangle (0.06f, 0.0f, 0.88f, 0.1f);
                p.addRectangle (0.06f, 0.9f, 0.88f, 0.1f);

                if (icon == Icon::rowsTaller)
                {
                    p.addRectangle (0.44f, 0.34f, 0.12f, 0.32f);
                    p.addTriangle (0.5f, 0.18f, 0.26f, 0.4f, 0.74f, 0.4f);
                    p.addTriangle (0.5f, 0.82f, 0.26f, 0.6f, 0.74f, 0.6f);
                }
                else
                {
                    p.addRectangle (0.06f, 0.46f, 0.88f, 0.08f);
                    p.addTriangle (0.5f, 0.4f, 0.28f, 0.18f, 0.72f, 0.18f);
                    p.addTriangle (0.5f, 0.6f, 0.28f, 0.82f, 0.72f, 0.82f);
                }
                break;

            case Icon::pitchCurve:
            {
                // A sung line: a scoop up into a held note that wavers.
                juce::Path line;
                line.startNewSubPath (0.04f, 0.86f);
                line.cubicTo (0.22f, 0.86f, 0.24f, 0.42f, 0.4f, 0.42f);

                for (int i = 0; i < 3; ++i)
                {
                    const auto x = 0.4f + (float) i * 0.18f;
                    line.quadraticTo (x + 0.045f, 0.28f, x + 0.09f, 0.42f);
                    line.quadraticTo (x + 0.135f, 0.56f, x + 0.18f, 0.42f);
                }

                p = stroked (line, 0.12f);
                break;
            }

            case Icon::magnet:
            {
                // A horseshoe, open at the top, with its two poles marked off.
                juce::Path shoe;
                shoe.startNewSubPath (0.2f, 0.36f);
                shoe.lineTo (0.2f, 0.54f);
                shoe.cubicTo (0.2f, 1.0f, 0.8f, 1.0f, 0.8f, 0.54f);
                shoe.lineTo (0.8f, 0.36f);
                p = stroked (shoe, 0.26f);
                p.addRectangle (0.07f, 0.04f, 0.26f, 0.24f);
                p.addRectangle (0.67f, 0.04f, 0.26f, 0.24f);
                break;
            }

            case Icon::zoomIn:
            case Icon::zoomOut:
            {
                // A magnifier: the lens is a stroked circle, so it stays a ring
                // without needing even-odd, and the handle starts at its rim.
                juce::Path lens;
                lens.addEllipse (0.06f, 0.06f, 0.66f, 0.66f);
                p = stroked (lens, 0.12f);

                juce::Path handle;
                handle.startNewSubPath (0.62f, 0.62f);
                handle.lineTo (0.94f, 0.94f);
                p.addPath (stroked (handle, 0.16f));

                p.addRectangle (0.24f, 0.35f, 0.3f, 0.09f);
                if (icon == Icon::zoomIn)
                    p.addRectangle (0.345f, 0.245f, 0.09f, 0.3f);
                break;
            }
        }

        p.applyTransform (juce::AffineTransform::scale (bounds.getWidth(), bounds.getHeight())
                              .translated (bounds.getX(), bounds.getY()));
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
        const auto iconSize = fixedIconSize > 0.0f ? fixedIconSize : juce::jlimit (9.0f, 13.0f, (float) height * 0.42f);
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
                                                   : juce::jlimit (9.0f, 13.0f, (float) getHeight() * 0.42f);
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
                             ? juce::Colour (palette::accent)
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
