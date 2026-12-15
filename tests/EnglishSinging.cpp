#include "EnglishSinging.h"

#include <cmath>
#include <cstdio>

#include <juce_audio_formats/juce_audio_formats.h>

#include "model/Singing.h"
#include "plugins/InstrumentData.h"
#include "voice/LyricText.h"
#include "voice/UtauLayout.h"
#include "voice/VocalScore.h"
#include "voice/Voicebank.h"

namespace carve::test
{

namespace
{
    // A tune that goes up and comes back, a beat a note, the last held; a
    // breath after every eight.
    constexpr double bpm = 100.0;
    constexpr int tune[] = { 60, 62, 64, 65, 67, 65, 64, 62 };

    float peakOf (const juce::File& wav)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (wav));
        float peak = 0.0f;

        if (reader != nullptr)
        {
            juce::AudioBuffer<float> audio ((int) reader->numChannels, (int) reader->lengthInSamples);
            reader->read (&audio, 0, audio.getNumSamples(), 0, true, true);
            peak = audio.getMagnitude (0, audio.getNumSamples());
        }

        return peak;
    }
}

int runEnglishSinging (RenderSong render, const juce::File& wav, const juce::String& text)
{
    plugins::useEnglishDictionary();
    wav.getParentDirectory().createDirectory();

    const auto lyrics = voice::lyrics::split (text, voice::lyrics::Reading::english);

    if (lyrics.empty())
    {
        std::printf ("No notes in \"%s\"\n", text.toRawUTF8());
        return 1;
    }

    auto song = model::Song::create ("English singing");
    song.setTempo (bpm, nullptr);
    auto generator = song.addGenerator ("Vocal EN", model::Generator::vocalModelEnType, nullptr);
    const auto beats = (double) lyrics.size() + 2.0 * (double) ((lyrics.size() - 1) / 8) + 3.0;
    auto pattern = generator.addPattern ("Line", std::ceil (beats / 4.0) * 4.0, nullptr);

    std::vector<voice::vocal::PartNote> part;
    double beat = 0.0;

    for (size_t i = 0; i < lyrics.size(); ++i)
    {
        if (i > 0 && i % 8 == 0)
            beat += 1.0;   // a breath

        const auto length = i + 1 == lyrics.size() ? 2.0 : 0.95;
        const auto pitch = tune[i % std::size (tune)];
        pattern.addNote (beat, length, pitch, 100, nullptr).setLyric (lyrics[i], nullptr);
        part.push_back ({ beat * 60.0 / bpm, length * 60.0 / bpm, pitch, 100, lyrics[i].toStdString() });
        beat += 1.0;
    }

    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);

    // What the singer makes of each note, as the phoneme band shows it.
    const auto spans = voice::vocal::describePart (part, 60.0, 1.0, 1.0, true);
    int unread = 0;

    std::printf ("%-4s %-14s %s\n", "note", "lyric", "sounds (ms from the note's start)");

    for (size_t i = 0; i < part.size(); ++i)
    {
        juce::String line;

        for (const auto& s : spans[i])
            line << voice::vocal::phoneName (s, true) << (s.kind == voice::vocal::PhoneSpan::Kind::held ? "~" : "")
                 << " " << juce::roundToInt ((s.start - part[i].start) * 1000.0)
                 << ".." << juce::roundToInt ((s.end - part[i].start) * 1000.0) << "  ";

        if (spans[i].empty())
        {
            line = "(sings nothing)";
            ++unread;
        }

        std::printf ("%-4d %-14s %s\n", (int) i + 1, part[i].lyric.c_str(), line.toRawUTF8());
    }

    const auto carveFile = wav.withFileExtension ("carve");

    if (song.saveToFile (carveFile))
        std::printf ("Wrote %s\n", carveFile.getFullPathName().toRawUTF8());

    if (! render (song, wav, 44100.0))
    {
        std::printf ("Render failed\n");
        return 1;
    }

    const auto peak = peakOf (wav);
    std::printf ("Peak %.1f dBFS\n", juce::Decibels::gainToDecibels (peak, -200.0f));
    return peak < 0.01f || unread > 0 ? 1 : 0;
}


