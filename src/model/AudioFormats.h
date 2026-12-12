#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace carve::model
{

// The audio file formats the app reads and writes: JUCE's basic ones (WAV
// first, the default; AIFF, FLAC, Ogg Vorbis, and the system's decoder --
// Core Audio on Apple, Media Foundation on Windows -- for MP3, M4A and the
// rest). What tracktion's AudioFileFormatManager offered the app, less its
// own raw-float format, which nothing of Carve's ever wrote.
//
// Held through a juce::SharedResourcePointer, so one set exists while
// anything holds it and none outlives the last holder:
//
//     juce::SharedResourcePointer<model::AudioFormats> formats;
//     std::unique_ptr<juce::AudioFormatReader> reader (formats->readers.createReaderFor (file));
struct AudioFormats
{
    AudioFormats()  { readers.registerBasicFormats(); }

    juce::AudioFormatManager readers;

    // Whether a file's name says it is one of these formats -- as tracktion's
    // canOpen did, by extension, without opening it.
    bool canOpen (const juce::File& file) const
    {
        return readers.findFormatForFileExtension (file.getFileExtension()) != nullptr;
    }

    // WAV, what exports and bounces write.
    juce::AudioFormat* getWavFormat() const  { return readers.getDefaultFormat(); }

    // Ogg Vorbis, the export window's compressed choice. Null in a build
    // without it.
    juce::AudioFormat* getOggFormat() const  { return readers.findFormatForFileExtension (".ogg"); }

    JUCE_DECLARE_NON_COPYABLE (AudioFormats)
};

} // namespace carve::model
