#include "AndroidApp.h"

#include <map>

#include "ChosenFile.h"
#include "FileChooser.h"
#include "Haptics.h"
#include "PhotosAndSharing.h"
#include "base/AndroidBridge.h"

extern "C" JNIEXPORT void JNICALL Java_com_hashrock_carve_CarveSupport_attach (JNIEnv* env, jclass support)
{
    carve::android::attach (env, support);
}

namespace carve::app
{

void hapticTap()  { android::call ("hapticTap"); }

void shareFile (juce::Component& from, const juce::File& file)
{
    // Kept, or the sheet goes with it. Closing it says nothing worth hearing.
    static juce::ScopedMessageBox sheet;
    sheet = juce::ContentSharer::shareFilesScoped ({ juce::URL (file) }, [] (bool, const juce::String&) {}, &from);
}

//==============================================================================
namespace
{
    // What was picked in this run, and where it was put. Message thread only.
    std::map<juce::String, juce::File>& chosenFiles()
    {
        static std::map<juce::String, juce::File> files;
        return files;
    }

    // Copies what was picked into the app's data, then calls `whenThere`.
    // There is one at a time, as there is one chooser. Deletes itself, or is
    // deleted with the app.
    class Fetch final : private juce::Thread,
                        private juce::Timer,
                        private juce::DeletedAtShutdown
    {
    public:
        Fetch (juce::Array<juce::URL> toFetch, std::function<void()> done)
            : juce::Thread ("fetch chosen files"), urls (std::move (toFetch)), whenThere (std::move (done))
        {
            startThread();
            startTimer (50);
        }

        ~Fetch() override
        {
            stopTimer();
            stopThread (10000);
        }

    private:
        struct Fetched
        {
            juce::String address;
            juce::File file;
        };

        void run() override
        {
            for (int i = 0; i < urls.size() && ! threadShouldExit(); ++i)
                if (! fetch (urls.getReference (i), i))
                    return;
        }

        bool fetch (const juce::URL& url, int index)
        {
            const auto address = url.toString (true);

            if (const auto own = android::callForText ("ownFile", address.toRawUTF8(), address.getNumBytesAsUTF8()); own.isNotEmpty())
            {
                fetched.push_back ({ address, juce::File (own) });
                return true;
            }

            const auto document = juce::AndroidDocument::fromDocument (url);
            const auto info = document.getInfo();
            auto name = juce::File::createLegalFileName (info.getName());

            if (name.isEmpty())
                name = "file";

            // Named after the address: the same file picked again is the same
            // file to the song, and two of one name are not.
            const auto folder = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                                    .getChildFile ("Carve DAW/Imported")
                                    .getChildFile (juce::String::toHexString (address.hashCode64()));
            const auto target = folder.getChildFile (name);
            const auto size = info.getSizeInBytes();
            const auto changed = juce::Time (info.getLastModified());

            if (size > 0 && info.getLastModified() > 0 && target.getSize() == size
                 && std::abs (target.getLastModificationTime().toMilliseconds() - changed.toMilliseconds()) < 2000)
            {
                fetched.push_back ({ address, target });
                return true;
            }

            const auto in = document.createInputStream();

            if (in == nullptr || folder.createDirectory().failed())
            {
                failed = name;
                return false;
            }

            juce::TemporaryFile temporary (target);

            {
                juce::FileOutputStream out (temporary.getFile());
                juce::HeapBlock<char> block (blockSize);
                juce::int64 done = 0;

                while (out.openedOk() && ! threadShouldExit())
                {
                    const auto read = in->read (block, blockSize);

                    if (read <= 0)
                        break;

                    if (! out.write (block, (size_t) read))
                        break;

                    done += read;
                    // -1 is a bar that only moves: some never say how large.
                    progress = size > 0 ? ((double) index + juce::jmin (1.0, (double) done / (double) size)) / (double) urls.size() : -1.0;
                }

                out.flush();

                // Short of what was promised is a connection that broke.
                if (! out.openedOk() || out.getStatus().failed() || (size > 0 && done != size) || threadShouldExit())
                {
                    failed = name;
                    return false;
                }
            }

            if (! temporary.overwriteTargetFileWithTemporary())
            {
                failed = name;
                return false;
            }

            if (info.getLastModified() > 0)
                target.setLastModificationTime (changed);

            fetched.push_back ({ address, target });
            return true;
        }

        void timerCallback() override
        {
            if (isThreadRunning())
            {
                // Nothing to see for what is there at once.
                if (++ticks == 8)
                    showProgress();

                shownProgress = progress;
                return;
            }

            stopTimer();
            const std::unique_ptr<Fetch> self (this);
            window.reset();

            if (cancelled)
                return;

            for (auto& each : fetched)
                chosenFiles()[each.address] = each.file;

            if (failed.isNotEmpty())
                showNativeMessage (juce::MessageBoxIconType::WarningIcon, TRANS ("Open failed"), describeMissingChosen ({ failed }));
            else
                whenThere();
        }

        void showProgress()
        {
            window = std::make_unique<juce::AlertWindow> (TRANS ("Getting the file..."), juce::String(), juce::MessageBoxIconType::NoIcon);
            window->addProgressBarComponent (shownProgress);
            window->addButton (TRANS ("Cancel"), 1, juce::KeyPress (juce::KeyPress::escapeKey));
            window->setAlwaysOnTop (true);
            window->enterModalState (true, juce::ModalCallbackFunction::create ([this, there = std::weak_ptr<bool> (alive)] (int button)
            {
                if (there.expired() || button != 1)
                    return;

                cancelled = true;
                window->setVisible (false);
                signalThreadShouldExit();
            }), false);
        }

        static constexpr int blockSize = 1 << 18;

        const juce::Array<juce::URL> urls;
        const std::function<void()> whenThere;
        std::vector<Fetched> fetched;   // the thread's until it ends, as is this:
        juce::String failed;
        std::atomic<double> progress { -1.0 };
        double shownProgress = -1.0;
        int ticks = 0;
        bool cancelled = false;
        std::unique_ptr<juce::AlertWindow> window;
        std::shared_ptr<bool> alive = std::make_shared<bool> (true);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fetch)
    };
}

