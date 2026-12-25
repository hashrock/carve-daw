// Singing in the piano roll: the pitch line a singing voice will sing,
// drawn over the notes and edited with the pen, and the lyrics -- which notes
// they go on, the check that marks unsung ones, and typing them in place.

#include "PianoRollComponent.h"
#include "PianoRollLyricEditor.h"
#include "Fonts.h"
#include "model/Singing.h"

#include <algorithm>
#include <utility>

namespace carve::app
{

//==============================================================================
// The sung pitch

void PianoRollComponent::setSingingVoice (std::function<std::optional<SingingVoice>()> getter)
{
    getSingingVoice = std::move (getter);

    if (! getSingingVoice && tool == Tool::pitch)
        setTool (Tool::draw);

    repaint();
}

double PianoRollComponent::msPerBeat() const
{
    // The song's opening tempo, as the bar lines take its opening signature:
    // a pattern is at no particular point in the song.
    return 60000.0 / (song ? juce::jmax (1.0, song->getTempoAt (0.0)) : 120.0);
}

std::vector<PianoRollComponent::PitchSegment> PianoRollComponent::pitchSegments() const
{
    if (! pattern || ! getSingingVoice)
        return {};

    const auto voice = getSingingVoice();

    if (! voice)
        return {};

    return model::singing::lineSegments (model::singing::inSingingOrder (pattern->getNotes()), *voice, msPerBeat());
}

std::vector<model::singing::BeatSpan> PianoRollComponent::lineGaps() const
{
    if (! pattern || ! getSingingVoice || ! getSingingVoice())
        return {};

    return model::singing::polyphonicSpans (model::singing::inSingingOrder (pattern->getNotes()));
}

bool PianoRollComponent::isInLineGap (double beat) const
{
    const auto spans = lineGaps();
    return std::any_of (spans.begin(), spans.end(), [beat] (const model::singing::BeatSpan& s)
    {
        return beat >= s.start && beat <= s.end;
    });
}

double PianoRollComponent::midiAtY (float y) const
{
    return highestPitch + 0.5 - (double) y / getRowHeight();
}

float PianoRollComponent::yForMidi (double midi) const
{
    return (float) ((highestPitch + 0.5 - midi) * getRowHeight());
}

void PianoRollComponent::drawPitchStroke (juce::Point<float> from, juce::Point<float> to)
{
    if (! pattern)
        return;

    if (from.x > to.x)
        std::swap (from, to);

    const auto length = pattern->getLengthBeats();
    const auto a = juce::jlimit (0.0, length, xToBeat (from.x));
    const auto b = juce::jlimit (0.0, length, xToBeat (to.x));
    const auto fromMidi = midiAtY (from.y), toMidi = midiAtY (to.y);
    const auto segments = pitchSegments();
    const auto mpb = msPerBeat();

    // The drawn pitch is what the pointer's line is away from the singer's
    // own, vibrato left out so that drawing does not iron it flat. Where no
    // note sings there is nothing to bend, and the curve stays at rest.
    auto valueAt = [&] (double beat)
    {
        if (pitchResetting)
            return 0.0f;

        const auto base = autoPitchAt (segments, beat, mpb, false);

        if (! base)
            return 0.0f;

        const auto t = b > a ? (beat - a) / (b - a) : 1.0;
        const auto target = fromMidi + (toMidi - fromMidi) * t;
        return model::Pattern::clampValue (model::Pattern::Controller::singPitch, (float) (target - *base));
    };

    // Where several notes sound at once there is no line to draw against:
    // the stroke passes over, leaving what is there. Putting it back to rest
    // needs no line, and is the one way to clear a bend nobody can see.
    const auto untouched = pitchResetting ? std::vector<model::singing::BeatSpan>() : lineGaps();
    model::singing::drawPitchStroke (*pattern, a, b, untouched, valueAt, &undoManager);
}

void PianoRollComponent::paintSungPitch (juce::Graphics& g) const
{
    const auto segments = pitchSegments();

    if (segments.empty())
        return;

    const auto drawn = pattern->getControllerPoints (model::Pattern::Controller::singPitch);
    const auto mpb = msPerBeat();
    const auto clip = g.getClipBounds().toFloat();
    const bool editing = tool == Tool::pitch;
    const auto gaps = lineGaps();

    // Where several notes sound at once, while the pitch tool is out: a band saying the line stops there and the tool
    // will not draw it -- a shade deeper where a drawn pitch still bends the
    // chord there unseen.
    if (editing)
    {
        for (const auto& span : gaps)
        {
            const auto x0 = juce::jmax (beatToX (span.start), clip.getX());
            const auto x1 = juce::jmin (beatToX (span.end), clip.getRight());

            if (x1 <= x0)
                continue;

            const auto band = juce::Rectangle<float> (x0, clip.getY(), x1 - x0, clip.getHeight());
            const auto bent = model::singing::drawnPitchWithin (drawn, span);
            g.setColour (juce::Colours::white.withAlpha (bent ? 0.10f : 0.05f));
            g.fillRect (band);

            g.setColour (juce::Colours::white.withAlpha (bent ? 0.22f : 0.12f));
            g.drawVerticalLine ((int) beatToX (span.start), clip.getY(), clip.getBottom());
            g.drawVerticalLine ((int) beatToX (span.end), clip.getY(), clip.getBottom());
        }
    }

    auto lineFor = [&] (bool withDrawn)
    {
        juce::Path path;

        for (const auto& segment : segments)
        {
            // No line where notes sound together: what is drawn would follow
            // one of them (or none, gliding between them) and sing nothing.
            for (const auto& piece : model::singing::outsideSpans (segment.from, segment.to, gaps))
            {
                const auto x0 = juce::jmax (beatToX (piece.start), clip.getX() - 2.0f);
                const auto x1 = juce::jmin (beatToX (piece.end), clip.getRight() + 2.0f);

                if (x1 <= x0)
                    continue;

                bool started = false;

                for (auto x = x0;; x += 2.0f)
                {
                    const auto atX = juce::jmin (x, x1);
                    const auto beat = xToBeat (atX);
                    auto midi = voice::sung::pitchAt (segment.shape, (beat - segment.start) * mpb);

                    if (withDrawn)
                        midi += model::Pattern::valueOn (drawn, beat);

                    midi = voice::sung::snapped (midi, segment.shape.snap);

                    const auto y = yForMidi (midi);

                    if (! started)
                        path.startNewSubPath (atX, y);
                    else
                        path.lineTo (atX, y);

                    started = true;

                    if (atX >= x1)
                        break;
                }
            }
        }

        return path;
    };

    // While drawing, the singer's own line underneath, for what the drawn
    // one is measured from.
    if (editing && ! drawn.empty())
    {
        g.setColour (juce::Colours::white.withAlpha (0.22f));
        g.strokePath (lineFor (false), juce::PathStrokeType (1.0f));
    }

    g.setColour (juce::Colour (0xff8fd6ff).withAlpha (editing ? 0.95f : 0.55f));
    g.strokePath (lineFor (true), juce::PathStrokeType (editing ? 2.0f : 1.4f, juce::PathStrokeType::curved,
                                                        juce::PathStrokeType::rounded));
}

//==============================================================================
// Lyrics

void PianoRollComponent::setShowsLyrics (bool shouldShow)
{
    if (showsLyrics == shouldShow)
        return;

    endLyricEdit (true);

    const auto rowHeightBefore = getRowHeight();
    showsLyrics = shouldShow;

    if (getRowHeight() != rowHeightBefore)
        updateSize();

    repaint();
}

void PianoRollComponent::setLyricCheck (LyricCheck check)
{
    lyricCheck = std::move (check);
    updateLyricEditorColour();
    repaint();
}

std::vector<juce::ValueTree> PianoRollComponent::findSilentNotes() const
{
    std::vector<juce::ValueTree> silent;

    if (! showsLyrics || ! lyricCheck || ! pattern)
        return silent;

    const auto ordered = model::singing::inSingingOrder (pattern->getNotes());
    const auto links = model::singing::linksOf (ordered);
    const auto defaultLyric = voice::lyrics::getDefaultLyric (lyricReading);

    // model::singing::previousLyricOf's rule, over the lyrics as shown: a
    // preview's lyric is checked against the preview's lyric before it.
    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& note = ordered[i];
        const auto lyric = shownLyricOf (note);
        juce::String previous;

        if (const auto from = links[i].previous)
        {
            previous = shownLyricOf (ordered[*from]);

            if (previous.isEmpty())
                previous = defaultLyric;
        }

        if (! lyricCheck (lyric.isNotEmpty() ? lyric : defaultLyric, previous, note.getPitch()))
            silent.push_back (note.state);
    }

