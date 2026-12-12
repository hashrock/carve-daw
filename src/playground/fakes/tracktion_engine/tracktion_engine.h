#pragma once

// NOT tracktion. The UI playground's stand-in for <tracktion_engine/tracktion_engine.h>:
// the handful of tracktion types that a few of the app's UI headers name, with
// just the members those headers call, so the headers compile and their
// components draw without the engine. See docs/ui-playground.md ("フェイク
// tracktion").
//
// Only carve-playground sees this file (its include path lists
// src/playground/fakes before src). carve, carve-tests and the rest compile
// against the real engine and never find it.
//
// What is here, and who needs it:
//   Engine (getPropertyStorage)            PianoRollWindow.h (PianoRollContent's settings file)
//   Engine (getAudioFileFormatManager,
//           getDeviceManager)              SampleBrowser.cpp (what it lists, its preview player)
//   AutomatableParameter                   KnobPanel.h (ParameterKnob), ParameterRows.h
//   LevelMeasurer                          LevelMeterView.h
//   decibelsToVolumeFaderPosition & co.    FaderLookAndFeel.h, TransportBar.cpp
//   Edit, TransportControl, TempoSequence,
//   the time types                         TransportBar.h / .cpp
//   SafeSelectable                         DrumPadGrid.h, InstrumentFxPanels.h
//   Plugin (an empty base)                 InstrumentFxPanels.h
//
// A header that names anything else fails to compile here: add the member
// (doing nothing, or what a story needs to show a state), or leave the
// component out of the playground. The members follow tracktion's names and
// signatures so the app's code reads the same against either.

