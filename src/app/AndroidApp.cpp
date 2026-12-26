#include "AndroidApp.h"

#include "Haptics.h"
#include "base/AndroidBridge.h"

extern "C" JNIEXPORT void JNICALL Java_com_hashrock_carve_CarveSupport_attach (JNIEnv* env, jclass support)
{
    carve::android::attach (env, support);
}

namespace carve::app
{

void hapticTap()  { android::call ("hapticTap"); }

namespace androidapp
{

juce::File shippedFiles()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Carve DAW/Shipped");
}

void unpackShippedFiles()
{
    const auto apk = juce::File::getSpecialLocation (juce::File::currentApplicationFile);
    const auto folder = shippedFiles();
    const auto stamp = folder.getChildFile ("unpacked-from.txt");
    // Every install puts the APK somewhere new.
    const auto from = apk.getFullPathName() + " " + juce::String (apk.getLastModificationTime().toMilliseconds());

    if (stamp.loadFileAsString() == from)
        return;

    folder.deleteRecursively();
    folder.createDirectory();

    juce::ZipFile zip (apk);
    const juce::String prefix ("assets/carve/");
    bool complete = zip.getNumEntries() > 0;

    for (int i = 0; i < zip.getNumEntries(); ++i)
    {
        const auto name = zip.getEntry (i)->filename;

        if (! name.startsWith (prefix) || name.endsWithChar ('/'))
            continue;

        const auto target = folder.getChildFile (name.substring (prefix.length()));
        target.getParentDirectory().createDirectory();

        const std::unique_ptr<juce::InputStream> in (zip.createStreamForEntry (i));
        juce::FileOutputStream out (target);
        complete = complete && in != nullptr && out.openedOk()
                    && out.writeFromInputStream (*in, -1) == in->getTotalLength();
    }

    // Not after a disk that filled up: the next start tries again.
    if (complete)
        stamp.replaceWithText (from);
}

} // namespace androidapp

} // namespace carve::app
