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

// A render goes to a temporary file first, and the destination is written
// from it once the render is done.
//
// The temporary file is always 32-bit float WAV, whatever the destination
// is to be. Writing the destination is then the one and only conversion: to
// the bit depth asked for, to Ogg Vorbis without first being rounded to
// integers, or to an encoder's input -- and loudness normalising, which needs
// the whole file measured before the first sample is written, works from it.
//
// (Renders once also started some blocks before the range and threw that
// away, for tracktion's renderer, which got the first block wrong whenever
// the graph had latency. carve-core's export has no such fault, and starts
// where the range does.)
struct RenderFile
{
    juce::File destination;   // where the finished file ends up
    juce::File renderFile;    // what the renderer actually writes

    // What params.audioFormat points into: held for as long as the render
    // is. Shared rather than a SharedResourcePointer, which a render that
    // is assigned (ExportComponent's, TrackBouncer's) could not be.
    std::shared_ptr<const juce::SharedResourcePointer<model::AudioFormats>> formats
        = std::make_shared<const juce::SharedResourcePointer<model::AudioFormats>>();
};

// The Ogg Vorbis quality a render is written at unless asked otherwise: an
// index into OggVorbisAudioFormat::getQualityOptions(), 192 kbps.
inline constexpr int defaultOggQualityIndex = 6;

// What a finished render measured, filled in by finishRenderFile when asked.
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

// Points `destFile` at a temporary float WAV file for the render to write:
// a CoreExportRequest's, before it is prepared.
RenderFile startRenderFile (juce::File& destFile);

// Once the render has finished: writes the render file into the
// destination, as `output` says, then deletes the render file. Returns an
// error, or empty on success. Safe on any thread. shouldStop, if given, is
// asked between chunks; a stop leaves neither file and returns an error.
juce::String finishRenderFile (const RenderFile&, const RenderOutput&,
                               std::function<bool()> shouldStop = {});

// Throws a render away -- cancelled or failed -- leaving neither file.
void discardRenderFile (const RenderFile&);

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
