#pragma once

#include <array>
#include <atomic>
#include <bitset>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginHost.h"

namespace carve::plugins
{

// The type a hosted plugin's PLUGIN tree says, instrument or insert.
inline constexpr const char* hostedTypeName = "carveHosted";

// A third-party VST3 / AU plugin as Carve hosts it: the
// juce::AudioPluginInstance, and everything a
// host does around it -- preparing it (only when the rate or block size
// change), starting it over for a render, MIDI in (held notes, panics, the
// MPE layout) and out, channel counts, the play head, latency, its state and
// its parameters under the ids tracktion's ExternalPlugin gave them.
//
// carve-core plays it directly (sync/CoreRender.cpp).
//
// Each user (carve-core's playback, an export, a render) adds one; the first
// prepares it and the last lets it go, and a new rate or block size prepares
// it again for everyone.
// Message thread, except process and startOver (the render's thread).
class HostedInstance : private juce::AudioProcessorListener,
                       private juce::AsyncUpdater
{
public:
    // Loads the plugin `description` names; one that does not load (not
    // installed, a build that hosts no plugins) makes an instance with none:
    // silent, or passing its input through.
    HostedInstance (const juce::PluginDescription&, double sampleRate, int blockSize);
    ~HostedInstance() override;

    juce::AudioPluginInstance* getPlugin() const        { return instance.get(); }
    const juce::PluginDescription& getDescription() const  { return description; }
    bool isLoaded() const                               { return instance != nullptr; }

    //==============================================================================
    // The plugin's state as a song stores it (base64), and back. An empty or
    // unreadable one leaves the plugin as it is.
    juce::String saveState() const;
    void restoreState (const juce::String& base64);

    // One of the plugin's automatable parameters, under the id tracktion's
    // ExternalPlugin gave it, so automation saved with it still finds it:
    // its own id where it has one, its index where not; a name used twice
    // gets a number.
    struct Parameter
    {
        juce::String id, name;
        juce::AudioProcessorParameter* parameter = nullptr;
    };
    const std::vector<Parameter>& getParameters() const  { return parameters; }

    // The parameter's value, 0 to 1, from automation: told to the plugin
    // only when it moves. Audio thread.
    static void setValue (const Parameter&, float value);

    //==============================================================================
    struct Format
    {
        double sampleRate = 0.0;
        int blockSize = 0;
        bool offline = false;   // a render: some plugins work otherwise when not in time

        bool sameSize (const Format& o) const  { return juce::exactlyEqual (sampleRate, o.sampleRate) && blockSize == o.blockSize; }
    };

    // One more user, at `format`: the first initialises the plugin, and so
    // does a new rate or block size. True when the rate or block size is not
    // the last one's: the caller then resets the plugin, as a new rate needs.
    bool addUser (const Format&);
    // One fewer: the last deinitialises it.
    void removeUser();
    bool isInUse() const  { return users > 0; }
    const Format& getFormat() const  { return format; }

    // The rate and block size carve-core's playback last prepared it for:
    // an export of a plugin playback holds puts it back to these after.
    // Message thread.
    std::optional<Format> playbackFormat;

    // Initialises it again at `format` without counting a user: what a
    // render of a plugin playback holds does so it starts as a new one
    // (deinitialise, initialise).
    void initialiseAgain (const Format&);

    // Tells the plugin whether it runs in time, outside initialise: carve-core
    // switches a plugin playback holds to non-realtime for an export.
    void setNonRealtime (bool);

    void reset();

    // Starts the plugin over for a render, as tracktion's renderer did for
    // its ExternalPlugin: reset, then fed silence until it gives silence
    // back (twenty seconds at most), so a reverb's tail or a voice left from
    // playback is not in the file. Not twice in a row: some plugins
    // (Pianoteq) are not quite the same after a reset, their output depending
    // on all they have played since they were loaded.
    void startOver();
    // A render's first block starts it over (set by addUser when offline).
    bool takeStartOverPending()  { return startOverPending.exchange (false); }

    // Its voices and tails cleared at once, if it heeds being asked. Unlike
    // reset, an Audio Unit too, which JUCE's reset does nothing to. Its state
    // and knobs stay. Message thread, with nothing processing it: the plugin
    // is switched off and on again.
    void clearSound();

    // At the next block, before anything else it is sent: told on every
    // channel to let every note go, pedals up, bend centred and all sound
    // off. Any thread.
    void panic()  { panicNeeded = true; }

    //==============================================================================
    double getLatencySeconds() const  { return latencySeconds.load(); }
    double getTailSeconds() const;
    int getNumInputs() const;
    int getNumOutputs() const;
    bool acceptsMidi() const  { return instance != nullptr && instance->acceptsMidi(); }

    //==============================================================================
    // Where the song is, for a plugin that follows the tempo: fills in the
    // tempo, the time signature and the bar from the time in seconds. Set by
    // whoever plays the plugin (the song's tempo is the same in both
    // engines). Message thread.
    // `owner` names who set it, so that only it takes it away again: the
    // plugin may outlive one of its players.
    using DescribeTime = std::function<void (double seconds, juce::AudioPlayHead::PositionInfo&)>;
    void setTimeDescriber (DescribeTime, const void* owner);
    void clearTimeDescriber (const void* owner);

    // A block: `audio` is processed in place (an effect, or an instrument's
    // cleared buffer); null runs the plugin for its MIDI only. The MIDI
    // timestamps are seconds from the block's start. `allNotesOff`: a stop
    // or a jump, said as the note-offs a plugin is sure to understand.
    struct Block
    {
        juce::AudioBuffer<float>* audio = nullptr;
        int startSample = 0, numSamples = 0;
        const juce::MidiMessage* const* midi = nullptr;
        size_t numMidi = 0;
        bool allNotesOff = false;
        bool playing = false;
        double timeSeconds = 0.0;   // the block's start in the song, for the play head
    };
    void process (const Block&);

    // What the plugin sent on in the last block, at sample positions in it.
    const juce::MidiBuffer& getMidiOut() const  { return midi; }

    // Called on the message thread after the plugin changed itself: its
    // parameters moved (its own editor, a preset), or its latency did.
    // onChanged follows either, once the plugin itself said it changed.
    std::function<void()> onParametersChanged;
    std::function<void()> onLatencyChanged;
    std::function<void()> onChanged;

    // Who set the callbacks above: the instance is the sync's (LiveShared)
    // and outlives whoever set them, and one made in its place sets them
    // before the old one goes, which must then leave them be.
    const void* callbacksOwner = nullptr;

private:
    class PlayHead;

    void initialise (const Format&);
    void deinitialise();
    void buildParameters();
    void prepareMidi (const Block&);
    void run (juce::AudioBuffer<float>&);

    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override;
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override;
    void handleAsyncUpdate() override;

    PluginHost::Ptr host;
    juce::PluginDescription description;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    std::unique_ptr<PlayHead> playHead;
    std::vector<Parameter> parameters;

    int users = 0;
    Format format;   // the last addUser's or initialiseAgain's
    bool prepared = false, renderingOffline = false;
    double preparedRate = 0.0;
    int preparedBlock = 0;

    // Made in initialise, for the render: a plugin whose channel count is
    // not the buffer's is processed in this one.
    juce::AudioBuffer<float> scratch;
    juce::MidiBuffer midi;
    bool supportsMpe = false;
    juce::MidiBuffer mpeLayout;

    // Which notes the plugin is holding, per channel, so that an all-notes-
    // off can be sent as note-offs, and a second note-on for a note already
    // down is not sent at all.
    std::array<std::bitset<128>, 16> activeNotes;
    std::atomic<bool> panicNeeded { false }, fresh { false }, startOverPending { false };

    std::atomic<double> latencySeconds { 0.0 };
    std::atomic<bool> latencyChanged { false }, parametersChanged { false }, processorChanged { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HostedInstance)
};

} // namespace carve::plugins
