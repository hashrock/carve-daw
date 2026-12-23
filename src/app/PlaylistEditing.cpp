// Editing the arrangement: painting and erasing clips, moving and copying a
// placement, resizing a pattern to the clips that play it, duplicating and
// deleting the selection, the clip's pattern menu, and splitting a clip or
// giving it a pattern of its own.

#include "PlaylistComponent.h"
#include "Fonts.h"
#include "model/PatternSplit.h"
#include "model/VisualSampler.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace carve::app
{

//==============================================================================
// Editing

juce::ValueTree PlaylistComponent::paintClip (int row, double beat)
{
    auto generator = song.getGenerator (row);

    // A video track's row is marked out for a flipbook instead (see
    // flipbookRange); nothing is painted on it.
    if (generator.isVisualSampler())
        return {};

    auto pattern = patternForRow (generator);
    if (! pattern || pattern->getLengthBeats() <= 0.0)
        return {};

    const auto start = snapToBar (beat);

    // Never stack. This is also what keeps a paint drag cheap: once a slot is
    // filled the test fails, so sweeping back and forth writes nothing.
    if (! isRangeFree (generator, start, pattern->getLengthBeats()))
        return {};

    return song.getPlaylist().addClip (generator, *pattern, start, &undoManager).state;
}

bool PlaylistComponent::eraseClip (int row, double beat)
{
    auto generator = song.getGenerator (row);
    auto placement = placementAt (generator, beat);
    if (! placement)
        return false;

    removePlacement (placement->state);
    return true;
}

void PlaylistComponent::removePlacement (const juce::ValueTree& state)
{
    song.getPlaylist().removeItem (model::PlaylistItem (state), &undoManager);
}

void PlaylistComponent::setPlacementStart (const juce::ValueTree& state, double startBeats)
{
    model::PlaylistItem (state).setStart (startBeats, &undoManager);
}

juce::ValueTree PlaylistComponent::copyPlacement (const juce::ValueTree& state, double startBeats)
{
    auto generator = song.findGenerator (state[model::ids::generatorId].toString());
    if (! generator)
        return {};

    auto playlist = song.getPlaylist();

    if (state.hasType (model::ids::AUDIOCLIP))
    {
        // The same slice of the same file: length and offset are the whole of
        // what an audio placement says beyond where it sits.
        const model::AudioClip source (state);
        auto copy = playlist.addAudioClip (*generator, source.getFile(), startBeats,
                                           source.getLengthSeconds(), &undoManager);

        if (source.getOffsetSeconds() > 0.0)
            copy.setOffsetSeconds (source.getOffsetSeconds(), &undoManager);

        return copy.state;
    }

    if (state.hasType (model::ids::VISUALCLIP))
    {
        // The whole node -- picture, look, length -- at its new place.
        auto copy = state.createCopy();
        copy.setProperty (model::ids::id, juce::Uuid().toString(), nullptr);
        copy.setProperty (model::ids::start, model::VisualClip::clampStart (startBeats), nullptr);
        playlist.state.appendChild (copy, &undoManager);
        return copy;
    }

    const model::PlaylistClip clip (state);
    auto pattern = generator->findPattern (clip.getPatternId());
    if (! pattern)
        return {};

    // A copy has to play the same thing for the same time, so it is placed
    // with everything the original said about itself rather than adjusted
    // into shape afterwards.
    return playlist.addClip (*generator, *pattern, startBeats,
                             model::ClipPlacement::of (clip), &undoManager).state;
}

std::vector<juce::ValueTree> PlaylistComponent::patternLengthFollowers (const model::Generator& generator,
                                                                         const model::Pattern& pattern) const
{
    const auto generatorId = generator.getId();
    const auto patternId = pattern.getId();
    const auto patternLength = pattern.getLengthBeats();
    std::vector<juce::ValueTree> result;

    for (const auto& child : song.getPlaylist().state)
    {
        if (! child.hasType (model::ids::CLIP))
            continue;

        const model::PlaylistClip clip (child);

        if (clip.getGeneratorId() != generatorId || clip.getPatternId() != patternId)
            continue;

        if (! clip.hasOwnLength()
                || std::abs (clip.getLength (patternLength) - clip.getPlayedLength (patternLength)) < beatTolerance)
            result.push_back (child);
    }

    return result;
}

void PlaylistComponent::paintPatternLengthHint (juce::Graphics& g, const PatternLengthDrag& edge) const
{
    const model::PlaylistClip grabbed (edge.clip);
    const auto generatorId = grabbed.getGeneratorId();
    int row = -1;

    for (int i = 0; i < song.getNumGenerators(); ++i)
        if (song.getGenerator (i).getId() == generatorId)
            row = i;

    if (row < 0)
        return;

    const auto accent = juce::Colour (0xffffd27a);
    g.setColour (accent.withAlpha (0.9f));

    for (const auto& state : edge.followers)
        if (state != edge.clip)
            if (auto placement = placementFor (state))
                g.drawRoundedRectangle (slotBounds (row, placement->start, placement->length).reduced (0.5f),
                                        3.0f, 1.5f);

    const auto count = (int) edge.followers.size();
    const auto text = count > 1 ? TRANS ("Pattern length - affects <n> placements").replace ("<n>", juce::String (count))
                                : TRANS ("Pattern length");

    auto placement = placementFor (edge.clip);

    if (! placement)
        return;

    const auto clipBounds = slotBounds (row, placement->start, placement->length);
    const auto font = juce::Font (uiFont (fonts::small, juce::Font::bold));
    const auto width = juce::GlyphArrangement::getStringWidth (font, text) + 12.0f;
    auto box = juce::Rectangle<float> (clipBounds.getRight() + 6.0f, clipBounds.getY() - 20.0f, width, 18.0f);

    // Inside the view: to the left of the edge near the right, below the clip
    // on the top row.
    auto visible = getLocalBounds().toFloat();

    if (auto* viewport = getViewport())
        visible = viewport->getViewArea().toFloat();

    if (box.getRight() > visible.getRight())
        box.setX (clipBounds.getRight() - 6.0f - width);
    if (box.getY() < headerBounds().getBottom())
        box.setY (clipBounds.getBottom() + 2.0f);

    g.setColour (juce::Colours::black.withAlpha (0.8f));
    g.fillRoundedRectangle (box, 3.0f);
    g.setColour (accent);
    g.setFont (font);
    g.drawText (text, box, juce::Justification::centred, false);
}

bool PlaylistComponent::resizePattern (const model::Generator& generator, model::Pattern pattern,
                                       double lengthBeats, const std::vector<juce::ValueTree>& followers)
{
    if (lengthBeats <= 0.0)
        return false;

    // Check every follower before writing any, so a refused length leaves the
    // song exactly as it was rather than half-resized.
    for (const auto& state : followers)
        if (const model::PlaylistClip clip (state);
            ! isRangeFree (generator, clip.getStart(), clip.getPlayedLength (lengthBeats), false, state))
            return false;

    // Every write calls back into refresh(), so work from our own copy.
    // (clang-tidy cannot see that refresh() rebuilds `followers`, and would
    // have this a reference into the vector being replaced.)
    const auto targets = followers;   // NOLINT(performance-unnecessary-copy-initialization)

    if (std::abs (pattern.getLengthBeats() - lengthBeats) > beatTolerance)
        pattern.setLengthBeats (lengthBeats, &undoManager);

    // A follower that had the old length written into it would otherwise keep
    // it; handing the length back to the pattern is what makes it follow.
    for (const auto& state : targets)
    {
        model::PlaylistClip clip (state);

        if (clip.hasOwnLength())
            clip.clearLength (&undoManager);
    }

    return true;
}

void PlaylistComponent::duplicateSelection()
{
    if (selectedClips.empty())
        return;

    // Adding clips calls back into refresh(), which rewrites selectedClips, so
    // hold our own copy for the duration.
    const auto clips = selectedClips;

    // Offset by the span of the selection, rounded up to a bar, so repeated ⌘D
    // lays down a chain of copies rather than piling them up.
    double spanStart = std::numeric_limits<double>::max(), spanEnd = 0.0;
    for (const auto& state : clips)
    {
        if (auto placement = placementFor (state))
        {
            spanStart = std::min (spanStart, placement->start);
            spanEnd = std::max (spanEnd, placement->getEnd());
        }
    }
    if (spanEnd <= spanStart)
        return;

    // A whole number of bars, and at least one, measured from the bar the
    // selection starts in -- so the copies land on the grid however the meter
    // changes across them.
    const auto from = snapToBar (spanStart);
    auto to = nextBarAfter (from);

    while (to < spanEnd - beatTolerance)
        to = nextBarAfter (to);

    // Pictures alone chain end to end: a cut is repeated right after itself,
    // not at the next bar.
    const bool allPictures = std::all_of (clips.begin(), clips.end(),
                                          [] (const juce::ValueTree& s) { return s.hasType (model::ids::VISUALCLIP); });
    const auto offset = allPictures ? spanEnd - spanStart : to - from;

    undoManager.beginNewTransaction();

    std::vector<juce::ValueTree> copies;

    for (const auto& state : clips)
    {
        auto placement = placementFor (state);
        auto generator = song.findGenerator (state[model::ids::generatorId].toString());

        if (! placement || ! generator)
            continue;

        const auto start = placement->start + offset;

        if (! isRangeFree (*generator, start, placement->length))
            continue;

        if (auto copy = copyPlacement (state, start); copy.isValid())
            copies.push_back (copy);
    }

    // Select the copies so ⌘D again continues the chain.
    if (! copies.empty())
    {
        selectedClips = std::move (copies);
        selectionChanged();
    }
}

void PlaylistComponent::deleteSelection()
{
    if (selectedClips.empty())
        return;

    // Each removal calls back into refresh(), which drops the clip from
    // selectedClips, so iterate a copy rather than the live vector.
    const auto clips = selectedClips;

    undoManager.beginNewTransaction();
    for (const auto& state : clips)
        removePlacement (state);

    clearSelection();
}

void PlaylistComponent::showPatternMenu (const model::PlaylistClip& clip,
                                         juce::Rectangle<float> buttonBounds)
{
    auto generator = song.findGenerator (clip.getGeneratorId());
    if (! generator || generator->getNumPatterns() == 0)
        return;

    // Only this generator's own patterns are offered: a clip plays its
    // generator's track, so anything else would have nowhere to sound.
    const auto patterns = generator->getPatterns();
    const auto currentId = clip.getPatternId();

    // New and Clone are ids of their own above the patterns', so one callback
    // can tell "the third pattern" from them. Well above: a part cut into
    // pieces can leave a generator with a thousand patterns.
    enum { newPatternId = 1000000, clonePatternId, patternFromClipId, clipFromPatternId,
           bounceToSlicerId, bounceToFileId, splitAtPlayheadId, splitEveryBarsId };

    juce::PopupMenu menu;
    for (int i = 0; i < (int) patterns.size(); ++i)
        menu.addItem (i + 1, patterns[(size_t) i].getName(), true,
                      patterns[(size_t) i].getId() == currentId);

    // Making a pattern from here, rather than only picking one that exists:
    // the timeline is where you can see the gap a new pattern should fill.
    menu.addSeparator();
    menu.addItem (newPatternId, TRANS ("New"));
    menu.addItem (clonePatternId, TRANS ("Clone"));

    // The two directions between a clip's own length and its pattern's. Only
    // a clip that has drifted from its pattern has anything to offer.
    if (auto current = generator->findPattern (currentId))
    {
        const auto patternLength = current->getLengthBeats();
        const bool differs = clip.hasOwnLength()
                                 && std::abs (clip.getLength (patternLength) - clip.getPlayedLength (patternLength)) > beatTolerance;

        menu.addSeparator();
        menu.addItem (patternFromClipId, TRANS ("Set Pattern Length to This Clip"), differs);
        menu.addItem (clipFromPatternId, TRANS ("Fit Clip to Pattern Length"), differs);

        // Split, at the playhead or into even pieces. Each offered only where
        // the model would cut something with it -- it, not a count here, is
        // what decides, so an item that is offered always does what it says.
        const auto clipStart = clip.getStart();
        const auto clipEnd = clipStart + clip.getLength (patternLength);

        juce::PopupMenu splitMenu;
        splitMenu.addItem (splitAtPlayheadId, TRANS ("At Playhead"),
                           model::patternsplit::wouldSplit (song, clip, { nearestBar (playheadBeats) }));
        splitMenu.addSeparator();

        for (const auto bars : splitBarChoices)
            splitMenu.addItem (splitEveryBarsId + bars,
                               bars == 1 ? TRANS ("Every Bar")
                                         : TRANS ("Every <n> Bars").replace ("<n>", juce::String (bars)),
                               model::patternsplit::wouldSplit (song, clip, splitCuts (clipStart, clipEnd, bars)));

        menu.addSubMenu (TRANS ("Split"), splitMenu);

        // A visual sampler's clip makes no sound to bounce.
        if (onBounceClip && generator->makesSound())
        {
            // Headed by the bars it covers, so what goes into the file is
            // never a guess.
            const auto start = clip.getStart();
            const auto end = start + clip.getLength (patternLength);
            const auto firstBar = song.toBarsAndBeats (start).bar + 1;
            const auto lastBar = song.toBarsAndBeats (juce::jmax (start, end - beatTolerance)).bar + 1;

            juce::PopupMenu bounceMenu;
            bounceMenu.addSectionHeader (firstBar == lastBar ? TRANS ("Bar <n>").replace ("<n>", juce::String (firstBar))
                                                             : TRANS ("Bars <first>-<last>").replace ("<first>", juce::String (firstBar))
                                                                                             .replace ("<last>", juce::String (lastBar)));
            bounceMenu.addItem (bounceToSlicerId, TRANS ("To New Slicer"));
            bounceMenu.addItem (bounceToFileId, TRANS ("To File"));

            menu.addSeparator();
            menu.addSubMenu (TRANS ("Bounce Clip"), bounceMenu);
        }
    }

    const auto options = juce::PopupMenu::Options()
                             .withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (buttonBounds.toNearestInt()));

    // The menu is asynchronous, so nothing captured here may be dereferenced
    // without checking that we - and the clip - are still around.
    juce::Component::SafePointer<PlaylistComponent> safeThis (this);
    const auto clipState = clip.state;

    showMenuForThisPlatform (menu, options, [safeThis, clipState, patterns] (int result)
    {
        if (safeThis == nullptr || result <= 0)
            return;

        if (result == newPatternId || result == clonePatternId)
        {
            safeThis->makePatternForClip (clipState, result == clonePatternId);
            return;
        }

        if (result == splitAtPlayheadId)
        {
            safeThis->splitClip (clipState, 0);
            return;
        }

        if (result > splitEveryBarsId && result <= splitEveryBarsId + splitBarChoices.back())
        {
            safeThis->splitClip (clipState, result - splitEveryBarsId);
            return;
        }

        if (result == bounceToSlicerId || result == bounceToFileId)
        {
            if (clipState.isAChildOf (safeThis->song.getPlaylist().state) && safeThis->onBounceClip)
                safeThis->onBounceClip (model::PlaylistClip (clipState), result == bounceToSlicerId);

            return;
        }

        if (result == patternFromClipId || result == clipFromPatternId)
        {
            if (! clipState.isAChildOf (safeThis->song.getPlaylist().state))
                return;

            model::PlaylistClip target (clipState);
            auto owner = safeThis->song.findGenerator (target.getGeneratorId());
            auto pattern = owner ? owner->findPattern (target.getPatternId()) : std::nullopt;

            if (! owner || ! pattern)
                return;

            safeThis->undoManager.beginNewTransaction();

            if (result == patternFromClipId)
            {
                auto followers = safeThis->patternLengthFollowers (*owner, *pattern);
                followers.push_back (clipState);
                safeThis->resizePattern (*owner, *pattern,
                                         target.getOffset() + target.getLength (pattern->getLengthBeats()), followers);
            }
            else if (safeThis->isRangeFree (*owner, target.getStart(),
                                            target.getPlayedLength (pattern->getLengthBeats()), false, clipState))
            {
                target.clearLength (&safeThis->undoManager);
            }

            return;
        }

        if (result > (int) patterns.size())
            return;

        model::PlaylistClip target (clipState);
        if (! clipState.isAChildOf (safeThis->song.getPlaylist().state))
            return;

        auto owner = safeThis->song.findGenerator (target.getGeneratorId());
        if (! owner)
            return;

        // Re-look the pattern up rather than trusting the copy the menu was
        // built from: it may have been renamed, resized or deleted since.
        auto chosen = owner->findPattern (patterns[(size_t) (result - 1)].getId());
        if (! chosen || chosen->getId() == target.getPatternId())
            return;

        // A longer pattern still has to fit; refuse rather than overlap. A clip
        // with its own length keeps it, so only then does the pattern's matter.
        if (! safeThis->isRangeFree (*owner, target.getStart(),
                                     target.getLength (chosen->getLengthBeats()),
                                     false, clipState))
            return;

        safeThis->undoManager.beginNewTransaction();
        target.setPatternId (chosen->getId(), &safeThis->undoManager);

        // Remember it: the next clip painted on this row is the row's selected
        // pattern, and having just said which one this clip plays is as clear
        // a statement of that as picking it in the generator's own picker.
        if (safeThis->onSelectPattern)
            safeThis->onSelectPattern (owner->getId(), chosen->getId());
    });
}

