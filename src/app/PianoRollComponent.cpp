#include <algorithm>
#include "base/PerfProbe.h"
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>

#include "PianoRollComponent.h"
#include "PianoRollDrawing.h"
#include "PlayModeGlyphs.h"
#include "Fonts.h"

#include "AppClipboard.h"
#include "NoteClipboard.h"
#include "NoteGestures.h"
#include "model/Singing.h"
#include "TimelineView.h"

namespace carve::app
{

namespace
{
    bool isBlackKey (int pitch)
    {
        const int n = pitch % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    }

    using pianoroll::isMultipleOf;
    using pianoroll::noteColour;

    // How a note's velocity is read off its colour.
    //
    // Brightness alone could not do it. The floor is pinned by the grid the
    // note is drawn on -- go much below the grid's own brightness and a quiet
    // note stops being visible at all -- which leaves under a factor of two to
    // spread the whole velocity range over, and real music spends most of its
    // time in the top half of that range. Two shades of the same orange, a few
    // percent apart, is what the velocity lane was added to work around.
    //
    // So saturation carries the difference instead, with brightness only
    // helping: a quiet note is washed out and a loud one is vivid, which reads
    // at a glance and at any size. The velocity lane is still where a value is
    // *edited*; this is only meant to say loud from quiet on the grid.
    juce::Colour noteColourFor (int velocity)
    {
        // Normalised over the velocities a note may actually hold (1..127, as
        // 0 is a note-off), so the quietest possible note sits at the bottom
        // of the ramp rather than a hundredth of the way up it.
        const auto v = juce::jlimit (0.0f, 1.0f,
                                     (float) (velocity - model::Note::quietestVelocity)
                                         / (float) (model::Note::loudestVelocity - model::Note::quietestVelocity));

        return noteColour.withSaturation (juce::jmap (v, 0.20f, noteColour.getSaturation()))
                         .withBrightness (juce::jmap (v, 0.60f, noteColour.getBrightness()));
    }
} // namespace

PianoRollComponent::PianoRollComponent (juce::UndoManager& um)
    : undoManager (um)
{
    // the tool keys, the zoom keys and Backspace are ours once the roll is clicked
    setWantsKeyboardFocus (true);

    // Two fingers spread or closed zoom about the point between them: apart
    // sideways stretches time, apart up and down makes the rows taller.
    twoFingerScroll.onPinch = [this] (const TwoFingerScroll::Pinch& pinch)
    {
        if (pinch.scaleX != 1.0)
            setPixelsPerBeat (pixelsPerBeat * pinch.scaleX, getLocalPoint (nullptr, pinch.centre).toFloat().x);

        if (pinch.scaleY != 1.0)
        {
            setRowZoom (rowZoom * pinch.scaleY);

            if (onRowZoomChanged)
                onRowZoomChanged();
        }
    };

    timeSigWatcher.onChanged = [this] { gridTimeSigChanged(); };

    updateSize();
}

PianoRollComponent::~PianoRollComponent()
{
    if (pattern)
        pattern->state.removeListener (this);
}

void PianoRollComponent::setSong (model::Song newSong)
{
    song = std::move (newSong);
    timeSigWatcher.setSong (song->state);
    gridTimeSigChanged();
}

// Only where the bar lines fall changes: the pattern, and so the roll's own
// size, is untouched. The ruler is told because it copies our arithmetic
// rather than doing its own, and nothing else would tell it.
void PianoRollComponent::gridTimeSigChanged()
{
    repaint();

    if (onViewChanged)
        onViewChanged();
}

model::TimeSignature PianoRollComponent::getGridTimeSig() const
{
    // Beat 0: see the header for why the song's opening signature is the one a
    // pattern -- which sits at no particular point in the song -- is drawn in.
    return song ? song->getTimeSigAt (0.0) : model::TimeSignature();
}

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

void PianoRollComponent::setDrumMap (std::map<int, DrumRow> newMap)
{
    if (drumMap == newMap)
        return;

    const auto widthBefore = getKeyboardWidth();
    const auto rowHeightBefore = getRowHeight();
    drumMap = std::move (newMap);

    // The column's width is part of the roll's own width, so a map arriving
    // resizes it -- and the ruler, which measures from the same number. A map
    // arriving or leaving also changes how tall a row is, which is the roll's
    // height.
    if (getKeyboardWidth() != widthBefore || getRowHeight() != rowHeightBefore)
        updateSize();

    repaint();
}

//==============================================================================
// Lyrics

class PianoRollComponent::LyricEditor : public juce::TextEditor
{
public:
    std::function<void (int direction)> onTab;

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key.getKeyCode() == juce::KeyPress::tabKey)
        {
            if (onTab)
                onTab (key.getModifiers().isShiftDown() ? -1 : 1);

            return true;
        }

        return juce::TextEditor::keyPressed (key);
    }
};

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

void PianoRollComponent::setShowsPlayModes (bool shouldShow)
{
    if (showsPlayModesFlag != shouldShow)
    {
        showsPlayModesFlag = shouldShow;
        repaint();
    }
}

void PianoRollComponent::setShowsTechniques (bool shouldShow)
{
    if (showsTechniquesFlag != shouldShow)
    {
        showsTechniquesFlag = shouldShow;
        repaint();
    }
}

void PianoRollComponent::setTechnique (model::Note::Technique technique)
{
    techniqueBrush = technique;
    applyToSelection ([&] (model::Note& note) { note.setTechnique (technique, &undoManager); });
    repaint();
}

std::optional<model::Note::Technique> PianoRollComponent::getShownTechnique() const
{
    return shownSetting (techniqueBrush, [] (const model::Note& n) { return n.getTechnique(); });
}

void PianoRollComponent::setSlideLength (double beats)
{
    slideLengthBrush = beats;
    applyToSelection ([&] (model::Note& note) { note.setSlideLength (beats, &undoManager); });
    repaint();
}

void PianoRollComponent::setSlideOut (double signedBeats)
{
    slideOutBrush = signedBeats;
    applyToSelection ([&] (model::Note& note) { note.setSlideOut (signedBeats, &undoManager); });
    repaint();
}

std::optional<double> PianoRollComponent::getShownSlideOut() const
{
    const auto shown = shownSetting (juce::roundToInt (slideOutBrush * 1000.0),
                                     [] (const model::Note& n) { return juce::roundToInt (n.getSlideOut() * 1000.0); });

    if (! shown)
        return std::nullopt;

    return *shown / 1000.0;
}

std::optional<double> PianoRollComponent::getShownSlideLength() const
{
    // Compared as the steps they are, not as doubles straight off the tree.
    const auto shown = shownSetting (juce::roundToInt (slideLengthBrush * 1000.0),
                                     [] (const model::Note& n) { return juce::roundToInt (n.getSlideLength() * 1000.0); });

    if (! shown)
        return std::nullopt;

    return *shown / 1000.0;
}

// How each marked note is reached, drawn from the note before it -- the one
// that starts last before it does, which is the note the bass moves from:
// a slide is a line from that note's end into this one's start, a hammer-on
// or pull-off an arc over the join, a forced pluck a tick at the start.
void PianoRollComponent::paintTechniques (juce::Graphics& g) const
{
    if (! pattern)
        return;

    using T = model::Note::Technique;
    const auto notes = pattern->getNotes();
    const auto ink = juce::Colour (0xfff0f0f4);

    const auto mark = juce::Colour (0xff5fc4b8);
    const auto outline = juce::Colour (0xff1d1d22);

    // Slides out: from where the slide leaves, off the end of the note and
    // away, thinning as it goes -- into nothing, not to a note.
    for (const auto& note : notes)
    {
        const auto out = note.getSlideOut();

        if (std::abs (out) < 1.0e-9)
            continue;

        const auto r = noteBounds (note).reduced (0.0f, 1.0f);
        const auto end = note.getStart() + note.getLength();
        const auto leave = std::max (note.getStart(), end - std::abs (out));
        const auto rise = (out > 0.0 ? -1.0f : 1.0f) * juce::jmax (12.0f, 2.5f * r.getHeight());
        const juce::Point<float> from { beatToX (leave), r.getCentreY() }, to { r.getRight() + 6.0f, r.getCentreY() + rise };

        juce::Path line;
        line.startNewSubPath (from);
        line.quadraticTo ({ (from.x + to.x) * 0.5f, from.y }, to);

        g.setColour (outline);
        g.strokePath (line, juce::PathStrokeType (4.0f));
        g.setColour (mark);
        g.strokePath (line, juce::PathStrokeType (2.0f));
        g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre (from));

        const float dashes[] { 2.0f, 2.0f };
        g.setColour (mark.withAlpha (0.6f));
        g.drawDashedLine ({ to, to.translated (5.0f, rise * 0.3f) }, dashes, 2, 1.5f);
    }

    for (const auto& note : notes)
    {
        const auto technique = note.getTechnique();

        if (technique == T::automatic)
            continue;

        const auto r = noteBounds (note).reduced (0.0f, 1.0f);

        if (technique == T::pluck)
        {
            g.setColour (ink);
            g.drawLine (r.getX() + 2.0f, r.getY() - 3.0f, r.getX() + 2.0f, r.getBottom(), 2.0f);
            continue;
        }

        const model::Note* before = nullptr;

        for (const auto& other : notes)
            if (other.getStart() < note.getStart() - 1.0e-9
                 && (before == nullptr || other.getStart() > before->getStart()))
                before = &other;

        // From a little inside the end of the note before (notes that touch
        // would otherwise leave no line to see), into this one's start.
        const auto to = juce::Point<float> (r.getX() + 3.0f, r.getCentreY());
        juce::Point<float> from = to.translated (-16.0f, technique == T::slide ? r.getHeight() : 0.0f);

        if (before != nullptr)
        {
            const auto b = noteBounds (*before);
            from = { juce::jmax (b.getX() + 2.0f, juce::jmin (b.getRight(), to.x) - 16.0f), b.getCentreY() };
        }

        // Teal, outlined dark: the notes themselves are the accent colour.

        // A slide is drawn as the pitch it takes: leaving the note before at
        // its pitch, the slide's length ahead of this note, and arriving at
        // this note's pitch on its beat.
        if (technique == T::slide && before != nullptr)
        {
            const auto length = juce::jmin (note.getSlideLength(), note.getStart() - before->getStart());
            const juce::Point<float> leave { beatToX (note.getStart() - length), noteBounds (*before).getCentreY() },
                                     land { r.getX(), r.getCentreY() };

            juce::Path arrow;
            arrow.addArrow ({ leave, land }, 2.0f, 9.0f, 8.0f);
            g.setColour (outline);
            g.strokePath (arrow, juce::PathStrokeType (2.5f));
            g.setColour (mark);
            g.fillPath (arrow);
            g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre (leave));
            continue;
        }

        if (technique == T::slide)
        {
            g.setColour (outline);
            g.drawLine ({ from, to }, 4.5f);
            g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre (to));
            g.setColour (mark);
            g.drawLine ({ from, to }, 2.0f);
            g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre (to));
        }
        else
        {
            juce::Path arc;
            const auto lift = juce::jmax (8.0f, r.getHeight());
            arc.startNewSubPath (from);
            arc.quadraticTo ({ (from.x + to.x) * 0.5f, juce::jmin (from.y, to.y) - lift }, to);
            g.setColour (outline);
            g.strokePath (arc, juce::PathStrokeType (4.0f));
            g.setColour (mark);
            g.strokePath (arc, juce::PathStrokeType (1.8f));

            g.setFont (uiFont (fonts::small, juce::Font::bold));
            g.drawText (before != nullptr && before->getPitch() > note.getPitch() ? "P" : "H",
                        juce::Rectangle<float> (12.0f, 14.0f).withCentre ({ (from.x + to.x) * 0.5f,
                                                                           juce::jmin (from.y, to.y) - lift * 0.5f - 7.0f }),
                        juce::Justification::centred);
        }
    }
}

