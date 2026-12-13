#pragma once

#include <cmath>
#include <limits>
#include <memory>

#include <functional>
#include <optional>

#include <juce_audio_formats/juce_audio_formats.h>

#include "model/AudioFormats.h"
#include "model/SongModel.h"

namespace carve::sync
{

// Renders that start early and throw the start away.
//
// This began as a workaround for tracktion's renderer, which carve-core's
// export replaced; exports still start early, so that a file comes out
// exactly as it did. What follows is why it was needed then.
//
// tracktion's renderer gets the first block of a render wrong whenever the
// graph has latency -- the master limiter's lookahead is enough. It drops the
// latency's worth of samples off the front of the output, as it should, but
// the first block's audio arrives a further latency late, and the second
// block is on time again. A sound at the very start of a render therefore
// comes out as a stretch of silence, then that sound late, then a jump back
// into place: a click about 10ms in for a 512-sample block. Nothing in
// Renderer::Parameters reaches this, and the code is the same upstream.
//
// So the render starts some blocks before the range that was asked for, into
// a temporary file beside the destination, and once it is done everything but
// the early part is written into the destination. The broken first block is
// in the part that is thrown away; what is kept is exactly the range asked
// for, sample for sample what it would have been had the renderer been right.
//
// The early part plays whatever the song has there -- nothing before the
// start of the song, or what leads into a loop range. tracktion already
// pre-rolls a little before every render to settle the graph, with the
// transport playing, so a range never started from cold anyway.
//
// The temporary file is always 32-bit float WAV, whatever the destination
// is to be. Writing the destination is then the one and only conversion: to
// the bit depth asked for (exactly what the renderer would have written,
// since it converts from the same floats with the same writer), or to Ogg
// Vorbis without first being rounded to integers.
struct PrerollRender
{
    juce::File destination;   // where the finished file ends up
    juce::File renderFile;    // what the renderer actually writes
    juce::int64 prerollSamples = 0;

    // What params.audioFormat points into: held for as long as the render
    // is. Shared rather than a SharedResourcePointer, which a render that
    // is assigned (ExportComponent's, TrackBouncer's) could not be.
    std::shared_ptr<const juce::SharedResourcePointer<model::AudioFormats>> formats
        = std::make_shared<const juce::SharedResourcePointer<model::AudioFormats>>();
};

// The Ogg Vorbis quality a render is written at unless asked otherwise: an
// index into OggVorbisAudioFormat::getQualityOptions(), 192 kbps.
inline constexpr int defaultOggQualityIndex = 6;

// What a finished render measured, filled in by finishPreroll when asked.
struct RenderReport
{
    double lufsAsRendered = -INFINITY;   // integrated, BS.1770
    double lufs = -INFINITY;             // as written
    double truePeakDb = -INFINITY;       // as written
    double gainDb = 0.0;                 // what normalising applied
    bool heldByCeiling = false;          // the gain would have pushed the true peak over the ceiling
};

// What the destination is to be.
struct RenderOutput
{
    juce::AudioFormat* format = nullptr;   // nullptr: WAV
    int bitDepth = 24;                     // ignored by formats with one depth (Ogg)
    int qualityIndex = 0;                  // into format->getQualityOptions(), where it has any
    // e.g. gameLoopMetadata(). For Ogg these are written as Vorbis comments
    // under their own names, once the file is finished.
    juce::StringPairArray metadata;

    // The exact number of samples to write, or negative for "everything the
    // render produced". A game loop needs this: its loop points are sample
    // positions, and the loop ends where the file does, so the file cannot
    // be a rounding error longer or shorter than the song says.
    juce::int64 exactLength = -1;

    // Normalising: brought to this integrated loudness (LUFS) by one gain over
    // the whole file -- no limiting -- unless that would put the true peak
    // over the ceiling, in which case it stops at the ceiling. NaN: as mixed.
    double loudnessTarget = std::numeric_limits<double>::quiet_NaN();
    double truePeakCeilingDb = -1.0;

    // TPDF dither at the written bit depth, for a fixed-point file short of
    // float: the rounding error made noise rather than distortion.
    bool dither = false;

    // Filled in, if given.
    std::shared_ptr<RenderReport> report;

    // For a format JUCE has no writer for -- AAC, MP3 -- whose encoder wants
    // a whole file to read. When set, `format` and `bitDepth` are ignored:
    // what would have gone to the destination, normalised as asked, goes to a
    // 32-bit float WAV in the temporary folder instead, and this is handed
    // that and the destination to write. Returns an error, or empty; asks
    // shouldStop (which may be empty) as it goes.
    std::function<juce::String (const juce::File& floatWav, const juce::File& destination,
                                const std::function<bool()>& shouldStop)> encode;
};

// How many samples early a render starts: whole blocks, at least half a
// second and at least two blocks, so a graph latency of up to about half a
// second -- far more than a lookahead limiter, as much as a linear-phase EQ --
// still leaves the broken block inside what is cut.
juce::int64 getPrerollSamples (int blockSize, double sampleRate);

// Moves the start of `time` (seconds) back by the preroll and points
// `destFile` at a temporary float WAV file: a CoreExportRequest's, before
// it is prepared.
PrerollRender applyPreroll (juce::File& destFile, juce::Range<double>& time, int blockSize, double sampleRate);

// Once the render has finished: writes everything after the preroll from the
// render file into the destination, as `output` says, then deletes the
// render file. Returns an error, or empty on success. Safe on any thread.
// shouldStop, if given, is asked between chunks; a stop leaves neither file
// and returns an error.
juce::String finishPreroll (const PrerollRender&, const RenderOutput&,
                            std::function<bool()> shouldStop = {});

// Throws a render away -- cancelled or failed -- leaving neither file.
void discardPreroll (const PrerollRender&);

//==============================================================================
// Game loops: a file that plays the song from its start to the end of its
// loop range, and says where the loop begins, so a game can play the intro
// once and repeat the rest. What goes past the end of the loop is cut, not
// folded back in.
//
// The loop is the song's LOOP range, the same one the transport plays, and
// the points are written as the two Vorbis comments games read: LOOPSTART,
// the first sample of the loop, and LOOPLENGTH, how many samples it runs.
// (Only Ogg Vorbis carries them. They are added to the finished file; see
// VorbisComments.h.)
struct GameLoop
{
    juce::Range<double> range;      // what to render, in seconds: song start to loop end
    juce::int64 loopStart = 0;      // samples from the start of the file
    juce::int64 loopLength = 0;     // samples; the loop ends where the file does

    juce::int64 getFileLength() const  { return loopStart + loopLength; }
};

// The song's game loop at this sample rate, or nothing when it has no loop
// range. Beats become seconds by the song's tempo map (SongTempo.h).
std::optional<GameLoop> getGameLoop (const model::Song&, double sampleRate);

juce::StringPairArray gameLoopMetadata (const GameLoop&);

} // namespace carve::sync
