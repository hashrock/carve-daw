#pragma once

#include <memory>
#include <vector>

#include "KernelPlugin.h"
#include "SoundFontKernel.h"

namespace carve::plugins
{

// The SF2 player (SoundFontKernel), shown to tracktion through KernelPlugin.
//
// What it plays is set from outside: EditSync hands it the model's file and
// preset on every sync (see Generator::getSoundFontFile), so nothing here is
// saved with the plugin and its own tree carries no settings.
//
// A font is read once per file however many generators play it. A General
// MIDI font is the usual reason to have one at all -- its piano on one
// generator, its bass on the next, its kit on a third -- and each of those
// re-reading a 100MB file would be three copies of it in memory. Every
// player playing the same file shares its samples and keeps only its own
// voices and channel state (TinySoundFont's tsf_copy).
//
// Loading is synchronous, on the message thread, for the same reason the
// renderer has to wait for a sampler's files before it starts: a render that
// began before the font was in would open on silence.
class SoundFontPlugin : public KernelPlugin<soundfont::SoundFontKernel>
{
public:
    using Preset = soundfont::Preset;
    using Font = soundfont::Font;

    explicit SoundFontPlugin (te::PluginCreationInfo info) : KernelPlugin (info) {}

    static const char* getPluginName()  { return NEEDS_TRANS ("SF2 Player"); }

    bool takesAudioInput() override  { return false; }
    int getNumOutputChannelsGivenInputs (int) override  { return 2; }

    // Points the player at a font and one of its presets. Re-reads the file
    // only when it is a different file (or the same one, rewritten since);
    // a preset change on the same font just retunes the channel. A preset the
    // font does not have falls back to its first. Message thread only.
    void setSource (const juce::File&, int bank, int program);

    // What setSource last managed: the loaded file (empty if none, or if it
    // could not be read), its presets in bank/program order, and the one
    // actually playing -- which is not the asked-for one after a fallback.
    juce::File getLoadedFile() const          { return loadedFile; }
    const std::vector<Preset>& getPresets() const;
    int getPlayingBank() const                { return playingBank; }
    int getPlayingProgram() const             { return playingProgram; }

    // Why the last file did not load, or empty when it did.
    juce::String getLoadError() const         { return report->error; }

private:
    std::shared_ptr<Font> font;
    juce::File loadedFile;
    juce::Time loadedStamp;
    // Under the model id the sync made this for, for the window (LoadReport).
    std::shared_ptr<LoadReport> report { LoadReport::obtain (LiveShared::ScopedCreation::creatingFor()) };
    int requestedBank = -1, requestedProgram = -1;
    int playingBank = 0, playingProgram = 0;
    std::uint64_t published = 0;   // the serial of the last Source handed over

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SoundFontPlugin)
};

class CorePlugin;

// Points a core SF2 player (CorePlugin.h) with a Shared of its own at a
// font and preset, as setSource does the app's: the source is made at the
// rate it is prepared for. False for a plugin of another type.
bool setSoundFontSource (CorePlugin&, const juce::File&, int bank, int program);

} // namespace carve::plugins