    return silent;
}

juce::String PianoRollComponent::shownLyricOf (const model::Note& note) const
{
    for (const auto& [tree, lyric] : lyricPreview)
        if (tree == note.state)
            return lyric;

    return note.getLyric();
}

std::vector<juce::ValueTree> PianoRollComponent::getLyricTargets() const
{
    std::vector<juce::ValueTree> targets;

    if (! pattern)
        return targets;

    const auto ordered = model::singing::inSingingOrder (pattern->getNotes());

    // The last note has none after it to pour over, and is the one selected
    // when a melody has just been drawn: that is no place chosen to start from.
    const bool startsAtSelected = selectedNotes.size() == 1 && ! ordered.empty() && ordered.back().state != selectedNotes.front();
    bool started = ! startsAtSelected;

    for (const auto& note : ordered)
    {
        if (startsAtSelected && note.state == selectedNotes.front())
            started = true;

        if (started && (selectedNotes.size() < 2 || isSelected (note.state)))
            targets.push_back (note.state);
    }

    return targets;
}

std::vector<juce::ValueTree> PianoRollComponent::getAllNotesInSingingOrder() const
{
    std::vector<juce::ValueTree> notes;

    if (pattern)
        for (const auto& note : model::singing::inSingingOrder (pattern->getNotes()))
            notes.push_back (note.state);

    return notes;
}

