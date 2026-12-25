// The tempo lane above the grid: its tempo and time signature markers, adding
// and removing them, and the menus and dialogs that edit their values.

#include "PlaylistComponent.h"
#include "PlaylistText.h"

#include <algorithm>
#include <cmath>

namespace carve::app
{

namespace
{
    // What the signature menu offers. Anything else needs a text field for two
    // numbers, which is a lot of dialog for a case this rare.
    constexpr model::TimeSignature commonTimeSignatures[] = {
        { 4, 4 }, { 3, 4 }, { 2, 4 }, { 5, 4 }, { 6, 4 }, { 6, 8 }, { 7, 8 }, { 9, 8 }, { 12, 8 }
    };
} // namespace

using playlisttext::formatBpm;
using playlisttext::formatTimeSig;
using playlisttext::markerFont;

//==============================================================================
// The tempo lane
//
// A tempo change may sit on any beat -- a fill that speeds up does not care
// where the bar line is -- but a time signature change may only sit on a bar
// line, because a bar that changes meter part way through is not a bar. Bar
// alignment is this view's rule and lives here; one change per beat is the
// model's, and the two add paths below simply let it hold.

std::vector<PlaylistComponent::Marker> PlaylistComponent::markers() const
{
    const auto lane = markerLaneBounds();
    const auto font = markerFont();
    std::vector<Marker> result;

    // A marker's left edge sits on its beat and its label runs to the right of
    // it, so the thing that marks the position is the edge the eye lines up
    // with the bar line under it.
    auto add = [&] (const juce::ValueTree& state, double beat, const juce::String& text)
    {
        const auto width = juce::GlyphArrangement::getStringWidth (font, text) + 10.0f;
        result.push_back ({ state, beat, text,
                            { beatToX (beat), lane.getY() + 2.0f, width, lane.getHeight() - 4.0f } });
    };

    for (const auto& change : song.getTempoChanges())
        add (change.state, change.getStartBeat(), formatBpm (change.getBpm()));

    for (const auto& change : song.getTimeSigChanges())
        add (change.state, change.getStartBeat(), formatTimeSig (change.getSignature()));

    return result;
}

std::optional<PlaylistComponent::Marker> PlaylistComponent::markerAt (juce::Point<float> position) const
{
    const auto all = markers();

    // In reverse, so whichever marker is drawn on top of an overlapping pair is
    // also the one that gets clicked.
    for (auto i = all.rbegin(); i != all.rend(); ++i)
        if (i->bounds.contains (position))
            return *i;

    return std::nullopt;
}

// What the song opens with, which is drawn at beat 0 while no change is there:
// the song's own tempo and signature, no marker.
juce::String PlaylistComponent::openingText() const
{
    return hasChangeAt (true, 0.0) || hasChangeAt (false, 0.0)
               ? juce::String()
               : formatBpm (song.getTempo()) + " " + formatTimeSig (song.getTimeSigAt (0.0));
}

juce::Rectangle<float> PlaylistComponent::openingBounds() const
{
    const auto text = openingText();

    if (text.isEmpty())
        return {};

    const auto lane = markerLaneBounds();
    return { beatToX (0.0), lane.getY(), juce::GlyphArrangement::getStringWidth (markerFont(), text) + 12.0f, lane.getHeight() };
}

// Whether a change of this kind owns this beat, not counting `ignore` -- the
// marker being dragged, which is allowed to sit where it already is.
//
// Asked of the model, which is where "one change per beat" is enforced: the
// two add methods refuse to make a second, setStartBeat refuses to drag one
// onto another, and a song loaded with a pair has one dropped. So there is at
// most one to find, and the only reason not to count it is `ignore`.
bool PlaylistComponent::hasChangeAt (bool tempo, double beat, const juce::ValueTree& ignore) const
{
    if (tempo)
        if (auto change = song.findTempoChangeAt (beat))
            return change->state != ignore;

    if (! tempo)
        if (auto change = song.findTimeSigChangeAt (beat))
            return change->state != ignore;

    return false;
}

// Both of these are one line past the snapping, because addTempoChange and
// addTimeSigChange clamp the beat and refuse a second change on one that is
// taken -- so a request on an occupied beat writes nothing and the change
// already there is still the one to edit. A transaction opened over a write
// that does not happen is not one the user can undo, so it costs nothing.
void PlaylistComponent::addTempoChangeAt (double beat, double bpm)
{
    undoManager.beginNewTransaction();
    song.addTempoChange (beat, bpm, &undoManager);
}

void PlaylistComponent::addTimeSigChangeAt (double beat, model::TimeSignature signature)
{
    // The bar line is this view's rule, and the only part of the position the
    // model has no opinion about.
    undoManager.beginNewTransaction();
    song.addTimeSigChange (nearestBar (std::max (0.0, beat)), signature, &undoManager);
}

void PlaylistComponent::removeMarker (const juce::ValueTree& state)
{
    undoManager.beginNewTransaction();

    if (state.hasType (model::ids::TEMPO))
        song.removeTempoChange (model::TempoChange (state), &undoManager);
    else
        song.removeTimeSigChange (model::TimeSigChange (state), &undoManager);
}

void PlaylistComponent::editTempoValue (juce::ValueTree existing, double beatForNew)
{
    const auto beat = existing.isValid() ? model::TempoChange (existing).getStartBeat() : beatForNew;
    const auto current = existing.isValid() ? model::TempoChange (existing).getBpm()
                                            : song.getTempoAt (beat);
    const auto bars = song.toBarsAndBeats (beat);

    // The one the song opens with is a value of the song's, not a change.
    const bool isOpening = ! existing.isValid() && beat <= 0.0 && ! hasChangeAt (true, 0.0);

    auto* window = new juce::AlertWindow (TRANS ("Tempo change"),
                                          TRANS ("Tempo in BPM from bar <n>").replace ("<n>", juce::String (bars.bar + 1)),
                                          juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor ("bpm", formatBpm (current), "BPM");
    window->addButton (TRANS ("OK"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    window->addButton (TRANS ("Cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    keepAboveOtherWindows (*window);

    // The dialog is asynchronous, so nothing captured here may be dereferenced
    // without checking that we - and the change - are still around. The window
    // itself outlives the callback: it is deleted after the callbacks run.
    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    window->enterModalState (true, juce::ModalCallbackFunction::create (
        [safeThis, window, existing, beat, isOpening] (int result)
        {
            if (safeThis == nullptr || result == 0)
                return;

            const auto bpm = window->getTextEditorContents ("bpm").getDoubleValue();

            if (bpm <= 0.0)
                return;   // not a number, or nonsense: leave the song alone

            if (existing.isValid())
            {
                // It may have been dragged, undone or deleted while the dialog
                // was up, so a change that has left the song writes nothing
                // rather than being resurrected.
                if (existing.isAChildOf (safeThis->song.state))
                {
                    safeThis->undoManager.beginNewTransaction();
                    model::TempoChange (existing).setBpm (bpm, &safeThis->undoManager);
                }

                return;
            }

            if (isOpening)
            {
                safeThis->undoManager.beginNewTransaction();
                safeThis->song.setTempo (bpm, &safeThis->undoManager);
                return;
            }

            safeThis->addTempoChangeAt (beat, bpm);
        }), true);
}

void PlaylistComponent::chooseTimeSigValue (juce::ValueTree existing, double beatForNew,
                                            juce::Rectangle<float> targetArea)
{
    const auto beat = existing.isValid() ? model::TimeSigChange (existing).getStartBeat() : beatForNew;
    const auto current = existing.isValid() ? model::TimeSigChange (existing).getSignature()
                                            : song.getTimeSigAt (beat);

    juce::PopupMenu menu;
    for (int i = 0; i < (int) std::size (commonTimeSignatures); ++i)
        menu.addItem (i + 1, formatTimeSig (commonTimeSignatures[i]), true,
                      commonTimeSignatures[i] == current);

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (targetArea.toNearestInt()));

    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    menu.showMenuAsync (menuOptions (options), [safeThis, existing, beat] (int result)
    {
        if (safeThis == nullptr || result <= 0 || result > (int) std::size (commonTimeSignatures))
            return;

        const auto chosen = commonTimeSignatures[result - 1];

        if (! existing.isValid())
        {
            safeThis->addTimeSigChangeAt (beat, chosen);
            return;
        }

        if (! existing.isAChildOf (safeThis->song.state))
            return;

        safeThis->undoManager.beginNewTransaction();
        model::TimeSigChange (existing).setSignature (chosen, &safeThis->undoManager);
    });
}

void PlaylistComponent::showMarkerMenu (const Marker& marker)
{
    juce::PopupMenu menu;
    menu.addItem (1, marker.isTempo() ? TRANS ("Edit tempo...") : TRANS ("Change signature..."));
    menu.addItem (2, TRANS ("Remove"));

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (marker.bounds.toNearestInt()));

    juce::Component::SafePointer<PlaylistComponent> safeThis (this);
    const auto state = marker.state;
    const auto bounds = marker.bounds;

    menu.showMenuAsync (menuOptions (options), [safeThis, state, bounds] (int result)
    {
        if (safeThis == nullptr || result <= 0 || ! state.isAChildOf (safeThis->song.state))
            return;

        if (result == 2)
        {
            safeThis->removeMarker (state);
            return;
        }

        if (state.hasType (model::ids::TEMPO))
            safeThis->editTempoValue (state, 0.0);
        else
            safeThis->chooseTimeSigValue (state, 0.0, bounds);
    });
}

void PlaylistComponent::showLaneMenu (double beat, juce::Point<float> position)
{
    // The two kinds land differently, so the beats are worked out here and the
    // menu says which bar each one would go on.
    // On the opening's own words, which run on past its beat, both are it.
    const bool onOpening = openingBounds().contains (position);
    const auto tempoBeat = onOpening ? 0.0 : std::max (0.0, std::round (beat));
    const auto sigBeat = onOpening ? 0.0 : nearestBar (std::max (0.0, beat));

    juce::PopupMenu signatures;
    for (int i = 0; i < (int) std::size (commonTimeSignatures); ++i)
        signatures.addItem (10 + i, formatTimeSig (commonTimeSignatures[i]));

    juce::PopupMenu menu;
    menu.addItem (1, onOpening ? TRANS ("Edit tempo...")
                               : TRANS ("Add tempo change at bar <n>...").replace ("<n>", juce::String (song.toBarsAndBeats (tempoBeat).bar + 1)));
    menu.addSubMenu (TRANS ("Add time signature at bar <n>").replace ("<n>", juce::String (song.toBarsAndBeats (sigBeat).bar + 1)),
                     signatures);

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (juce::Rectangle<int> ((int) position.x,
                                                                                             (int) position.y,
                                                                                             1, 1)));

    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    showMenuForThisPlatform (menu, options, [safeThis, tempoBeat, sigBeat] (int result)
    {
        if (safeThis == nullptr || result <= 0)
            return;

        if (result == 1)
        {
            safeThis->editTempoValue ({}, tempoBeat);
            return;
        }

        const auto index = result - 10;

        if (index >= 0 && index < (int) std::size (commonTimeSignatures))
            safeThis->addTimeSigChangeAt (sigBeat, commonTimeSignatures[index]);
    });
}

} // namespace carve::app
