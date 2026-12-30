#pragma once

#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "carve_song.h"

#include "ModelInstances.h"
#include "model/SongModel.h"

namespace carve::sync
{

// How the song is listened to, which the song does not say either: whether
// the mastering chain is heard.
//
// Each is a type of its own rather than a bool, so one cannot be taken for
// the other: with bools, removing a member here left { {}, mastering }
// compiling, and it turned the monitors on and the mastering off.
struct Listening
{
    struct Mastering
    {
        explicit constexpr Mastering (bool isOn) : on (isOn) {}
        bool on;
    };

    struct Monitors
    {
        explicit constexpr Monitors (bool isOn) : on (isOn) {}
        bool on;
    };

    Mastering mastering { true };
    // The app's own two at the master's end, after everything a file gets:
    // the reference player (A/B) and the analyzer. Only as it plays.
    Monitors monitors { false };
};

// Their effect ids in carve-core's song; their Shared is LiveShared's under
// LiveShared::effectKey of these, and ModelInstances answers for them.
inline constexpr const char* referencePlayerEffectId = "app-reference-player";
inline constexpr const char* masterAnalyzerEffectId = "app-master-analyzer";

// The song as carve-core reads it (its song.rs), made from the model: each
// sounding generator a track whose instrument is { "type": "native", ... }
// for one of Carve's that carve-core plays itself (carve-core/src/native.rs),
// else { "type": "hosted", "generator": <id> } -- or silence, for an audio
// generator -- whose clips
// are compiled from its patterns (ClipContent.h), and whose MIDI is what
// tracktion's playback sent, so that songs made before carve-core played
// them sound as they did. What it leaves out goes in `skipped`.
//
// `instances` answers for the singers, whose triggers name the notes their
// instance has prepared, and for each plugin's tree (which of them carve-core
// plays itself, and their settings). The pass that
// prepares them is skipped when nothing has changed since the last
// (detail::compileClipsPreparing), so a song made again re-plans nothing. An
// audio clip's file is read for what it says of itself (a loop tracktion
// stretched), and one that is not a WAV is decoded for carve-core.
// Whether an audio file says it is a loop or a note, which tracktion's
// insertClipWithState played to the song's tempo or key: its loop
// information (a LOOPINFO of tracktion's own, an ACID or AIFF chunk, Core
// Audio's tempo and key) is loopable -- not a one-shot, with beats and a time
// signature -- or has a root note. carve-core plays neither, and leaves such
// a clip's track out.
bool saysItIsALoopOrANote (const juce::File&, juce::AudioFormatManager& readers);

// One instrument or effect as carve-core makes it (carve_song.h's
// CarvePluginSpec; carve-core/src/native.rs reads a native one's). An empty
// string is a key the spec leaves out.
struct CorePluginSpec
{
    int kind = CARVE_PLUGIN_HOSTED;
    juce::String plugin, generator, effect, bus, sidechain;
    std::optional<std::vector<std::pair<int, int>>> wires;
    std::vector<double> inputs;
    struct Curve
    {
        int param = 0;
        double start = 0.0, end = 0.0;
        std::vector<CarveAutomationPoint> points;
    };
    std::vector<Curve> automation;
    std::optional<std::vector<std::pair<double, double>>> tempo;
    std::vector<double> events;
    juce::var patch;   // void: none
};

// A clip of MIDI messages, laid out as carve_song.h hands them over.
struct CoreClip
{
    double start = 0.0, length = 0.0;
    std::vector<CarveMidiEvent> midi;
    std::vector<std::uint8_t> bytes;
};

struct CoreAudioClip
{
    double start = 0.0, length = 0.0, offset = 0.0;
    juce::String file;
};

struct CoreSend
{
    juce::String to;
    double gainDb = 0.0;
};

struct CoreTrack
{
    juce::String id, name;
    CorePluginSpec instrument;
    double volumeDb = 0.0, pan = 0.0;
    bool mute = false;
    std::vector<CarveCurvePoint> volumeAutomation, panAutomation;
    std::vector<CoreClip> clips;
    std::vector<CorePluginSpec> effects;
    std::vector<CoreAudioClip> audioClips;
    juce::String group;   // empty: straight to the master
    std::vector<CoreSend> sends;
};

// A group (the song's pan law, a pan) or a return (the linear law, no pan).
struct CoreBus
{
    bool isReturn = false;
    juce::String id, name;
    double volumeDb = 0.0, pan = 0.0;
    bool mute = false;
    std::vector<CorePluginSpec> effects;
};

// The song as carve-core plays it (carve-core/src/song.rs), in the form it
// is handed over in (carve_song.h): no JSON on the way.
struct CoreSong
{
    double bpm = 120.0, sampleRate = 48000.0, tail = 1.0, masterVolumeDb = 0.0;
    bool equalPower = true;
    std::vector<std::pair<double, double>> tempoChanges;   // (beat, bpm)
    std::vector<CoreTrack> tracks;
    std::vector<CoreBus> groups, returns;
    std::vector<CorePluginSpec> masterEffects;
};

class ClipCache;

// `clipCache`, when given, keeps each generator's MIDI clips between calls and
// hands back the ones nothing has changed for since (ClipCache.h): the song is
// the same as without it, made faster.
CoreSong coreSongOf (const model::Song&, double sampleRate, const Listening&, CoreInstances& instances,
                     juce::StringArray& skipped, ClipCache* clipCache = nullptr);

// The song handed to carve-core (carve_song_new): free it with
// carve_song_free. Null, with `error`, if carve-core refused it.
CarveSong* makeCarveSong (const CoreSong&, juce::String& error);

// The same song as carve-core's JSON songs spell it (song.rs), as the app
// handed it over before: for CARVE_DUMP_SONG, the tests' look inside, and
// the check that both hand-offs give carve-core the same song.
juce::var coreSongJson (const CoreSong&);

} // namespace carve::sync
