#include "PluginHost.h"

#include <optional>

namespace carve::plugins
{

namespace
{
    // What the scanner child is started with, and recognises itself by.
    constexpr const char* scannerCommandLineId = "carve-plugin-scanner";

    // How long one plugin may take to scan before the child is taken for
    // hung. Some (a sample library checking its content) are slow; none
    // should take this long.
    constexpr int scanTimeoutMs = 120000;

    juce::MemoryBlock toBlock (const juce::XmlElement& xml)
    {
        const auto text = xml.toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
        return { text.toRawUTF8(), text.getNumBytesAsUTF8() };
    }

    std::unique_ptr<juce::XmlElement> fromBlock (const juce::MemoryBlock& block)
    {
        return juce::parseXML (block.toString());
    }

    //==========================================================================
    // The parent's end: one child at a time, asked about one file at a time.
    // The reply comes on the connection's own thread, so the scan may wait
    // for it on any thread, the message thread included.
    class ScanCoordinator : public juce::ChildProcessCoordinator
    {
    public:
        ~ScanCoordinator() override  { killWorkerProcess(); }

        bool start()
        {
            return launchWorkerProcess (juce::File::getSpecialLocation (juce::File::currentExecutableFile),
                                        scannerCommandLineId, 0, 0);
        }

        // The plugins the child found in the file, or nothing if it died,
        // hung or was told to stop on the way.
        std::optional<juce::OwnedArray<juce::PluginDescription>> scan (const juce::String& formatName,
                                                                       const juce::String& fileOrIdentifier,
                                                                       const std::function<bool()>& shouldStop)
        {
            replied.reset();
            {
                const juce::ScopedLock sl (lock);
                reply.reset();
            }

            juce::XmlElement request ("SCAN");
            request.setAttribute ("format", formatName);
            request.setAttribute ("identifier", fileOrIdentifier);

            if (lost || ! sendMessageToWorker (toBlock (request)))
                return std::nullopt;

            const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) scanTimeoutMs;

            while (! replied.wait (100))
                if (shouldStop() || juce::Time::getMillisecondCounter() > deadline)
                    return std::nullopt;

            const juce::ScopedLock sl (lock);

            if (reply == nullptr)
                return std::nullopt;   // the connection went, not a reply

            juce::OwnedArray<juce::PluginDescription> found;

            for (auto* item : reply->getChildIterator())
            {
                auto description = std::make_unique<juce::PluginDescription>();

                if (description->loadFromXml (*item))
                    found.add (description.release());
            }

            return found;
        }

        bool isLost() const  { return lost; }

    private:
        void handleMessageFromWorker (const juce::MemoryBlock& block) override
        {
            {
                const juce::ScopedLock sl (lock);
                reply = fromBlock (block);
            }
            replied.signal();
        }

        void handleConnectionLost() override
        {
            lost = true;
            replied.signal();
        }

        juce::CriticalSection lock;
        std::unique_ptr<juce::XmlElement> reply;
        juce::WaitableEvent replied;
        std::atomic<bool> lost { false };
    };

    // What the KnownPluginList calls instead of scanning a file itself. A
    // plugin that kills the child gets a second chance with a fresh one --
    // the culprit is often the plugin before it, leaving the process in a
    // bad way -- and is blacklisted if it kills that one too.
    class ChildProcessScanner : public juce::KnownPluginList::CustomScanner
    {
    public:
        bool findPluginTypesFor (juce::AudioPluginFormat& format,
                                 juce::OwnedArray<juce::PluginDescription>& result,
                                 const juce::String& fileOrIdentifier) override
        {
            // One file at a time: the child has one message thread.
            const juce::ScopedLock sl (scanLock);

            for (int attempt = 0; attempt < 2; ++attempt)
            {
                if (coordinator == nullptr || coordinator->isLost())
                {
                    coordinator = std::make_unique<ScanCoordinator>();

                    if (! coordinator->start())
                    {
                        coordinator.reset();
                        return false;
                    }
                }

                auto found = coordinator->scan (format.getName(), fileOrIdentifier, [this] { return shouldExit(); });

                if (found.has_value())
                {
                    result.addCopiesOf (*found);
                    return true;
                }

                // Hung, crashed or cancelled: whichever it was, this child
                // is done with.
                coordinator.reset();

                // Cancelled is not the plugin's fault.
                if (shouldExit())
                    return true;
            }

            return false;
        }

        void scanFinished() override
        {
            const juce::ScopedLock sl (scanLock);
            coordinator.reset();
        }

    private:
        juce::CriticalSection scanLock;
        std::unique_ptr<ScanCoordinator> coordinator;
    };

    class ScanWorker;
    std::unique_ptr<ScanWorker>& scanWorker();