juce::String PianoRollComponent::getLyricText (const std::vector<juce::ValueTree>& notes) const
{
    if (! pattern)
        return {};

    // Where the breaths are is the whole pattern's business: a note starts a
    // phrase by the note before it in the song, chosen or not.
    const auto ordered = model::singing::inSingingOrder (pattern->getNotes());
    const auto links = model::singing::linksOf (ordered);
    std::vector<voice::lyrics::Sung> sung;

    for (const auto& tree : notes)
        for (size_t i = 0; i < ordered.size(); ++i)
            if (ordered[i].state == tree)
            {
                const auto breath = ! links[i].previous.has_value();
                sung.push_back ({ ordered[i].getLyric(), breath });
                break;
            }

    return voice::lyrics::join (sung, lyricReading);
}

void PianoRollComponent::setLyricPreview (const std::vector<juce::ValueTree>& notes, const std::vector<juce::String>& lyrics)
{
    std::vector<std::pair<juce::ValueTree, juce::String>> preview;

    for (size_t i = 0; i < juce::jmin (notes.size(), lyrics.size()); ++i)
        preview.emplace_back (notes[i], lyrics[i]);

    if (preview.empty() && lyricPreview.empty())
        return;

    lyricPreview = std::move (preview);
    repaint();
}

void PianoRollComponent::applyLyrics (const std::vector<juce::ValueTree>& notes, const std::vector<juce::String>& lyrics)
{
    endLyricEdit (true);
    clearLyricPreview();
    undoManager.beginNewTransaction();

    for (size_t i = 0; i < juce::jmin (notes.size(), lyrics.size()); ++i)
    {
        if (! notes[i].getParent().isValid())   // deleted while the panel was open
            continue;

        model::Note note (notes[i]);
        const auto lyric = lyrics[i].trim();

        // A note with no lyric already sings the default: writing it in
        // would change the song for nothing.
        if (lyric == note.getLyric() || (note.getLyric().isEmpty() && lyric == voice::lyrics::getDefaultLyric (lyricReading)))
            continue;

        note.setLyric (lyric, &undoManager);
    }
}

// Red while what is typed has no recording, so a lyric is found wanting
// before it is committed rather than after.
void PianoRollComponent::updateLyricEditorColour()
{
    if (lyricEditor == nullptr || ! lyricNote.isValid())
        return;

    const auto text = lyricEditor->getText().trim();
    const auto sings = ! lyricCheck
                        || lyricCheck (text.isNotEmpty() ? text : voice::lyrics::getDefaultLyric (lyricReading),
                                       lyricNotePrevious, model::Note (lyricNote).getPitch());

    lyricEditor->applyColourToAllText (sings ? juce::Colours::white : juce::Colour (0xffff8a7a));
    lyricEditor->setColour (juce::TextEditor::focusedOutlineColourId,
                            sings ? juce::Colours::white : juce::Colour (0xffe0604f));
    lyricEditor->setColour (juce::TextEditor::textColourId, sings ? juce::Colours::white : juce::Colour (0xffff8a7a));
    lyricEditor->repaint();
}

