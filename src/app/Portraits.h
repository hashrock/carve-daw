#pragma once

#include <functional>
#include <map>
#include <memory>
#include <vector>

#include <juce_events/juce_events.h>

#include "model/VisualSampler.h"
#include "visual/Portrait.h"

namespace carve::app
{

// The characters a video can have in it: the ones the app was given before,
// kept with what was put right about each.
//
// Each is a folder of its own beside the settings: a copy of the file it came
// in -- which may have been in another app's folder, or thrown away since --
// and a .json of the rest. None of it goes into a song, which is handed on
// where a character's terms may not let the character go. A song's clips name
// theirs by the hash of that file (model::VisualLook::Portrait), so one that
// is here already is found by itself, and one that is not is asked for.
//
// Reading and drawing one takes long enough to be seen, so both are done on a
// thread of their own. Everything here is called, and calls back, on the
// message thread. What is ready to be drawn is put on visual's
// PortraitShelf, where the scenes find it.
//
// One for the whole app, there for as long as anybody holds it: get at it
// through a juce::SharedResourcePointer.
class Portraits
{
public:
    struct Kept
    {
        juce::String id;
        juce::File file;         // the copy
        juce::String fileName;   // what it was called where it came from
        juce::String hash;       // of the file, SHA-256
        visual::PortraitSource source;
        juce::String name;
        juce::String credit;     // who to name beside the video, as the user has it
        visual::PortraitLook look;

        // Where it was last put: where it goes in the next song.
        float size = model::VisualLook::defaultPortraitSize, position = 0.5f, down = 0.5f;

        // What a song's clip says of it.
        model::VisualLook::Portrait getReference() const;
    };

    struct Opened
    {
        std::shared_ptr<const visual::PortraitDrawing> drawing;
        std::shared_ptr<const visual::PortraitPicture> picture;
        std::vector<zip::Entry> notes;
        bool approximate = false;
    };

    // Told of anything that has changed below.
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void portraitsChanged() = 0;
    };

    // Why something could not be done, in words to show, already translated.
    using OnProblem = std::function<void (const juce::String&)>;

    Portraits();
    ~Portraits();

    void addListener (Listener* listener)      { listeners.add (listener); }
    void removeListener (Listener* listener)   { listeners.remove (listener); }

    const std::vector<Kept>& getAll() const    { return all; }
    const Kept* find (const juce::String& id) const;
    const Kept* find (const model::VisualLook::Portrait&) const;

    // The one chosen last, for the next place that wants one; null for nobody.
    const Kept* getUsual() const;
    void setUsual (const juce::String& id);

    // Reads one, if it is not read yet: it is there to be drawn some time
    // after. Null until then, and for one that cannot be read, of which
    // getProblem says why.
    void want (const juce::String& id);
    const Opened* getOpened (const juce::String& id) const;
    juce::String getProblem (const juce::String& id) const;

    // The same for every character a song shows.
    void wantAllOf (const model::Song&);

    // Whether one of them is still being read: a video written now would be
    // without it.
    bool isReading (const model::Song&) const;

    // Puts the rest out of memory: they are large.
    void letGoOfAllBut (const model::Song&);

    // Whom to name beside a video of the song.
    juce::StringArray getCredits (const model::Song&) const;

    // While true, something is still being read.
    bool isLoading() const                     { return numJobs > 0; }

    // What is in a file the user picked.
    void look (const juce::File&, std::function<void (std::vector<visual::PortraitSource>)> found, OnProblem);

    // Keeps a copy, and reads it. One that is kept already is only handed
    // back, as it was left. `done` with its id, when it is there to be seen.
    void add (const juce::File&, const visual::PortraitSource&, std::function<void (juce::String id)> done, OnProblem);

    void remove (const juce::String& id);      // its copy as well

    void setLook (const juce::String& id, const visual::PortraitLook&);
    void setPlace (const juce::String& id, float size, float position, float down);
    void setCredit (const juce::String& id, const juce::String&);

    // The clips of a song whose character is not on this device: one clip for
    // each character.
    std::vector<model::VisualClip> findMissing (const model::Song&) const;

    // Every clip that has the character `clip` has gets this one instead. Not
    // undoable, as a file that is found again is not: the end of the loading.
    static void relink (const model::Song&, const model::VisualLook::Portrait& missing, const Kept&);

    // Looks through a folder for those that are missing: the same file by
    // its contents, whatever it is called now, or else one of its name unless
    // `onlyTheSame`. Those found are added, and the clips given them; `done`
    // after the last, or at once when there is nothing to look for.
    void findInFolder (const model::Song&, const juce::File& folder, bool onlyTheSame, std::function<void()> done);

    static juce::File getFolder();

private:
    struct State
    {
        Opened opened;
        juce::String problem;
        bool wanted = false;
        int latest = 0;
    };

    static std::vector<Kept> readAll();
    static bool write (const Kept&);
    static juce::String describe (visual::PortraitDrawing::Problem, const juce::String& fileName);
    static Opened open (const Kept&, visual::PortraitDrawing::Problem&);

    Kept* findKept (const juce::String& id);
    void finishOpening (const juce::String& id, Opened);
    void changed();
    void announceKnown() const;

    // `work` on the thread; what it returns is called back here, unless this
    // has gone by then.
    void run (std::function<std::function<void()>()> work);

    std::vector<Kept> all;
    std::map<juce::String, State> states;      // by id
    juce::ListenerList<Listener> listeners;
    int numJobs = 0;

    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
    juce::ThreadPool thread { juce::ThreadPoolOptions{}.withThreadName ("Carve Portrait").withNumberOfThreads (1) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Portraits)
};

} // namespace carve::app
