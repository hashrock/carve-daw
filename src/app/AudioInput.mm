#include "AudioInput.h"

#import <AVFoundation/AVFoundation.h>

#include <vector>

#if JUCE_MAC
 #import <CoreAudio/CoreAudio.h>
#endif

namespace carve::app::audioinput
{

RecordingInput::Permission getPermission()
{
    using Permission = RecordingInput::Permission;
    switch ([AVCaptureDevice authorizationStatusForMediaType: AVMediaTypeAudio])
    {
        case AVAuthorizationStatusAuthorized:    return Permission::allowed;
        case AVAuthorizationStatusNotDetermined: return Permission::undecided;
        case AVAuthorizationStatusRestricted:
        case AVAuthorizationStatusDenied:        return Permission::denied;
    }
    return Permission::denied;
}

void askPermission (std::function<void (bool)> answered)
{
    // Answered on a queue of the system's own.
    [AVCaptureDevice requestAccessForMediaType: AVMediaTypeAudio
                             completionHandler: ^(BOOL granted)
                             {
                                 juce::MessageManager::callAsync ([answered, granted] { answered (granted == YES); });
                             }];
}

#if JUCE_MAC
namespace
{
    template <typename Value>
    std::vector<Value> valuesOf (AudioObjectID object, AudioObjectPropertySelector selector,
                                 AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal)
    {
        const AudioObjectPropertyAddress address { selector, scope, kAudioObjectPropertyElementMain };
        UInt32 bytes = 0;
        if (AudioObjectGetPropertyDataSize (object, &address, 0, nullptr, &bytes) != noErr)
            return {};
        std::vector<Value> values (bytes / sizeof (Value));
        if (values.empty() || AudioObjectGetPropertyData (object, &address, 0, nullptr, &bytes, values.data()) != noErr)
            return {};
        return values;
    }

    template <typename Value>
    Value valueOf (AudioObjectID object, AudioObjectPropertySelector selector,
                   AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal)
    {
        const auto values = valuesOf<Value> (object, selector, scope);
        return values.empty() ? Value {} : values.front();
    }
}

double stampToAirSeconds (const juce::String& deviceName, bool isInput)
{
    const auto scope = isInput ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput;
    for (const auto device : valuesOf<AudioDeviceID> (kAudioObjectSystemObject, kAudioHardwarePropertyDevices))
    {
        const auto streams = valuesOf<AudioStreamID> (device, kAudioDevicePropertyStreams, scope);
        if (streams.empty())
            continue;
        const auto name = valueOf<CFStringRef> (device, kAudioObjectPropertyName);
        if (name == nullptr)
            continue;
        const auto isIt = juce::String::fromCFString (name) == deviceName;
        CFRelease (name);
        const auto rate = valueOf<Float64> (device, kAudioDevicePropertyNominalSampleRate);
        if (isIt && rate > 0.0)
            return (valueOf<UInt32> (device, kAudioDevicePropertyLatency, scope)
                    + valueOf<UInt32> (streams.front(), kAudioStreamPropertyLatency)) / rate;
    }
    return 0.0;
}

double roundTripSeconds()        { return 0.0; }
juce::String portNames (bool)    { return {}; }
#else
double stampToAirSeconds (const juce::String&, bool)  { return 0.0; }

double roundTripSeconds()
{
    // A block that comes in as another goes out was captured over the one
    // before, and what goes out is heard after the one after.
    auto* session = [AVAudioSession sharedInstance];
    return session.inputLatency + session.outputLatency + 2.0 * session.IOBufferDuration;
}

juce::String portNames (bool input)
{
    auto* route = [AVAudioSession sharedInstance].currentRoute;
    juce::StringArray names;
    for (AVAudioSessionPortDescription* port in input ? route.inputs : route.outputs)
        names.add (juce::String::fromUTF8 (port.portName.UTF8String));
    return names.joinIntoString (", ");
}
#endif

} // namespace carve::app::audioinput
