#pragma once

#include <array>
#include <memory>
#include <vector>

#include "voice/VocalModel.h"

#ifdef CARVE_RUST_WAVETABLE
struct CarveVocal;
#endif

namespace carve::plugins
{

// What VocalModelKernel sings with: the modelled voice and the small room it
// sings in. The app plays carve-core's port of the two
// (carve-core/src/instruments/vocal_model, through carve_vocal.h); the C++
// original (src/voice/VocalModel.h and the Room below) stays for
// `carve-render --check-rust-ports`, which renders the same notes through
// both and wants them sample for sample the same. What is sung -- the events
// -- is planned by the kernel either way.
class VocalModelEngine
{
public:
    enum class Backend { rust, cpp };

    // What the app plays: the port when carve-core is linked.
    static constexpr Backend defaultBackend =
       #ifdef CARVE_RUST_WAVETABLE
        Backend::rust;
       #else
        Backend::cpp;
       #endif

    VocalModelEngine (double sampleRate, const voice::vocal::Options&, Backend);
    ~VocalModelEngine();

    void setOption (voice::vocal::Synth::Key, double value);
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
    // The room: a small feedback delay network, in place of the prototype's
    // convolution with decaying noise (1.8s, a 0.33s time constant).
    struct Room
    {
        void prepare (double rate);
        void process (const float* in, float* left, float* right, int n, float wet);

        static constexpr int numLines = 8;
        std::array<std::vector<float>, numLines> lines;
        std::array<int, numLines> positions {};
        std::array<float, numLines> feedback {}, damp {};
        std::array<float, numLines> state {};
    };

    std::unique_ptr<voice::vocal::Synth> synth;   // Backend::cpp
    Room room;
    std::array<float, 512> mono {};

   #ifdef CARVE_RUST_WAVETABLE
    CarveVocal* port = nullptr;                    // Backend::rust
   #endif
};

} // namespace carve::plugins
