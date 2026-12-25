#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_events/juce_events.h>

#include "visual/Portrait.h"
#include "visual/ShortVideo.h"

namespace carve::app
{

// The characters a short video can have in it: the ones chosen before, kept
// by the app with what was put right about each, and the one in use now.
//
// Each is a folder of its own beside the settings: a copy of the file it came
// in -- which may have been in another app's folder, or thrown away since --
// and a .json of the rest. None of it goes into a song, which is handed on
// where a character's terms may not let the character go.
//
// Reading and drawing one takes long enough to be seen, so both are done on a
// thread of their own. Everything here is called, and calls back, on the
// message thread.
class ShortPortrait
{
public:
    struct Kept
    {
        juce::String id;
        juce::File file;
        visual::PortraitSource source;
        juce::String name;
        juce::String credit;     // who to name beside the video, as the user has it
        visual::PortraitLook look;
        float size = visual::ShortVideo::defaultPortraitSize, position = 0.5f;
    };

    ShortPortrait();
    ~ShortPortrait();

    // Something below has changed.
    std::function<void()> onChange;

    // In words to show, already translated.
    std::function<void (const juce::String&)> onProblem;

    // Brings back the one in use last time. Once; later calls do nothing.
    void openLast();

    const std::vector<Kept>& getAll() const   { return all; }
    const Kept* getChosen() const;
    void choose (const juce::String& id);     // empty for nobody
    void remove (const juce::String& id);     // its copy as well

    // What is in a file the user picked. Told on the message thread; not at
    // all when there is nothing (onProblem says so).
    void look (const juce::File&, std::function<void (std::vector<visual::PortraitSource>)> found);

    // Keeps a copy and puts it to use. One that is kept already is only
    // chosen again, as it was left. `done` when it is there to be seen.
    void add (const juce::File&, const visual::PortraitSource&, std::function<void()> done);

    void setLook (const visual::PortraitLook&);
    void setPlace (float size, float position);
    void setCredit (const juce::String&);

    // While true, what is in use is not there to draw yet.
    bool isLoading() const                    { return numJobs > 0; }

    // Null while there is none.
    const visual::PortraitDrawing* getDrawing() const                            { return opened.drawing.get(); }
    std::shared_ptr<const visual::PortraitPicture> getPicture() const            { return opened.picture; }
    bool isApproximate() const                                                   { return opened.approximate; }
    const std::vector<zip::Entry>& getNotes() const                              { return opened.notes; }

    // As tall as the video wants it.
    std::shared_ptr<const visual::PortraitPicture> getPictureForVideo (visual::VideoSize) const;

    static juce::File getFolder();

private:
    struct Opened
    {
        std::shared_ptr<const visual::PortraitDrawing> drawing;
        std::shared_ptr<const visual::PortraitPicture> picture;
        std::vector<zip::Entry> notes;
        bool approximate = false;
    };

    static std::vector<Kept> readAll();
    static bool write (const Kept&);
    static juce::String describe (visual::PortraitDrawing::Problem, const juce::String& fileName);
    static Opened open (const Kept&, visual::PortraitDrawing::Problem&);

    Kept* findChosen();
    void openChosen();
    void changed();
    void problem (const juce::String&);

    // `work` on the thread; what it returns is called back here, unless this
    // has gone by then.
    void run (std::function<std::function<void()>()> work);

    std::vector<Kept> all;
    juce::String chosenId;
    Opened opened;
    bool openedLast = false;
    int numJobs = 0, latest = 0;

    mutable std::shared_ptr<const visual::PortraitPicture> forVideo;
    mutable int forVideoHeight = 0;

    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
    juce::ThreadPool thread { juce::ThreadPoolOptions{}.withThreadName ("Carve Portrait").withNumberOfThreads (1) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ShortPortrait)
};

} // namespace carve::app
