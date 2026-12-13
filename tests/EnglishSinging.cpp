#include "EnglishSinging.h"

#include <cmath>
#include <cstdio>

#include <juce_audio_formats/juce_audio_formats.h>

#include "model/Singing.h"
#include "plugins/InstrumentData.h"
#include "voice/LyricText.h"
#include "voice/VocalScore.h"

namespace carve::test
{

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

    // A tune that goes up and comes back, a beat a note at 100 bpm, the last
    // note held; a phrase a line of eight.
    constexpr double bpm = 100.0;
    const int tune[] = { 60, 62, 64, 65, 67, 65, 64, 62 };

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

    std::printf ("Peak %.1f dBFS\n", juce::Decibels::gainToDecibels (peak, -200.0f));
    return peak < 0.01f || unread > 0 ? 1 : 0;
}

}
