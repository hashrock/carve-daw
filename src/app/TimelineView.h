#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "KeyScroll.h"
#include "PlayheadFollower.h"
#include "Shortcuts.h"

// Machinery the playlist and the piano roll both need. They are different
// enough to be separate components -- one shows generators against time, the
// other pitches against time -- but they zoom identically, and were each
// carrying their own copy of it.

namespace carve::app
{

// The most bars a length can be set to by hand -- the piano roll's ruler and
// the clip panel's two length steppers. The model has no ceiling; this one
// is only where the controls stop, and it is one number so that a pattern
// the ruler can make is one the panel can show. A whole song imported from
// MIDI is a single pattern before it is cut up, so it is generous.
inline constexpr double maxEditableBars = 1024.0;

// Zoom that keeps whatever is under anchorX under anchorX afterwards.
//
// The order is easy to get subtly wrong, which is the reason this is shared
// rather than written twice: the anchor beat has to be read before the scale
// moves, the view has to be resized to the new scale before the viewport is
// repositioned, and the anchor's offset has to be measured in screen space
// rather than in content space.
template <typename BeatAtX, typename XAtBeat, typename ApplyScale>
void zoomAroundAnchor (const juce::Component& view, float anchorX,
                       BeatAtX&& beatAtX, XAtBeat&& xAtBeat, ApplyScale&& applyScale)
{
    auto* viewport = view.findParentComponentOfClass<juce::Viewport>();
    const auto anchorBeat = beatAtX (anchorX);
    const auto anchorScreenX = juce::roundToInt (anchorX)
                                   - (viewport != nullptr ? viewport->getViewPositionX() : 0);

    applyScale();

    if (viewport != nullptr)
        viewport->setViewPosition (juce::jmax (0, juce::roundToInt (xAtBeat (anchorBeat)) - anchorScreenX),
                                   viewport->getViewPositionY());
}

// The scroll keys, as far as Settings > Editing has them go: a part of the
// view, so it is the same at any zoom. `run` is the view's own. False when the
// key is not one of them.
inline bool scrollByKey (juce::Viewport* viewport, KeyScroll& run, const juce::KeyPress& key)
{
    using shortcuts::Command;
    const auto held = [&key] (Command command)  { return shortcuts::matches (key, command) ? 1 : 0; };
    const juce::Point<int> way { held (Command::scrollRight) - held (Command::scrollLeft),
                                 held (Command::scrollDown) - held (Command::scrollUp) };

    if (viewport == nullptr || way.isOrigin())
        return false;

    const auto extent = way.x != 0 ? viewport->getViewWidth() : viewport->getViewHeight();
    const auto distance = run.press (shortcuts::keyScrolling(), way.x, way.y, extent, juce::Time::getMillisecondCounter());
    viewport->setViewPosition (viewport->getViewPosition() + way * distance);
    return true;
}

// One tick of following the playhead (see PlayheadFollower) for a view inside
// a viewport. Only sideways: which rows are on show is the user's business.
inline void followPlayheadIn (juce::Viewport& viewport, PlayheadFollower& follower, bool active,
                              std::optional<int> playheadX, int pinnedLeft)
{
    const auto* content = viewport.getViewedComponent();

    if (content == nullptr)
        return;

    const PlayheadFollower::View view { viewport.getViewPositionX(), viewport.getMaximumVisibleWidth(),
                                        content->getWidth(), pinnedLeft };
    const bool held = juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown();

    if (const auto x = follower.update (active, playheadX, view, held))
        viewport.setViewPosition (*x, viewport.getViewPositionY());
}

} // namespace carve::app
