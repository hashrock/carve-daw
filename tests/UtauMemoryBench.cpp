// See UtauMemoryBench.h. Numbers, not checks: how much memory a UTAU singer
// holds for a part, and where it goes.

#include "UtauMemoryBench.h"

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#if defined(__linux__)
 #include <malloc.h>
#elif defined(__APPLE__)
 #include <mach/mach.h>
 #include <malloc/malloc.h>
#endif

#include "model/SongModel.h"
#include "plugins/UtauPlugin.h"
#include "sync/EditSync.h"
#include "voice/VoiceSynth.h"

namespace te = tracktion;

namespace carve::test
{
namespace
{

void pump (int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
}

// VmRSS and VmHWM (its peak) from /proc, in MB; on Apple the physical
// footprint and its peak, which is what iOS holds an app to. 0 where there
// is neither.
struct Rss
{
    double nowMb = 0.0, peakMb = 0.0;

    static Rss read()
    {
        Rss rss;
       #if defined(__APPLE__)
        task_vm_info_data_t info {};
        mach_msg_type_number_t count = TASK_VM_INFO_COUNT;

        if (task_info (mach_task_self(), TASK_VM_INFO, (task_info_t) &info, &count) == KERN_SUCCESS)
        {
            rss.nowMb = (double) info.phys_footprint / 1048576.0;
            rss.peakMb = (double) info.ledger_phys_footprint_peak / 1048576.0;
        }
       #else
        std::ifstream in ("/proc/self/status");
        std::string line;

        while (std::getline (in, line))
        {
            if (line.rfind ("VmRSS:", 0) == 0)
                rss.nowMb = std::stod (line.substr (6)) / 1024.0;
            else if (line.rfind ("VmHWM:", 0) == 0)
                rss.peakMb = std::stod (line.substr (6)) / 1024.0;
        }
       #endif

        return rss;
    }
};

void trim()
{
#if defined(__linux__)
    malloc_trim (0);
#elif defined(__APPLE__)
    malloc_zone_pressure_relief (nullptr, 0);
#endif
}

plugins::UtauSinger* findSinger (te::Edit& edit)
{
    for (auto* track : te::getAudioTracks (edit))
        if (auto* singer = track->pluginList.findFirstPluginOfType<plugins::UtauPlugin>())
            return &singer->getSinger();

    return nullptr;
}

double settle (plugins::UtauSinger& singer, double& peakMb)
{
    const auto start = juce::Time::getMillisecondCounterHiRes();
    int lastSubmitted = -1, quiet = 0;

    while (quiet < 5 && juce::Time::getMillisecondCounterHiRes() - start < 1800000.0)
    {
        pump (20);
        peakMb = juce::jmax (peakMb, Rss::read().nowMb);
        const auto submitted = singer.getNumSubmitted();

        if (submitted == lastSubmitted && singer.getNumPending() == 0)
            ++quiet;
        else
            quiet = 0;

        lastSubmitted = submitted;
    }

    return (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
}

void report (const char* stage, const Rss& rss)
{
    std::printf ("  %-34s RSS %7.1f MB  (peak so far %7.1f MB)\n", stage, rss.nowMb, rss.peakMb);
}

} // namespace

int runUtauMemoryBench (te::Engine& engine, const juce::File& voicebankFolder, int numPhrases, double beatsPerNote,
                        int analysisCacheMb)
{
    voice::setAnalysisCacheBudget ((size_t) juce::jmax (0, analysisCacheMb) << 20);
    constexpr int perPhrase = 12;
    const char* lyrics[] = { "か", "き", "く", "け", "こ", "さ", "し", "す", "せ", "そ", "た", "ち", "つ", "て", "と",
                             "な", "に", "ぬ", "ね", "の", "は", "ひ", "ふ", "へ", "ほ", "ま", "み", "む", "め", "も",
                             "や", "ゆ", "よ", "ら", "り", "る", "れ", "ろ", "わ", "あ", "い", "う", "え", "お", "ん" };
    constexpr int numLyrics = (int) (sizeof (lyrics) / sizeof (lyrics[0]));

    std::printf ("UTAU memory: %d phrases x %d notes, %.2f beats a note, bank %s\n", numPhrases, perPhrase, beatsPerNote,
                 voicebankFolder.getFullPathName().toRawUTF8());

    trim();
    report ("engine up", Rss::read());

    juce::UndoManager um;
    auto song = model::Song::create ("utau-memory");
    auto generator = song.addGenerator ("Vocal", model::Generator::utauType, nullptr);
    generator.setVoicebankFolder (voicebankFolder, nullptr);

    const auto phraseBeats = perPhrase * beatsPerNote + 4.0;
    auto pattern = generator.addPattern ("P", numPhrases * phraseBeats, nullptr);
    int n = 0;

    // Not a repeating pattern: a note with the same lyric, pitch and
    // neighbours as another is the same snippet, and would not be counted.
    juce::Random random (1);

    for (int p = 0; p < numPhrases; ++p)
        for (int i = 0; i < perPhrase; ++i, ++n)
        {
            auto note = pattern.addNote (p * phraseBeats + i * beatsPerNote, beatsPerNote,
                                         55 + random.nextInt (20), 100, nullptr);
            note.setLyric (juce::String::fromUTF8 (lyrics[random.nextInt (numLyrics)]), nullptr);
        }

    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);

