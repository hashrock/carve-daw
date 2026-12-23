#pragma once

#include <juce_core/juce_core.h>

namespace carve::files
{

// Replaces a file's contents, safely where it can and plainly where it must.
//
// The safe way is to write a temporary file beside the target and move it
// over: a failure halfway leaves the original. That needs permission to
// create a second file in the same folder, and inside the App Sandbox a file
// the user picked in a panel comes with permission for that one path and
// nothing next to it. There the only write available is straight onto the
// file, so that is the fallback.
//
// Only for that, though. When the temporary file could be made but not
// filled -- the disk is full -- writing straight onto the target would fail
// the same way, having emptied the last good copy first.
inline bool replaceFileContents (const juce::File& file, const void* data, size_t size)
{
    const auto writeTo = [data, size] (juce::FileOutputStream& stream)
    {
        if (! stream.write (data, size))
            return false;

        stream.flush();
        return stream.getStatus().wasOk();
    };

    {
        const juce::TemporaryFile temporary (file, juce::TemporaryFile::useHiddenFile);
        bool written = false;

        {
            juce::FileOutputStream stream (temporary.getFile());

            if (stream.openedOk())
            {
                if (! writeTo (stream))
                    return false;

                written = true;
            }
        }

        if (written && temporary.overwriteTargetFileWithTemporary())
            return true;
    }

    juce::FileOutputStream stream (file);

    if (! stream.openedOk())
        return false;

    stream.setPosition (0);
    stream.truncate();
    return writeTo (stream);
}

// The same for text, written exactly as juce::File::replaceWithText writes
// it: UTF-8, no byte-order mark, its default line endings.
inline bool replaceFileText (const juce::File& file, const juce::String& text)
{
    juce::MemoryOutputStream out;
    out.writeText (text, false, false, "\r\n");
    return replaceFileContents (file, out.getData(), out.getDataSize());
}

} // namespace carve::files
