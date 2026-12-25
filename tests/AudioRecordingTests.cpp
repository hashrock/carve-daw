// How a recording goes, from the button to the clip, with a microphone that
// is asked for, refused, unplugged and lost at any moment (AudioRecording.h;
// spec/recording.qnt is the same machine).

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <rapidcheck.h>

#include "MessagePump.h"
#include "app/AudioRecording.h"

using namespace carve;
using app::AudioRecording;

namespace
{
constexpr double rate = 8000.0;

// The transport, the microphone and the disk of one device opened both ways,
// a block at a time.
struct Studio final : app::RecordingInput
{
    Studio()
    {
        folder.createDirectory();
        song.setTempo (120.0, nullptr);
        audio = song.addGenerator ("Vocal", model::Generator::audioType, nullptr).getId();
        synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr).getId();
        recording = std::make_unique<AudioRecording> (*this, recorder, settings, undo, song, AudioRecording::Host {
            [this] { return playing; }, [this] { return position / rate * 2.0; }, [this] (int bars) { playing = playable; counting = playable ? bars * 5 : 0; }, [this] (bool on) { clicks = on; }, [this] { playing = false; },
            [this] (bool on) { straightOn = on; }, [this] (const juce::String&, const juce::String&) { ++told; },
            [this] (const juce::String& name) { return folder.getNonexistentChildFile (name, ".wav"); } });
    }

    ~Studio() override
    {
        recording.reset();
        folder.deleteRecursively();
        settings.getFile().deleteFile();
    }

    Permission getPermission() const override  { return permission; }
    void askPermission (std::function<void (bool)> then) override  { answer = std::move (then); }
    juce::Result open() override
    {
        openedWhilePlaying = openedWhilePlaying || (oneSession && playing);
        isIn = plugged;
        return plugged ? juce::Result::ok() : juce::Result::fail ("Nothing there");
    }
    void close() override
    {
        openedWhilePlaying = openedWhilePlaying || (oneSession && playing && plugged);
        isIn = false;
    }
    bool isOpen() const override              { return isIn; }
    bool interruptsPlayback() const override  { return oneSession; }
    double getRate() const override           { return rate; }
    int getNumChannels() const override       { return 1; }
    sync::AudioRecorder::Alignment getAlignment() const override  { return sync::AudioRecorder::Alignment::sameBlock; }
    double getLatencySeconds() const override { return 0.0; }

    void reply (bool yes)
    {
        permission = yes ? Permission::allowed : Permission::denied;
        if (auto then = std::exchange (answer, nullptr))
            then (yes);
    }

    void block()
    {
        std::vector<float> in (400, 0.25f);
        const float* channels[] = { in.data() };
        const bool runs = playing && counting == 0;
        if (runs)
            position += 400;
        counting = playing ? std::max (0, counting - 1) : 0;
        recorder.blockPlayed ({ runs ? position : -1, rate, 400, -1.0, isIn ? channels : nullptr, isIn ? 1 : 0 });
    }

    // The timer looks as often as a block goes by.
    void run (int blocks)
    {
        for (int i = 0; i < blocks; ++i)
        {
            block();
            recording->tick();
        }
    }

    void unplug()
    {
        plugged = false;
        if (isIn && onLost != nullptr)
            onLost();
    }

    int numClips() const  { return (int) song.getPlaylist().getAudioClips().size(); }
    int numFiles() const  { return folder.getNumberOfChildFiles (juce::File::findFiles); }

    void setCountedIn (bool on)  { recording->setCountedIn (on); }

    // Asked, answered and opened: from the button to the song running.
    void record()
    {
        permission = Permission::allowed;
        recording->start (audio);
        test::deliverMessages();
        REQUIRE (recording->getState() == AudioRecording::State::recording);
    }

    juce::File folder = juce::File::createTempFile ("takes");
    juce::PropertiesFile settings { folder.getSiblingFile (folder.getFileName() + ".settings"), juce::PropertiesFile::Options() };
    juce::UndoManager undo;
    model::Song song = model::Song::create ("Song");
    juce::String audio, synth;
    sync::AudioRecorder recorder;
    std::unique_ptr<AudioRecording> recording;

    Permission permission = Permission::undecided;
    std::function<void (bool)> answer;
    bool plugged = true, isIn = false, oneSession = true, playing = false, playable = true, straightOn = false, clicks = false;
    int counting = 0;   // blocks before the song runs
    bool openedWhilePlaying = false;
    std::int64_t position = 0;
    int told = 0;
};
} // namespace

TEST_CASE ("A take becomes one clip where it was played, and one undo takes it away", "[recording]")
{
    Studio s;
    const int count = GENERATE (0, 1);
    s.setCountedIn (count > 0);
    s.position = 8000;   // a second, beat 2
    s.record();
    CHECK (s.straightOn);
    CHECK (s.settings.getValue (AudioRecording::runningKey).isNotEmpty());
    CHECK (s.clicks);
    s.run (20 + 5 * count);
    s.recording->finish();

    CHECK_FALSE (s.clicks);
    CHECK_FALSE (s.straightOn);
    CHECK (s.settings.getValue (AudioRecording::runningKey).isEmpty());
    REQUIRE (s.numClips() == 1);
    const auto clip = s.song.getPlaylist().getAudioClips().front();
    CHECK (clip.getGeneratorId() == s.audio);
    CHECK (std::abs (clip.getStart() - 2.0) < 1.0e-6);
    CHECK (std::abs (clip.getLengthSeconds() - 1.0) < 1.0e-6);
    // The input closes once the song has stopped, not under it.
    CHECK (s.isIn);
    s.playing = false;
    s.recording->tick();
    CHECK_FALSE (s.isIn);

    s.undo.undo();
    CHECK (s.numClips() == 0);
    CHECK (s.numFiles() == 1);   // what was played is not undone
}

