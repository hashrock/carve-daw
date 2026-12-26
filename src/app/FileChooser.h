#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// The system's file chooser: JUCE's own, but on Android.
//
// There what is picked is a content:// address, which only a stream can be
// read from, and may be another app's to fetch from the network. The whole of
// Carve reads files by path, and a song refers to its samples by one. So what
// was picked is copied into the app's data first -- off the message thread,
// with its progress shown and a way out if it takes a while -- and the
// callback is called once it is there. sandbox::claimChosen then gives the
// copy. A file of the app's own folder is not copied: it has a path.
#if JUCE_ANDROID
class FileChooser final : public juce::FileChooser
{
public:
    using juce::FileChooser::FileChooser;

    // Hides JUCE's. As there, deleting this forgets the callback.
    void launchAsync (int flags, std::function<void (const juce::FileChooser&)> callback);

private:
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
};
#else
using FileChooser = juce::FileChooser;
#endif

} // namespace carve::app