template <typename Value, typename Getter>
std::optional<Value> PianoRollComponent::shownSetting (Value brush, Getter get) const
{
    if (selectedNotes.empty())
        return brush;

    const Value first = get (model::Note (selectedNotes.front()));

    for (const auto& state : selectedNotes)
        if (get (model::Note (state)) != first)
            return std::nullopt;

    return first;
}

template <typename Setter>
void PianoRollComponent::applyToSelection (Setter set)
{
    if (! pattern || selectedNotes.empty())
        return;

    undoManager.beginNewTransaction();

    for (const auto& state : selectedNotes)
    {
        model::Note note (state);
        set (note);
    }
}

void PianoRollComponent::setPlayMode (model::Note::PlayMode mode)
{
    applyToSelection ([&] (model::Note& note) { note.setPlayMode (mode, &undoManager); });
}

void PianoRollComponent::setRetrigger (int divisionsPerBeat)
{
    applyToSelection ([&] (model::Note& note) { note.setRetrigger (divisionsPerBeat, &undoManager); });
}

void PianoRollComponent::setBuzzPitch (int midiNote)
{
    applyToSelection ([&] (model::Note& note) { note.setBuzzPitch (midiNote, &undoManager); });
}

void PianoRollComponent::setBuzzRamped (bool ramped)
{
    applyToSelection ([&] (model::Note& note) { note.setBuzzRamped (ramped, &undoManager); });
}

void PianoRollComponent::resetPlayModes()
{
    applyToSelection ([&] (model::Note& note)
    {
        note.setPlayMode (model::Note::PlayMode::forward, &undoManager);
        note.setRetrigger (0, &undoManager);
        note.setBuzzPitch (model::Note::defaultBuzzPitch, &undoManager);
        note.setBuzzRamped (false, &undoManager);
        note.setTune (0, &undoManager);
        note.setRollDynamics (model::Note::RollDynamics::flat, &undoManager);
        note.setRollStep (0, &undoManager);
    });
}

void PianoRollComponent::setTune (int semitones)
{
    applyToSelection ([&] (model::Note& note) { note.setTune (semitones, &undoManager); });
}

void PianoRollComponent::setRollDynamics (model::Note::RollDynamics dynamics)
{
    applyToSelection ([&] (model::Note& note) { note.setRollDynamics (dynamics, &undoManager); });
}

void PianoRollComponent::setRollStep (int semitones)
{
    applyToSelection ([&] (model::Note& note) { note.setRollStep (semitones, &undoManager); });
}

std::optional<int> PianoRollComponent::getShownRollStep() const
{
    return shownSetting (0, [] (const model::Note& n) { return n.getRollStep(); });
}

std::optional<int> PianoRollComponent::getShownTune() const
{
    return shownSetting (0, [] (const model::Note& n) { return n.getTune(); });
}

void PianoRollComponent::setSingParam (model::Note::SingParam param, int value)
{
    if (! pattern)
        return;

    for (const auto& state : selectedNotes)
    {
        model::Note note (state);

        if (note.getSingParam (param) != value)
            note.setSingParam (param, value, &undoManager);
    }
}

std::optional<int> PianoRollComponent::getShownSingParam (model::Note::SingParam param) const
{
    return shownSetting (0, [param] (const model::Note& n) { return n.getSingParam (param); });
}

std::optional<model::Note> PianoRollComponent::getSoleSelectedNote() const
{
    if (selectedNotes.size() != 1)
        return std::nullopt;

    return model::Note (selectedNotes.front());
}

std::optional<model::Note::RollDynamics> PianoRollComponent::getShownRollDynamics() const
{
    return shownSetting (model::Note::RollDynamics::flat, [] (const model::Note& n) { return n.getRollDynamics(); });
}

std::optional<model::Note::PlayMode> PianoRollComponent::getShownPlayMode() const
{
    return shownSetting (model::Note::PlayMode::forward, [] (const model::Note& n) { return n.getPlayMode(); });
}

std::optional<int> PianoRollComponent::getShownRetrigger() const
{
    return shownSetting (0, [] (const model::Note& n) { return n.getRetrigger(); });
}

std::optional<int> PianoRollComponent::getShownBuzzPitch() const
{
    return shownSetting (model::Note::defaultBuzzPitch, [] (const model::Note& n) { return n.getBuzzPitch(); });
}

std::optional<bool> PianoRollComponent::getShownBuzzRamped() const
{
    return shownSetting (false, [] (const model::Note& n) { return n.isBuzzRamped(); });
}

