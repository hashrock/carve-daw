// Carve's own list of scanned plugins (plugins/PluginHost.h): taken over
// from the one tracktion's PluginManager kept in the engine's settings, so a
// user who scanned with an older build does not scan again, and read from
// Carve's own file from then on.

#include <catch2/catch_test_macros.hpp>

#include "plugins/HostedPlugin.h"
#include "plugins/PluginHost.h"

namespace te = tracktion;

namespace
{
// What tracktion would have written in the settings folder: its plugin list,
// in its Settings.xml under knownPluginList64, and nothing else.
void writeFormerSettings (const juce::File& folder, const juce::XmlElement* list)
{
    juce::PropertiesFile::Options options;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    juce::PropertiesFile settings (folder.getChildFile ("Settings.xml"), options);
    settings.clear();
    if (list != nullptr)
        settings.setValue ("knownPluginList64", list);
    settings.saveIfNeeded();
}

juce::PluginDescription makeDescription (const juce::String& name, bool instrument)
{
    juce::PluginDescription description;
    description.name = name;
    description.pluginFormatName = "VST3";
    description.manufacturerName = "Someone";
    description.fileOrIdentifier = "/Library/Audio/Plug-Ins/VST3/" + name + ".vst3";
    description.uniqueId = name.hashCode();
    description.isInstrument = instrument;
    return description;
}
} // namespace

TEST_CASE ("The scanned plugins are taken over from tracktion's list, then kept in Carve's own file", "[plugins]")
{
    const juce::TemporaryFile temporary;
    const auto folder = temporary.getFile();
    REQUIRE (folder.createDirectory());

    // What an older build's scan left: two plugins, and one that crashed.
    juce::KnownPluginList former;
    former.addType (makeDescription ("Keys", true));
    former.addType (makeDescription ("Squash", false));
    former.addToBlacklist ("/Library/Audio/Plug-Ins/VST3/Crashes.vst3");

    writeFormerSettings (folder, former.createXml().get());

    {
        carve::plugins::PluginHost host;
        host.restore (folder);

        CHECK (host.known.getNumTypes() == 2);
        CHECK (host.known.getBlacklistedFiles().contains ("/Library/Audio/Plug-Ins/VST3/Crashes.vst3"));
        CHECK (folder.getChildFile ("KnownPlugins.xml").existsAsFile());
    }

    // From then on the file is the list: tracktion's is no longer read, so
    // a plugin removed in Carve does not come back from it.
    writeFormerSettings (folder, nullptr);

    {
        carve::plugins::PluginHost host;
        host.restore (folder);
        CHECK (host.known.getNumTypes() == 2);

        host.known.removeType (*host.known.getTypeForFile ("/Library/Audio/Plug-Ins/VST3/Squash.vst3"));
        host.save();
    }

    {
        carve::plugins::PluginHost host;
        host.restore (folder);
        REQUIRE (host.known.getNumTypes() == 1);
        CHECK (host.known.getTypes()[0].name == "Keys");
    }

    folder.deleteRecursively();
}

TEST_CASE ("A hosted plugin's PLUGIN element names the plugin it was made from", "[plugins]")
{
    const auto description = makeDescription ("Keys", true);
    const auto state = carve::plugins::HostedPlugin::create (description);

    CHECK (state[te::IDs::type].toString() == carve::plugins::HostedPlugin::xmlTypeName);

    auto xml = juce::parseXML (state["description"].toString());
    REQUIRE (xml != nullptr);

    juce::PluginDescription read;
    REQUIRE (read.loadFromXml (*xml));
    CHECK (read.isDuplicateOf (description));
    CHECK (read.isInstrument);
}

// A plugin that is not there (not installed, or a build hosting none) still
// makes an instance carve-core can play: silent, nothing to start over, and
// counted like any other.
TEST_CASE ("A hosted instance of a plugin that does not load is silent and counts its users", "[plugins]")
{
    auto description = makeDescription ("Not Installed", true);
    description.fileOrIdentifier = "/nowhere/Not Installed.vst3";
    carve::plugins::HostedInstance hosted (description, 48000.0, 512);

    CHECK_FALSE (hosted.isLoaded());
    CHECK (hosted.saveState().isEmpty());
    CHECK (hosted.getParameters().empty());

    const carve::plugins::HostedInstance::Format format { 48000.0, 512, true };
    CHECK (hosted.addUser (format));                // a size it had not had
    CHECK_FALSE (hosted.addUser (format));
    CHECK (hosted.isInUse());
    hosted.removeUser();
    CHECK (hosted.isInUse());
    hosted.removeUser();
    CHECK_FALSE (hosted.isInUse());
    CHECK (juce::exactlyEqual (hosted.getLatencySeconds(), 0.0));

    juce::AudioBuffer<float> audio (2, 64);
    audio.clear();
    audio.setSample (0, 0, 0.5f);
    carve::plugins::HostedInstance::Block block;
    block.audio = &audio;
    block.numSamples = 64;
    hosted.process (block);
    CHECK (juce::exactlyEqual (audio.getSample (0, 0), 0.5f));   // what it was given, as it was
}
