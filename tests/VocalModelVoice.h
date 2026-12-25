#pragma once

#include "voice/VocalModel.h"

struct CarveVocal;

namespace carve::test
{

// carve-core's modelled voice and the small room it sings in, on their own
// (carve-core/src/instruments/vocal_model, through carve_vocal.h): what the
// tests move directly, an event at a time, without its kernel.
class VocalModelVoice
{
public:
    VocalModelVoice (double sampleRate, const voice::vocal::Options&);
    ~VocalModelVoice();

    VocalModelVoice (const VocalModelVoice&) = delete;
    VocalModelVoice& operator= (const VocalModelVoice&) = delete;

    void setOption (voice::vocal::OptionKey, double value);
    void setVowelPreset (int index);
    void schedule (const voice::vocal::Event* events, int count, double offset = 0.0);
    void clear();
    void silence();

    // numSamples samples into left and right (null for one channel),
    // overwriting, `wet` of the room added. No allocation.
    void render (float* left, float* right, int numSamples, float wet);

    double time() const;
    double getCenter() const;
    bool isVoiced() const;
    double getMeasuredHz() const;

private:
    CarveVocal* port = nullptr;
};

} // namespace carve::test