void PianoRollComponent::paintPlayMode (juce::Graphics& g, const model::Note& note, juce::Rectangle<float> r) const
{
    const auto ink = juce::Colours::black.withAlpha (0.7f);

    // The roll's restarts: a tick at each, after the first, which is the
    // note's own start -- rising from the bottom as far as that restart is
    // loud, so a crescendo is a ramp of ticks.
    if (const auto division = note.getRetrigger(); division > 0)
    {
        g.setColour (ink);

        const auto step = 1.0 / division;
        const auto count = juce::jmax (1, (int) std::ceil (note.getLength() / step - 1.0e-9));
        const auto velocity = juce::jmax (1, note.getVelocity());
        const auto full = r.getHeight() - 4.0f;

        for (int index = 1; index < count; ++index)
        {
            const auto x = beatToX (note.getStart() + index * step);
            const auto loudness = (float) model::Note::rollVelocity (velocity, note.getRollDynamics(), index, count) / (float) velocity;

            if (x > r.getX() + 1.0f && x < r.getRight() - 1.0f)
                g.drawVerticalLine ((int) x, r.getBottom() - 2.0f - full * loudness, r.getBottom() - 2.0f);
        }
    }

    // The tune, at the tail where it does not cover the mode's mark, and a
    // roll's climb after it: how far each restart moves on from the last.
    auto signedText = [] (int semitones) { return (semitones > 0 ? "+" : "") + juce::String (semitones); };
    const auto tune = note.getTune();
    const auto climb = note.getRetrigger() > 0 ? note.getRollStep() : 0;
    juce::StringArray tail;

    if (tune != 0)
        tail.add (signedText (tune));

    if (climb != 0)
        tail.add (TRANS ("<n>/hit").replace ("<n>", signedText (climb)));

    if (! tail.isEmpty() && r.getWidth() > (climb != 0 ? 48.0f : 26.0f))
    {
        g.setColour (ink);
        g.setFont (uiFont (fonts::small));
        g.drawText (tail.joinIntoString (" "), r.reduced (3.0f, 0.0f), juce::Justification::centredRight, false);
    }

    const auto mode = note.getPlayMode();

    if (mode == model::Note::PlayMode::forward || r.getWidth() < 8.0f)
        return;

    // A small glyph at the head of the note, in the first restart's span.
    const auto firstSpan = note.getRetrigger() > 0 ? juce::jmin (r.getWidth(), (float) (getPixelsPerBeat() / note.getRetrigger()))
                                                   : r.getWidth();
    auto box = r.withWidth (juce::jmin (firstSpan, 14.0f)).reduced (2.0f, 2.0f);
    box = box.withSizeKeepingCentre (box.getWidth(), juce::jmin (box.getHeight(), 10.0f));

    // A fade is drawn across the whole note -- the level at each moment, the
    // way a clip's fade is -- every other mode as its mark at the head.
    if (mode == model::Note::PlayMode::fadeIn || mode == model::Note::PlayMode::fadeOut)
    {
        const auto wedge = r.reduced (1.0f, 2.0f);
        const bool in = mode == model::Note::PlayMode::fadeIn;
        juce::Path fade;
        fade.startNewSubPath (wedge.getX(), wedge.getBottom());
        fade.lineTo (in ? wedge.getRight() : wedge.getX(), wedge.getY());
        fade.lineTo (wedge.getRight(), wedge.getBottom());
        fade.closeSubPath();
        g.setColour (ink.withMultipliedAlpha (0.25f));
        g.fillPath (fade);
        return;
    }

    playmode::drawGlyph (g, mode, box, note.isBuzzRamped(), ink);

    // A buzz says which note, where there is room for it.
    if (mode == model::Note::PlayMode::buzz && r.getWidth() > 40.0f)
    {
        g.setColour (ink);
        g.setFont (uiFont (fonts::small));
        g.drawText (juce::MidiMessage::getMidiNoteName (note.getBuzzPitch(), true, true, 3),
                    r.withTrimmedLeft (box.getRight() - r.getX() + 3.0f),
                    juce::Justification::centredLeft, false);
    }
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
    bool started = selectedNotes.size() != 1;

    for (const auto& note : ordered)
    {
        if (selectedNotes.size() == 1 && note.state == selectedNotes.front())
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

void PianoRollComponent::mouseDoubleClick (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (! showsLyrics)
        return;

    if (auto note = noteAt (e.position))
        beginLyricEdit (*note);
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

int PianoRollComponent::getKeyboardWidth() const
{
    return drumMap.empty() ? noteKeyboardWidth : drumKeyboardWidth;
}

int PianoRollComponent::pitchToViewY (int pitch) const
{
    return (int) pitchToY (juce::jlimit (lowestPitch, highestPitch, pitch));
}

std::optional<juce::Range<int>> PianoRollComponent::getDrumPitchRange() const
{
    if (drumMap.empty())
        return std::nullopt;

    return juce::Range<int> (drumMap.begin()->first, drumMap.rbegin()->first);
}

void PianoRollComponent::setPattern (std::optional<model::Pattern> newPattern)
{
    // The same pattern again is nothing to do -- and everything below would
    // be harm: the host retargets the editor after every sync, and a sync
    // follows every note edit, so this arrives between the mouse events of a
    // drag. Dropping the drag and the selection here is what made a resize
    // stop after its first step and left the next note at the old length.
    if (pattern && newPattern && pattern->state == newPattern->state)
        return;

    if (pattern)
        pattern->state.removeListener (this);

    // A lyric half typed into the pattern being left still belongs to it.
    endLyricEdit (true);
    lyricPreview.clear();

    pattern = std::move (newPattern);
    dragMode = DragMode::none;
    draggedNote.reset();

    // the selection belongs to the pattern that was on screen, not to the roll
    selectedNotes.clear();
    rubberBandBaseSelection.clear();
    rubberBand = {};

    if (pattern)
        pattern->state.addListener (this);

    updateSize();
    notifyShortcutContext();
    cancelPendingUpdate();
    notifyNotesChanged();
    repaint();
}

void PianoRollComponent::setGridBeats (double beats)
{
    // exactlyEqual because the question is "would this write change anything",
    // not "are these two numbers close"; it also keeps -Wfloat-equal quiet
    if (beats > 0.0 && ! juce::exactlyEqual (beats, gridBeats))
    {
        gridBeats = beats;
        repaint();
    }
}

void PianoRollComponent::setSnapEnabled (bool shouldSnap)
{
    snapEnabled = shouldSnap;
}

void PianoRollComponent::setTool (Tool newTool)
{
    if (tool == newTool)
        return;

    tool = newTool;
    notifyShortcutContext();

    if (isMouseOver (false))
        setMouseCursor (cursorFor (getMouseXYRelative().toFloat(),
                                   juce::ModifierKeys::getCurrentModifiers()));
}

void PianoRollComponent::patternChanged()
{
    carve::perf::Scope perfProbe ("roll.patternChanged");
    // The pattern length drives the component width, so any property change
    // may need a resize. setSize() early-outs when nothing moved, which makes
    // this cheap enough to run for note edits too.
    pruneSelection();
    updateSize();
    triggerAsyncUpdate();   // notifyNotesChanged, coalesced (see onNotesChanged)
    repaint();
}

juce::Viewport* PianoRollComponent::getViewport() const
{
    return findParentComponentOfClass<juce::Viewport>();
}

void PianoRollComponent::updateSize()
{
    auto width = getKeyboardWidth() + juce::roundToInt (getLengthBeats() * pixelsPerBeat);

    // Zoomed far enough out a short pattern is narrower than the viewport;
    // stay at least as wide as it so the roll's own background, and not the
    // viewport's, fills the window.
    if (auto* viewport = getViewport())
        width = juce::jmax (width, viewport->getMaximumVisibleWidth());

    setSize (width, (highestPitch - lowestPitch + 1) * getRowHeight());
}

double PianoRollComponent::getLengthBeats() const
{
    return pattern ? pattern->getLengthBeats() : defaultLengthBeats;
}

std::vector<model::Note> PianoRollComponent::getNotes() const
{
    return pattern ? pattern->getNotes() : std::vector<model::Note>();
}

double PianoRollComponent::xToBeat (float x) const     { return (x - (float) getKeyboardWidth()) / pixelsPerBeat; }
float PianoRollComponent::beatToX (double beat) const  { return (float) (getKeyboardWidth() + beat * pixelsPerBeat); }

void PianoRollComponent::setPlayheadBeat (std::optional<double> beat)
{
    // Tolerant compare: this arrives on a timer, and repainting the roll for a
    // sub-pixel move would burn paint for nothing while stopped.
    if (playheadBeat.has_value() != beat.has_value()
         || (beat.has_value() && std::abs (*playheadBeat - *beat) > 1.0e-3))
    {
        // Only the columns the line leaves and reaches: this arrives thirty
        // times a second while playing, and repainting the whole roll each
        // time is what made editing during playback lag on the iPad.
        auto column = [this] (const std::optional<double>& b)
        {
            return b ? juce::Rectangle<int> ((int) std::floor (beatToX (*b)) - 2, 0, 5, getHeight())
                     : juce::Rectangle<int>();
        };

        repaint (column (playheadBeat));
        playheadBeat = beat;
        repaint (column (playheadBeat));
    }
}
int PianoRollComponent::yToPitch (float y) const       { return highestPitch - (int) (y / (float) getRowHeight()); }
float PianoRollComponent::pitchToY (int pitch) const   { return (float) ((highestPitch - pitch) * getRowHeight()); }

void PianoRollComponent::setPixelsPerBeat (double newPixelsPerBeat, float anchorX)
{
    newPixelsPerBeat = juce::jlimit (minPixelsPerBeat, maxPixelsPerBeat, newPixelsPerBeat);

    if (std::abs (newPixelsPerBeat - pixelsPerBeat) < 1.0e-6)
        return;

    zoomAroundAnchor (*this, anchorX,
                      [this] (float x) { return xToBeat (x); },
                      [this] (double beat) { return beatToX (beat); },
                      [this, newPixelsPerBeat]
                      {
                          pixelsPerBeat = newPixelsPerBeat;
                          updateSize();
                      });

    // the ruler works in our coordinates, so it has to be told the scale moved
    if (onViewChanged)
        onViewChanged();

    repaint();
}

void PianoRollComponent::zoomBy (double factor)
{
    // No pointer to zoom about, so hold the middle of the visible span still.
    auto anchorX = (float) (getWidth() / 2);

    if (auto* viewport = getViewport())
        anchorX = (float) (viewport->getViewPositionX() + viewport->getViewWidth() / 2);

    setPixelsPerBeat (pixelsPerBeat * factor, anchorX);
}

void PianoRollComponent::setRowZoom (double zoom)
{
    zoom = juce::jlimit (minRowZoom, maxRowZoom, zoom);

    if (std::abs (zoom - rowZoom) < 1.0e-6)
        return;

    // The pitch in the middle of the view stays there, the way a horizontal
    // zoom holds the beat in the middle.
    auto* viewport = getViewport();
    const auto centreY = viewport != nullptr ? (float) (viewport->getViewPositionY() + viewport->getViewHeight() / 2)
                                             : (float) getHeight() / 2.0f;
    const auto centreRows = centreY / (float) getRowHeight();

    rowZoom = zoom;
    updateSize();

    if (viewport != nullptr)
        viewport->setViewPosition (viewport->getViewPositionX(),
                                   juce::roundToInt (centreRows * (float) getRowHeight()) - viewport->getViewHeight() / 2);

    if (onViewChanged)
        onViewChanged();

    repaint();
}

double PianoRollComponent::snapDown (double beat, const juce::ModifierKeys& mods) const
{
    if (! isSnapActive (mods))
        return beat;

    return std::floor (beat / gridBeats + 1.0e-9) * gridBeats;
}

double PianoRollComponent::snapUp (double beat, const juce::ModifierKeys& mods) const
{
    if (! isSnapActive (mods))
        return beat;

    return std::ceil (beat / gridBeats - 1.0e-9) * gridBeats;
}

// What a move drag snaps to. Nearest rather than down, because a move is
// measured from where the note already is: a note sitting on a grid line --
// which is where nearly every note is -- would otherwise fall a whole
// division the instant the pointer moved one pixel left, while needing a
// full division of travel to move right. Nearest makes the two directions
// alike, and puts half a division of slack around standing still.
double PianoRollComponent::snapNearest (double beat, const juce::ModifierKeys& mods) const
{
    if (! isSnapActive (mods))
        return beat;

    return std::floor (beat / gridBeats + 0.5) * gridBeats;
}

double PianoRollComponent::minLengthBeats (const juce::ModifierKeys& mods) const
{
    return isSnapActive (mods) ? gridBeats : freeMinLengthBeats;
}

juce::Rectangle<float> PianoRollComponent::noteBounds (const model::Note& note) const
{
    return { beatToX (note.getStart()), pitchToY (note.getPitch()),
             (float) (note.getLength() * pixelsPerBeat), (float) getRowHeight() };
}

std::optional<model::Note> PianoRollComponent::noteAt (juce::Point<float> position) const
{
    if (! pattern)
        return std::nullopt;

    // iterate in reverse so the most recently added note wins on overlap
    for (int i = pattern->getNumNotes(); --i >= 0;)
    {
        auto note = pattern->getNote (i);
        if (noteBounds (note).contains (position))
            return note;
    }
    return std::nullopt;
}

bool PianoRollComponent::isOnSelectedNote (juce::Point<float> position) const
{
    for (const auto& state : selectedNotes)
        if (noteBounds (model::Note (state)).expanded (selectedNoteHitSlack).contains (position))
            return true;

    return false;
}

bool PianoRollComponent::isOverResizeZone (const model::Note& note, juce::Point<float> position) const
{
    const auto bounds = noteBounds (note);

    // never let the resize zone swallow a short note whole, or it becomes
    // impossible to drag
    const auto zone = juce::jmin (resizeZoneWidth, bounds.getWidth() * 0.4f);
    return position.x > bounds.getRight() - zone;
}

//==============================================================================
// Selection (UI state only)

bool PianoRollComponent::isSelected (const juce::ValueTree& note) const
{
    return std::find (selectedNotes.begin(), selectedNotes.end(), note) != selectedNotes.end();
}

void PianoRollComponent::selectNote (const model::Note& note, bool extend)
{
    if (! extend)
    {
        if (isSelected (note.state))
            return;   // keep a multi-selection intact when re-clicking part of it
        selectedNotes.clear();
    }
    else if (isSelected (note.state))
    {
        std::erase (selectedNotes, note.state);
        notifyShortcutContext();
        repaint();
        return;
    }

    selectedNotes.push_back (note.state);
    notifyShortcutContext();
    repaint();
}

void PianoRollComponent::setSelection (std::vector<juce::ValueTree> newSelection)
{
    if (newSelection == selectedNotes)
        return;

    selectedNotes = std::move (newSelection);
    selectionIsJustDrawn = false;
    notifyShortcutContext();
    repaint();
}

void PianoRollComponent::clearSelection()
{
    setSelection ({});
}

void PianoRollComponent::selectAllNotes()
{
    if (! pattern)
        return;

    std::vector<juce::ValueTree> all;

    for (const auto& note : pattern->getNotes())
        all.push_back (note.state);

    setSelection (std::move (all));
}

void PianoRollComponent::pruneSelection()
{
    // Notes removed - by us, by undo, or by a pattern reload - leave detached
    // trees behind; drop anything that is no longer part of the pattern.
    const auto sizeBefore = selectedNotes.size();

    if (pattern)
    {
        const auto patternState = pattern->state;
        std::erase_if (selectedNotes, [&] (const juce::ValueTree& note)
        {
            return ! note.isAChildOf (patternState);
        });
    }
    else
    {
        selectedNotes.clear();
    }

    if (selectedNotes.size() != sizeBefore)
        notifyShortcutContext();
}

void PianoRollComponent::beginSelectionDrag()
{
    // Snapshot where the selection started, so every move during the drag is
    // measured from the beginning of the gesture rather than from the last
    // event; that is what keeps the set's shape while it is dragged.
    dragOriginStarts.clear();
    dragOriginPitches.clear();

    for (const auto& state : selectedNotes)
    {
        const model::Note note (state);
        dragOriginStarts.push_back (note.getStart());
        dragOriginPitches.push_back (note.getPitch());
    }

    if (draggedNote)
    {
        dragAnchorOriginStart = draggedNote->getStart();
        dragAnchorOriginPitch = draggedNote->getPitch();
        dragLastPitch = dragAnchorOriginPitch;
    }
}

void PianoRollComponent::dragSelectionTo (double anchorStart, int anchorPitch)
{
    if (! pattern || selectedNotes.empty() || selectedNotes.size() != dragOriginStarts.size())
        return;

    // Every write calls back into patternChanged(), which rewrites
    // selectedNotes, so work from our own copy for the whole gesture.
    const auto notes = selectedNotes;

    // Where the gesture started, which is what it is clamped against: the
    // selection keeps its shape when it runs into an end of the pattern or of
    // the keyboard, instead of collapsing onto the boundary.
    std::vector<gestures::NoteSpan> origins;
    origins.reserve (notes.size());

    for (size_t i = 0; i < notes.size(); ++i)
        origins.push_back ({ dragOriginStarts[i], model::Note (notes[i]).getLength(),
                             dragOriginPitches[i] });

    const auto bounds = gestures::boundsOf (origins);

    const auto deltaBeats = gestures::clampMoveBeats (bounds, pattern->getLengthBeats(),
                                                      anchorStart - dragAnchorOriginStart);
    const auto deltaPitch = gestures::clampMovePitch (bounds, { lowestPitch, highestPitch },
                                                      anchorPitch - dragAnchorOriginPitch);

    for (size_t i = 0; i < notes.size(); ++i)
    {
        model::Note note (notes[i]);
        const auto start = dragOriginStarts[i] + deltaBeats;
        const auto pitch = dragOriginPitches[i] + deltaPitch;

        // Only write when the result actually moved: every property change
        // triggers a full resync, and a drag produces a lot of events.
        if (! juce::exactlyEqual (start, note.getStart()))
            note.setStart (start, &undoManager);

        if (pitch != note.getPitch())
            note.setPitch (pitch, &undoManager);
    }

    // Preview only when the grabbed note actually lands on a new row, so that
    // dragging along a row does not machine-gun the same pitch.
    const auto anchorNewPitch = dragAnchorOriginPitch + deltaPitch;

    if (anchorNewPitch != dragLastPitch)
    {
        dragLastPitch = anchorNewPitch;
        previewNote (anchorNewPitch, draggedNote ? draggedNote->getVelocity() : defaultNoteVelocity);
    }
}

bool PianoRollComponent::duplicateSelectionForDrag()
{
    if (! pattern || selectedNotes.empty())
        return false;

    // Every addNote calls back into patternChanged(), which rewrites
    // selectedNotes, so work from our own copy.
    const auto originals = selectedNotes;
    const auto anchorState = draggedNote ? draggedNote->state : juce::ValueTree();

    std::vector<juce::ValueTree> copies;
    copies.reserve (originals.size());

    for (const auto& state : originals)
    {
        const model::Note note (state);
        auto copy = pattern->addNote (note.getStart(), note.getLength(),
                                      note.getPitch(), note.getVelocity(), &undoManager);
        copy.copyExtrasFrom (state, &undoManager);   // a copy sings the same word, rolls the same roll

        // The copy of the note the pointer grabbed carries the drag from here,
        // so the block keeps moving relative to where it was picked up.
        if (state == anchorState)
            draggedNote = copy;

        copies.push_back (copy.state);
    }

    // The copies are what is being dragged, and what stays selected at the end
    // -- the originals are left exactly where they were.
    setSelection (std::move (copies));
    beginSelectionDrag();
    return true;
}

void PianoRollComponent::syncDragDuplicate (const juce::ModifierKeys& mods)
{
    if (! pattern || dragMode != DragMode::move || selectedNotes.size() != dragOriginStarts.size())
        return;

    const bool wantCopies = isDuplicateModifier (mods);

    if (wantCopies && originCopies.empty())
    {
        // Copies go where the drag began, not where the notes are now, so the
        // originals appear to have stayed put and the dragged ones to be new
        // -- the same picture a copy held from the press gives.
        const auto notes = selectedNotes;

        for (size_t i = 0; i < notes.size(); ++i)
        {
            const model::Note note (notes[i]);
            auto copy = pattern->addNote (dragOriginStarts[i], note.getLength(),
                                          dragOriginPitches[i], note.getVelocity(), &undoManager);
            copy.copyExtrasFrom (notes[i], &undoManager);
            originCopies.push_back (copy.state);
        }
    }
    else if (! wantCopies && ! originCopies.empty())
    {
        // Let go of the key before the mouse: back to a plain move.
        for (const auto& state : originCopies)
            pattern->removeNote (model::Note (state), &undoManager);

        originCopies.clear();
    }
}

void PianoRollComponent::resizeSelectionBy (double deltaBeats, const juce::ModifierKeys& mods)
{
    if (! pattern || resizeTargets.size() != resizeOriginLengths.size())
        return;

    // Every write calls back into patternChanged(), which rewrites
    // selectedNotes, so work from our own copy for the whole gesture.
    const auto targets = resizeTargets;
    const auto minLength = minLengthBeats (mods);

    for (size_t i = 0; i < targets.size(); ++i)
    {
        model::Note note (targets[i]);

        // The same change for every note rather than the same length: a
        // chord whose notes were voiced to different lengths should keep
        // that voicing when the whole thing is stretched, and a selection
        // resized to one length is only a drag away for anyone who wants it.
        //
        // Clamped per note rather than once against the grabbed one: the
        // selection can reach further into the pattern than the note under the
        // pointer, and a note may not run off the end of it.
        const auto maxLength = juce::jmax (minLength, pattern->getLengthBeats() - note.getStart());
        const auto clamped = juce::jlimit (minLength, maxLength, resizeOriginLengths[i] + deltaBeats);

        // Only write when the result actually changed: every property change
        // triggers a full resync, and a drag produces a lot of events.
        if (! juce::exactlyEqual (clamped, note.getLength()))
            note.setLength (clamped, &undoManager);
    }
}

void PianoRollComponent::deleteSelection()
{
    if (! pattern || selectedNotes.empty())
        return;

    // Each removal calls back into patternChanged(), which drops the note from
    // selectedNotes, so iterate a copy rather than the live vector.
    const auto notes = selectedNotes;

    undoManager.beginNewTransaction();

    for (const auto& state : notes)
        pattern->removeNote (model::Note (state), &undoManager);

    clearSelection();
}

juce::Rectangle<float> PianoRollComponent::getSelectionBounds() const
{
    juce::Rectangle<float> bounds;

    for (const auto& state : selectedNotes)
    {
        const auto b = noteBounds (model::Note (state));
        bounds = bounds.isEmpty() ? b : bounds.getUnion (b);
    }

    return bounds;
}

void PianoRollComponent::beginHandleGesture()
{
    if (! pattern || selectedNotes.empty())
        return;

    undoManager.beginNewTransaction();

    // The earliest note anchors the move, the way the note under the pointer
    // anchors a drag in the roll: it is the one that lands on the grid.
    auto anchor = selectedNotes.front();

    for (const auto& state : selectedNotes)
        if (model::Note (state).getStart() < model::Note (anchor).getStart())
            anchor = state;

    draggedNote = model::Note (anchor);
    handleGestureStretched = false;
    beginSelectionDrag();

    resizeTargets = selectedNotes;
    resizeOriginLengths.clear();

    for (const auto& state : resizeTargets)
        resizeOriginLengths.push_back (model::Note (state).getLength());
}

void PianoRollComponent::moveSelectionBy (double deltaBeats, int deltaPitch)
{
    if (! draggedNote)
        return;

    dragSelectionTo (snapNearest (dragAnchorOriginStart + deltaBeats, {}),
                     dragAnchorOriginPitch + (showsDrumRows() ? 0 : deltaPitch));
}

void PianoRollComponent::stretchSelectionBy (double deltaBeats)
{
    if (isSnapActive ({}) && gridBeats > 0.0)
        deltaBeats = std::round (deltaBeats / gridBeats) * gridBeats;

    resizeSelectionBy (deltaBeats, {});
    handleGestureStretched = true;
}

void PianoRollComponent::endHandleGesture()
{
    // A stretch from the note bar sets the length new notes are drawn at,
    // as a resize drag on the note's edge does: the anchor's, which is the
    // note a move lands on the grid.
    if (handleGestureStretched && draggedNote)
        lastNoteLength = draggedNote->getLength();

    handleGestureStretched = false;
    draggedNote.reset();
    resizeTargets.clear();
    resizeOriginLengths.clear();
}

void PianoRollComponent::duplicateSelection()
{
    if (! pattern || selectedNotes.empty())
        return;

    const auto originals = selectedNotes;
    double first = std::numeric_limits<double>::max(), end = 0.0;

    for (const auto& state : originals)
    {
        const model::Note note (state);
        first = juce::jmin (first, note.getStart());
        end = juce::jmax (end, note.getStart() + note.getLength());
    }

    // The copy starts where the selection ends, moved on to the next grid line
    // so that a phrase drawn on the grid stays on it.
    auto offset = end - first;

    if (snapEnabled && gridBeats > 0.0)
        offset = std::ceil (offset / gridBeats - 1.0e-6) * gridBeats;

    if (offset <= 0.0)
        return;

    const auto patternLength = pattern->getLengthBeats();
    std::vector<juce::ValueTree> copies;

    undoManager.beginNewTransaction();

    for (const auto& state : originals)
    {
        const model::Note note (state);
        const auto start = note.getStart() + offset;

        if (start >= patternLength - 1.0e-9)
            continue;

        const auto length = juce::jmin (note.getLength(), patternLength - start);
        auto copy = pattern->addNote (start, length, note.getPitch(), note.getVelocity(), &undoManager);
        copy.copyExtrasFrom (state, &undoManager);
        copies.push_back (copy.state);
    }

    if (! copies.empty())
        setSelection (std::move (copies));
}

void PianoRollComponent::updateRubberBand (juce::Point<float> position)
{
    rubberBand = juce::Rectangle<float> (rubberBandAnchor, position);

    if (! pattern)
        return;

    // Selection is UI state, so recomputing it from scratch on every move is
    // free: no model write, no resync.
    auto newSelection = rubberBandBaseSelection;

    for (const auto& note : pattern->getNotes())
        if (noteBounds (note).intersects (rubberBand)
             && std::find (newSelection.begin(), newSelection.end(), note.state) == newSelection.end())
            newSelection.push_back (note.state);

    setSelection (std::move (newSelection));
    repaint();   // the band itself moved even when the selection did not
}

//==============================================================================
// Velocity

bool PianoRollComponent::isVelocityEditable (const model::Note& note) const
{
    // See the header: a selection narrows the lane to it, no selection leaves
    // the lane open to everything under the pointer.
    return selectedNotes.empty() || isSelected (note.state);
}

void PianoRollComponent::beginLaneGesture (lanes::Kind kind)
{
    undoManager.beginNewTransaction();

    laneGestureKind = kind;
    velocityOriginNotes = selectedNotes;
    velocityOrigins.clear();

    if (lanes::isPerNote (kind))
        for (const auto& state : velocityOriginNotes)
            velocityOrigins.push_back (lanes::valueOf (kind, model::Note (state)));
}

void PianoRollComponent::offsetSelectionLaneValue (int delta)
{
    // The selection this gesture began on is the one it moves. Anything that
    // changed it under the drag -- an undo, a pattern reload -- ends the
    // gesture rather than having it write to notes the user never aimed at.
    if (! pattern || ! lanes::isPerNote (laneGestureKind)
         || velocityOriginNotes.empty() || velocityOriginNotes != selectedNotes)
        return;

    // Every write calls back into patternChanged(), so work from our own copy.
    // setValue writes only what changed: every property change triggers a
    // full resync, and a drag produces a lot of events.
    const auto notes = velocityOriginNotes;

    for (size_t i = 0; i < notes.size(); ++i)
        lanes::setValue (laneGestureKind, model::Note (notes[i]), velocityOrigins[i] + delta, &undoManager);
}

void PianoRollComponent::setNoteLaneValue (const model::Note& note, int value)
{
    // Clamped to the kind's range by setValue. For velocity the floor is 1,
    // not 0: velocity 0 is a note-off in MIDI, so a bar dragged all the way
    // down has to mean "as quiet as it goes" rather than "silently gone".
    if (lanes::isPerNote (laneGestureKind))
        lanes::setValue (laneGestureKind, model::Note (note.state), value, &undoManager);
}

std::vector<model::Pattern::ControllerPoint> PianoRollComponent::getControllerPoints (model::Pattern::Controller controller) const
{
    return pattern ? pattern->getControllerPoints (controller) : std::vector<model::Pattern::ControllerPoint>();
}

void PianoRollComponent::drawControllerStroke (model::Pattern::Controller controller, double fromBeat, float fromValue,
                                               double toBeat, float toValue)
{
    if (! pattern)
        return;

    if (fromBeat > toBeat)
    {
        std::swap (fromBeat, toBeat);
        std::swap (fromValue, toValue);
    }

    const auto length = pattern->getLengthBeats();
    fromBeat = juce::jlimit (0.0, length, fromBeat);
    toBeat = juce::jlimit (0.0, length, toBeat);

    // A point every 1/32 of a beat along the stroke: the curve is drawn by
    // hand, and points much closer than the sync's own steps add nothing.
    constexpr double spacing = 1.0 / 32.0;
    std::vector<model::Pattern::ControllerPoint> points;

    auto valueAt = [&] (double beat)
    {
        const auto span = toBeat - fromBeat;
        return span > 0.0 ? fromValue + (toValue - fromValue) * (float) ((beat - fromBeat) / span) : toValue;
    };

    points.push_back ({ fromBeat, valueAt (fromBeat) });

    for (auto beat = std::floor (fromBeat / spacing + 1.0) * spacing; beat < toBeat - 1.0e-9; beat += spacing)
        points.push_back ({ beat, valueAt (beat) });

    if (toBeat > fromBeat)
        points.push_back ({ toBeat, toValue });

    pattern->replaceControllerPoints (controller, fromBeat, toBeat, points, &undoManager);
}

void PianoRollComponent::eraseControllerStroke (model::Pattern::Controller controller, double fromBeat, double toBeat)
{
    if (pattern)
        pattern->removeControllerPoints (controller, fromBeat, toBeat, &undoManager);
}

//==============================================================================
// Quantise

void PianoRollComponent::setQuantiseSettings (double strength, double swing)
{
    quantiseStrength = juce::jlimit (0.0, 1.0, strength);
    quantiseSwing = juce::jlimit (gestures::QuantiseSettings::straightSwing,
                                  gestures::QuantiseSettings::maxSwing, swing);
}

void PianoRollComponent::quantiseNotes()
{
    if (! pattern)
        return;

    // The selection when there is one, the whole pattern when there is not
    // (see the header).
    //
    // Copied out, because every write calls our own listener back
    // synchronously and that rewrites the selection underneath us.
    std::vector<model::Note> notes;

    if (selectedNotes.empty())
        notes = pattern->getNotes();
    else
        for (const auto& state : selectedNotes)
            notes.emplace_back (state);

    if (notes.empty())
        return;

    const gestures::QuantiseSettings settings { gridBeats, quantiseStrength, quantiseSwing };
    const auto patternLength = pattern->getLengthBeats();

    // One transaction for the whole operation, however many notes it moves.
    undoManager.beginNewTransaction();

    for (auto& note : notes)
    {
        const auto start = note.getStart();
        const auto newStart = gestures::quantisedStart (start, note.getLength(), settings,
                                                        patternLength);

        if (! juce::exactlyEqual (newStart, start))
            note.setStart (newStart, &undoManager);
    }
}

//==============================================================================
// Clipboard

bool PianoRollComponent::copySelection() const
{
    const auto text = noteclipboard::encode (selectedNotes);

    if (text.isEmpty())
        return false;

    appclipboard::copyText (text);
    return true;
}

void PianoRollComponent::cutSelection()
{
    // Delete only once the copy is actually on the clipboard, so a cut that
    // could not copy cannot lose the notes.
    if (copySelection())
        deleteSelection();
}

// A keyboard paste lands under the pointer, snapped to the grid, while the
// pointer is over the grid: it is where the user is already looking. The grid
// rather than the bar line: a paste is often a phrase moved a beat or two, and
// rounding that down to the bar put it somewhere it had to be dragged out of
// again. Snap off means exactly the pointer, like every other gesture.
//
// Off the grid it lands on the playhead, as the touch build's paste button
// does (see pasteAtPlayhead) -- and where the playhead is not in this
// pattern, the notes go back exactly where they were copied from.
std::optional<double> PianoRollComponent::getPasteTargetBeat() const
{
    if (! isMouseOver (true))
        return getPlayheadPasteBeat();

    const auto position = getMouseXYRelative().toFloat();

    if (position.x < (float) getKeyboardWidth())
        return getPlayheadPasteBeat();

    // The modifiers as they are now: a paste comes from the keyboard, so there
    // is no mouse event to read them off, but Ctrl held while it is pressed
    // should mean what it does everywhere else.
    return pasteBeatAt (position.x, juce::ModifierKeys::getCurrentModifiers());
}

double PianoRollComponent::pasteBeatAt (float x, const juce::ModifierKeys& mods) const
{
    return noteclipboard::targetBeatAt (xToBeat (x), isSnapActive (mods) ? gridBeats : 0.0);
}

void PianoRollComponent::pasteNotes()
{
    if (! pattern)
        return;

    // Anything that is not ours -- plain text, XML from another program -- is
    // left alone rather than guessed at.
    if (const auto payload = noteclipboard::decode (appclipboard::getText(), clipboardLimits()))
        pastePayload (*payload, getPasteTargetBeat());
}

void PianoRollComponent::pastePayload (const noteclipboard::Payload& payload, std::optional<double> targetBeat)
{
    if (! pattern)
        return;

    undoManager.beginNewTransaction();
    auto pasted = noteclipboard::pasteInto (*pattern, payload, targetBeat, &undoManager);

    // The paste becomes the selection, so it can be dragged somewhere else or
    // deleted again without having to be found first.
    setSelection (std::move (pasted));

    // Another generator's piano roll may well be scrolled to other octaves
    // than the one the notes were copied from.
    revealSelection();
}

bool PianoRollComponent::pasteAtPlayhead()
{
    return pattern && pasteAtPlayheadFrom (appclipboard::getText());
}

bool PianoRollComponent::pasteAtPlayheadFrom (const juce::String& clipboardText)
{
    if (! pattern)
        return false;

    const auto payload = noteclipboard::decode (clipboardText, clipboardLimits());

    if (! payload)
        return false;

    pastePayload (*payload, getPlayheadPasteBeat());
    return true;
}

std::optional<double> PianoRollComponent::getPlayheadPasteBeat() const
{
    if (! playheadBeat)
        return std::nullopt;

    return noteclipboard::targetBeatAt (*playheadBeat,
                                        isSnapActive (juce::ModifierKeys::getCurrentModifiers()) ? gridBeats : 0.0);
}

void PianoRollComponent::revealSelection()
{
    auto* viewport = getViewport();
    const auto bounds = getSelectionBounds();

    if (viewport == nullptr || bounds.isEmpty())
        return;

    // Only the pitch axis: a paste lands where it was asked to in time, which
    // is already on screen.
    const auto visible = viewport->getViewArea();

    if (bounds.getY() >= (float) visible.getY() && bounds.getBottom() <= (float) visible.getBottom())
        return;

    const auto centreY = juce::roundToInt (bounds.getCentreY()) - visible.getHeight() / 2;
    viewport->setViewPosition (visible.getX(), juce::jmax (0, centreY));
}

//==============================================================================
void PianoRollComponent::paint (juce::Graphics& g)
{
    carve::perf::Scope perfProbe ("roll.paint");
    g.fillAll (juce::Colour (0xff232327));

    const auto lengthBeats = getLengthBeats();
    const auto gridRight = beatToX (lengthBeats);

    // rows
    for (int pitch = lowestPitch; pitch <= highestPitch; ++pitch)
    {
        const auto y = pitchToY (pitch);

        if (! drumMap.empty())
        {
            // With a drum map the black keys mean nothing -- the rows are
            // sounds, not a scale -- so what is shaded instead is every lane
            // that has nothing on it. What is left lit is what can be played.
            const auto row = drumMap.find (pitch);
            const auto playable = row != drumMap.end() && row->second.assigned;

            if (! playable)
            {
                g.setColour (juce::Colour (0xff18181c));
                g.fillRect ((float) getKeyboardWidth(), y, gridRight - (float) getKeyboardWidth(), (float) getRowHeight());
            }
        }
        else if (isBlackKey (pitch))
        {
            g.setColour (juce::Colour (0xff1c1c20));
            g.fillRect ((float) getKeyboardWidth(), y, gridRight - (float) getKeyboardWidth(), (float) getRowHeight());
        }
        if (pitch % 12 == 0)   // octave line above each C row
        {
            g.setColour (juce::Colour (0xff3a3a40));
            g.drawHorizontalLine ((int) y + getRowHeight(), (float) getKeyboardWidth(), gridRight);
        }
    }

    // Vertical grid, thinned as the zoom closes it up: the sub-grid goes as
    // soon as its lines are a few pixels apart and the beat lines follow, so
    // that what is left never merges into a solid block. Bars survive at every
    // zoom, because they are what the roll is read against.
    const bool drawSubGrid = gridBeats * pixelsPerBeat >= 5.0;
    const bool drawBeats = pixelsPerBeat >= 9.0;

    if (drawSubGrid)
    {
        // Stepped by index rather than by accumulating gridBeats so that a
        // triplet grid does not drift across a long pattern. Whole beats are
        // skipped here because the pass below draws them in their own colour.
        const int numGridLines = (int) std::floor (lengthBeats / gridBeats + 1.0e-9);
        g.setColour (juce::Colour (0xff2c2c31));

        for (int i = 0; i <= numGridLines; ++i)
        {
            const double beat = (double) i * gridBeats;
            if (! isMultipleOf (beat, 1.0))
                g.drawVerticalLine ((int) beatToX (beat), 0.0f, (float) getHeight());
        }
    }

    // Beats and bars are two passes rather than one, because a bar is not a
    // whole number of beats in every signature -- a 7/8 bar is three and a
    // half -- so a bar line does not have to land on one of these. Bars come
    // second so that they win wherever the two do coincide.
    const auto beatsPerBar = getBeatsPerBar();

    if (drawBeats)
    {
        g.setColour (juce::Colour (0xff3a3a40));

        for (int beat = 0; (double) beat <= lengthBeats; ++beat)
            if (! isMultipleOf ((double) beat, beatsPerBar))
                g.drawVerticalLine ((int) beatToX ((double) beat), 0.0f, (float) getHeight());
    }

    g.setColour (juce::Colour (0xff55555e));

    for (int bar = 0; (double) bar * beatsPerBar <= lengthBeats; ++bar)
        g.drawVerticalLine ((int) beatToX ((double) bar * beatsPerBar), 0.0f, (float) getHeight());

    // end of the pattern, which an off-grid length would otherwise not mark
    g.setColour (juce::Colour (0xff6a6a74));
    g.drawVerticalLine ((int) gridRight, 0.0f, (float) getHeight());

    // notes
    if (pattern)
    {
        const auto silentNotes = findSilentNotes();

        for (const auto& note : pattern->getNotes())
        {
            auto r = noteBounds (note).reduced (0.0f, 1.0f);
            const bool selected = isSelected (note.state);
            const bool silent = std::find (silentNotes.begin(), silentNotes.end(), note.state) != silentNotes.end();

            if (silent)
            {
                // Nothing to sing it with: dark, hatched, and outlined in red,
                // so it reads as a hole in the line rather than a note.
                g.setColour (juce::Colour (0xff3a2e31));
                g.fillRoundedRectangle (r, 2.0f);

                {
                    juce::Graphics::ScopedSaveState clip (g);
                    g.reduceClipRegion (r.getSmallestIntegerContainer());
                    g.setColour (juce::Colour (0xffe0604f).withAlpha (0.45f));

                    for (auto x = r.getX() - r.getHeight(); x < r.getRight(); x += 6.0f)
                        g.drawLine (x, r.getBottom(), x + r.getHeight(), r.getY(), 1.0f);
                }

                g.setColour (selected ? juce::Colours::white : juce::Colour (0xffe0604f));
                g.drawRoundedRectangle (r, 2.0f, selected ? 1.6f : 1.2f);
            }
            else
            {
                g.setColour (noteColourFor (note.getVelocity()).brighter (selected ? 0.4f : 0.0f));
                g.fillRoundedRectangle (r, 2.0f);
                g.setColour (selected ? juce::Colours::white : juce::Colours::black.withAlpha (0.4f));
                g.drawRoundedRectangle (r, 2.0f, selected ? 1.6f : 1.0f);
            }

            if (showsPlayModesFlag)
                paintPlayMode (g, note, r);

            // The lyric, or the default one dimmed: a note with nothing typed
            // still sings, and should say what.
            if (showsLyrics && r.getWidth() > 6.0f)
            {
                const auto lyric = shownLyricOf (note);
                g.setFont (uiFont (fonts::small));

                if (silent)
                    g.setColour (juce::Colour (0xffff8a7a).withAlpha (lyric.isNotEmpty() ? 1.0f : 0.6f));
                else
                    g.setColour (juce::Colours::black.withAlpha (lyric.isNotEmpty() ? 0.85f : 0.35f));
                g.drawText (lyric.isNotEmpty() ? lyric : voice::lyrics::getDefaultLyric (lyricReading),
                            r.reduced (3.0f, 0.0f), juce::Justification::centredLeft, false);
            }
        }
    }

    if (showsTechniquesFlag)
        paintTechniques (g);

    paintSungPitch (g);

    if (dragMode == DragMode::rubberBand && ! rubberBand.isEmpty())
    {
        g.setColour (noteColour.withAlpha (0.15f));
        g.fillRect (rubberBand);
        g.setColour (noteColour.withAlpha (0.8f));
        g.drawRect (rubberBand, 1.0f);
    }

    // playhead, in the playlist's colour, drawn under the keyboard column so
    // it disappears behind it rather than crossing the key names
    if (playheadBeat && *playheadBeat >= 0.0 && *playheadBeat <= lengthBeats)
    {
        g.setColour (juce::Colours::orangered);
        g.drawVerticalLine ((int) beatToX (*playheadBeat), 0.0f, (float) getHeight());
    }

    // keyboard column -- or, for a drum generator, the names of its sounds
    for (int pitch = lowestPitch; pitch <= highestPitch; ++pitch)
    {
        const auto y = pitchToY (pitch);
        const auto row = drumMap.find (pitch);
        const auto named = row != drumMap.end();

        if (named)
        {
            // Lit for a sound that is there, dark for a pad waiting to be
            // filled: the same distinction the shading in the grid makes, so
            // the eye can start at either end.
            g.setColour (row->second.assigned ? juce::Colour (0xffd8d8dc) : juce::Colour (0xff34343a));
            g.fillRect (0.0f, y, (float) getKeyboardWidth() - 2.0f, (float) getRowHeight() - 0.5f);

            g.setColour (row->second.assigned ? juce::Colour (0xff2a2a2e) : juce::Colour (0xff6a6a74));
            g.setFont (uiFont (fonts::small));   // a lane is one row tall; drawFittedText shrinks what will not fit
            g.drawFittedText (row->second.name, 3, (int) y, getKeyboardWidth() - 6, getRowHeight(),
                              juce::Justification::centredLeft, 1, 0.7f);
            continue;
        }

        g.setColour (drumMap.empty() ? (isBlackKey (pitch) ? juce::Colour (0xff2a2a2e)
                                                           : juce::Colour (0xffd8d8dc))
                                     : juce::Colour (0xff232327));   // outside the kit
        g.fillRect (0.0f, y, (float) getKeyboardWidth() - 2.0f, (float) getRowHeight() - 0.5f);

        if (drumMap.empty() && pitch % 12 == 0)
        {
            g.setColour (juce::Colour (0xff707078));
            g.setFont (uiFont (fonts::small));
            g.drawText ("C" + juce::String (pitch / 12 - 1),
                        2, (int) y, getKeyboardWidth() - 8, getRowHeight(), juce::Justification::centredRight);
        }
    }
}

juce::MouseCursor PianoRollComponent::cursorFor (juce::Point<float> position,
                                                 const juce::ModifierKeys& mods) const
{
    // the keyboard column plays rather than edits
    if (position.x < (float) getKeyboardWidth())
        return juce::MouseCursor::PointingHandCursor;

    // an empty editor has nothing to edit
    if (! pattern)
        return juce::MouseCursor::NormalCursor;

    // Over notes sounding together the pen draws nothing; it only puts the
    // pitch back to rest there.
    if (singsPitch() && getEffectiveTool (mods) == Tool::pitch)
        return isInLineGap (xToBeat (position.x)) && ! isEraseGesture (mods) ? juce::MouseCursor::NormalCursor
                                                                                   : juce::MouseCursor::CrosshairCursor;

    if (isEraseGesture (mods))
        return juce::MouseCursor::CrosshairCursor;

    if (auto note = noteAt (position))
        return isOverResizeZone (*note, position) ? juce::MouseCursor::LeftRightResizeCursor
                                                  : juce::MouseCursor::DraggingHandCursor;

    // empty grid: the draw tool would add a note here, the select tool would
    // start a rubber band
    return getEffectiveTool (mods) == Tool::select ? juce::MouseCursor::CrosshairCursor
                                                : juce::MouseCursor::NormalCursor;
}

void PianoRollComponent::updateCursor (const juce::MouseEvent& e)
{
    setMouseCursor (cursorFor (e.position, e.mods));
}

void PianoRollComponent::modifierKeysChanged (const juce::ModifierKeys& modifiers)
{
    // holding alt turns the pointer into the erase cursor without moving the
    // mouse, so react to the modifier itself as well as to mouseMove
    if (dragMode == DragMode::none && isMouseOver (false))
        setMouseCursor (cursorFor (getMouseXYRelative().toFloat(), modifiers));

    // A move in progress becomes a copy the moment the key goes down, not on
    // the next mouse movement -- the copies should appear under a still hand.
    if (dragMode == DragMode::move && ! pendingDuplicate)
        syncDragDuplicate (modifiers);

    // alt and cmd change what the next drag will do, and the help bar says so
    notifyShortcutContext();
}

void PianoRollComponent::mouseMove (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    updateCursor (e);
}

void PianoRollComponent::mouseWheelMove (const juce::MouseEvent& e,
                                         const juce::MouseWheelDetails& wheel)
{
    if (e.mods.isCommandDown())
    {
        setPixelsPerBeat (pixelsPerBeat * std::pow (2.0, (double) wheel.deltaY * 1.5), e.position.x);
        return;
    }

    // Everything else belongs to the viewport: plain scrolling pans the roll,
    // and a shifted or horizontal wheel pans it in time.
    Component::mouseWheelMove (e, wheel);
}

// A trackpad pinch zooms in time about the pointer, as Cmd+scroll does.
void PianoRollComponent::mouseMagnify (const juce::MouseEvent& e, float scaleFactor)
{
    setPixelsPerBeat (pixelsPerBeat * (double) scaleFactor, e.position.x);
}

void PianoRollComponent::eraseAt (juce::Point<float> position)
{
    if (! pattern)
        return;

    // notes may overlap, so keep going until the cursor is over empty grid;
    // bounded by the note count so a stuck removal cannot hang the UI
    for (int guard = pattern->getNumNotes(); --guard >= 0;)
    {
        auto note = noteAt (position);
        if (! note)
            break;

        pattern->removeNote (*note, &undoManager);
    }
}

void PianoRollComponent::eraseAlong (juce::Point<float> from, juce::Point<float> to)
{
    // Sample along the segment rather than only at the end points: mouse
    // events arrive far apart during a fast sweep, and a note is only 12px
    // tall, so testing the end point alone would skip whole rows.
    const auto distance = from.getDistanceFrom (to);
    const int steps = juce::jlimit (1, 64, (int) std::ceil (distance / 4.0f));

    for (int i = 1; i <= steps; ++i)
        eraseAt (from + (to - from) * ((float) i / (float) steps));
}

void PianoRollComponent::playKeyAt (float y)
{
    const auto pitch = juce::jlimit (lowestPitch, highestPitch, yToPitch (y));

    // Once per key: a press, or a drag reaching a new one. A drag along one
    // key would otherwise retrigger it on every pixel.
    if (pitch == lastKeyPlayed)
        return;

    lastKeyPlayed = pitch;

    // Outside a kit's lanes there is nothing to hear.
    if (showsDrumRows() && drumMap.find (pitch) == drumMap.end())
        return;

    previewNote (pitch, defaultNoteVelocity);
}

void PianoRollComponent::mouseDown (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseDown (e, getViewport(), [this, &e] { cancelGesture (e); }))
        return;

    // Its own transaction even where the press goes on to change nothing, so
    // that taking the gesture back can never reach the one before it.
    if (isTouchUi)
        undoManager.beginNewTransaction();

    // The key names play their note, as a keyboard would: the quickest way to
    // find which lane of a kit is the snare without writing a note to hear it.
    if (e.position.x < (float) getKeyboardWidth())
    {
        if (! e.mods.isPopupMenu())
        {
            dragMode = DragMode::keyboard;
            lastKeyPlayed = -1;   // a second press on the same key plays it again
            playKeyAt (e.position.y);
        }
        return;
    }

    if (! pattern)
        return;

    grabKeyboardFocus();   // the tool keys and Backspace are ours once the roll is clicked

    // One transaction per gesture: everything mouseDrag does afterwards is
    // appended to it, so a whole move or erase sweep undoes in a single step.
    undoManager.beginNewTransaction();

    // The pitch tool draws the sung line wherever the pointer goes, over
    // notes or not; a right drag puts it back to the singer's own.
    if (singsPitch() && getEffectiveTool (e.mods) == Tool::pitch)
    {
        dragMode = DragMode::pitch;
        pitchResetting = isEraseGesture (e.mods);
        lastPitchPosition = e.position;
        drawPitchStroke (e.position, e.position);
        return;
    }

    // A right click on a note that is part of the selection takes the whole
    // selection away. Sweeping notes out one by one is what the erase gesture
    // below is for; once a set has been picked out deliberately, "delete this"
    // is the only thing a right click on it can mean.
    //
    // Tested against the selection with some slack rather than with noteAt:
    // the exact test made this a coin toss. A press a pixel off a selected
    // note -- on its outline, in the gap between rows -- fell through to the
    // eraser, and the eraser then took out the one note under the pointer
    // (there, or a pixel later, when the secondary click jittered) and left
    // the rest selected. The outline is what the user is aiming at, so it
    // counts. Nor does an unselected note lying over a selected one get in
    // the way, as it did with noteAt: the selection is what is asked about.
    if (isEraseGesture (e.mods) && isOnSelectedNote (e.position))
    {
        deleteSelection();
        updateCursor (e);
        return;
    }

    if (isEraseGesture (e.mods))
    {
        dragMode = DragMode::erase;
        lastErasePosition = e.position;
        eraseAt (e.position);
        updateCursor (e);
        return;
    }

    if (auto note = noteAt (e.position))
    {
        // Resizing is about the one note under the pointer, so it neither
        // reads nor changes the selection.
        if (isOverResizeZone (*note, e.position))
        {
            draggedNote = note;
            dragMode = DragMode::resize;

            // Dragging the edge of a note that is part of the selection sets
            // the length of the whole selection: giving a chord's notes the
            // same length one at a time is exactly the tedium a selection is
            // for. A note outside the selection is still only itself, which is
            // what keeps a quick resize from disturbing what is selected.
            resizeTargets = isSelected (note->state) && selectedNotes.size() > 1
                                ? selectedNotes
                                : std::vector<juce::ValueTree> { note->state };

            resizeOriginLengths.clear();

            for (const auto& state : resizeTargets)
                resizeOriginLengths.push_back (model::Note (state).getLength());

            previewNote (note->getPitch(), note->getVelocity());
            updateCursor (e);
            return;
        }

        // Cmd on a note is two gestures at once, and which one it is only
        // becomes clear when the mouse either moves or does not: a drag from
        // here duplicates the selection and moves the copy, a click alone is
        // the selection toggle it has always been. So arm both and let
        // mouseDrag/mouseUp decide.
        //
        // Whichever tool is up. Drawing a part is exactly when copying the bar
        // just drawn is worth having, and reaching for the select tool first
        // is the interruption Shift-to-select exists to avoid.
        if (isDuplicateModifier (e.mods))
        {
            pendingDuplicate = true;

            // Only a note that was already selected has a toggle to hold back;
            // adding an unselected one to the selection is what a duplicate
            // drag needs anyway, so that half happens now.
            if (isSelected (note->state))
                pendingToggleNote = note;
            else
                selectNote (*note, true);
        }
        else
        {
            selectNote (*note, selection::isExtendModifier (e.mods));

            // Cmd-clicking a note that was selected takes it back out again,
            // and then there is nothing under the pointer left to drag.
            if (! isSelected (note->state))
            {
                dragMode = DragMode::none;
                updateCursor (e);
                return;
            }
        }

        draggedNote = note;
        previewNote (note->getPitch(), note->getVelocity());

        // Remember where inside the note it was grabbed, in both axes, so
        // the note keeps its position under the cursor for the whole drag
        // instead of snapping its centre to the pointer.
        dragMode = DragMode::move;
        grabOffsetBeats = xToBeat (e.position.x) - note->getStart();
        dragStartPosition = e.position;
        beginSelectionDrag();
        updateCursor (e);
        return;
    }

    if (getEffectiveTool (e.mods) == Tool::select)
    {
        // Empty grid with the select tool: rubber band. Cmd adds to what is
        // already selected, so the band starts from the current selection
        // rather than replacing it. Shift does not: holding it is what asked
        // for the select tool in the first place, so it cannot also mean
        // "add", and a shift-band from the draw tool has to be able to start a
        // fresh selection.
        if (! selection::isRubberBandExtendModifier (e.mods))
            clearSelection();

        dragMode = DragMode::rubberBand;
        rubberBandAnchor = e.position;
        rubberBand = {};
        rubberBandBaseSelection = selectedNotes;
        updateCursor (e);
        return;
    }

    if (isTouchUi && ! selectedNotes.empty() && ! selectionIsJustDrawn)
    {
        clearSelection();
        return;
    }

    const auto minLength = minLengthBeats (e.mods);
    const auto maxStart = juce::jmax (0.0, pattern->getLengthBeats() - minLength);
    const auto start = juce::jlimit (0.0, maxStart, snapDown (xToBeat (e.position.x), e.mods));
    const auto pitch = juce::jlimit (lowestPitch, highestPitch, yToPitch (e.position.y));
    const auto length = juce::jmax (minLength,
                                    juce::jmin (lastNoteLength, pattern->getLengthBeats() - start));

    draggedNote = pattern->addNote (start, length, pitch, defaultNoteVelocity, &undoManager);

    // A slicer's play modes are not carried: what the play-mode bar set was
    // for the notes selected then, and a new note plays forward, untuned.

    if (showsTechniquesFlag)
    {
        draggedNote->setTechnique (techniqueBrush, &undoManager);
        draggedNote->setSlideLength (slideLengthBrush, &undoManager);
        draggedNote->setSlideOut (slideOutBrush, &undoManager);
    }
    previewNote (pitch, defaultNoteVelocity);

    // The new note becomes the selection, so that the drag that follows moves
    // only it and Backspace takes it away again.
    setSelection ({ draggedNote->state });
    selectionIsJustDrawn = true;

    dragMode = DragMode::move;
    grabOffsetBeats = xToBeat (e.position.x) - start;
    dragStartPosition = e.position;
    beginSelectionDrag();
    updateCursor (e);
}

void PianoRollComponent::mouseDrag (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    carve::perf::interval ("roll.dragGap");
    carve::perf::Scope perfProbe ("roll.drag");
    if (twoFingerScroll.mouseDrag (e, getViewport()))
        return;

    // Running a finger down the keys plays each one it reaches.
    if (dragMode == DragMode::keyboard)
    {
        playKeyAt (e.position.y);
        return;
    }

    if (! pattern)
        return;

    if (dragMode == DragMode::pitch)
    {
        drawPitchStroke (lastPitchPosition, e.position);
        lastPitchPosition = e.position;
        return;
    }

    if (dragMode == DragMode::erase)
    {
        // A press that has not yet travelled past JUCE's drag threshold is
        // still a click as far as the user is concerned: the pixel or two a
        // trackpad's secondary click drifts must not sweep the eraser across
        // a neighbouring note that was never aimed at.
        if (! e.mouseWasDraggedSinceMouseDown())
            return;

        eraseAlong (lastErasePosition, e.position);
        lastErasePosition = e.position;
        return;
    }

    if (dragMode == DragMode::rubberBand)
    {
        updateRubberBand (e.position);
        return;
    }

    if (! draggedNote)
        return;

    if (dragMode == DragMode::move)
    {
        // The press armed a duplicate and the mouse has now moved, so this is
        // one. Done once, on the first drag event: from here it is an ordinary
        // move of the copies.
        if (pendingDuplicate)
        {
            pendingDuplicate = false;
            pendingToggleNote.reset();
            duplicateSelectionForDrag();
        }
        else
        {
            // The modifier can also arrive (or go) once the drag is under way.
            syncDragDuplicate (e.mods);
        }

        // The row moves on how far the pointer has travelled since the press,
        // rounded to the nearest row -- not on which row the pointer is over.
        // The latter changes the moment the pointer crosses a row line, so a
        // note grabbed near the top of its row jumped to the next one after a
        // pixel of movement; this way it takes half a row either way.
        const auto rowsMoved = (int) std::lround ((dragStartPosition.y - e.position.y)
                                                      / (float) getRowHeight());

        dragSelectionTo (snapNearest (xToBeat (e.position.x) - grabOffsetBeats, e.mods),
                         dragAnchorOriginPitch + rowsMoved);
    }
    else if (dragMode == DragMode::resize && ! resizeOriginLengths.empty())
    {
        // The pointer sets the length of the note it grabbed; the rest of the
        // selection changes by the same amount, not to the same edge or the
        // same length, so a resize keeps the shape of what was selected.
        const auto grabbedLength = snapUp (xToBeat (e.position.x) - draggedNote->getStart(), e.mods);
        resizeSelectionBy (grabbedLength - resizeOriginLengths.front(), e.mods);
    }
}

void PianoRollComponent::cancelGesture (const juce::MouseEvent& e)
{
    // Whatever the first finger drew, moved or erased goes back, and the
    // drag is wound up as if the finger had lifted without meaning anything.
    pendingToggleNote.reset();
    dragMode = DragMode::none;
    clearSelection();
    undoManager.undoCurrentTransactionOnly();
    mouseUp (e);
}

bool PianoRollComponent::cancelDrag()
{
    if (dragMode == DragMode::none)
        return false;

    // The band only ever changed the selection, so it is the selection that
    // goes back; every other drag wrote to the pattern inside the transaction
    // its press opened, and taking that back puts the notes where they were.
    if (dragMode == DragMode::rubberBand)
        setSelection (rubberBandBaseSelection);
    else
        undoManager.undoCurrentTransactionOnly();

    // As mouseUp winds a drag up, but without what a release means: no
    // toggle for an armed Cmd click, no length remembered from a resize.
    pendingDuplicate = false;
    pendingToggleNote.reset();
    originCopies.clear();
    dragMode = DragMode::none;
    draggedNote.reset();
    dragOriginStarts.clear();
    dragOriginPitches.clear();
    resizeTargets.clear();
    resizeOriginLengths.clear();
    rubberBand = {};
    rubberBandBaseSelection.clear();
    pruneSelection();
    repaint();
    return true;
}

bool PianoRollComponent::nudgeSelection (double deltaBeats, int deltaPitch)
{
    // Not in the middle of a drag: the drag owns the selection's position.
    if (! pattern || selectedNotes.empty() || dragMode != DragMode::none)
        return false;

    nudgeTransactions.begin (undoManager, juce::Time::getMillisecondCounter());

    // The drag's own machinery, anchored on the earliest note: the same
    // clamping, so a chord keeps its shape at the ends of the pattern and of
    // the keyboard, and the same preview of the new pitch.
    auto anchor = selectedNotes.front();

    for (const auto& state : selectedNotes)
        if (model::Note (state).getStart() < model::Note (anchor).getStart())
            anchor = state;

    draggedNote = model::Note (anchor);
    beginSelectionDrag();
    dragSelectionTo (dragAnchorOriginStart + deltaBeats, dragAnchorOriginPitch + deltaPitch);
    draggedNote.reset();
    dragOriginStarts.clear();
    dragOriginPitches.clear();
    return true;
}

void PianoRollComponent::mouseUp (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseUp (e))
        return;

    if (draggedNote && dragMode == DragMode::resize)
        lastNoteLength = draggedNote->getLength();

    // Drawn back to nothing everywhere: no curve at all, rather than one
    // that says nothing.
    if (dragMode == DragMode::pitch && pattern)
        pattern->removeControllerIfResting (model::Pattern::Controller::singPitch, &undoManager);

    // An armed duplicate that never became a drag was a plain Cmd click, and
    // those toggle the note out of the selection.
    if (pendingToggleNote)
        selectNote (*pendingToggleNote, true);

    pendingDuplicate = false;
    pendingToggleNote.reset();
    originCopies.clear();   // they stay in the pattern; only the handle on them goes

    dragMode = DragMode::none;
    draggedNote.reset();
    dragOriginStarts.clear();
    dragOriginPitches.clear();
    resizeTargets.clear();
    resizeOriginLengths.clear();
    rubberBand = {};
    rubberBandBaseSelection.clear();
    updateCursor (e);
    repaint();
}

bool PianoRollComponent::keyPressed (const juce::KeyPress& key)
{
    // Esc takes back the drag under way; with none, it lets go of the
    // selection. With neither it is not ours.
    if (key == juce::KeyPress::escapeKey)
    {
        if (cancelDrag())
            return true;

        if (selectedNotes.empty())
            return false;

        clearSelection();
        return true;
    }

    // The arrows move the selection: up and down a semitone (an octave with
    // Shift), left and right a grid step. A drum pattern's rows are
    // instruments rather than pitches, so there up and down would change the
    // drum; they are left to scroll, as with nothing selected.
    {
        const auto keyCode = key.getKeyCode();
        const auto mods = key.getModifiers();
        const bool vertical = keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey;
        const bool horizontal = keyCode == juce::KeyPress::leftKey || keyCode == juce::KeyPress::rightKey;
        const bool plain = ! mods.isCommandDown() && ! mods.isCtrlDown() && ! mods.isAltDown();

        if (plain && vertical && ! showsDrumRows())
        {
            const int semitones = mods.isShiftDown() ? 12 : 1;
            return nudgeSelection (0.0, keyCode == juce::KeyPress::upKey ? semitones : -semitones);
        }

        if (plain && horizontal && ! mods.isShiftDown() && gridBeats > 0.0)
            return nudgeSelection (keyCode == juce::KeyPress::rightKey ? gridBeats : -gridBeats, 0);
    }

    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        deleteSelection();
        return true;
    }

    if (key == juce::KeyPress ('d'))
    {
        setTool (Tool::draw);
        return true;
    }

    if (key == juce::KeyPress ('e'))
    {
        setTool (Tool::select);
        return true;
    }

    if (key == juce::KeyPress ('p') && singsPitch())
    {
        setTool (Tool::pitch);
        return true;
    }

    if (key == juce::KeyPress ('c', juce::ModifierKeys::commandModifier, 0))
    {
        copySelection();
        return true;
    }

    if (key == juce::KeyPress ('x', juce::ModifierKeys::commandModifier, 0))
    {
        cutSelection();
        return true;
    }

    if (key == juce::KeyPress ('v', juce::ModifierKeys::commandModifier, 0))
    {
        pasteNotes();
        return true;
    }

    // Cmd+D duplicates what is selected, as it does in the playlist. With
    // nothing selected it is not ours: it bubbles up to MainComponent, which
    // clones the pattern the roll is showing, as it always did.
    if (key == juce::KeyPress ('d', juce::ModifierKeys::commandModifier, 0) && ! selectedNotes.empty())
    {
        duplicateSelection();
        return true;
    }

    // Ctrl as well as Cmd, for hands that learned it on a PC: Ctrl+A has no
    // other meaning here, unlike the other Cmd shortcuts.
    if (key == juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0)
         || key == juce::KeyPress ('a', juce::ModifierKeys::ctrlModifier, 0))
    {
        selectAllNotes();
        return true;
    }

    if (key == juce::KeyPress ('l', juce::ModifierKeys::commandModifier, 0) && showsLyrics)
    {
        if (onLyricsRequested)
            onLyricsRequested();

        return true;
    }

    if (key == juce::KeyPress ('q'))
    {
        // Repeats whatever the panel was last left on, so that the panel is
        // opened once to dial a feel in and then stays shut.
        quantiseNotes();
        return true;
    }

    if (key == juce::KeyPress ('-') || key == juce::KeyPress ('='))
    {
        zoomBy (key == juce::KeyPress ('=') ? 1.5 : 1.0 / 1.5);
        return true;
    }

    // MainComponent owns Space and Cmd+Z / Shift+Cmd+Z globally: let everything
    // else bubble up through the window to it.
    return false;
}

} // namespace carve::app
