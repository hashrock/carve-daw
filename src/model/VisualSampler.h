#pragma once

#include <cstdint>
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

    // What follows is for the clips drawn from the song rather than from a
    // file (VisualContent's piano roll, spectrum and text).

    // The colour: automatic is each part's own in a roll, a spread of them
    // across a spectrum, white for text.
    enum class Tint { automatic, white, pink, orange, yellow, green, cyan, violet };

    // Bars standing on a line, bars both ways from one, or one line filled.
    enum class Style { bars, mirror, line };

    enum class Align { left, centre, right };

    // Where in the frame: the middle of what is drawn, down from the top, and
    // its height (a text's: one line's), both 0..1 of the frame's height.
    struct Place
    {
        float position = 0.5f, size = 0.3f;
    };

    // Where a clip that was never moved sits. Upright, clear of what a phone
    // lays over a short video: its last fifth and its top.
    static Place defaultPlaceOf (VisualContent, Song::VideoShape);

    static constexpr float minSize = 0.02f;

    static juce::StringArray getEffectNames();     // display names, in Effect order
    static juce::StringArray getIntervalNames();
    static juce::StringArray getPlayModeNames();
    static juce::StringArray getRateNames();
    static juce::StringArray getTintNames();
    static juce::StringArray getStyleNames();
    static juce::StringArray getAlignNames();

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

    Place getPlace (VisualContent, Song::VideoShape) const;
    void setPosition (float, juce::UndoManager*);
    void setSize (float, juce::UndoManager*);

    Tint getTint() const;
    void setTint (Tint, juce::UndoManager*);

    Style getStyle() const;
    void setStyle (Style, juce::UndoManager*);

    // The one generator whose notes a roll shows, by itself and with its
    // lyrics and sung pitch; empty for every part laid over the others. One
    // that is no longer in the song counts as empty.
    juce::String getSourceId() const  { return state[ids::visualSource]; }
    void setSourceId (const juce::String&, juce::UndoManager*);

    // How many beats fit across the frame; 0 for what suits its shape.
    static constexpr int maxBeats = 64;
    int getBeats() const  { return juce::jlimit (0, maxBeats, (int) state.getProperty (ids::visualBeats, 0)); }
    void setBeats (int, juce::UndoManager*);

    juce::String getText() const  { return state[ids::visualText]; }
    void setText (const juce::String&, juce::UndoManager*);

    // The family a text is drawn in, by name; empty for the usual one. The
    // device may not have it (see visual/TextFonts.h).
    juce::String getFont() const  { return state[ids::visualFont]; }
    void setFont (const juce::String&, juce::UndoManager*);

    // How heavy its strokes are, as CSS counts them. A family has only some
    // weights, so it is drawn in the nearest of its own; this stays as asked
    // for, for the next font tried.
    static constexpr int lightestWeight = 100, defaultWeight = 700, heaviestWeight = 900;
    int getWeight() const  { return juce::jlimit (lightestWeight, heaviestWeight, (int) state.getProperty (ids::visualWeight, defaultWeight)); }
    void setWeight (int, juce::UndoManager*);

    // 0..1: how strong a text's dark edge is, and the shadow it casts. The
    // default edge is the soft one everything drawn from the song has.
    static constexpr float defaultOutline = 0.5f, defaultShadow = 0.0f;
    float getOutline() const;
    void setOutline (float, juce::UndoManager*);
    float getShadow() const;
    void setShadow (float, juce::UndoManager*);

    Align getAlign() const;
    void setAlign (Align, juce::UndoManager*);

    // Whether a roll of one part writes its words over the notes.
    bool showsLyrics() const  { return state.getProperty (ids::visualLyrics, true); }
    void setShowsLyrics (bool, juce::UndoManager*);

    // A colour clip's own, as 0xffrrggbb: always opaque, and dark until chosen.
    static constexpr std::uint32_t defaultColour = 0xff20202a;
    std::uint32_t getColour() const;
    void setColour (std::uint32_t argb, juce::UndoManager*);

    // How a picture of another shape sits in the frame: all of it seen, or
    // the frame filled and what is over cut off.
    enum class Fit { whole, fill };
    static juce::StringArray getFitNames();
    Fit getFit() const;
    void setFit (Fit, juce::UndoManager*);

    // The character on a portrait's clip. Only which one it is: a song is
    // handed on where a character's terms may not let the character go, so
    // whoever opens it has the file already or is asked for it. The hash is of
    // the whole file, and `path` the place in it when it is a zip of several.
    struct Portrait
    {
        juce::String hash, path, fileName, name;
        juce::int64 bytes = 0;

        bool isEmpty() const             { return hash.isEmpty(); }
        juce::String getKey() const      { return isEmpty() ? juce::String() : hash + "/" + path; }
        bool operator== (const Portrait&) const = default;
    };

    Portrait getPortrait() const;
    void setPortrait (const Portrait&, juce::UndoManager*);

    // A portrait's height, of the frame's: over 1, it is nearer and cut off
    // below.
    static constexpr float defaultPortraitSize = 0.62f, smallestPortrait = 0.3f, largestPortrait = 2.0f;
    float getPortraitSize() const;
    void setPortraitSize (float, juce::UndoManager*);

    // How far a portrait or a text is moved from where it would be, 0..1 of
    // the frame with 0.5 for not at all: across it (a portrait's middle, a
    // text's from where its alignment has it), and a portrait's down from
    // where it stands. How far down a text is, is its place's position.
    float getAcross() const;
    void setAcross (float, juce::UndoManager*);
    float getDown() const;
    void setDown (float, juce::UndoManager*);

    juce::ValueTree state;
};

// A picture on screen for a stretch of song time: a picture clip, as the
// renderer reads it.
struct VisualHit
{
    VisualLook look;
    double startBeat = 0.0, endBeat = 0.0;
};

// Whether a row goes on after the song's last beat, for as long as an export
// goes on for its reverb: those a quick video made (QuickVideo.h), as nobody
// wants their video to go black there. (A longer clip would make the song
// longer.)
bool outlastsSong (const Generator&);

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
