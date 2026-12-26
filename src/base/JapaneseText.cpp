#include "JapaneseText.h"

#include <cerrno>
#include <string>
#include <vector>

#if JUCE_WINDOWS
 #include <windows.h>
#elif JUCE_ANDROID
 #include "AndroidBridge.h"
#else
 #include <iconv.h>
#endif

namespace carve::text
{

namespace
{
    juce::String decodeShiftJis (const char* data, size_t size)
    {
       #if JUCE_WINDOWS
        const auto wide = MultiByteToWideChar (932, 0, data, (int) size, nullptr, 0);

        if (wide <= 0)
            return {};

        std::vector<wchar_t> buffer ((size_t) wide);
        MultiByteToWideChar (932, 0, data, (int) size, buffer.data(), wide);
        return juce::String (buffer.data(), (size_t) wide);
       #elif JUCE_ANDROID
        // Its iconv has only the Unicode ones.
        return android::callForText ("decodeShiftJis", data, size);
       #else
        // CP932 is Microsoft's Shift_JIS, which is what Windows UTAU wrote:
        // plain SHIFT_JIS lacks its extensions (the circled numbers, ～ and a
        // few more a voicebank author might use). Both libiconv and glibc
        // know it by this name.
        auto cd = iconv_open ("UTF-8", "CP932");

        if (cd == (iconv_t) -1)
            cd = iconv_open ("UTF-8", "SHIFT_JIS");

        if (cd == (iconv_t) -1)
            return {};

        std::string out;
        out.resize (size * 3 + 16);

        auto* in = const_cast<char*> (data);
        auto inLeft = size;
        auto* outPtr = out.data();
        auto outLeft = out.size();

        while (inLeft > 0)
        {
            if (iconv (cd, &in, &inLeft, &outPtr, &outLeft) == (size_t) -1)
            {
                // A byte that is not Shift_JIS: skip it and carry on, so one
                // bad line costs that line rather than the whole file.
                if (errno == EILSEQ || errno == EINVAL)
                {
                    ++in;
                    --inLeft;
                    continue;
                }

                break;
            }
        }

        iconv_close (cd);
        out.resize (out.size() - outLeft);
        return juce::String (juce::CharPointer_UTF8 (out.c_str()));
       #endif
    }
}

juce::String decode (const void* bytes, size_t size)
{
    auto* data = static_cast<const char*> (bytes);

    if (size >= 3 && (juce::uint8) data[0] == 0xef && (juce::uint8) data[1] == 0xbb && (juce::uint8) data[2] == 0xbf)
    {
        data += 3;
        size -= 3;
    }

    if (juce::CharPointer_UTF8::isValidString (data, (int) size))
        return juce::String::fromUTF8 (data, (int) size);

    return decodeShiftJis (data, size);
}

} // namespace carve::text