int runUtauSinging (RenderSong render, const juce::File& voicebank, const juce::File& wav, const juce::String& text)
{
    plugins::useEnglishDictionary();
    wav.getParentDirectory().createDirectory();

    juce::String error;
    const auto bank = voice::Voicebank::loadShared (voicebank, error);

    if (bank == nullptr)
    {
        std::printf ("%s\n", error.toRawUTF8());
        return 1;
    }

    using voice::lyrics::Reading;
    const auto lyrics = voice::lyrics::split (text, bank->isArpasing()     ? Reading::english
                                                    : bank->isKoreanCvvc() ? Reading::korean
                                                                           : Reading::voicebank);

    if (lyrics.empty())
    {
        std::printf ("No notes in \"%s\"\n", text.toRawUTF8());
        return 1;
    }

    auto song = model::Song::create ("UTAU singing");
    song.setTempo (bpm, nullptr);
    auto generator = song.addGenerator ("Vocal", model::Generator::utauType, nullptr);
    generator.setVoicebankFolder (voicebank, nullptr);
    const auto beats = (double) lyrics.size() + (double) ((lyrics.size() - 1) / 8) + 3.0;
    auto pattern = generator.addPattern ("Line", std::ceil (beats / 4.0) * 4.0, nullptr);
    double beat = 0.0;

    for (size_t i = 0; i < lyrics.size(); ++i)
    {
        if (i > 0 && i % 8 == 0)
            beat += 1.0;   // a breath

        pattern.addNote (beat, i + 1 == lyrics.size() ? 2.0 : 1.0, tune[i % std::size (tune)], 100, nullptr)
            .setLyric (lyrics[i], nullptr);
        beat += 1.0;
    }

    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);

    // What each note is sung from, as the sync and the phoneme band have it.
    constexpr double msPerBeat = 60000.0 / bpm;
    const auto ordered = model::singing::inSingingOrder (pattern.getNotes());
    const auto links = model::singing::linksOf (ordered);
    std::vector<voice::arpasing::SungNote> sung;

    for (const auto& note : ordered)
        sung.push_back ({ note.getLyric(), note.getStart() * msPerBeat, note.getLength() * msPerBeat, false, note.getPitch() });

    const auto phones = bank->singsPhones() ? model::singing::phonesFor (*bank, sung, links)
                                            : std::vector<voice::arpasing::NotePhones>();
    int unread = 0;
    std::printf ("%-4s %-8s %s\n", "note", "lyric", "recordings (start..anchor..end, ms from the note's start)");

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        voice::utau::NoteInput input;
        input.lyric = ordered[i].getLyric();
        input.pitch = ordered[i].getPitch();
        input.lengthMs = sung[i].lengthMs;

        if (const auto from = links[i].previous)
        {
            input.hasPrevious = true;
            input.previousLyric = ordered[*from].getLyric();
            input.previousLengthMs = sung[*from].lengthMs;
        }

        if (const auto into = links[i].next)
        {
            input.hasNext = true;
            input.nextLyric = ordered[*into].getLyric();
            input.nextPitch = ordered[*into].getPitch();
            input.nextStartMs = sung[*into].startMs - sung[i].startMs;
        }

        if (! phones.empty())
            input.phones = phones[i];

        const auto layout = voice::utau::layoutNote (*bank, input);
        juce::String line;

        auto add = [&line] (const voice::utau::Part& part)
        {
            line << "[" << part.entry.alias << "] " << juce::roundToInt (part.startMs()) << ".."
                 << juce::roundToInt (part.anchorMs) << ".." << juce::roundToInt (part.endMs) << "  ";
        };

        if (layout.main)
            add (*layout.main);
        else
            ++unread;

        if (layout.vc)
            add (*layout.vc);

        for (const auto& part : layout.more)
            add (part);

        std::printf ("%-4d %-8s %s\n", (int) i + 1, input.lyric.toRawUTF8(), line.isEmpty() ? "(sings nothing)" : line.toRawUTF8());
    }

    if (const auto carveFile = wav.withFileExtension ("carve"); song.saveToFile (carveFile))
        std::printf ("Wrote %s\n", carveFile.getFullPathName().toRawUTF8());

    if (! render (song, wav, 44100.0))
    {
        std::printf ("Render failed\n");
        return 1;
    }

    const auto peak = peakOf (wav);
    std::printf ("Peak %.1f dBFS\n", juce::Decibels::gainToDecibels (peak, -200.0f));
    return peak < 0.01f || unread > 0 ? 1 : 0;
}

}
