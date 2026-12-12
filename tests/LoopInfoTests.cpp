// An audio clip's file says it is a loop or a note (sync::saysItIsALoopOrANote)
// as tracktion's LoopInfo read it, which carve-core's song leaves out: read
// with JUCE alone, so that carve-core needs no te::Engine to build a song.

#include <catch2/catch_test_macros.hpp>

#include "model/AudioFormats.h"
#include "sync/CoreSong.h"

namespace te = tracktion;

namespace carve::test
{
te::Engine& syncTestEngine();   // SyncProperties.cpp, which owns it
}

namespace
{
// A short WAV with `metadata` in its chunks (ACID, smpl, tracktion's own).
juce::File writeWav (const juce::File& folder, const juce::String& name, const juce::StringPairArray& metadata)
{
    auto file = folder.getChildFile (name + ".wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> out (file.createOutputStream().release());
    std::unordered_map<juce::String, juce::String> meta;
    for (const auto& key : metadata.getAllKeys())
        meta[key] = metadata[key];
    auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (1)
                                                .withBitsPerSample (16).withMetadataValues (meta));
    REQUIRE (writer != nullptr);
    juce::AudioBuffer<float> buffer (1, 44100);
    buffer.clear();
    REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
    return file;
}

bool tracktionSays (const juce::File& file)
{
    const auto loop = te::AudioFile (carve::test::syncTestEngine(), file).getInfo().loopInfo;
    return loop.isLoopable() || loop.getRootNote() != -1;
}
} // namespace

TEST_CASE ("An audio file is a loop or a note as tracktion's LoopInfo read it", "[sync][loopinfo]")
{
    const juce::TemporaryFile folderHolder;
    const auto folder = folderHolder.getFile();
    REQUIRE (folder.createDirectory());
    const juce::SharedResourcePointer<carve::model::AudioFormats> formats;

    auto acid = [] (std::initializer_list<std::pair<const char*, const char*>> values)
    {
        juce::StringPairArray m;
        for (const auto& [k, v] : values)
            m.set (k, v);
        return m;
    };
    using W = juce::WavAudioFormat;

    const std::vector<std::pair<juce::String, juce::StringPairArray>> cases {
        { "plain", {} },
        { "loop", acid ({ { W::acidBeats, "4" }, { W::acidNumerator, "4" }, { W::acidDenominator, "4" } }) },
        { "oneshot", acid ({ { W::acidOneShot, "1" }, { W::acidBeats, "4" }, { W::acidNumerator, "4" }, { W::acidDenominator, "4" } }) },
        { "beatsOnly", acid ({ { W::acidBeats, "4" } }) },
        { "rooted", acid ({ { W::acidRootSet, "1" }, { W::acidRootNote, "60" } }) },
        { "rootNotSet", acid ({ { W::acidRootSet, "0" }, { W::acidRootNote, "60" } }) },
        { "unityNote", acid ({ { "MidiUnityNote", "60" }, { "NumSampleLoops", "0" } }) },
        { "ownLoopInfo", acid ({ { W::tracktionLoopInfo, "<LOOPINFO numBeats=\"8\" numerator=\"4\" denominator=\"4\"/>" } }) },
        { "ownOneShot", acid ({ { W::tracktionLoopInfo, "<LOOPINFO numBeats=\"8\" numerator=\"4\" denominator=\"4\" oneShot=\"1\"/>" } }) },
        { "ownRoot", acid ({ { W::tracktionLoopInfo, "<LOOPINFO rootNote=\"48\"/>" } }) },
        // No tempo of its own: one guessed from the name, a loop if that
        // makes whole bars of its second.
        { "beat_240bpm", {} },
        { "beat_120bpm", {} },
        { "beat_243_C", {} },
        { "beat_0240", {} },
        { "cue", acid ({ { "CueLabel0Text", "Tempo: 240" }, { "NumCueLabels", "1" } }) },
    };

    for (const auto& [name, metadata] : cases)
    {
        const auto file = writeWav (folder, name, metadata);
        INFO (name);
        CHECK (carve::sync::saysItIsALoopOrANote (file, formats->readers) == tracktionSays (file));
    }

    // Files of one's own, to compare many: CARVE_LOOPINFO_DIR=<folder>.
    if (const auto* dir = std::getenv ("CARVE_LOOPINFO_DIR"))
    {
        int compared = 0;
        for (const auto& entry : juce::RangedDirectoryIterator (juce::File (dir), true, "*.wav;*.aif;*.aiff;*.mp3;*.m4a;*.flac;*.ogg"))
        {
            INFO (entry.getFile().getFullPathName());
            CHECK (carve::sync::saysItIsALoopOrANote (entry.getFile(), formats->readers) == tracktionSays (entry.getFile()));
            ++compared;
        }
        WARN ("compared " << compared << " files");
    }
}
