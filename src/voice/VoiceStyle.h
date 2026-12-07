#pragma once

namespace carve::voice
{

// How a UTAU singer's voice is coloured on top of the recordings: the
// generator's settings (model::Generator::VoiceStyle, which is this) and what
// the singer (plugins::UtauPlugin) synthesises with. Here rather than in the
// model so the plugin can take it without the whole song model.
//
// The defaults sing the recordings as they are, but for their levels, which
// are evened out as UTAU's resamplers do.
struct VoiceStyle
{
    double gender = 0.0;        // -100..100: + a longer vocal tract (deeper, older), - shorter
    double breath = 50.0;       //    0..100: how much breath, 50 as recorded
    double brightness = 0.0;    // -100..100: tilt of the spectrum, 0 as recorded
    double modulation = 0.0;    //    0..100: how much of the recording's own pitch wobble is kept
    double normalize = 86.0;    //    0..100: how far each recording is brought to one level (UTAU's P flag)
    double gain = 0.0;          //  -24..24 dB: the singer's level, for a bank recorded quiet or loud
    double vibrato = 0.0;       //    0..100: depth of a vibrato that grows in on a held note
    double vibratoRate = 5.5;   //    3..8 Hz: its speed
    double portamento = 40.0;   //    0..200 ms: the glide into a note that follows on, either side of its start
    double snap = 0.0;          //    0..100: how far the pitch is pulled onto the semitones (voice::sung::snapped)
    double overshoot = 0.0;     //    0..100: how far past a note a leap lands (voice::sung::overshootAt)
    double scoop = 0.0;         //    0..100: how deep a high, long note is scooped into from below (voice::sung::scoopAt)

    bool operator== (const VoiceStyle&) const = default;
};

} // namespace carve::voice
