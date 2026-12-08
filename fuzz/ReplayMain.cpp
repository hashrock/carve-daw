// The main() of a replay build: what libFuzzer would do with a corpus
// directory and -runs=0, for a compiler that has no libFuzzer (Apple's
// clang). Every file named, and every file under every directory
// named, goes through the target's LLVMFuzzerTestOneInput once, in name
// order so two runs do the same thing.
//
//   carve-fuzz-song-replay fuzz/corpus/song crash-1234
//
// A crash or a failed CARVE_FUZZ_CHECK ends the process as it would under the
// fuzzer; the file being run is printed before it is, so the culprit is the
// last line on the screen. Exit status 0 means every file went through.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include <juce_core/juce_core.h>

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size);

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf (stderr, "usage: %s <file or directory>...\n", argv[0]);
        return 2;
    }

    juce::Array<juce::File> inputs;

    for (int i = 1; i < argc; ++i)
    {
        const juce::File path (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[i])));

        if (path.isDirectory())
        {
            auto found = path.findChildFiles (juce::File::findFiles, true);
            found.sort();

            for (const auto& file : found)
                if (! file.getFileName().startsWithChar ('.'))
                    inputs.add (file);
        }
        else if (path.existsAsFile())
        {
            inputs.add (path);
        }
        else
        {
            std::fprintf (stderr, "no such file or directory: %s\n", argv[i]);
            return 2;
        }
    }

    for (const auto& file : inputs)
    {
        std::fprintf (stderr, "Running: %s\n", file.getFullPathName().toRawUTF8());

        // std::vector, not a MemoryBlock: an empty file is a valid input, and
        // ASan should see the exact size so a read one past the end is caught.
        std::ifstream stream (file.getFullPathName().toStdString(), std::ios::binary);
        std::vector<std::uint8_t> bytes ((std::istreambuf_iterator<char> (stream)), std::istreambuf_iterator<char>());
        std::unique_ptr<std::uint8_t[]> exact (new std::uint8_t[bytes.size()]);
        std::copy (bytes.begin(), bytes.end(), exact.get());

        LLVMFuzzerTestOneInput (exact.get(), bytes.size());
    }

    std::fprintf (stderr, "Ran %d inputs\n", inputs.size());
    return 0;
}