void PianoRollComponent::beginLyricEdit (const model::Note& note)
{
    endLyricEdit (true);

    lyricNote = note.state;
    lyricNotePrevious = {};

    if (pattern)
    {
        const auto ordered = model::singing::inSingingOrder (pattern->getNotes());

        for (size_t i = 0; i < ordered.size(); ++i)
            if (ordered[i].state == note.state)
                lyricNotePrevious = model::singing::previousLyricOf (ordered, i);
    }

    lyricEditor = std::make_unique<LyricEditor>();
    lyricEditor->setFont (uiFont (fonts::small));
    lyricEditor->setText (note.getLyric(), juce::dontSendNotification);
    lyricEditor->setTextToShowWhenEmpty (voice::lyrics::getDefaultLyric (lyricReading), juce::Colour (0xff6e6e78));
    lyricEditor->setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff1c1c20));
    lyricEditor->setColour (juce::TextEditor::outlineColourId, juce::Colours::white);
    lyricEditor->setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::white);
    lyricEditor->setIndents (3, 0);
    lyricEditor->setSelectAllWhenFocused (true);

    lyricEditor->onReturnKey = [this] { endLyricEdit (true); };
    lyricEditor->onEscapeKey = [this] { endLyricEdit (false); };
    lyricEditor->onTab = [this] (int direction) { stepLyricEdit (direction); };
    lyricEditor->onTextChange = [this] { updateLyricEditorColour(); };

    // A click elsewhere commits; deferred, because losing focus is reported
    // from inside the focus change, and the editor cannot be deleted there.
    lyricEditor->onFocusLost = [safe = juce::Component::SafePointer<PianoRollComponent> (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr && safe->lyricEditor != nullptr && ! safe->lyricEditor->hasKeyboardFocus (true))
                safe->endLyricEdit (true);
        });
    };

    // Wide enough to type a few kana into even on a short note, and as tall
    // as a row, laid over the note.
    const auto bounds = noteBounds (note);
    lyricEditor->setBounds (juce::Rectangle<float> (bounds.getX(), bounds.getY(),
                                                    juce::jmax (bounds.getWidth(), 64.0f), (float) getRowHeight())
                                .getSmallestIntegerContainer());

    addAndMakeVisible (*lyricEditor);
    updateLyricEditorColour();
    lyricEditor->grabKeyboardFocus();
}

void PianoRollComponent::endLyricEdit (bool commit)
{
    if (lyricEditor == nullptr)
        return;

    // Out of the way first: committing changes the tree, whose listeners can
    // come back round to here.
    auto editor = std::move (lyricEditor);
    const auto noteState = std::exchange (lyricNote, {});

    if (commit && noteState.isValid() && noteState.getParent().isValid())
    {
        model::Note note (noteState);

        if (editor->getText().trim() != note.getLyric())
        {
            undoManager.beginNewTransaction();
            note.setLyric (editor->getText(), &undoManager);
        }
    }

    removeChildComponent (editor.get());
    editor.reset();
    grabKeyboardFocus();
    repaint();
}

void PianoRollComponent::stepLyricEdit (int direction)
{
    const auto current = lyricNote;
    endLyricEdit (true);

    if (! pattern || ! current.isValid())
        return;

    // In time order, which is the order a line of lyrics is sung in; a chord's
    // notes go bottom up.
    const auto notes = model::singing::inSingingOrder (pattern->getNotes());

    for (size_t i = 0; i < notes.size(); ++i)
        if (notes[i].state == current)
        {
            const auto next = (int) i + direction;

            if (next >= 0 && next < (int) notes.size())
            {
                selectedNotes = { notes[(size_t) next].state };
                beginLyricEdit (notes[(size_t) next]);
            }

            return;
        }
}

} // namespace carve::app