#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace tracktion
{
inline namespace core
{
    struct TimeDuration
    {
        double seconds = 0.0;
        double inSeconds() const  { return seconds; }
        static TimeDuration fromSeconds (double s)  { return { s }; }
    };

    struct TimePosition
    {
        double seconds = 0.0;
        double inSeconds() const  { return seconds; }
        static TimePosition fromSeconds (double s)  { TimePosition t; t.seconds = s; return t; }

        TimeDuration operator- (TimePosition other) const  { return { seconds - other.seconds }; }
        bool operator>= (TimePosition other) const  { return seconds >= other.seconds; }
        bool operator< (TimePosition other) const   { return seconds < other.seconds; }
    };

    struct BeatPosition
    {
        double beats = 0.0;
        double inBeats() const  { return beats; }
        static BeatPosition fromBeats (double b)  { BeatPosition p; p.beats = b; return p; }
    };

    template <typename Position>
    struct RangeOf
    {
        RangeOf() = default;
        RangeOf (Position s, Position e) : start (s), end (e) {}

        Position getStart() const  { return start; }
        Position getEnd() const    { return end; }

        Position start, end;
    };

    using TimeRange = RangeOf<TimePosition>;
    using BeatRange = RangeOf<BeatPosition>;
}

inline namespace engine
{
    //==========================================================================
    // tracktion's volume taper (tracktion_Volume.cpp), so a fader and the
    // master knob sit where they would in the app.
    inline float decibelsToVolumeFaderPosition (float dB)
    {
        return dB > -100.0f ? std::exp ((dB - 6.0f) * (1.0f / 20.0f)) : 0.0f;
    }

    inline float volumeFaderPositionToDB (float position)
    {
        return position > 0.0f ? 20.0f * std::log (position) + 6.0f : -100.0f;
    }

    //==========================================================================
    struct PropertyStorage
    {
        juce::File getAppPrefsFolder() const
        {
            return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("carve-playground-prefs");
        }
    };

    // JUCE's basic formats, so the browser lists the files the app would.
    struct AudioFileFormatManager
    {
        AudioFileFormatManager()  { readFormatManager.registerBasicFormats(); }

        juce::AudioFormatManager readFormatManager;
    };

    // A device manager that never opens a device: the browser's preview
    // player hangs its callback on it and is never called.
    struct DeviceManager
    {
        juce::AudioDeviceManager deviceManager;
    };

    class Engine
    {
    public:
        PropertyStorage& getPropertyStorage()                  { return storage; }
        AudioFileFormatManager& getAudioFileFormatManager()    { return formats; }
        DeviceManager& getDeviceManager()                      { return devices; }

    private:
        PropertyStorage storage;
        AudioFileFormatManager formats;
        DeviceManager devices;
    };

    //==========================================================================
    // A parameter with a value and a range, and nothing behind it: a story
    // sets it up and hands it to a ParameterKnob or a ParameterSliderRow.
    class AutomatableParameter : public juce::ReferenceCountedObject
    {
    public:
        using Ptr = juce::ReferenceCountedObjectPtr<AutomatableParameter>;

        AutomatableParameter (juce::String parameterName, juce::NormalisableRange<float> range,
                              float value, std::optional<float> defaultValueIn = {}, juce::String unit = {})
            : valueRange (range), name (std::move (parameterName)), label (std::move (unit)),
              current (value), defaultValue (defaultValueIn)
        {
        }

        juce::NormalisableRange<float> valueRange;

        juce::Range<float> getValueRange() const        { return valueRange.getRange(); }
        std::optional<float> getDefaultValue() const    { return defaultValue; }
        juce::String getParameterName() const           { return name; }

        float getCurrentValue() const                   { return current; }
        float getCurrentBaseValue() const               { return current; }
        float getCurrentNormalisedValue() const         { return valueRange.convertTo0to1 (current); }
        void setNormalisedParameter (float v, juce::NotificationType)  { current = valueRange.convertFrom0to1 (v); }
        void setParameter (float v, juce::NotificationType)            { current = valueRange.snapToLegalValue (v); }

        juce::String getCurrentValueAsStringWithLabel() const
        {
            if (valueToString)
                return valueToString (current);

            return juce::String (current, std::abs (current) < 10.0f ? 2 : 1) + (label.isNotEmpty() ? " " + label : juce::String());
        }

        // A story can give the plugin's own formatting (tracktion takes it as
        // addParam's valueToStringFunction), for a value that is not a number:
        // a note value, a mode.
        std::function<juce::String (float)> valueToString;

        void parameterChangeGestureBegin()  {}
        void parameterChangeGestureEnd()    {}

    private:
        juce::String name, label;
        float current;
        std::optional<float> defaultValue;
    };

    //==========================================================================
    // A meter source that reads whatever level the story gave it.
    class LevelMeasurer
    {
    public:
        struct DbTimePair
        {
            float dB = -100.0f;
        };

        struct Client
        {
            DbTimePair getAndClearAudioLevel (int channel)
            {
                return { source != nullptr ? source->levelDb[juce::jlimit (0, 1, channel)] : -100.0f };
            }

            LevelMeasurer* source = nullptr;
        };

        void addClient (Client& c)     { c.source = this; }
        void removeClient (Client& c)  { c.source = nullptr; }

        void setLevels (float left, float right)  { levelDb[0] = left; levelDb[1] = right; }

        float levelDb[2] { -100.0f, -100.0f };

    private:
        JUCE_DECLARE_WEAK_REFERENCEABLE (LevelMeasurer)
    };

    //==========================================================================
    // A tempo of its own (120 by default), constant: the transport bar only
    // turns the transport's seconds into beats and back.
    struct TempoSequence
    {
        double bpm = 120.0;

        BeatPosition toBeats (TimePosition t) const  { return BeatPosition::fromBeats (t.inSeconds() * bpm / 60.0); }
        TimePosition toTime (BeatPosition b) const   { return TimePosition::fromSeconds (b.inBeats() * 60.0 / bpm); }
        TimeRange toTime (BeatRange r) const         { return { toTime (r.getStart()), toTime (r.getEnd()) }; }
    };

    struct EditPlaybackContext
    {
        LevelMeasurer masterLevels;
    };

    // Plays nothing: it remembers what it was told, so the bar shows a
    // position, a loop, play and stop.
    class TransportControl
    {
    public:
        struct Flag
        {
            bool value = false;
            bool get() const            { return value; }
            Flag& operator= (bool v)    { value = v; return *this; }
        };

        bool isPlaying() const                  { return playing; }
        void play (bool)                        { playing = true; }
        void stop (bool, bool)                  { playing = false; }
        void ensureContextAllocated()           {}

        TimePosition getPosition() const        { return position; }
        void setPosition (TimePosition t)       { position = t; }

        TimeRange getLoopRange() const          { return loopRange; }
        void setLoopRange (TimeRange r)         { loopRange = r; }

        Flag looping;

    private:
        bool playing = false;
        TimePosition position;
        TimeRange loopRange;
    };

    class Edit
    {
    public:
        TransportControl& getTransport()                     { return transport; }
        const TransportControl& getTransport() const         { return transport; }
        EditPlaybackContext* getCurrentPlaybackContext()      { return context.get(); }

        // A context, as the transport has once it has played: with one the
        // master meter reads its levels.
        EditPlaybackContext& createPlaybackContext()
        {
            context = std::make_unique<EditPlaybackContext>();
            return *context;
        }

        TempoSequence tempoSequence;

    private:
        TransportControl transport;
        std::unique_ptr<EditPlaybackContext> context;
    };

    //==========================================================================
    // Nothing but a base to cast from: a panel that is a template on its
    // plugin type (InstrumentFxPanels.h) holds it as a te::Plugin and casts
    // back, so a story's stand-in plugin derives from this.
    class Plugin
    {
    public:
        virtual ~Plugin() = default;
    };

    //==========================================================================
    // A pointer to something a story owns, outliving nothing: the story keeps
    // the object alive for as long as the component that points at it.
    template <typename Type>
    class SafeSelectable
    {
    public:
        SafeSelectable() = default;
        SafeSelectable (Type* o) : object (o) {}
        SafeSelectable& operator= (Type* o)  { object = o; return *this; }

        Type* get() const         { return object; }
        Type* operator->() const  { return object; }
        explicit operator bool() const  { return object != nullptr; }
        bool operator== (std::nullptr_t) const  { return object == nullptr; }
        bool operator!= (std::nullptr_t) const  { return object != nullptr; }

    private:
        Type* object = nullptr;
    };
}
} // namespace tracktion

// The app's headers say te:: and get the alias from whichever carve header
// got there first (EngineSetup.h, a plugin's header); some of those are not
// in the playground, so it is here too.
namespace te = tracktion;
