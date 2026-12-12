#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "model/AudioFormats.h"
#include "model/SongModel.h"
#include "RenderJob.h"
#include "RenderThread.h"
#include "export/AudioEncoder.h"
#include "export/VideoEncoder.h"
#include "sync/RenderPreroll.h"

namespace te = tracktion;

namespace carve::app
{

// Mixdown to an audio file: pick what to write, a range, a sample rate and a
// bit depth, choose a destination, watch a progress bar. "What to write" is
// either the mix as it is heard or one file per generator -- stems -- which is
// the same render run once per track, into a folder.
//
// The render runs on a thread of our own rather than through the engine's
// UIBehaviour::runTaskWithProgressBar. Two reasons, and the second is the one
// that matters:
//
//  - the GUI builds its Engine with the default UIBehaviour, whose
//    runTaskWithProgressBar is a jassertfalse that does nothing, so a render
//    handed to it would silently produce an empty file (the console renderer
//    only works because it installs HeadlessUIBehaviour to run the job inline);
//  - RenderTask's first block builds its NodeRenderContext through
//    tracktion's callBlocking, which posts to the message thread and waits.
//    Running the task on the message thread -- inline, or under a modal loop --
//    would deadlock or freeze the app. It has to be a real background thread
//    with the message loop left free to serve it.
//
// Sized to its content -- put it in a window of preferredWidth x preferredHeight.
class ExportComponent : public juce::Component,
                        private juce::Timer,
                        private juce::ValueTree::Listener
{
public:
    ExportComponent (te::Edit&, model::Song);
    ~ExportComponent() override;

    static constexpr int preferredWidth = 400;

    // The mastering note's row (see masteringNoteLabel), kept whether or not
    // it is showing: a dialog that grows as a box is ticked jumps under the
    // pointer.
    static constexpr int masteringNoteHeight = 30;
    static constexpr int preferredHeight = 368 + 30 + 26 + masteringNoteHeight;

    // The song is where the loop range and the default file name come from;
    // the Edit only knows about seconds.
    void setSong (model::Song);

    // What choosing a video's frame in the dialog is undone through: the
    // shape is the song's (Song::VideoShape), which the Video window shows
    // too, so picking it here is an edit like any other.
    void setUndoManager (juce::UndoManager* um)  { undoManager = um; }

    // Whether the mastering chain is being listened to, for the note that
    // says the file will sound different when it is not. Read from the Edit
    // when the dialog opens; the owner passes on later changes.
    void setMasteringMode (bool on)  { masteringMode = on; refreshOptions(); }

    bool isRendering() const  { return renderThread != nullptr || videoThread != nullptr; }

    // Renders the current options as one mixdown to this file, replacing
    // whatever is there. Returns immediately; the render runs on its own
    // thread. Public because it is the whole of what this component does --
    // the file chooser is just one way of arriving at a destination.
    void renderTo (const juce::File& destination);

    // One file per audible generator, written into `folder` (created if it is
    // not there). Returns immediately, like renderTo: the files are rendered
    // one after another on the same thread, and the transport is only handed
    // back once the last one is done.
    void renderStemsTo (const juce::File& folder);

    // Stops a running render and throws the half-written file away. Safe to
    // call when nothing is rendering, and safe to call before destroying this.
    void cancelRender();

    // The dialog is done with -- the owner should destroy the window. Never
    // called from inside a render; cancel first.
    std::function<void()> onFinished;

    // True just before a batch takes the transport, false once it has handed
    // it back. The owner has to make the Edit play the song for that long:
    // in Pattern mode the live Edit holds the auditioned patterns looping
    // instead of the playlist, and a render is of whatever the Edit holds.
    // Not called on destruction -- nothing is left to restore by then.
    //
    // withMastering says whether the song's mastering chain is to be in the
    // render, whatever mastering mode the transport is in: the chain is what a
    // mixdown is finished with, so it is on unless the user unticks it (to
    // hand an unmastered mix to someone else). A stem render leaves the
    // master's plugins out entirely, so it does not care either way.
    std::function<void (bool rendering, bool withMastering)> onRenderingChanged;

    // Asked as each file starts: whether carve-core plays the song, and so
    // renders it too (see RenderJob). Empty: tracktion.
    std::function<bool()> renderWithCarveCore;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    enum class Content { mixdown = 1, stems = 2 };
    // MP4: the mixdown rendered to a temporary WAV as usual, then encoded
    // with the video tracks' pictures (see VideoEncoder.h).
    // AAC, MP3: rendered to a float WAV and handed to the system's encoder
    // (see AudioEncoder.h), offered where there is one.
    enum class Format { wav = 1, ogg = 2, mp4 = 3, aac = 4, mp3 = 5 };

    // gameLoop: from the start of the song to the end of the loop range, cut
    // there, with the loop's start written into the file for a game to
    // repeat from (see sync::GameLoop).
    enum class Range { wholeSong = 1, loopRange = 2, gameLoop = 3 };

    // One file's worth of render. A mixdown is a batch of one; a stem export
    // is one of these per generator, run in order.
    struct Job
    {
        juce::File destination;
        juce::BigInteger tracks;        // indices into te::getAllTracks (edit)
        juce::String label;             // what the status line calls it
        bool includeMasterPlugins = true;
        bool requireAudio = true;       // fail rather than write silence
    };

    // A track that reaches the master on its own, and the file a stem export
    // would give it.
    struct Stem
    {
        te::AudioTrack* track = nullptr;
        juce::String name;              // the file's, without an extension
    };

    struct StemPlan
    {
        std::vector<Stem> stems;        // audible ones, in track order
        int numStems = 0;               // including the ones being skipped
    };

    bool isStemExport() const;
    bool isOggExport() const;
    bool isMp4Export() const;

    // AAC or MP3, when that is the format.
    std::optional<AudioCodec> getSelectedCodec() const;

    // The second box's choices for the format: Ogg's qualities, or the
    // codec's bitrates (whose ids are the kbit/s).
    void fillQualityBox();
    int qualityBoxFormat = 0;
    bool songHasVideo() const;
    bool isGameLoopExport() const;

    // The chosen format, and its extension with the dot.
    juce::AudioFormat* getSelectedFormat() const;
    juce::String getSelectedExtension() const;

    // The game loop at the chosen sample rate, when that is the range.
    std::optional<sync::GameLoop> getSelectedGameLoop() const;

    // Everything about the destination file but its name. The same for
    // every file of a batch.
    sync::RenderOutput getRenderOutput() const;

    // What a stem export would write right now: one per thing that reaches the
    // master on its own -- an ungrouped generator, or a group bus, never a
    // track inside one (a bus pulls in everything that feeds it, so a member
    // cannot be rendered alone). Mute and solo are left to speak for
    // themselves: rendering a muted track would only write a silent file.
    StemPlan planStems() const;

    void refreshOptions();
    void updateRangeSummary();

    // The range to render, in edit time. Empty when there is nothing to render.
    te::TimeRange getTimeRange() const;

    void chooseDestinationAndRender();

    // Starts a batch: takes the transport, then renders each job in turn.
    // Reports and tears down by itself if the first one cannot be built.
    void startJobs (std::vector<Job>);
    bool startCurrentJob();

    // Tears the render down in the order the engine needs: the thread first
    // (it owns the task's execution), then the task, then the render status --
    // which is what puts the transport back. Message thread only.
    void stopRender (bool deletePartialFile);

    void timerCallback() override;
    void renderFinished();

    void setStatus (const juce::String& text, juce::Colour colour);

    // Whether onRenderingChanged was last told true, so it hears each change
    // once whichever way a batch ends.
    bool toldRendering = false;
    void setToldRendering (bool);

    static constexpr int labelColumnWidth = 92;

    te::Edit& edit;
    juce::SharedResourcePointer<model::AudioFormats> formats;
    model::Song song;
    juce::UndoManager* undoManager = nullptr;

    // The frame box follows the song's shape however it changes: from the
    // Video window, or an undo.
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;

    // The batch's overall progress, which the timer works out from the
    // render's. Declared before the bar: ProgressBar reads the value it is
    // given in its constructor.
    double progressForBar = 0.0;

    juce::Label headingLabel, contentLabel, formatLabel, rangeLabel, sampleRateLabel, bitDepthLabel;

    // bitDepthBox, qualityBox and frameBox share a row: WAV has a depth,
    // Ogg, AAC and MP3 a bitrate, and a video its frame -- across, or upright
    // for a short video (ids are 1 + Song::VideoShape).
    juce::ComboBox contentBox, formatBox, rangeBox, sampleRateBox, bitDepthBox, qualityBox, frameBox;
    juce::ToggleButton tailButton { TRANS ("Add a 1 second tail") };
    juce::ToggleButton masteringButton { TRANS ("Through the mastering chain") };

    // Under it: a warning, two lines at most, shown only when the render will
    // put a chain in that playback leaves out (see refreshOptions).
    juce::Label masteringNoteLabel;
    bool masteringMode = false;

    // Loudness: as mixed, or normalised to a delivery target with its true
    // peak ceiling (mixdowns only: stems are parts of a mix, not finished
    // tracks). Dither: for a 16-bit WAV.
    juce::Label loudnessLabel;
    juce::ComboBox loudnessBox;
    juce::ToggleButton ditherButton { TRANS ("Dither (TPDF) at 16 bit") };
    std::shared_ptr<sync::RenderReport> lastReport;
    juce::Label summaryLabel, statusLabel;
    juce::ProgressBar progressBar { progressForBar };
    juce::TextButton exportButton { TRANS ("Export...") }, closeButton { TRANS ("Close") };

    std::shared_ptr<juce::FileChooser> fileChooser;

    // The batch being rendered, and where in it we are. Empty when idle.
    std::vector<Job> jobs;
    size_t currentJob = 0;

    // What the finished message needs: where the stems went (empty for a
    // mixdown) and how much was written.
    juce::File stemFolder;
    juce::int64 bytesWritten = 0;

    // Declared in destruction order: renderStatus outlives the task and the
    // thread, so the transport is only reallocated once nothing is rendering.
    // It is held for the whole batch, not per file.
    std::unique_ptr<te::Edit::ScopedRenderStatus> renderStatus;
    std::unique_ptr<RenderJob> renderJob;
    std::unique_ptr<RenderThread> renderThread;

    // The file being rendered starts early and is trimmed into its
    // destination once done (see RenderPreroll.h); this is that render's
    // temporary file and how much of it to cut.
    sync::PrerollRender preroll;

    // The second half of an MP4 export: the encode, on a thread of its own,
    // from the WAV the render left in `videoAudio` to `videoDestination`.
    class VideoThread : public juce::Thread
    {
    public:
        explicit VideoThread (VideoEncodeJob j) : juce::Thread ("Carve Video"), job (std::move (j)) {}
        ~VideoThread() override  { stopThread (10000); }

        void run() override
        {
            error = encodeVideo (job, progress, [this] { return threadShouldExit(); });
            finished = true;
        }

        VideoEncodeJob job;
        std::atomic<float> progress { 0.0f };
        std::atomic<bool> finished { false };
        juce::String error;
    };

    juce::File videoDestination, videoAudio;
    std::unique_ptr<VideoThread> videoThread;
    void startVideo();
    void videoFinished();
    void stopVideo (bool deletePartialFile);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ExportComponent)
};

} // namespace carve::app