    auto edit = te::Edit::createSingleTrackEdit (engine);
    sync::EditSync editSync (song, *edit);
    pump (50);

    auto* singer = findSinger (*edit);

    if (singer == nullptr || singer->getVoicebank() == nullptr)
    {
        std::printf ("  no singer, or the bank did not load\n");
        return 1;
    }

    const auto songSec = edit->tempoSequence.toTime (tracktion::BeatPosition::fromBeats (numPhrases * phraseBeats)).inSeconds();
    std::printf ("  bank: %d aliases; song %.1f s, %d notes\n", singer->getVoicebank()->getNumAliases(), songSec, n);

    trim();
    report ("song built, before synthesis", Rss::read());

    double sampledPeak = 0.0;
    const auto wall = settle (*singer, sampledPeak);
    const auto afterSing = Rss::read();
    report ("all notes synthesised", afterSing);

    trim();
    const auto trimmed = Rss::read();
    report ("  after trimming the heap", trimmed);

    const auto snippets = singer->getSnippetStats();
    const auto cache = voice::getAnalysisCacheStats();

    std::printf ("  synthesis: %d notes, %.1f s wall, %.1f s worker CPU, %d failed%s%s\n",
                 singer->getNumSynthesised(), wall, singer->getBackgroundSeconds(), singer->getNumFailed(),
                 singer->getNumFailed() > 0 ? ": " : "", singer->getLastRenderError().toRawUTF8());
    std::printf ("  held audio: %d snippets, %.1f s of audio, %.1f MB (float32 mono), longest %.2f s\n",
                 snippets.snippets, snippets.samples / 44100.0, snippets.bytes / 1048576.0, snippets.longestSec);
    std::printf ("  WORLD analysis cache: %zu entries, %zu frames, %.1f MB (of %.0f MB); %zu analysed, %zu found kept\n",
                 cache.entries, cache.frames, (double) cache.bytes / 1048576.0, (double) cache.budget / 1048576.0,
                 cache.misses, cache.hits);

    // The voice changed: every note sung again, the same stretches of the
    // same recordings -- as many of them found kept as the budget allows.
    const auto before = voice::getAnalysisCacheStats();
    double resingPeak = 0.0;
    generator.setVoiceStyleValue (model::ids::voiceGender, 20.0, nullptr);
    const auto resingWall = settle (*singer, resingPeak);
    const auto after = voice::getAnalysisCacheStats();
    const auto resingMisses = after.misses - before.misses, resingHits = after.hits - before.hits;
    std::printf ("  voice changed, sung again: %.1f s wall, %zu analysed, %zu found kept\n",
                 resingWall, resingMisses, resingHits);

    std::printf ("RESULT phrases=%d beats=%.2f notes=%d song_s=%.1f snippets_mb=%.1f cache_mb=%.1f "
                 "rss_mb=%.1f rss_trim_mb=%.1f peak_mb=%.1f worker_cpu_s=%.1f analysed=%zu kept_hits=%zu "
                 "resing_analysed=%zu resing_kept=%zu resing_wall_s=%.1f\n",
                 numPhrases, beatsPerNote, n, songSec, snippets.bytes / 1048576.0, cache.bytes / 1048576.0,
                 afterSing.nowMb, trimmed.nowMb, afterSing.peakMb, singer->getBackgroundSeconds(),
                 cache.misses, cache.hits, resingMisses, resingHits, resingWall);
    return 0;
}

} // namespace carve::test