std::vector<double> PlaylistComponent::splitCuts (double start, double end, int everyBars) const
{
    // Counted from the bar the clip starts in, so a clip laid on the bar grid
    // (as every pattern clip is) is cut into whole pieces of the same length.
    std::vector<double> cuts;
    const auto firstBar = start <= 0.0 ? 0 : song.toBarsAndBeats (start).bar;

    for (int bar = firstBar + everyBars;; bar += everyBars)
    {
        const auto beat = song.beatOfBar (bar);

        if (beat >= end - beatTolerance)
            break;

        if (beat > start + beatTolerance)
            cuts.push_back (beat);

        // More than a split makes: offered as nothing to cut.
        if (cuts.size() >= (size_t) model::patternsplit::maxPieces)
            return {};
    }

    return cuts;
}

void PlaylistComponent::splitClip (juce::ValueTree clipState, int everyBars)
{
    // Asynchronous menu: the clip may have gone, or the playhead moved.
    if (! clipState.isAChildOf (song.getPlaylist().state))
        return;

    model::PlaylistClip target (clipState);
    auto owner = song.findGenerator (target.getGeneratorId());
    auto pattern = owner ? owner->findPattern (target.getPatternId()) : std::nullopt;

    if (! owner || ! pattern)
        return;

    const auto start = target.getStart();
    const auto end = start + target.getLength (pattern->getLengthBeats());
    const auto cuts = everyBars > 0 ? splitCuts (start, end, everyBars)
                                    : std::vector<double> { nearestBar (playheadBeats) };

    undoManager.beginNewTransaction();
    const auto result = model::patternsplit::splitClip (song, target, cuts, &undoManager);

    if (! result)
        return;

    if (everyBars > 0)
        model::patternsplit::mergeIdenticalPatterns (song, *owner, result->createdPatterns, &undoManager);

    // The pieces that are still there: a merge may have folded some of the
    // patterns they played, but never a placement.
    selectedClips.clear();

    for (const auto& piece : result->clips)
        if (piece.state.isAChildOf (song.getPlaylist().state))
            selectedClips.push_back (piece.state);

    selectionChanged();
    repaint();
}

