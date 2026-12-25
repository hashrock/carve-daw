#pragma once

#include "voice/VocalModel.h"

struct CarveVocal;

namespace carve::plugins
{

// What VocalModelKernel sings with: the modelled voice and the small room it
// sings in, both carve-core's (carve-core/src/instruments/vocal_model,
// through carve_vocal.h). What is sung -- the events -- is planned by the
// kernel.
class VocalModelEngine
{
public:
    VocalModelEngine (double sampleRate, const voice::vocal::Options&);
    ~VocalModelEngine();

    VocalModelEngine (const VocalModelEngine&) = delete;
    VocalModelEngine& operator= (const VocalModelEngine&) = delete;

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

} // namespace carve::plugins