TEST_CASE ("A take over what the track already holds goes on a track of its own", "[recording]")
{
    Studio s;
    s.setCountedIn (false);
    for (int take = 0; take < 2; ++take)
    {
        s.position = 0;
        s.record();
        s.run (20);
        s.recording->finish();
        s.playing = false;
        s.block();
    }
    REQUIRE (s.numClips() == 2);
    const auto clips = s.song.getPlaylist().getAudioClips();
    CHECK (clips[0].getGeneratorId() == s.audio);
    CHECK (clips[1].getGeneratorId() != s.audio);
    s.undo.undo();
    CHECK (s.numClips() == 1);
    CHECK (s.song.getNumGenerators() == 2);
}

TEST_CASE ("Stopped while it is counted in, a take leaves nothing", "[recording]")
{
    Studio s;
    s.record();
    s.block();
    s.block();
    s.recording->tick();
    CHECK (s.recording->getState() == AudioRecording::State::recording);
    s.recording->finish();
    CHECK (s.numClips() == 0);
    CHECK (s.numFiles() == 0);
    CHECK_FALSE (s.undo.canUndo());
}

TEST_CASE ("A take the app never finished is found once", "[recording]")
{
    Studio s;
    CHECK_FALSE (AudioRecording::takeLeftBehind (s.settings));
    const auto file = s.folder.getChildFile ("left.wav");
    file.replaceWithText ("x");
    s.settings.setValue (AudioRecording::runningKey, file.getFullPathName());
    CHECK (AudioRecording::takeLeftBehind (s.settings) == file);
    CHECK_FALSE (AudioRecording::takeLeftBehind (s.settings));
}

TEST_CASE ("Whatever happens to a recording, it ends, and what was played is kept", "[recording]")
{
    REQUIRE (rc::check ("in any order", []
    {
        Studio s;
        s.oneSession = *rc::gen::arbitrary<bool>();
        s.permission = *rc::gen::weightedElement<app::RecordingInput::Permission> ({
            { 3, app::RecordingInput::Permission::allowed }, { 3, app::RecordingInput::Permission::undecided },
            { 1, app::RecordingInput::Permission::denied } });
        const auto ops = *rc::gen::container<std::vector<int>> (rc::gen::weightedOneOf<int> ({
            // Mostly a song running with a take in it; now and then the rest.
            { 6, rc::gen::just (13) }, { 4, rc::gen::just (0) }, { 2, rc::gen::elementOf (std::vector<int> { 3, 4, 7, 9 }) },
            { 1, rc::gen::inRange (2, 13) } }));
        int blocks = 0, clips = 0;   // heard by the take running; what there should be

        for (const auto op : ops)
        {
            const bool was = s.recording->getState() == AudioRecording::State::recording;
            bool movedAway = false;
            switch (op)
            {
                case 0: case 1: s.recording->start (s.audio); break;
                case 2:  s.recording->start (s.synth); break;
                case 3:  s.recording->finish(); break;
                case 4:  s.reply (true); break;
                case 5:  s.reply (false); break;
                case 6:  s.playing = false; break;
                case 7:  s.playing = s.playable; break;
                case 8:  s.unplug(); break;
                case 9:  s.plugged = true; break;
                case 10: s.recording->setListening (! s.recording->isListening()); break;
                case 11: s.playable = ! s.playable; break;
                case 12: movedAway = std::exchange (s.position, 80000) != 80000; break;   // the user moves the playhead
                default: break;
            }
            if (op >= 12)
            {
                const int before = s.counting;
                s.block();
                s.block();
                const int blocksBefore = blocks;
                blocks += was && s.playing ? std::max (0, 2 - before) : 0;
                // Sent elsewhere before it ran: nothing was played along with it.
                if (movedAway && blocksBefore == 0)
                    blocks = 0;
            }
            else if (s.recording->getState() == AudioRecording::State::opening)
                test::deliverMessages();
            s.recording->tick();

            const auto state = s.recording->getState();
            const bool is = state == AudioRecording::State::recording;
            if (was && ! is)
            {
                // A block or more was heard past the first, which has nothing
                // before it to be told as running.
                clips += blocks >= 2 ? 1 : 0;
                RC_ASSERT (s.numClips() == clips);
            }
            if (! is)
                blocks = 0;

            RC_ASSERT (s.recorder.isRecording() == is);
            RC_ASSERT (s.straightOn == is);
            RC_ASSERT (! is || (s.playing && s.isIn));
            RC_ASSERT (s.settings.getValue (AudioRecording::runningKey).isNotEmpty() == is);
            RC_ASSERT (! s.openedWhilePlaying);
            // The microphone is let go of when nothing wants it.
            if (state == AudioRecording::State::idle && ! s.recording->isListening() && ! (s.oneSession && s.playing))
                RC_ASSERT (! s.isIn);
        }
        RC_CLASSIFY (clips > 0, "kept a take");
    }));
}