    //==========================================================================
    // The child's end. A request arrives on the connection's thread and is
    // scanned on the message thread, where plugin formats expect to load.
    class ScanWorker : public juce::ChildProcessWorker
    {
    public:
        void handleMessageFromCoordinator (const juce::MemoryBlock& block) override
        {
            auto request = fromBlock (block);

            if (request == nullptr)
                return;

            const auto formatName = request->getStringAttribute ("format");
            const auto identifier = request->getStringAttribute ("identifier");

            juce::MessageManager::callAsync ([this, formatName, identifier] { scan (formatName, identifier); });
        }

        void handleConnectionLost() override
        {
            // Gone before the app shuts JUCE down, which it must not outlive.
            juce::MessageManager::callAsync ([]
            {
                scanWorker().reset();
                juce::JUCEApplicationBase::quit();
            });
        }

    private:
        void scan (const juce::String& formatName, const juce::String& identifier)
        {
            juce::OwnedArray<juce::PluginDescription> found;

            for (auto* format : host->formats.getFormats())
                if (format->getName() == formatName)
                    format->findAllTypesForFile (found, identifier);

            juce::XmlElement reply ("FOUND");

            for (auto* description : found)
                reply.addChildElement (description->createXml().release());

            sendMessageToCoordinator (toBlock (reply));
        }

        PluginHost::Ptr host;
    };

    std::unique_ptr<ScanWorker>& scanWorker()
    {
        static std::unique_ptr<ScanWorker> worker;
        return worker;
    }
} // namespace

//==============================================================================
PluginHost::PluginHost()
{
    juce::addDefaultFormatsToManager (formats);
}

PluginHost::~PluginHost()
{
    known.removeChangeListener (this);
}

void PluginHost::restore (const juce::File& settingsFolder)
{
    if (restored)
        return;

    restored = true;
    listFile = settingsFolder.getChildFile ("KnownPlugins.xml");

    if (auto xml = juce::parseXML (listFile))
    {
        known.recreateFromXml (*xml);
    }
    else if (const auto tracktionFile = settingsFolder.getChildFile ("Settings.xml"); tracktionFile.existsAsFile())
    {
        // Taken over from tracktion's PluginManager, which kept the list in
        // the engine's settings (te::SettingID::knownPluginList64). Read
        // only, and left there, so an older build still finds it.
        juce::PropertiesFile::Options options;
        options.storageFormat = juce::PropertiesFile::storeAsXML;
        options.millisecondsBeforeSaving = -1;
        juce::PropertiesFile former (tracktionFile, options);

        if (auto list = former.getXmlValue ("knownPluginList64"))
        {
            known.recreateFromXml (*list);
            save();
        }
    }

    known.addChangeListener (this);
}

void PluginHost::save()
{
    if (listFile == juce::File())
        return;

    if (auto xml = known.createXml())
        if (listFile.getParentDirectory().createDirectory())
            xml->writeTo (listFile);
}

void PluginHost::scanInChildProcess()
{
   #if CARVE_PLUGIN_HOSTING
    known.setCustomScanner (std::make_unique<ChildProcessScanner>());
   #endif
}

juce::File PluginHost::getDeadMansPedalFile() const
{
    const auto folder = listFile != juce::File() ? listFile.getParentDirectory()
                                                 : juce::File::getSpecialLocation (juce::File::tempDirectory);
    return folder.getChildFile ("PluginScanDeadMansPedal");
}

std::unique_ptr<juce::AudioPluginInstance> PluginHost::createInstance (const juce::PluginDescription& description,
                                                                       double sampleRate, int blockSize,
                                                                       juce::String& error)
{
    auto toLoad = description;

    for (const auto& type : known.getTypes())
    {
        const auto sameId = (description.uniqueId != 0 && type.uniqueId == description.uniqueId)
                            || (description.deprecatedUid != 0 && type.deprecatedUid == description.deprecatedUid);

        if (type.pluginFormatName == description.pluginFormatName && type.name == description.name && sameId)
        {
            toLoad = type;
            break;
        }
    }

    return formats.createPluginInstance (toLoad, sampleRate, blockSize, error);
}

void PluginHost::changeListenerCallback (juce::ChangeBroadcaster*)
{
    save();
}

//==============================================================================
bool runScannerIfChild (const juce::String& commandLine)
{
   #if CARVE_PLUGIN_HOSTING
    if (! commandLine.contains (scannerCommandLineId))
        return false;

    auto worker = std::make_unique<ScanWorker>();

    if (! worker->initialiseFromCommandLine (commandLine, scannerCommandLineId))
        return false;

    scanWorker() = std::move (worker);
    return true;
   #else
    juce::ignoreUnused (commandLine, scanWorker);
    return false;
   #endif
}

} // namespace carve::plugins
