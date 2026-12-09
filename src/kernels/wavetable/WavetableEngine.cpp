#include "WavetableEngine.h"

#include <algorithm>

namespace carve::kernels::wt
{

//==============================================================================
void Engine::handle (const juce::MidiMessage& m)
{
    if (m.isNoteOn())
    {
        sustained.reset ((size_t) m.getNoteNumber());
        synth.noteOn (m.getNoteNumber(), m.getFloatVelocity());
    }
    else if (m.isNoteOff())
    {
        if (sustainDown)
            sustained.set ((size_t) m.getNoteNumber());
        else
            synth.noteOff (m.getNoteNumber());
    }
    else if (m.isPitchWheel())
    {
        synth.setPitchBend ((float) (m.getPitchWheelValue() - 8192) / 8192.0f);
    }
    else if (m.isControllerOfType (1))
    {
        synth.setModWheel ((float) m.getControllerValue() / 127.0f);
    }
    else if (m.isSustainPedalOn())
    {
        sustainDown = true;
    }
    else if (m.isSustainPedalOff())
    {
        sustainDown = false;

        for (int n = 0; n < 128; ++n)
            if (sustained.test ((size_t) n))
                synth.noteOff (n);

        sustained.reset();
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
    {
        allNotesOff();
    }
}

void Engine::allNotesOff()
{
    synth.allNotesOff();
    sustained.reset();
    sustainDown = false;
}

void Engine::render (float* left, float* right, int numSamples)
{
    if (numSamples <= 0)
        return;

    std::fill_n (left, numSamples, 0.0f);

    if (right != nullptr)
    {
        std::fill_n (right, numSamples, 0.0f);
        synth.process (left, right, numSamples);

        for (int i = 0; i < numSamples; ++i)
        {
            left[i] *= volume;
            right[i] *= volume;
        }

        return;
    }

    float l[256], r[256];

    for (int from = 0; from < numSamples;)
    {
        const int n = std::min (256, numSamples - from);
        std::fill_n (l, n, 0.0f);
        std::fill_n (r, n, 0.0f);
        synth.process (l, r, n);

        for (int i = 0; i < n; ++i)
            left[from + i] = 0.5f * (l[i] + r[i]) * volume;

        from += n;
    }
}

void Engine::render (float* left, float* right, int numSamples, const juce::MidiBuffer& midi)
{
    int pos = 0;

    for (const auto metadata : midi)
    {
        const int at = juce::jlimit (0, numSamples, metadata.samplePosition);

        if (at > pos)
        {
            render (left + pos, right != nullptr ? right + pos : nullptr, at - pos);
            pos = at;
        }

        handle (metadata.getMessage());
    }

    render (left + pos, right != nullptr ? right + pos : nullptr, numSamples - pos);
}

} // namespace carve::kernels::wt