void FileChooser::launchAsync (int flags, std::function<void (const juce::FileChooser&)> callback)
{
    juce::FileChooser::launchAsync (flags, [there = std::weak_ptr<bool> (alive), then = std::move (callback)] (const juce::FileChooser& chooser)
    {
        const auto urls = chooser.getURLResults();

        if (urls.isEmpty())
        {
            then (chooser);
            return;
        }

        new Fetch (urls, [there, then, &chooser]
        {
            if (! there.expired())
                then (chooser);
        });
    });
}

//==============================================================================
namespace androidapp
{

juce::File chosenFile (const juce::URL& url)
{
    const auto found = chosenFiles().find (url.toString (true));
    return found != chosenFiles().end() ? found->second : juce::File();
}

void leave()  { android::call ("leave"); }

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

namespace
{
    // JUCE asks for the keyboard as a field takes the focus and never again. In
    // a dialog that is before the dialog's window has the system's focus, which
    // Android ignores: "Save song" came up with a caret and no keyboard.
    class ScreenKeyboard final : private juce::FocusChangeListener,
                                 private juce::MouseListener,
                                 private juce::DeletedAtShutdown
    {
    public:
        ScreenKeyboard()
        {
            juce::Desktop::getInstance().addFocusChangeListener (this);
            juce::Desktop::getInstance().addGlobalMouseListener (this);
        }

        ~ScreenKeyboard() override
        {
            juce::Desktop::getInstance().removeGlobalMouseListener (this);
            juce::Desktop::getInstance().removeFocusChangeListener (this);
        }

    private:
        void globalFocusChanged (juce::Component* focused) override  { showFor (focused); }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (auto* focused = juce::Component::getCurrentlyFocusedComponent();
                focused != nullptr && (focused == e.eventComponent || focused->isParentOf (e.eventComponent)))
                showFor (focused);
        }

        static void showFor (juce::Component* field)
        {
            if (const auto* target = dynamic_cast<juce::TextInputTarget*> (field); target == nullptr || ! target->isTextInputActive())
                return;

            if (auto* peer = field->getPeer())
                android::callWithView ("showKeyboard", peer->getNativeHandle());
        }

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ScreenKeyboard)
    };
}

void start()
{
    new ScreenKeyboard();   // deleted with the app

    // The types of its own that Android has no name for, or several. The
    // picker greys out what does not match, so these ask for everything, and
    // a wrong file is told apart when it is read.
    for (const auto* extension : { "carve", "ust", "ustx", "sf2", "sfz", "psd", "psb" })
        juce::FileChooser::registerCustomMimeTypeForFileExtension ("*/*", extension);

    juce::FileChooser::registerCustomMimeTypeForFileExtension ("audio/vnd.wave", "wav");
    juce::FileChooser::registerCustomMimeTypeForFileExtension ("audio/x-flac", "flac");
    juce::FileChooser::registerCustomMimeTypeForFileExtension ("audio/ogg", "ogg");
    juce::FileChooser::registerCustomMimeTypeForFileExtension ("application/ogg", "ogg");
    juce::FileChooser::registerCustomMimeTypeForFileExtension ("image/webp", "webp");
}

} // namespace androidapp

} // namespace carve::app
