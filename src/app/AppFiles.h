#pragma once

#include <juce_core/juce_core.h>

#include "SandboxAccess.h"
#include "base/FileNames.h"

namespace carve::app::appfiles
{

// Where the iPad build writes what it makes.
//
// A save panel on the iPad is the document picker, and a file it names
// outside the app is one the app may only touch in place: no temporary file
// beside it to rename over it, no new files in its folder -- which is how
// songs, renders and stems are all written. So on the iPad the app writes
// into its own Documents folder, which Files shows as On My iPad (or iPhone) > Carve DAW,
// and the user carries files on from there. On the desktop nothing here is
// used; the save panels go wherever the user likes.
// Android is the same with a folder of the app's own: what its picker hands
// over is a content:// address and no file at all, and the shared Documents
// is not one an app may count on.
#if JUCE_IOS || JUCE_ANDROID
inline constexpr bool writesIntoDocuments = true;
#else
inline constexpr bool writesIntoDocuments = false;
#endif

// Whether the system can hand over a whole folder that is then read and
// written like any other. Android's is another tree of content:// addresses,
// so what asks for a folder is not offered there.
#if JUCE_ANDROID
inline constexpr bool canChooseFolders = false;

// Nor can its Files app be opened on a file (juce::File::revealToUser does
// nothing there).
inline constexpr bool canRevealFiles = false;
#else
inline constexpr bool canChooseFolders = true;
inline constexpr bool canRevealFiles = true;
#endif

inline juce::File documents()
{
   #if JUCE_ANDROID
    const auto folder = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Documents");
    folder.createDirectory();
    return folder;
   #else
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
   #endif
}

// Renders, stems, MIDI and the rest: kept apart from the songs.
inline juce::File exports()
{
    auto folder = documents().getChildFile ("Exports");
    folder.createDirectory();
    return folder;
}

// The flipbooks drawn in the app: files like any picture a pad plays, so
// they are kept where the user can find, copy and back them up.
inline juce::File flipbooks()
{
    auto folder = documents().getChildFile ("Carve Flipbooks");
    folder.createDirectory();
    return folder;
}

// Where recordings go: with the user's own music, except in a build that may
// only write in a place of its own (the Mac App Store's).
inline juce::File recordings()
{
   #if JUCE_IOS || JUCE_ANDROID
    return documents().getChildFile ("Carve Recordings");
   #elif CARVE_APP_STORE
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support/Carve DAW/Recordings");
   #else
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Carve DAW Recordings");
   #endif
}

// `name` (with `extension`, dot and all, or none for a folder) in `folder`,
// numbered rather than writing over something already there.
inline juce::File freshChild (const juce::File& folder, const juce::String& name, const juce::String& extension)
{
    return folder.getNonexistentChildFile (nameInFolder (name, "Untitled"), extension, true);
}

// The voicebanks the app unpacked from their zips (#166): beside the sound
// library, in the app's own data rather than Documents, as they are the
// app's working copies and not something the user made. Relocated with it
// when the iPad's container changes (relocateIntoThisInstall).
inline juce::File unpackedVoicebanks()
{
    const auto data = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);

   #if JUCE_MAC || JUCE_IOS
    return data.getChildFile ("Application Support/Carve DAW/Voicebanks");
   #else
    return data.getChildFile ("Carve DAW/Voicebanks");
   #endif
}

// The backings unpacked from the zips their USTs came in: working copies too,
// but of what a song plays, so they stay.
inline juce::File unpackedBackings()
{
    return unpackedVoicebanks().getSiblingFile ("Backing Tracks");
}

inline bool isInDocuments (const juce::File& file)
{
    return file.isAChildOf (documents());
}

// Whether a file the user chose can be saved over where it is. On the iPad
// one from elsewhere in Files can be read and not that, unless it sits in a
// folder the user handed over.
inline bool canSaveInPlace (const juce::File& file)
{
    return ! writesIntoDocuments || isInDocuments (file)
            || sandbox::isInsideGrantedFolder (file.getParentDirectory());
}

// What the Files app calls the device's own storage. Android's lists the app
// beside it (CarveDocuments.java), so there it is the Files app itself.
inline juce::String onThisDevice()
{
   #if JUCE_ANDROID
    return TRANS ("Files app");
   #endif

    return juce::SystemStats::getDeviceDescription().startsWith ("iPhone") ? TRANS ("On My iPhone") : TRANS ("On My iPad");
}

// A place as the user would find it: through Files on the iPad -- the real
// path there is a container's, a long string of IDs -- and as a path
// everywhere else.
inline juce::String describe (const juce::File& file)
{
    if (writesIntoDocuments && file == documents())
        return onThisDevice() + " > Carve DAW";

    if (writesIntoDocuments && isInDocuments (file))
        return (onThisDevice() + " > Carve DAW > " + file.getRelativePathFrom (documents()).replace ("/", " > "))
                   .trimCharactersAtEnd ("> ").trimEnd();

    if (writesIntoDocuments)
    {
        // iCloud Drive's folders live under a container path no one has seen.
        const auto path = file.getFullPathName();
        const juce::String iCloud ("/Mobile Documents/com~apple~CloudDocs");

        if (const auto at = path.indexOf (iCloud); at >= 0)
            return ("iCloud Drive" + path.substring (at + iCloud.length()).replace ("/", " > ")).trimEnd();

        // Another provider's: its own name for the folder is all there is.
        return file.getFileName();
    }

    return file.getFullPathName();
}

} // namespace carve::app::appfiles
