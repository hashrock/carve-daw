#pragma once

#include <vector>

#include "voice/VocalModel.h"
#include "voice/VocalScore.h"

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

// carve-core's planning of what the tests sing without a part: the lung
// pressure for a note, a key pressed, and let go of (te: when, on the voice's
// clock).
double pressureFor (int midi, char vowel, double center);
std::vector<voice::vocal::Event> planKey (double t, int midi, const voice::vocal::Mora&, double center);
std::vector<voice::vocal::Event> planKeyUp (double te);

// A whole score's events in time order, its notes in seconds from `start`.
struct ScoreNote
{
    double t = 0, dur = 0;
    int midi = 60;
    std::vector<voice::vocal::Mora> moras;
};

std::vector<voice::vocal::Event> planScore (const std::vector<ScoreNote>&, double start, double center);

} // namespace carve::test
