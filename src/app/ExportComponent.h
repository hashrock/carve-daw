#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "model/AudioFormats.h"
#include "model/SongModel.h"
#include "FileChooser.h"
#include "RenderJob.h"
#include "RenderThread.h"
#include "Portraits.h"
#include "export/AudioEncoder.h"
#include "export/VideoEncoder.h"
#include "visual/VisualRenderer.h"
#include "sync/RenderFile.h"

namespace carve::app
{


// Mixdown to an audio file: pick what to write, a range, a sample rate and a
// bit depth, choose a destination, watch a progress bar. "What to write" is
// either the mix as it is heard or one file per generator -- stems -- which is
// the same render run once per track, into a folder.
//
// The render (carve-core's, RenderJob) runs on a thread of its own, with the
// message loop left free: the dialog shows its progress and can cancel it.
//
// Sized to its content -- put it in a window of preferredWidth x preferredHeight.
// Given less (a small phone, under tabs), the choices scroll, and what the
// dialog is for stays put under them: the result, and the buttons.
class ExportComponent : public juce::Component,
                        private juce::Timer,
                        private juce::ValueTree::Listener,
                        private Portraits::Listener
{
public:
    // `masteringMode`: whether the mastering chain is being listened to now.
    ExportComponent (model::Song, bool masteringMode);
    ~ExportComponent() override;

    static constexpr int preferredWidth = 400;

    // The mastering note's row (see masteringNoteLabel), kept whether or not
    // it is showing: a dialog that grows as a box is ticked jumps under the
    // pointer.
    static constexpr int masteringNoteHeight = 30;
    static constexpr int preferredHeight = 368 + 30 + 26 + masteringNoteHeight;

    // Under the format while the song has no picture for a video to show: why
    // MP4 cannot be chosen, and a button for what would change that. The
    // dialog is this much taller then.
    static constexpr int videoNoteHeight = 34 + 24 + 8;
    void setOnAddPictures (std::function<void (juce::Rectangle<int> screenArea)>);

    // The song is what is rendered, and where the loop range and the
    // default file name come from.
    void setSong (model::Song);

    // What choosing a video's frame in the dialog is undone through: the
    // shape is the song's (Song::VideoShape), which the Video window shows
    // too, so picking it here is an edit like any other.
    void setUndoManager (juce::UndoManager* um)  { undoManager = um; }

    // Whether the mastering chain is being listened to, for the note that
    // says the file will sound different when it is not. Given when the
    // dialog opens; the owner passes on later changes.
    void setMasteringMode (bool on)  { masteringMode = on; refreshOptions(); }

    // What an export of the song as it is would leave out, and why (as
    // sync::CorePlayback::getSkipped): said before there is a file, in the
    // status line's place until that has something else to say.
    void setLeftOut (const juce::StringArray&);

    // The size it wants now: what there is to say of a video needs more.
    // Under tabs (WindowHost) it is given its size, and lays out in that.
    int getWantedHeight() const;

    // The MP4 of the song's video, as the format box chooses it: nothing where
    // there is none to write.
    void chooseVideo();

    // What makes a video of a song that has none, for the button beside the
    // one above.
    void setOnQuickVideo (std::function<void()>);

    // Asked for before a file is written that a singer with no voicebank would
    // be missing from: the owner opens the library for it.
    std::function<void (const juce::String& generatorId)> onGetVoice;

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

    // True just before a batch starts, false once it has ended: the owner
    // holds playback off for that long. Not called on destruction --
    // nothing is left to restore by then.
    //
    // withMastering says whether the song's mastering chain is to be in the
    // render, whatever mastering mode the transport is in: the chain is what a
    // mixdown is finished with, so it is on unless the user unticks it (to
    // hand an unmastered mix to someone else). A stem render leaves the
    // master's plugins out entirely, so it does not care either way.
    std::function<void (bool rendering, bool withMastering)> onRenderingChanged;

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
        std::optional<std::set<juce::String>> tracks;   // CoreExportRequest's; none: every track
        juce::String label;             // what the status line calls it
        bool includeMasterPlugins = true;
        bool requireAudio = true;       // fail rather than write silence
    };

    // A track that reaches the master on its own, and the file a stem export
    // would give it.
    struct Stem
    {
        juce::String trackId;           // a generator's id, or "group:<id>"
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

    // The characters in the video: one that is still being read is waited for.
    juce::SharedResourcePointer<Portraits> portraits;
    void portraitsChanged() override  { refreshOptions(); }

    // Whom to name beside the last video written, to paste there.
    juce::TextButton creditButton { TRANS ("Copy the Credit") };
    juce::String lastCredit;

    // The last video written, to hand on (PhotosAndSharing.h).
    juce::TextButton shareButton { TRANS ("Share...") };
    juce::File lastVideo;
    juce::File lastShareable;   // the last video, or whatever Share... is offered for
    bool keepingScreenOn = false;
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

    // The range to render, in seconds. Empty when there is nothing to render.
    juce::Range<double> getTimeRange() const;

    // The export button: straight on, or once it has been said who will not be
    // heard in it.
    void exportPressed();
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

    // The choices, down to the summary, in a viewport; and how tall they are
    // laid out at a width.
    juce::Component form;
    juce::Viewport formScroll;
    int layOutForm (int width);

    // What a label's words need at this width: more lines than it is usually
    // given on a screen narrower than the dialog was made for, and no more
    // than that elsewhere.
    int heightFor (const juce::Label&, int width, int usual) const;

    juce::SharedResourcePointer<model::AudioFormats> formats;
    model::Song song;
    juce::UndoManager* undoManager = nullptr;

    // The frame box follows the song's shape however it changes: from the
    // Video window, or an undo.
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;

    // A picture put on the playlist while the dialog is open makes a video of
    // it possible; the last one taken off, not.
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree& child) override         { picturesChanged (child); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree& child, int) override  { picturesChanged (child); }
    void picturesChanged (const juce::ValueTree& child);

    juce::Label videoNoteLabel;
    juce::TextButton addPicturesButton { TRANS ("Draw or Load a GIF...") };
    juce::TextButton quickVideoButton { TRANS ("Quick Video...") };
    std::function<void (juce::Rectangle<int>)> onAddPictures;
    std::function<void()> onQuickVideo;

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

    // In the dither's place, which a video has no use for. Of the app and not
    // the song: whoever wants it once wants it on the next video too.
    juce::ToggleButton logoButton { TRANS ("End with the Carve logo (+4 s)") };
    bool endsWithLogo() const;
    std::shared_ptr<sync::RenderReport> lastReport;
    juce::Label summaryLabel, statusLabel;
    juce::ProgressBar progressBar { progressForBar };
    juce::TextButton exportButton { TRANS ("Export...") }, closeButton { TRANS ("Close") };

    std::shared_ptr<FileChooser> fileChooser;

    // The batch being rendered, and where in it we are. Empty when idle.
    std::vector<Job> jobs;
    size_t currentJob = 0;

    // What the finished message needs: where the stems went (empty for a
    // mixdown) and how much was written.
    juce::File stemFolder;
    juce::int64 bytesWritten = 0;

    // Declared in destruction order: the thread goes before the job it runs.
    std::unique_ptr<RenderJob> renderJob;
    std::unique_ptr<RenderThread> renderThread;

    // What the files of this export left out (RenderJob::getSkipped), said
    // with the result.
    juce::StringArray leftOut;
    juce::String leftOutNotice;   // setLeftOut's, as shown

    // The file being rendered goes to a temporary file, written into its
    // destination once done (see RenderFile.h); this is that file.
    sync::RenderFile renderFile;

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