void PlaylistComponent::makePatternForClip (juce::ValueTree clipState, bool clone)
{
    // Asynchronous menu: the clip may have been deleted or the song replaced
    // since it was built.
    if (! clipState.isAChildOf (song.getPlaylist().state))
        return;

    model::PlaylistClip target (clipState);
    auto owner = song.findGenerator (target.getGeneratorId());

    if (! owner)
        return;

    const auto current = owner->findPattern (target.getPatternId());

    if (! current)
        return;   // nothing to clone, and nothing to take a length from

    undoManager.beginNewTransaction();

    // A new pattern opens at the length of the one the clip plays now rather
    // than at a bar: the clip then keeps exactly the footprint it has, so this
    // can never be refused for overlapping its neighbour the way picking a
    // longer pattern from the list above can. A clone has that length already.
    auto made = clone ? owner->duplicatePattern (*current, &undoManager)
                      : owner->createPattern (&undoManager, current->getLengthBeats());

    target.setPatternId (made.getId(), &undoManager);

    // An empty pattern with no way to see it is a dead end, so open the roll on
    // it -- the same window a double click on the clip opens. Cloning is the
    // middle of "make one, clone it, vary it", which wants it just as much.
    if (onEditPattern)
        onEditPattern (owner->getId(), made.getId());
}

} // namespace carve::app
