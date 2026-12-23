#pragma once

#include <juce_core/juce_core.h>

#include "Localisation.h"
#include "MessageBoxes.h"
#include "SandboxAccess.h"

// What a FileChooser came back with, told apart from a chooser that was
// cancelled: a file in iCloud Drive, or in another app's folder in Files, can
// be picked and still not be there to open, and doing nothing about it looked
// just like Cancel.
namespace carve::app
{

struct ChosenFiles
{
    juce::Array<juce::File> files;   // there, and the app's to read
    juce::StringArray missing;       // picked, and not to be had: their names
};

inline ChosenFiles claimChosenFiles (const juce::Array<juce::URL>& chosen)
{
    ChosenFiles result;

    for (const auto& url : chosen)
    {
        if (url.isEmpty())
            continue;   // cancelled

        if (const auto file = sandbox::claimChosen (url); file.exists())
            result.files.add (file);
        else
            result.missing.add (url.isLocalFile() ? url.getLocalFile().getFileName()
                                                  : juce::URL::removeEscapeChars (url.getFileName()));
    }

    return result;
}

inline juce::String describeMissingChosen (const juce::StringArray& names)
{
    return TRANS ("Could not get <file>. If it is in iCloud or another online drive, download it to this device first, then choose it again.")
               .replace ("<file>", names.joinIntoString (", "));
}

// The files picked, having told the user about any that could not be had.
// Empty for a cancelled chooser.
inline juce::Array<juce::File> takeChosenFiles (const juce::Array<juce::URL>& chosen)
{
    auto result = claimChosenFiles (chosen);

    if (! result.missing.isEmpty())
        showNativeMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Open failed"), describeMissingChosen (result.missing));

    return result.files;
}

// The same for a chooser of one file or folder: File() for none.
inline juce::File takeChosenFile (const juce::URL& chosen)
{
    return takeChosenFiles ({ chosen }).getFirst();
}

} // namespace carve::app
