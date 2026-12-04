#pragma once

#include <optional>
#include <vector>

#include "SongModel.h"

namespace carve::model
{

// What a visual sampler's pad holds besides its picture: how the picture
// moves when the pad is hit, and how an animation plays. All of it lives on
// the pad's SOUND node (see ModelIds.h), each value stored only once it
// differs from its default, so a pad that was just given a picture carries
// nothing but the picture.
//
// A pad is a SOUND keyed to exactly its own note, the way a drum sampler's
// is; a visual sampler holds nothing else, so the model never has to tell a
// pad from a stretched sample.
class VisualPad
{
public:
    explicit VisualPad (juce::ValueTree v) : state (std::move (v)) {}

    // One template, chosen from a list: the whole of a pad's motion.
    enum class Effect { none, shake, bounce, zoom, flash, spin, strobe, wobble };

    // How an animation runs while its pad is shown. A still picture has one
    // frame and ignores this.
    enum class PlayMode { loop, once, pingpong };

    // How fast an animation steps: a fraction of a beat, so it keeps time
    // with the song, a fixed rate, or the GIF's own frame timings.
    enum class Rate { sixteenth, eighth, quarter, fps8, fps12, source };

    static constexpr float defaultAmount = 0.5f;

    static juce::StringArray getEffectNames();     // display names, in Effect order
    static juce::StringArray getPlayModeNames();
    static juce::StringArray getRateNames();

    int getNote() const               { return SamplerSound (state).getMinNote(); }
    juce::String getName() const      { return state[ids::name]; }
    juce::File getFile() const        { return SamplerSound (state).getFile(); }

    Effect getEffect() const;
    void setEffect (Effect, juce::UndoManager*);

    // 0..1: how far the effect goes -- how far a shake throws the picture,
    // how much a zoom punches in.
    float getAmount() const;
    void setAmount (float, juce::UndoManager*);

    float getOpacity() const;
    void setOpacity (float, juce::UndoManager*);

    // A one-shot pad stays up past its note-off, until the next hit on the
    // same generator; an animation played once holds its last frame. A
    // gated one shows for as long as its note is held.
    bool isOneShot() const;
    void setOneShot (bool, juce::UndoManager*);

    PlayMode getPlayMode() const;
    void setPlayMode (PlayMode, juce::UndoManager*);

    Rate getRate() const;
    void setRate (Rate, juce::UndoManager*);

    juce::ValueTree state;
};

// A pad hit: a note on a visual sampler, placed in song time. Transposition
// of its playlist clip is already applied, so `note` is the pad it lands on.
struct VisualHit
{
    int note = 0;
    double startBeat = 0.0, endBeat = 0.0;
    int velocity = 100;

    // Placed on the playlist as a picture clip rather than played from a
    // note: shown for exactly its length, one-shot or not.
    bool placed = false;

    bool operator== (const VisualHit&) const = default;
};

// Every hit a visual sampler's notes make, in song beats, sorted by start
// (then by note, so a chord is drawn lowest first). Song mode reads the
// playlist, as the sync does: a placement repeats its pattern to fill its
// length and cuts the last repeat short. Pattern mode passes the pattern
// being auditioned and the shared loop length, and gets that pattern from
// beat zero, repeated to fill the loop -- the same notes the engine plays.
std::vector<VisualHit> getVisualHits (const Song&, const Generator&);
std::vector<VisualHit> getVisualHits (const Pattern& auditioned, double loopBeats);

// Which of `hits` is on screen at `beat`, for a generator whose pads are
// `pads`. A gated hit shows while its note is held; a one-shot one from its
// start until the next hit on the same generator begins. Sorted back to
// front: earlier hits first, and among hits that start together the lower
// note first, so the higher one is drawn over it.
std::vector<VisualHit> getShownVisualHits (const std::vector<VisualHit>& hits, double beat,
                                           const std::vector<VisualPad>& pads);

// The pad the playlist paints with: the one last picked in the Inst tab, as
// long as it still has a picture, otherwise the first that does. Nothing
// when no pad has one. Kept on the generator, out of the undo history: it
// is where the user's hand is, not part of the song.
std::optional<int> getCurrentPadNote (const Generator&);
void setCurrentPadNote (Generator&, int note);

// The pads of a visual sampler, each a picture on one note.
std::vector<VisualPad> getVisualPads (const Generator&);
std::optional<VisualPad> findVisualPad (const std::vector<VisualPad>&, int note);

} // namespace carve::model
