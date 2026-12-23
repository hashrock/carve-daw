#pragma once

#include <optional>
#include <vector>

#include "SongModel.h"

namespace carve::model
{

// How a picture clip looks while it is on screen: how the picture moves and
// how an animation plays. It lives on the clip's VISUALCLIP node beside its
// place on the playlist (see VisualClip and ModelIds.h), each value stored
// only once it differs from its default, so a clip that was just dropped
// carries nothing but its file and its place.
//
// Per clip, not per picture: the same picture can come in shaking once and
// faded the next time, the way a shot is graded where it is cut in.
class VisualLook
{
public:
    explicit VisualLook (juce::ValueTree v) : state (std::move (v)) {}

    // One template, chosen from a list: the whole of a clip's motion.
    enum class Effect { none, shake, bounce, zoom, flash, spin, strobe, wobble };

    // How an animation runs while its clip is shown. A still picture has one
    // frame and ignores this.
    enum class PlayMode { loop, once, pingpong };

    // How fast an animation steps: a fraction of a beat, so it keeps time
    // with the song, a fixed rate, or a GIF's own frame timings.
    enum class Rate { sixteenth, eighth, quarter, fps8, fps12, source };

    // How often the effect comes round, on the song's own bars and beats.
    enum class Interval { bar, half, quarter, eighth };

    static constexpr float defaultAmount = 0.5f;

    static juce::StringArray getEffectNames();     // display names, in Effect order
    static juce::StringArray getIntervalNames();
    static juce::StringArray getPlayModeNames();
    static juce::StringArray getRateNames();

    juce::File getFile() const  { return FileRef::getFile (state); }

    Effect getEffect() const;
    void setEffect (Effect, juce::UndoManager*);

    // Every beat unless chosen, but for the strobe, which is eighths: on and
    // off by turns.
    static Interval defaultIntervalOf (Effect);
    Interval getInterval() const;
    void setInterval (Interval, juce::UndoManager*);

    // 0..1: how far the effect goes -- how far a shake throws the picture,
    // how much a zoom punches in.
    float getAmount() const;
    void setAmount (float, juce::UndoManager*);

    float getOpacity() const;
    void setOpacity (float, juce::UndoManager*);

    PlayMode getPlayMode() const;
    void setPlayMode (PlayMode, juce::UndoManager*);

    Rate getRate() const;
    void setRate (Rate, juce::UndoManager*);

    juce::ValueTree state;
};

// A picture on screen for a stretch of song time: a picture clip, as the
// renderer reads it.
struct VisualHit
{
    VisualLook look;
    double startBeat = 0.0, endBeat = 0.0;
};

// Where a song beat is in an effect's rounds. They are counted from each bar
// line, so a round starts on every bar whatever the time signature: the last
// of a bar that does not divide evenly (a 7/8 bar in quarters) is cut short.
struct EffectRound
{
    double index = 0.0;   // how many have been since the song began
    double phase = 0.0;   // 0 as it starts, up to 1 as the next does
};

EffectRound effectRoundAt (const Song&, double beat, VisualLook::Interval);

// Every picture clip of a visual sampler, in song beats, sorted by start.
// Clips that start together keep their playlist order, so the one placed
// later is drawn over the other.
std::vector<VisualHit> getVisualHits (const Song&, const Generator&);

// Which of `hits` is on screen at `beat`: each from its start until its end,
// back to front, as `hits` is.
std::vector<VisualHit> getShownVisualHits (const std::vector<VisualHit>& hits, double beat);

// Where a picture added to a video track from outside the playlist goes --
// the browser's Load into selected generator, New Flipbook in the track's
// menu: a bar, the one `beat` (the playhead) is in, or the first bar after it
// with none of the track's clips on it. Never over a picture already there.
struct PictureSlot
{
    double startBeat = 0.0, lengthBeats = 0.0;
};

PictureSlot findPictureSlot (const Song&, const Generator&, double beat);

} // namespace carve::model
