#include "VideoExportCheck.h"

#include <cmath>
#include <iostream>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_graphics/juce_graphics.h>

#include "export/VideoEncoder.h"
#include "export/VideoEncoderCommon.h"

namespace carve::test
{

namespace
{
    constexpr double lengthSeconds = 2.0;

    // A tone a side, so a swapped or dropped channel can be heard.
    bool writeTone (const juce::File& file)
    {
        constexpr double sampleRate = 48000.0;
        const auto samples = (int) (sampleRate * lengthSeconds);
        juce::AudioBuffer<float> buffer (2, samples);

        for (int i = 0; i < samples; ++i)
        {
            const auto t = (double) i / sampleRate;
            buffer.setSample (0, i, (float) (0.25 * std::sin (juce::MathConstants<double>::twoPi * 440.0 * t)));
            buffer.setSample (1, i, (float) (0.25 * std::sin (juce::MathConstants<double>::twoPi * 660.0 * t)));
        }

        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();

        if (stream == nullptr)
            return false;

        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (stream,
                                           juce::AudioFormatWriterOptions{}.withSampleRate (sampleRate)
                                                                           .withNumChannels (2)
                                                                           .withBitsPerSample (24));

        return writer != nullptr && writer->writeFromAudioSampleBuffer (buffer, 0, samples);
    }

    void paintTestCard (juce::Graphics& g, juce::Rectangle<float> area, double seconds)
    {
        auto top = area;
        const auto bottom = top.removeFromBottom (area.getHeight() / 2);

        g.setColour (juce::Colour (255, 0, 0));
        g.fillRect (top);
        g.setColour (juce::Colour (0, 0, 255));
        g.fillRect (bottom);

        // Left to right over the two seconds, clear of the corners.
        const auto x = area.getX() + area.getWidth() * (float) (0.1 + 0.8 * seconds / lengthSeconds);
        g.setColour (juce::Colours::white);
        g.fillRect (juce::Rectangle<float> (x - 8.0f, area.getY() + area.getHeight() * 0.25f, 16.0f, area.getHeight() * 0.5f));
    }

    // A singer's notes, the spectrum and a title, for a video drawn from the
    // song: no pictures, so everything in it is.
    model::Song overlaySong()
    {
        auto song = model::Song::create ("Overlays");
        song.setVideoShape (model::Song::VideoShape::portrait, nullptr);
        auto singer = song.addGenerator ("Singer", model::Generator::utauType, nullptr);
        auto tune = singer.addPattern ("Tune", 4.0, nullptr);

        for (int beat = 0; beat < 4; ++beat)
            tune.addNote (beat, 1.0, 60 + 2 * beat, 100, nullptr).setLyric ("la", nullptr);

        auto playlist = song.getPlaylist();
        playlist.addClip (singer, tune, 0.0, nullptr);

        for (const auto* type : { model::Generator::visualTextType, model::Generator::visualPianoRollType, model::Generator::visualSpectrumType })
        {
            auto row = song.addGenerator ("Overlay", type, nullptr);
            model::VisualLook look (playlist.addVisualClip (row, {}, 0.0, 16.0, nullptr).state);
            look.setText ("Carve", nullptr);
            look.setSourceId (singer.getId(), nullptr);
        }

        return song;
    }

