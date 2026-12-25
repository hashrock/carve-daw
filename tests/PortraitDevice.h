#pragma once

#include <memory>

#include <catch2/catch_test_macros.hpp>
#include <juce_gui_basics/juce_gui_basics.h>

#include "MessagePump.h"
#include "app/AppSettings.h"
#include "app/Portraits.h"

namespace carve::test
{

struct TempFolder
{
    juce::File dir = juce::File::createTempFile ("carve-portraits");
    TempFolder()   { dir.createDirectory(); }
    ~TempFolder()  { dir.deleteRecursively(); }
};

// A device: the app's folder, with nothing in it yet, and what reads the
// characters in it.
struct Device
{
    juce::File before = app::AppSettings::getFolder();
    TempFolder folder;
    std::unique_ptr<juce::SharedResourcePointer<app::Portraits>> held;

    Device()
    {
        app::AppSettings::useFolder (folder.dir);
        startAgain();
    }

    ~Device()
    {
        held.reset();
        app::AppSettings::useFolder (before);
    }

    // As the app does the next time.
    void startAgain()
    {
        held.reset();
        held = std::make_unique<juce::SharedResourcePointer<app::Portraits>>();
    }

    app::Portraits& portraits()  { return **held; }

    void wait()
    {
        for (const auto end = juce::Time::getMillisecondCounter() + 60000; portraits().isLoading() && juce::Time::getMillisecondCounter() < end;)
        {
            deliverMessages();
            juce::Thread::sleep (2);
        }

        REQUIRE (! portraits().isLoading());
    }

    app::Portraits::Kept add (const juce::File& file)
    {
        juce::String added;
        portraits().look (file, [&] (const std::vector<visual::PortraitSource>& sources)
        {
            portraits().add (file, sources.front(), [&added] (const juce::String& id) { added = id; }, {});
        }, {});
        wait();
        REQUIRE (portraits().find (added) != nullptr);
        return *portraits().find (added);
    }
};

// The fuzz test's, which have every kind of character there is.
inline juce::File portraitSeed (const char* name)
{
    return juce::File (CARVE_FUZZ_CORPUS_DIR).getChildFile ("portrait").getChildFile (name);
}

inline void checkNothingOverlaps (const juce::Component& page)
{
    juce::Array<juce::Component*> shown;

    for (auto* child : page.getChildren())
        if (child->isVisible() && ! child->getBounds().isEmpty())
            shown.add (child);

    for (auto* child : shown)
    {
        INFO (child->getBounds().toString().toStdString());
        CHECK (page.getLocalBounds().contains (child->getBounds()));

        for (auto* other : shown)
            CHECK ((other == child || ! other->getBounds().intersects (child->getBounds())));
    }
}

} // namespace carve::test
