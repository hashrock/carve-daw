#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "CoreSong.h"
#include "model/SongModel.h"

namespace carve::sync
{

// The MIDI clips coreSongOf made for each generator last, kept so that a song
// made again after an edit compiles only the generators the edit touched
// (compiling every generator's patterns into MIDI was most of a reload).
//
// Whether a generator's clips may still be used is decided by a version per
// generator, bumped from the song tree's listener callbacks, never by
// comparing what the clips were made from (passInputsOf writes that out as
// XML, which costs more than the compile). The listener sorts each change by
// where it lands in the tree:
//
//   * inside a generator: that generator's clips go -- except its mixer
//     properties and its automation, modifiers, sends and effects, which the
//     clips do not read (the same split as passInputsOf);
//   * a placement in the playlist: the clips of the generator it names go
//     (a placement moved to another generator, or the playlist's order
//     changed: every generator's);
//   * the groups, the returns, the master and the mastering chain: nothing
//     (no clip reads them);
//   * anything else -- the song's own properties (its tempo), its tempo and
//     time signature changes, the generators' order, children the model may
//     grow later: every generator's clips go.
//
// So anything not known to leave the clips alone throws them away. A cached
// entry also keeps the generator's tree node and what the song was listened
// to as (sample rate, the auditioned pattern and loop), compared on each use.
// The singers' clips are not kept here (their instance decides what they
// hold, compileClipsPreparing keeps those), but the same versions tell
// compileClipsPreparing whether a singer's pass reads what it read last
// (passKey), in place of writing that out. Message thread only.
class ClipCache : private juce::ValueTree::Listener
{
public:
    ClipCache();
    ~ClipCache() override;

    ClipCache (const ClipCache&) = delete;
    ClipCache& operator= (const ClipCache&) = delete;

    // What a generator's clips were made under, beside its tree.
    struct Listening
    {
        double sampleRate = 0.0;
        bool audition = false;
        juce::String auditionedPattern;   // the generator's entry, or empty
        double auditionLoopBeats = 0.0;

        bool operator== (const Listening& other) const
        {
            // Exactly: any other rate or loop compiles other clips.
            return juce::exactlyEqual (sampleRate, other.sampleRate) && audition == other.audition
                   && auditionedPattern == other.auditionedPattern
                   && juce::exactlyEqual (auditionLoopBeats, other.auditionLoopBeats);
        }
    };

    // Watches `song`'s tree from now on, forgetting every other song's clips
    // if it is not the one watched. Before find, keep and passKey.
    void watch (const model::Song&);

    // The clips kept for `generator`, if nothing they were made from has
    // changed since; null otherwise.
    const std::vector<CoreClip>* find (const model::Song&, const model::Generator&, const Listening&) const;

    // Keeps `clips` as `generator`'s, made from the watched song as it is now.
    void keep (const model::Song&, const model::Generator&, const Listening&, const std::vector<CoreClip>& clips);

    // What `generator`'s clips are made from in the watched song, as a key:
    // equal keys, nothing changed between them -- the song's tempo and metre,
    // the generator but for its mixer, automation, modifiers, sends and
    // effects, its placements (passInputsOf's list). Keys from different
    // caches, or from before a clear, never compare equal. Null for a song
    // not watched.
    std::optional<juce::String> passKey (const model::Song&, const model::Generator&) const;

    // Forgets every generator's clips.
    void clear();

private:
    struct Entry
    {
        juce::ValueTree node;
        std::uint64_t epoch = 0, version = 0;
        Listening listening;
        std::vector<CoreClip> clips;
    };

    std::uint64_t versionOf (const juce::String& generatorId) const;
    void touched (const juce::ValueTree& node, const juce::ValueTree* removedChild, const juce::Identifier* property);

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override;
    void valueTreeParentChanged (juce::ValueTree&) override;
    void valueTreeRedirected (juce::ValueTree&) override;

    juce::ValueTree watched;
    // This cache among all of them, for passKey.
    const std::uint64_t serial;
    // Bumped by a change every generator's clips may read.
    std::uint64_t epoch = 1;
    std::map<juce::String, std::uint64_t> versions;
    std::uint64_t nextVersion = 1;
    std::map<juce::String, Entry> entries;
    // Per generator id, the node passKey last saw and a number for it: a
    // node of another generator under the same id (a song breaking the
    // model's rules) gets a key of its own.
    mutable std::map<juce::String, std::pair<juce::ValueTree, std::uint64_t>> nodes;
    mutable std::uint64_t nodeSerial = 0;
};

} // namespace carve::sync