    bool isSamePicture (const juce::Image& a, const juce::Image& b)
    {
        for (int y = 0; y < a.getHeight(); y += 2)
            for (int x = 0; x < a.getWidth(); x += 2)
                if (a.getPixelAt (x, y) != b.getPixelAt (x, y))
                    return false;

        return true;
    }
} // namespace

int runVideoExportCheck (const juce::File& destination)
{
    const auto format = app::getVideoFormat();

    if (! format)
    {
        std::cout << "No video encoder: " << app::getVideoUnavailableReason() << "\n";
        return 2;
    }

    std::cout << "Encoder: " << format->name << "\n";

    const auto tone = juce::File::createTempFile (".wav");

    if (! writeTone (tone))
    {
        std::cerr << "Could not write " << tone.getFullPathName() << "\n";
        return 1;
    }

    app::VideoEncodeJob job;
    job.audioFile = tone;
    job.destination = destination.withFileExtension (format->extension);
    job.lengthSeconds = lengthSeconds;
    job.paint = paintTestCard;

    std::atomic<float> progress { 0.0f };
    const auto start = juce::Time::getMillisecondCounterHiRes();
    const auto error = app::encodeVideo (job, progress, [] { return false; });
    const auto took = (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
    tone.deleteFile();

    if (error.isNotEmpty())
    {
        std::cerr << "Video export failed: " << error << "\n";
        return 1;
    }

    if (job.destination.getSize() <= 0)
    {
        std::cerr << "Video export wrote nothing to " << job.destination.getFullPathName() << "\n";
        return 1;
    }

    std::cout << "Wrote " << job.destination.getFullPathName() << " (" << job.destination.getSize() << " bytes, "
              << juce::String (took, 2) << " s, progress " << progress.load() << ")\n";

    // Upright, as a short video is: the same card in 720x1280, beside it as
    // "<name>-portrait".
    if (! writeTone (tone))
    {
        std::cerr << "Could not write " << tone.getFullPathName() << "\n";
        return 1;
    }

    auto portrait = job;
    portrait.size = visual::getVideoSize (model::Song::VideoShape::portrait);
    portrait.destination = job.destination.getSiblingFile (job.destination.getFileNameWithoutExtension() + "-portrait"
                                                           + job.destination.getFileExtension());
    std::atomic<float> portraitProgress { 0.0f };

    if (const auto portraitError = app::encodeVideo (portrait, portraitProgress, [] { return false; });
        portraitError.isNotEmpty() || portrait.destination.getSize() <= 0)
    {
        std::cerr << "Portrait video export failed: " << portraitError << "\n";
        return 1;
    }

    std::cout << "Wrote " << portrait.destination.getFullPathName() << " (" << portrait.destination.getSize() << " bytes)\n";

    // What is drawn from the song, as "<name>-overlays", with the logo after
    // it; and its spectrum
    // really is the mixdown's, not the silence a file that didn't open gives.
    if (! writeTone (tone))
    {
        std::cerr << "Could not write " << tone.getFullPathName() << "\n";
        return 1;
    }

    auto overlays = portrait;
    overlays.paint = nullptr;
    overlays.endsWithLogo = true;
    overlays.scene = visual::VisualScene::build (overlaySong(), nullptr);
    overlays.destination = job.destination.getSiblingFile (job.destination.getFileNameWithoutExtension() + "-overlays"
                                                           + job.destination.getFileExtension());
    std::atomic<float> overlaysProgress { 0.0f };

    if (const auto overlaysError = app::encodeVideo (overlays, overlaysProgress, [] { return false; });
        overlaysError.isNotEmpty() || overlays.destination.getSize() <= 0)
    {
        std::cerr << "Overlay video export failed: " << overlaysError << "\n";
        return 1;
    }

    auto silent = overlays;
    silent.audioFile = juce::File();
    app::video::FrameRenderer heardFrames (overlays), silentFrames (silent);

    if (isSamePicture (heardFrames.render (30), silentFrames.render (30)))
    {
        std::cerr << "The exported spectrum doesn't show the mixdown\n";
        return 1;
    }

    std::cout << "Wrote " << overlays.destination.getFullPathName() << " (" << overlays.destination.getSize() << " bytes)\n";

    // Stopped part way, as the export window's Cancel does: no error, and
    // nothing left behind -- neither the video nor anything beside it.
    if (! writeTone (tone))
    {
        std::cerr << "Could not write " << tone.getFullPathName() << "\n";
        return 1;
    }

    auto stopped = job;
    stopped.destination = job.destination.getSiblingFile (job.destination.getFileNameWithoutExtension() + "-stopped"
                                                          + job.destination.getFileExtension());
    const auto folder = stopped.destination.getParentDirectory();
    const auto before = folder.findChildFiles (juce::File::findFiles, false).size();
    std::atomic<float> stoppedProgress { 0.0f };
    const auto stopError = app::encodeVideo (stopped, stoppedProgress, [&] { return stoppedProgress.load() > 0.3f; });
    const auto after = folder.findChildFiles (juce::File::findFiles, false).size();
    tone.deleteFile();

    if (stopError.isNotEmpty())
    {
        std::cerr << "A stopped video export reported an error: " << stopError << "\n";
        return 1;
    }

    if (stopped.destination.exists() || after != before)
    {
        std::cerr << "A stopped video export left a file behind in " << folder.getFullPathName() << "\n";
        return 1;
    }

    std::cout << "Stopped at " << stoppedProgress.load() << " and left nothing behind\n";
    return 0;
}

}
