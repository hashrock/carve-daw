#pragma once

// Media Foundation, as the Windows video and audio encoders both start it.
// Included after JUCE, so the system's macros never meet JUCE's declarations.
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#include <wrl/client.h>

#include <cstring>
#include <system_error>

#include <juce_core/juce_core.h>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
 #define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

namespace carve::app::mf
{

using Microsoft::WRL::ComPtr;

inline juce::String describe (HRESULT hr)
{
    return juce::String (std::system_category().message ((int) hr)).trim()
         + " (0x" + juce::String::toHexString ((int) hr) + ")";
}

// The N editions have no Media Foundation until the Media Feature Pack is
// put in, so its DLLs are delay-loaded (see CMakeLists.txt) and looked for
// before anything in them is called.
inline bool hasSystemDll (const wchar_t* name)
{
    if (auto* library = ::LoadLibraryExW (name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
    {
        ::FreeLibrary (library);
        return true;
    }

    return false;
}

inline bool hasMediaFoundation()
{
    return hasSystemDll (L"mfplat.dll") && hasSystemDll (L"mfreadwrite.dll");
}

// COM and Media Foundation for as long as one of these lives. COM may
// already be set up on this thread the other way (JUCE's message thread
// is single-threaded); Media Foundation works either way.
struct Scope
{
    Scope()
    {
        const auto com = ::CoInitializeEx (nullptr, COINIT_MULTITHREADED);
        comStarted = SUCCEEDED (com);
        started = ::MFStartup (MF_VERSION, MFSTARTUP_LITE);
    }

    ~Scope()
    {
        if (SUCCEEDED (started))
            ::MFShutdown();

        if (comStarted)
            ::CoUninitialize();
    }

    bool ok() const  { return SUCCEEDED (started); }

    bool comStarted = false;
    HRESULT started = E_FAIL;
};

inline bool hasEncoder (const GUID& category, const GUID& majorType, const GUID& subtype)
{
    MFT_REGISTER_TYPE_INFO output { majorType, subtype };
    IMFActivate** activates = nullptr;
    UINT32 count = 0;

    const auto hr = ::MFTEnumEx (category,
                                 MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE
                                     | MFT_ENUM_FLAG_SORTANDFILTER,
                                 nullptr, &output, &activates, &count);

    for (UINT32 i = 0; i < count; ++i)
        activates[i]->Release();

    ::CoTaskMemFree (activates);
    return SUCCEEDED (hr) && count > 0;
}

constexpr LONGLONG unitsPerSecond = 10'000'000;   // Media Foundation's 100 ns

// Each step either does its part or says what failed.
struct Failure
{
    juce::String message;
};

inline void check (HRESULT hr, const char* what)
{
    if (FAILED (hr))
        throw Failure { juce::String (what) + ": " + describe (hr) };
}

inline ComPtr<IMFSample> sampleOf (const void* data, DWORD size, LONGLONG start, LONGLONG duration)
{
    ComPtr<IMFMediaBuffer> buffer;
    check (::MFCreateMemoryBuffer (size, &buffer), "Out of memory");

    BYTE* destination = nullptr;
    check (buffer->Lock (&destination, nullptr, nullptr), "Out of memory");
    std::memcpy (destination, data, size);
    buffer->Unlock();
    check (buffer->SetCurrentLength (size), "Out of memory");

    ComPtr<IMFSample> sample;
    check (::MFCreateSample (&sample), "Out of memory");
    check (sample->AddBuffer (buffer.Get()), "Out of memory");
    check (sample->SetSampleTime (start), "Out of memory");
    check (sample->SetSampleDuration (duration), "Out of memory");
    return sample;
}

// 16-bit PCM, which is what Windows' AAC and MP3 encoders take.
inline ComPtr<IMFMediaType> pcmType (int sampleRate, int channels)
{
    ComPtr<IMFMediaType> type;
    check (::MFCreateMediaType (&type), "Could not describe the sound");
    check (type->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio), "Could not describe the sound");
    check (type->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_PCM), "Could not describe the sound");
    check (type->SetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, 16), "Could not describe the sound");
    check (type->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32) sampleRate), "Could not describe the sound");
    check (type->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, (UINT32) channels), "Could not describe the sound");
    check (type->SetUINT32 (MF_MT_AUDIO_BLOCK_ALIGNMENT, (UINT32) (channels * 2)), "Could not describe the sound");
    check (type->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32) (sampleRate * channels * 2)), "Could not describe the sound");
    return type;
}

} // namespace carve::app::mf
