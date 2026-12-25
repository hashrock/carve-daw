// The automation lanes: one under each expanded row, showing one parameter's
// curve at a time. Their geometry, which parameter shows, mapping values to
// heights and back, and hit-testing the points and the curve.

#include "PlaylistComponent.h"
#include "FaderTaper.h"
#include "LongPress.h"

#include <algorithm>
#include <cmath>

namespace carve::app
{

//==============================================================================
// Automation lanes
//
// One lane per expanded generator row, showing one parameter's curve at a
// time; the selector in the lane's label cell switches which. Points are the
// model's own values against the parameter's own range -- the lane maps
// linearly between the two and never has to know what the number means.

bool PlaylistComponent::isGeneratorExpanded (const juce::String& generatorId) const
{
    return std::find (expandedGenerators.begin(), expandedGenerators.end(), generatorId)
               != expandedGenerators.end();
}

bool PlaylistComponent::isRowExpanded (int row) const
{
    // Automation is the song's; the rack has no timeline to draw it against.
    return ! rackMode && ! compact && row >= 0 && row < song.getNumGenerators()
               && isGeneratorExpanded (song.getGenerator (row).getId());
}

void PlaylistComponent::toggleRowExpanded (int row)
{
    if (row < 0 || row >= song.getNumGenerators())
        return;

    const auto id = song.getGenerator (row).getId();

    if (isGeneratorExpanded (id))
        std::erase (expandedGenerators, id);
    else
        expandedGenerators.push_back (id);

    // Pure UI state, like the selection: expanding a lane must not dirty the
    // document or touch the undo history.
    updateSize();
    repaint();
}

std::vector<std::pair<PlaylistComponent::RowSwitch, juce::Rectangle<float>>> PlaylistComponent::rowSwitches (int row) const
{
    if (row < 0 || row >= song.getNumGenerators())
        return {};

    constexpr auto width = (float) forTouch (22, 30), height = (float) forTouch (16, 26);
    juce::Rectangle<float> box (labelBandLeft() + 8.0f, rowY (row) + (float) rowHeight() - 4.0f - height, width, height);

    // A finger's: with the 2px rowSwitchAt adds around each, the pair fills the
    // column up to the meter and the lower half of the row.
    if (compact)
        box = { labelBandLeft() + 4.0f, rowY (row) + (float) rowHeight() - 39.0f, 34.0f, 36.0f };

    const auto step = box.getWidth() + 4.0f;

    if (song.getGenerator (row).isReference())
        return { { RowSwitch::solo, box }, { RowSwitch::match, box.translated (step, 0.0f).withWidth (compact ? box.getWidth() : 36.0f) } };

    return { { RowSwitch::mute, box }, { RowSwitch::solo, box.translated (step, 0.0f) } };
}

PlaylistComponent::RowSwitch PlaylistComponent::rowSwitchAt (int row, juce::Point<float> p) const
{
    for (const auto& [kind, box] : rowSwitches (row))
        if (box.expanded (2.0f).contains (p))
            return kind;

    return RowSwitch::none;
}

void PlaylistComponent::toggleRowSwitch (int row, RowSwitch kind)
{
    auto generator = song.getGenerator (row);
    undoManager.beginNewTransaction();

    if (kind == RowSwitch::mute)
        generator.setMuted (! generator.isMuted(), &undoManager);
    else if (kind == RowSwitch::solo)
        generator.setSoloed (! generator.isSoloed());   // not an edit: see Generator::setSoloed
    else if (kind == RowSwitch::match)
        generator.setReferenceLevelMatched (! generator.isReferenceLevelMatched(), &undoManager);

    repaint();
}

// The height of the row and as wide, up against the meter.
juce::Rectangle<float> PlaylistComponent::volumeKnobTouchTarget (int row) const
{
    return { labelBandRight() - (float) (RowMeters::width + touchTarget::minimum), rowY (row), (float) touchTarget::minimum, (float) rowHeight() };
}

juce::Rectangle<float> PlaylistComponent::volumeKnobBounds (int row) const
{
    if (compact || row < 0 || row >= song.getNumGenerators() || ! song.getGenerator (row).makesSound())
        return {};

    // In the middle of its own square (see volumeKnobAt).
    if (isTouchUi)
        return juce::Rectangle<float> (26.0f, 26.0f).withCentre (volumeKnobTouchTarget (row).getCentre());

    // Between the switches (a reference's Match, and the recording light, end
    // at 70) and the disclosure.
    return { labelBandLeft() + 74.0f, rowY (row) + (float) rowHeight() - 20.5f, 17.0f, 17.0f };
}

int PlaylistComponent::volumeKnobAt (juce::Point<float> p) const
{
    if (! inLabelBand (p) || headerBounds().contains (p))
        return -1;

    const int row = clipRowAt (p.y);
    const auto knob = volumeKnobBounds (row);

    if (knob.isEmpty() || rowSwitchAt (row, p) != RowSwitch::none)
        return -1;

    const auto target = isTouchUi ? volumeKnobTouchTarget (row) : knob.expanded (3.0f, 2.0f);
    return target.contains (p) ? row : -1;
}

bool PlaylistComponent::beginVolumeDrag (const juce::MouseEvent& e)
{
    const int row = volumeKnobAt (e.position);

    if (row < 0)
        return false;

    const auto generator = song.getGenerator (row);
    VolumeDrag held { generator.getId(), dbToFaderPosition (generator.getVolumeDb()), e.position.y, false, {} };

    if (isVolumePopupFor (row))
        held.dbToGoBackTo = generator.getVolumeDb();
    else
        undoManager.beginNewTransaction();

    drag = held;

    if (usesVolumePopup)
    {
        // Held still it is a fader being looked at; the row's menu is a hold
        // on its name.
        optOutOfLongPress (*this);
        showVolumePopup (generator, row);
    }

    repaint();
    return true;
}

bool PlaylistComponent::isVolumePopupFor (int row) const
{
    return volumePopup != nullptr && row >= 0 && row < song.getNumGenerators()
               && song.getGenerator (row).getId() == volumePopup->getGeneratorId();
}

void PlaylistComponent::showVolumePopup (const model::Generator& generator, int row)
{
    if (isVolumePopupFor (row))
        return;

    auto* window = getTopLevelComponent();
    volumePopup = std::make_unique<VolumeFaderPopup> (generator.getId(), generator.getVolumeDb());
    volumePopup->setVolumeDb (generator.getVolumeDb());
    volumePopup->setLevelDb (rowMeters.getLevelDb (generator.getId()));

    volumePopup->onChange = [this] (float db)
    {
        if (auto track = song.findGenerator (volumePopup->getGeneratorId()))
            track->setVolumeDb (db, &undoManager);
    };
    volumePopup->letsThrough = [this] (juce::Point<int> onScreen)
    {
        const auto at = getLocalPoint (nullptr, onScreen).toFloat();
        const auto* viewport = getViewport();
        return (viewport == nullptr || viewport->getScreenBounds().contains (onScreen)) && volumeKnobAt (at) >= 0;
    };
    volumePopup->onDismiss = [this] (bool secondFinger)
    {
        if (dragAs<VolumeDrag>() != nullptr)
        {
            // Two fingers that landed far apart in time: a scroll after all.
            // Otherwise the window has turned: what was set stays.
            if (secondFinger)
                takeBackVolumeDrag();

            drag = {};
            getProperties().remove (noLongPressProperty);
        }

        closeVolumePopup();
    };

    const juce::Rectangle<int> cell ((int) labelBandLeft(), (int) rowY (row), labelColumnWidth(), rowHeight());
    volumePopup->showIn (*window, window->getLocalArea (this, cell));
}

void PlaylistComponent::closeVolumePopup()
{
    if (std::exchange (volumePopup, nullptr) == nullptr)
        return;

    undoManager.beginNewTransaction();
    repaint();
}

void PlaylistComponent::takeBackVolumeDrag()
{
    const auto held = *dragAs<VolumeDrag>();

    // Back to where the fader came up at, the step is undone whole: written
    // back, it would stay as one that does nothing.
    if (! held.dbToGoBackTo || (volumePopup != nullptr && juce::exactlyEqual (*held.dbToGoBackTo, volumePopup->getFirstDb())))
        undoManager.undoCurrentTransactionOnly();
    else if (auto generator = song.findGenerator (held.generatorId))
        generator->setVolumeDb (*held.dbToGoBackTo, &undoManager);
}

void PlaylistComponent::dragVolumeTo (VolumeDrag& held, const juce::MouseEvent& e)
{
    // A finger held for the row's menu is never perfectly still.
    if (! held.moved && std::abs (e.position.y - held.lastY) < (isTouchUi ? 4.0f : 1.0f))
        return;

    auto generator = song.findGenerator (held.generatorId);

    if (! generator)
        return;

    // From here a hold is the knob being held at a value, not a long press.
    if (! held.moved)
        optOutOfLongPress (*this);

    // By what it has moved since the last event, so taking the key up or
    // down on the way changes how fast it goes on and never jumps.
    const auto steps = held.moved || ! isTouchUi ? held.lastY - e.position.y : 0.0f;
    const bool fine = e.mods.isShiftDown() || e.mods.isCommandDown() || e.mods.isAltDown();
    constexpr float pixelsForAll = 160.0f;

    held.moved = true;
    held.lastY = e.position.y;

    const auto travel = juce::jlimit (0.0f, 1.0f, held.travel + steps / pixelsForAll * (fine ? 0.1f : 1.0f));

    if (! juce::exactlyEqual (travel, held.travel))
    {
        held.travel = travel;
        generator->setVolumeDb (faderPositionToDb (travel), &undoManager);
    }
}

void PlaylistComponent::endVolumeDrag (const juce::MouseEvent& e)
{
    const auto held = *dragAs<VolumeDrag>();
    drag = {};
    getProperties().remove (noLongPressProperty);

    // A tap that took hold of the knob from beside it was aimed at the row.
    if (! usesVolumePopup && ! held.moved && ! volumeKnobBounds (clipRowAt (e.position.y)).contains (e.position))
    {
        if (! rackMode)
            clearSelection();

        if (onSelectGenerator)
            onSelectGenerator (held.generatorId);
    }

    repaint();
}

juce::Rectangle<float> PlaylistComponent::disclosureTarget (int row) const
{
    if (compact)
        return {};

    // For a finger, all there is between the switches and the volume knob.
    if (isTouchUi)
    {
        const auto switches = rowSwitches (row);
        const auto left = switches.empty() ? labelBandLeft() : switches.back().second.getRight() + 2.0f;
        return { left, rowY (row) + 20.0f, volumeKnobTouchTarget (row).getX() - left, (float) rowHeight() - 20.0f };
    }

    return disclosureBounds (row);
}

juce::Rectangle<float> PlaylistComponent::disclosureBounds (int row) const
{
    // The volume knob has the right end there, and the name the top.
    if (isTouchUi)
        return { labelBandLeft() + 81.0f, rowY (row) + (float) rowHeight() - 24.0f, 14.0f, 14.0f };

    // The right end of the row's label cell, where the pattern chevron sits on
    // a clip: the same corner meaning "there is more here" in both places.
    return { labelBandRight() - 20.0f, rowY (row) + (float) rowHeight() * 0.5f - 7.0f,
             14.0f, 14.0f };
}

juce::Rectangle<float> PlaylistComponent::automationLaneBounds (int row) const
{
    if (! isRowExpanded (row))
        return {};

    return { 0.0f, rowY (row) + (float) rowHeight(), (float) getWidth(), (float) automationLaneHeight };
}

juce::Rectangle<float> PlaylistComponent::automationCurveBounds (int row) const
{
    return automationLaneBounds (row).withTrimmedLeft (labelBandRight());
}

juce::Rectangle<float> PlaylistComponent::laneSelectorBounds (int row) const
{
    const auto lane = automationLaneBounds (row);
    if (lane.isEmpty())
        return {};

    return { labelBandLeft() + 6.0f, lane.getCentreY() - 9.0f, (float) labelColumnWidth() - 14.0f, 18.0f };
}

std::vector<PlaylistComponent::AutomatableParamInfo> PlaylistComponent::automatableParamsFor (const juce::String& generatorId) const
{
    if (getAutomatableParams)
        if (auto params = getAutomatableParams (generatorId); ! params.empty())
            return params;

    // No host wired up, or nothing live to describe: volume and pan exist on
    // every track no matter what it hosts. Volume is the fader position, which
    // is why its default is 0.65 rather than a dB figure.
    return { { model::AutomationLane::volumeTarget, {}, "Volume", 0.0f, 1.0f, 0.65f },
             { model::AutomationLane::panTarget, {}, "Pan", -1.0f, 1.0f, 0.0f } };
}

PlaylistComponent::AutomatableParamInfo PlaylistComponent::displayedParamFor (const juce::String& generatorId) const
{
    const auto params = automatableParamsFor (generatorId);

    if (const auto choice = laneParamChoices.find (generatorId); choice != laneParamChoices.end())
        for (const auto& info : params)
            if (info.target == choice->second.first && info.param == choice->second.second)
                return info;

    // No choice yet, or the chosen parameter's plugin has gone: the first
    // offered parameter, which the fallback list makes volume.
    return params.front();
}

std::optional<model::AutomationLane> PlaylistComponent::displayedLaneFor (const model::Generator& generator) const
{
    const auto info = displayedParamFor (generator.getId());
    return generator.findAutomationLane (info.target, info.param);
}

float PlaylistComponent::valueToLaneY (float value, const AutomatableParamInfo& info,
                                       juce::Rectangle<float> curveArea) const
{
    const auto range = std::max (1.0e-6f, info.maxValue - info.minValue);
    const auto proportion = juce::jlimit (0.0f, 1.0f, (value - info.minValue) / range);
    const auto top = curveArea.getY() + autoLaneValuePad;
    const auto bottom = curveArea.getBottom() - autoLaneValuePad;
    return bottom - (info.reversed ? 1.0f - proportion : proportion) * (bottom - top);
}

float PlaylistComponent::laneYToValue (float y, const AutomatableParamInfo& info,
                                       juce::Rectangle<float> curveArea) const
{
    const auto top = curveArea.getY() + autoLaneValuePad;
    const auto bottom = curveArea.getBottom() - autoLaneValuePad;
    const auto proportion = juce::jlimit (0.0f, 1.0f, (bottom - y) / std::max (1.0f, bottom - top));
    return info.minValue + (info.reversed ? 1.0f - proportion : proportion) * (info.maxValue - info.minValue);
}

std::optional<model::AutomationPoint> PlaylistComponent::autoPointAt (int row,
                                                                     juce::Point<float> position) const
{
    if (row < 0 || row >= song.getNumGenerators())
        return std::nullopt;

    auto generator = song.getGenerator (row);
    auto lane = displayedLaneFor (generator);
    if (! lane)
        return std::nullopt;

    const auto info = displayedParamFor (generator.getId());
    const auto curveArea = automationCurveBounds (row);
    const auto points = lane->getPoints();

    // In reverse, so of two points drawn on top of each other the one drawn
    // last is also the one that gets grabbed -- same rule as clips and markers.
    for (auto i = points.rbegin(); i != points.rend(); ++i)
    {
        const juce::Point<float> centre (beatToX (i->getBeat()),
                                         valueToLaneY (i->getValue(), info, curveArea));
        if (centre.getDistanceFrom (position) <= autoPointHitRadius)
            return *i;
    }

    return std::nullopt;
}

float PlaylistComponent::curveValueAtBeat (const std::vector<model::AutomationPoint>& points, double beat)
{
    if (points.empty())
        return 0.0f;

    if (beat <= points.front().getBeat())
        return points.front().getValue();

    for (size_t i = 1; i < points.size(); ++i)
    {
        const auto b0 = points[i - 1].getBeat(), b1 = points[i].getBeat();

        if (beat <= b1)
        {
            // Two points on one beat make a step; the later one wins from
            // that beat on, which is what dividing by ~zero would not say.
            if (b1 - b0 < beatTolerance)
                return points[i].getValue();

            const auto t = (beat - b0) / (b1 - b0);
            return points[i - 1].getValue()
                     + (float) t * (points[i].getValue() - points[i - 1].getValue());
        }
    }

    return points.back().getValue();
}

bool PlaylistComponent::isNearCurveSegment (int row, juce::Point<float> position) const
{
    if (row < 0 || row >= song.getNumGenerators())
        return false;

    auto generator = song.getGenerator (row);
    auto lane = displayedLaneFor (generator);
    if (! lane || lane->getNumPoints() == 0)
        return false;

    const auto info = displayedParamFor (generator.getId());
    const auto curveArea = automationCurveBounds (row);
    const auto value = curveValueAtBeat (lane->getPoints(), xToBeat (position.x));

    return std::abs (valueToLaneY (value, info, curveArea) - position.y) <= autoSegmentHitDistance;
}

void PlaylistComponent::showLaneParamMenu (int row)
{
    if (row < 0 || row >= song.getNumGenerators())
        return;

    auto generator = song.getGenerator (row);
    const auto generatorId = generator.getId();
    const auto params = automatableParamsFor (generatorId);
    const auto current = displayedParamFor (generatorId);

    juce::PopupMenu menu;
    for (int i = 0; i < (int) params.size(); ++i)
    {
        const auto& info = params[(size_t) i];

        // A star on whatever already has points, so the parameters with
        // automation on them can be found without flipping through the list.
        auto lane = generator.findAutomationLane (info.target, info.param);
        const bool automated = lane && lane->getNumPoints() > 0;

        menu.addItem (i + 1, info.label + (automated ? " *" : ""), true,
                      info.target == current.target && info.param == current.param);
    }

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (laneSelectorBounds (row).toNearestInt()));

    // The menu is asynchronous, so nothing captured here may be dereferenced
    // without checking that we are still around.
    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    menu.showMenuAsync (options, [safeThis, generatorId, params] (int result)
    {
        if (safeThis == nullptr || result <= 0 || result > (int) params.size())
            return;

        const auto& chosen = params[(size_t) (result - 1)];

        // The choice is UI state: the AUTOCURVE itself is only made once a
        // point lands on it, so browsing parameters leaves the song alone.
        safeThis->laneParamChoices[generatorId] = { chosen.target, chosen.param };
        safeThis->repaint();
    });
}

} // namespace carve::app
