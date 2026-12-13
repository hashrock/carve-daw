#include "LabComponent.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <juce_dsp/juce_dsp.h>

#include "sync/ClipContent.h"
#include "sync/LiveSync.h"
#include "sync/ModelInstances.h"
#include "sync/SongTempo.h"
#include "sync/TempoMap.h"
#include "plugins/EffectTypes.h"
#include "sync/InstrumentTypes.h"

namespace carve::lab
{

namespace
{
    constexpr double sampleRate = 44100.0;
    // The lab hears the song as an export does: the mastering chain on.
    constexpr bool masteringOn = true;
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    // As carve-core's low_db (spectrum.rs CURVE_HOP_SECS), so every curve
    // here has the same points.
    constexpr double curveHop = 0.025;
    constexpr int sidebarWidth = 260;
    constexpr int plotLeft = 46, plotRight = 12;
    const char* const bandNames[] = { "Sub 20-60", "Low 60-120", "Low-mid 120-250" };

    float powerToDb (double p)
    {
        return p > 1.0e-20 ? (float) (10.0 * std::log10 (p)) : -200.0f;
    }

    // The level (stereo mean power, dB) every curveHop, over the 50 ms
    // around each point: as carve-core measures low_db, over every band.
    std::vector<float> levelCurve (const float* left, const float* right, size_t length)
    {
        const auto hop = (size_t) std::lround (curveHop * sampleRate);
        std::vector<double> blocks;
        for (size_t at = 0; at < length; at += hop)
        {
            const auto n = std::min (hop, length - at);
            double sum = 0.0;
            for (size_t i = at; i < at + n; ++i)
                sum += 0.5 * ((double) left[i] * left[i] + (double) right[i] * right[i]);
            blocks.push_back (sum / (double) n);
        }
        std::vector<float> out;
        out.reserve (blocks.size());
        for (size_t i = 0; i < blocks.size(); ++i)
        {
            // Silence is no point rather than a line along the floor.
            const auto db = powerToDb (i == 0 ? blocks[0] : 0.5 * (blocks[i - 1] + blocks[i]));
            out.push_back (db < -100.0f ? nan : db);
        }
        return out;
    }

    std::vector<float> floats (const juce::var& v)
    {
        std::vector<float> out;
        if (const auto* array = v.getArray())
        {
            out.reserve ((size_t) array->size());
            for (const auto& x : *array)
                out.push_back ((float) (double) x);
        }
        return out;
    }

    std::vector<std::vector<float>> bandsOf (const juce::var& v)
    {
        std::vector<std::vector<float>> out;
        if (const auto* array = v.getArray())
            for (const auto& b : *array)
                out.push_back (floats (b));
        return out;
    }

    juce::Colour heat (float v)
    {
        static const juce::ColourGradient gradient = []
        {
            juce::ColourGradient g (juce::Colour (0xff17171a), 0.0f, 0.0f, juce::Colour (0xffffe082), 1.0f, 0.0f, false);
            g.addColour (0.4, juce::Colour (0xff1e3f7a));
            g.addColour (0.75, juce::Colour (0xff26a69a));
            return g;
        }();
        return gradient.getColourAtPosition (juce::jlimit (0.0, 1.0, (double) v));
    }

    // The signal's spectrum every 1024 samples (8192-point FFT), one row a
    // MIDI key: the loudest bin within a semitone of the key's pitch. Rows
    // line up with a piano roll's, so a note's fundamental and harmonics sit
    // on and above it.
    std::shared_ptr<LabComponent::Spectrogram> makeSpectrogram (const LabComponent::Signal& signal, int line)
    {
        constexpr int order = 13, size = 1 << order, hop = 1024;
        auto out = std::make_shared<LabComponent::Spectrogram>();
        out->line = line;
        out->hop = hop / sampleRate;
        const auto length = signal.left.size();
        out->frames = (int) (length / hop) + 1;

        juce::dsp::FFT fft (order);
        std::vector<float> window (size), data (2 * size);
        for (int n = 0; n < size; ++n)
            window[(size_t) n] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) n / (float) size);

        // Per key, the bins it covers.
        std::vector<std::pair<int, int>> bins (128);
        for (int key = 0; key < 128; ++key)
        {
            const auto hz = 440.0 * std::pow (2.0, (key - 69) / 12.0);
            const auto centre = hz * size / sampleRate;
            const auto half = hz * (std::pow (2.0, 1.0 / 24.0) - std::pow (2.0, -1.0 / 24.0)) * size / sampleRate;
            const auto lo = juce::jlimit (1, size / 2, (int) std::floor (centre - half));
            const auto hi = juce::jlimit (lo, size / 2, (int) std::ceil (centre + half));
            bins[(size_t) key] = { lo, hi };
        }

        std::vector<float> db ((size_t) out->frames * 128, -200.0f);
        auto loudest = -200.0f;
        for (int f = 0; f < out->frames; ++f)
        {
            const auto start = (long) f * hop - size / 2;
            for (int n = 0; n < size; ++n)
            {
                const auto i = start + n;
                const auto x = i >= 0 && (size_t) i < length ? 0.5f * (signal.left[(size_t) i] + signal.right[(size_t) i]) : 0.0f;
                data[(size_t) n] = x * window[(size_t) n];
            }
            std::fill (data.begin() + size, data.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (data.data(), true);
            for (int key = 0; key < 128; ++key)
            {
                const auto [lo, hi] = bins[(size_t) key];
                const auto peak = *std::max_element (data.begin() + lo, data.begin() + hi + 1);
                const auto d = peak > 1.0e-9f ? 20.0f * std::log10 (peak) : -200.0f;
                db[(size_t) f * 128 + (size_t) key] = d;
                loudest = std::max (loudest, d);
            }
        }

        // 70 dB under the loudest point, dark to bright.
        out->image = juce::Image (juce::Image::RGB, juce::jmax (1, out->frames), 128, true);
        juce::Image::BitmapData pixels (out->image, juce::Image::BitmapData::writeOnly);
        for (int f = 0; f < out->frames; ++f)
            for (int key = 0; key < 128; ++key)
                pixels.setPixelColour (f, 127 - key, heat ((db[(size_t) f * 128 + (size_t) key] - (loudest - 70.0f)) / 70.0f));
        return out;
    }

    // A curve of `points` (one every curveHop; NaN for none) between the
    // view's ends. Denser than pixels, each pixel spans its quietest to its
    // loudest point (filled faintly) so no hit falls between two pixels;
    // the loudest are joined by a line. `ghost`: the line only, faint.
    void drawCurve (juce::Graphics& g, juce::Rectangle<float> plot, const std::vector<float>& points, double start, double end,
                    const std::function<float (float)>& yOf, juce::Colour colour, float thickness, bool ghost)
    {
        if (points.empty() || end <= start)
            return;
        const auto span = end - start;
        const auto width = (int) plot.getWidth();
        juce::Path line;
        auto open = false;
        auto add = [&] (float px, float py)
        {
            if (open)
                line.lineTo (px, py);
            else
                line.startNewSubPath (px, py);
            open = true;
        };

        if (span / curveHop > width)
        {
            g.setColour (colour.withMultipliedAlpha (0.25f));
            for (int p = 0; p < width; ++p)
            {
                const auto from = (size_t) std::max (0.0, (start + span * p / width) / curveHop);
                const auto to = std::min (points.size(), (size_t) std::max (0.0, (start + span * (p + 1) / width) / curveHop) + 1);
                auto quiet = std::numeric_limits<float>::max(), loud = std::numeric_limits<float>::lowest();
                for (auto i = from; i < to; ++i)
                    if (! std::isnan (points[i]))
                    {
                        quiet = std::min (quiet, points[i]);
                        loud = std::max (loud, points[i]);
                    }
                if (quiet > loud)
                {
                    open = false;
                    continue;
                }
                const auto px = plot.getX() + (float) p + 0.5f;
                if (! ghost)
                    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (px - 0.5f, yOf (loud), px + 0.5f, yOf (quiet)));
                add (px, yOf (loud));
            }
        }
        else
        {
            const auto first = (size_t) std::max (0.0, std::floor (start / curveHop));
            const auto last = std::min (points.size(), (size_t) std::ceil (end / curveHop) + 2);
            for (auto i = first; i < last; ++i)
            {
                if (std::isnan (points[i]))
                {
                    open = false;
                    continue;
                }
                add (plot.getX() + plot.getWidth() * (float) (((double) i * curveHop - start) / span), yOf (points[i]));
            }
        }
        g.setColour (ghost ? colour.withMultipliedAlpha (0.4f) : colour);
        g.strokePath (line, juce::PathStrokeType (ghost ? 1.0f : thickness));
    }

    juce::Colour trackColour (int index)
    {
        static const juce::uint32 colours[] = { 0xff4fc3f7, 0xffffb74d, 0xff81c784, 0xffe57373, 0xffba68c8,
                                                0xfffff176, 0xff4db6ac, 0xfff06292, 0xff9575cd, 0xffa1887f };
        return juce::Colour (colours[(size_t) index % std::size (colours)]);
    }

    juce::String ms (double m)
    {
        return (m < 10.0 ? juce::String (m, 1) : juce::String (juce::roundToInt (m))) + " ms";
    }
}

//==============================================================================
LabComponent::LabComponent (const juce::File& songFile)
    : file (songFile)
{
    pinButton.onClick = [this] { pin(); };
    addAndMakeVisible (pinButton);
    rollToggle.onClick = [this] { setShowRoll (rollToggle.getToggleState()); };
    addAndMakeVisible (rollToggle);
    sidebarView.setViewedComponent (&sidebar, false);
    sidebarView.setScrollBarsShown (true, false);
    addAndMakeVisible (sidebarView);
    setSize (1280, 860);
    startFull();
}

LabComponent::~LabComponent()
{
    if (worker.joinable())
        worker.join();
    sidebarItems.clear();
    current.reset();
    before.reset();
    dry.reset();
}

int LabComponent::mixLine() const
{
    return current != nullptr ? current->ids.size() : 0;
}

juce::String LabComponent::lineName (int line) const
{
    if (current == nullptr)
        return {};
    return line == mixLine() ? juce::String ("Master") : current->names[line];
}

juce::Colour LabComponent::lineColour (int line) const
{
    return line == mixLine() ? juce::Colours::white : trackColour (line);
}

//==============================================================================
// The worker.

void LabComponent::startFull()
{
    song.reset();
    if (auto loaded = model::Song::loadFromFile (file))
        song = std::make_unique<model::Song> (std::move (*loaded));
    if (song == nullptr)
    {
        status = "Could not read " + file.getFullPathName();
        return;
    }
    // What carve-core plays from beside the song's trees (LiveSync.h).
    sync::fillLiveShared (*song, nullptr, sampleRate);

    juce::String error;
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    auto analysis = sync::CoreAnalysis::prepare (*song, sampleRate, error, masteringOn);
    if (analysis == nullptr)
    {
        status = "Could not prepare: " + error;
        return;
    }
    analysis->captureDry();
    status = "Rendering " + file.getFileName() + " in full...";
    launch (std::move (analysis), true, juce::Time::getMillisecondCounterHiRes() - t0);
}

void LabComponent::requestRemix()
{
    if (dry == nullptr)
        return;
    if (busy)
    {
        remixWanted = true;
        return;
    }
    juce::String error;
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    auto analysis = sync::CoreAnalysis::prepare (*song, sampleRate, error, masteringOn);
    const auto redone = analysis != nullptr ? analysis->replayChanged (dry, changed, error) : -1;
    if (redone < 0)
    {
        status = "Could not re-render: " + error;
        repaint();
        return;
    }
    // What changes from here on is after this render's settings: marked
    // for the next.
    std::fill (changed.begin(), changed.end(), false);
    launch (std::move (analysis), false, juce::Time::getMillisecondCounterHiRes() - t0, redone);
}

void LabComponent::markChanged (int line)
{
    // The master's effects always re-render: nothing to mark.
    if (line >= 0 && (size_t) line < changed.size())
        changed[(size_t) line] = true;
}

void LabComponent::launch (std::unique_ptr<sync::CoreAnalysis> analysis, bool capture, double prepareMs, int redone)
{
    busy = true;
    if (worker.joinable())
        worker.join();
    worker = std::thread ([safe = juce::Component::SafePointer<LabComponent> (this), a = analysis.release(), capture, prepareMs,
                           redone, line = selected, roll = showRoll]
    {
        juce::String error;
        auto result = std::make_shared<Result>();
        std::shared_ptr<sync::CoreAnalysis::Dry> keptDry;
        std::vector<std::vector<float>> dryLevels;
        std::shared_ptr<Spectrogram> spectrum;

        if (const auto report = a->run (error))
        {
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const auto parsed = juce::JSON::parse (*report);
            result->prepareMs = prepareMs;
            result->renderMs = parsed["timing"]["render_ms"];
            result->measureMs = parsed["timing"]["analyse_ms"];
            result->fromDry = ! capture;
            result->redone = redone;
            const auto tracks = parsed["tracks"];
            result->tracks = tracks.size();
            for (int i = 0; i < tracks.size(); ++i)
            {
                result->ids.add (tracks[i]["id"].toString());
                result->names.add (tracks[i]["name"].toString());
            }
            const auto spectrumReport = parsed["spectrum"];
            for (const auto& b : floats (spectrumReport["bar_secs"]))
                result->barSecs.push_back (b);

            // The stems, then the mix: copied, so `a` can go at once.
            const auto stems = (size_t) tracks.size();
            for (size_t i = 0; i <= stems; ++i)
            {
                const float* left = nullptr;
                const float* right = nullptr;
                size_t length = 0;
                Signal s;
                if (a->stem (i == stems ? SIZE_MAX : i, left, right, length))
                {
                    s.left.assign (left, left + length);
                    s.right.assign (right, right + length);
                }
                result->level.push_back (levelCurve (s.left.data(), s.right.data(), s.left.size()));
                result->lines.push_back (std::move (s));
                result->low.push_back (bandsOf (i == stems ? spectrumReport["master"]["low_db"]
                                                           : spectrumReport["tracks"][(int) i]["low_db"]));
            }

            // From a replay: the same dry signals, with this render's
            // signals after the faders for the next replay to copy.
            keptDry = a->takeDry();
            if (capture)
            {
                std::vector<float> left, right;
                for (size_t i = 0; keptDry != nullptr && i < stems; ++i)
                    dryLevels.push_back (keptDry->track (i, left, right)
                                             ? levelCurve (left.data(), right.data(), std::min (left.size(), result->lines[0].left.size()))
                                             : std::vector<float>());
            }
            const auto shown = line < 0 || (size_t) line > stems ? 0 : (size_t) line;
            if (roll && ! result->lines.empty())
                spectrum = makeSpectrogram (result->lines[shown], (int) shown);
            result->viewsMs = juce::Time::getMillisecondCounterHiRes() - t0;
        }

        juce::MessageManager::callAsync ([safe, result, keptDry, dryLevels, spectrum, a, error]() mutable
        {
            // Gone (the app quitting): the analysis is left, as its
            // instruments went with the Edit.
            if (auto* lab = safe.getComponent())
                lab->finished (result, keptDry, std::move (dryLevels), spectrum, a, error);
        });
    });
}

void LabComponent::finished (std::shared_ptr<Result> result, std::shared_ptr<sync::CoreAnalysis::Dry> keptDry,
                             std::vector<std::vector<float>> dryLevels, std::shared_ptr<Spectrogram> spectrum,
                             sync::CoreAnalysis* done, juce::String error)
{
    if (worker.joinable())
        worker.join();
    // Its instruments are let go of here, on the message thread, while
    // nothing else plays them.
    delete done;

    if (error.isNotEmpty() || result->lines.empty())
    {
        status = "Analysis failed: " + error;
    }
    else
    {
        const auto first = current == nullptr;
        current = result;
        if (keptDry != nullptr)
            dry = keptDry;
        if (keptDry != nullptr && ! result->fromDry)
        {
            dryLevel = std::move (dryLevels);
            fullRenderMs = result->renderMs;
            changed.assign ((size_t) result->tracks, false);
        }
        if (before == nullptr)
            before = result;
        if (spectrum != nullptr)
            spectrogram = spectrum;
        if (first)
        {
            viewStart = 0.0;
            viewEnd = juce::jmax (1.0, (double) result->lines[0].left.size() / sampleRate);
            if (lowEnd.empty())
                pickLowEnd();
            select (selected < 0 ? (lowEnd.empty() ? 0 : lowEnd.front()) : selected);
        }

        const auto dryBytes = dry != nullptr ? dry->bytes() : 0;
        const auto how = ! result->fromDry ? juce::String ("in full")
                                           : "from dry signals, " + juce::String (result->redone) + " of " + juce::String (result->tracks) + " tracks";
        status = "full render " + ms (fullRenderMs) + "   |   " + how + ": prepare "
                 + ms (result->prepareMs) + ", render " + ms (result->renderMs) + ", measure " + ms (result->measureMs)
                 + ", views " + ms (result->viewsMs) + "   |   signals kept " + juce::String ((double) dryBytes / 1048576.0, 1)
                 + " MB";
    }
    busy = false;
    repaint();
    afterJob();
}

void LabComponent::requestSpectrogram()
{
    if (current == nullptr)
        return;
    if (busy)
    {
        spectrogramWanted = true;
        return;
    }
    busy = true;
    if (worker.joinable())
        worker.join();
    worker = std::thread ([safe = juce::Component::SafePointer<LabComponent> (this), result = current, line = selected]
    {
        auto spectrum = makeSpectrogram (result->lines[(size_t) line], line);
        juce::MessageManager::callAsync ([safe, spectrum]
        {
            if (auto* lab = safe.getComponent())
                lab->spectrogramFinished (spectrum);
        });
    });
}

void LabComponent::spectrogramFinished (std::shared_ptr<Spectrogram> spectrum)
{
    if (worker.joinable())
        worker.join();
    spectrogram = std::move (spectrum);
    busy = false;
    repaint();
    afterJob();
}

void LabComponent::afterJob()
{
    if (std::exchange (remixWanted, false))
        requestRemix();
    else if (showRoll && (std::exchange (spectrogramWanted, false) || spectrogram == nullptr || spectrogram->line != selected))
        requestSpectrogram();
    checkIdle();
}

void LabComponent::checkIdle()
{
    if (! busy && onIdle != nullptr)
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LabComponent> (this)]
        {
            if (auto* lab = safe.getComponent(); lab != nullptr && ! lab->busy && lab->onIdle != nullptr)
                std::exchange (lab->onIdle, nullptr)();
        });
}

bool LabComponent::turnKnob (int index, float proportion)
{
    int i = 0;
    for (auto* item : sidebarItems)
        if (auto* slider = dynamic_cast<juce::Slider*> (item))
            if (i++ == index)
            {
                slider->setValue (slider->getMinimum() + (double) proportion * (slider->getMaximum() - slider->getMinimum()),
                                  juce::sendNotificationSync);
                return true;
            }
    return false;
}

void LabComponent::setView (double startSeconds, double endSeconds)
{
    viewStart = startSeconds;
    viewEnd = juce::jmax (startSeconds + 0.1, endSeconds);
    repaint();
}

//==============================================================================
// The sidebar: the tracks, and the picked one's effects' knobs.

void LabComponent::pin()
{
    before = current;
    repaint();
}

void LabComponent::select (int line)
{
    selected = line;
    notes.clear();
    if (current != nullptr && line >= 0 && line < mixLine())
        if (auto generator = song->findGenerator (current->ids[line]))
        {
            // The notes its clips play, as the sync compiles them for
            // carve-core (ClipContent.h).
            const auto tempo = sync::tempoSequenceOf (*song);
            const sync::TempoMap tempoMap (*song);
            auto timeOf = [&tempoMap] (double beat) { return tempoMap.secondsAt (beat); };
            for (const auto& clip : sync::detail::compileClips (*song, *generator, tempo, nullptr, nullptr, nullptr, 0.0))
                for (const auto& n : clip.notes)
                    notes.push_back ({ timeOf (clip.startBeat + n.startBeats),
                                       timeOf (clip.startBeat + n.startBeats + n.lengthBeats), n.pitch });
        }
    rebuildSidebar();
    if (showRoll && (spectrogram == nullptr || spectrogram->line != selected))
        requestSpectrogram();
    repaint();
}

void LabComponent::pickLowEnd()
{
    // The stems loudest across the sub and low bands: the two loudest, and a
    // third within 12 dB of the loudest -- the ones there is a sharing to
    // decide between.
    lowEnd.clear();
    if (current == nullptr)
        return;
    std::vector<std::pair<double, int>> loudness;
    for (int line = 0; line < mixLine(); ++line)
    {
        double sum = 0.0;
        size_t count = 0;
        const auto& bands = current->low[(size_t) line];
        for (size_t b = 0; b < 2 && b < bands.size(); ++b)
            for (auto x : bands[b])
            {
                sum += std::isnan (x) ? 0.0 : std::pow (10.0, x / 10.0);
                ++count;
            }
        loudness.emplace_back (count > 0 && sum > 0.0 ? 10.0 * std::log10 (sum / (double) count) : -200.0, line);
    }
    std::sort (loudness.begin(), loudness.end(), std::greater<>());
    for (const auto& [db, line] : loudness)
        if (lowEnd.size() < 3 && db > -100.0 && (lowEnd.size() < 2 || db >= loudness.front().first - 12.0))
            lowEnd.push_back (line);
}

void LabComponent::toggleLowEnd (int line)
{
    if (const auto at = std::find (lowEnd.begin(), lowEnd.end(), line); at != lowEnd.end())
        lowEnd.erase (at);
    else
        lowEnd.push_back (line);
    rebuildSidebar();
    repaint();
}

void LabComponent::setLowEnd (std::vector<int> lines)
{
    lowEnd = std::move (lines);
    if (lowEnd.empty())
        pickLowEnd();
    rebuildSidebar();
    repaint();
}

void LabComponent::setShowRoll (bool on)
{
    showRoll = on;
    rollToggle.setToggleState (on, juce::dontSendNotification);
    if (! on)
        spectrogram.reset();   // its memory, and a stale one when it comes back
    else if (spectrogram == nullptr || spectrogram->line != selected)
        requestSpectrogram();
    repaint();
}

void LabComponent::rebuildSidebar()
{
    sidebarItems.clear();
    if (current == nullptr)
        return;
    const auto width = sidebarWidth - 20;
    int y = 8;
    auto own = [this] (auto* item)
    {
        sidebarItems.add (item);
        return item;
    };
    auto heading = [&] (const juce::String& title)
    {
        auto* label = own (new juce::Label ({}, title));
        label->setFont (juce::FontOptions (13.0f, juce::Font::bold));
        label->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.55f));
        label->setBounds (4, y, width, 22);
        sidebar.addAndMakeVisible (label);
        y += 24;
    };

    heading ("TRACKS  (LOW: compare in the low end)");
    for (int line = 0; line <= mixLine(); ++line)
    {
        auto* button = own (new juce::TextButton (lineName (line)));
        button->setClickingTogglesState (false);
        button->setToggleState (line == selected, juce::dontSendNotification);
        button->setColour (juce::TextButton::buttonOnColourId, lineColour (line).withAlpha (0.45f));
        button->setColour (juce::TextButton::buttonColourId, lineColour (line).withAlpha (0.12f));
        button->onClick = [this, line] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LabComponent> (this), line]
                                                                          { if (auto* lab = safe.getComponent()) lab->select (line); }); };
        button->setBounds (4, y, line == mixLine() ? width : width - 52, 24);
        sidebar.addAndMakeVisible (button);
        if (line != mixLine())
        {
            // Whether the line is one of the low end panel's.
            const auto on = std::find (lowEnd.begin(), lowEnd.end(), line) != lowEnd.end();
            auto* low = own (new juce::TextButton ("LOW"));
            low->setToggleState (on, juce::dontSendNotification);
            low->setColour (juce::TextButton::buttonOnColourId, lineColour (line).withAlpha (0.7f));
            low->setColour (juce::TextButton::buttonColourId, juce::Colours::white.withAlpha (0.04f));
            low->setTooltip ("Compare this track in the low end panel");
            low->onClick = [this, line] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LabComponent> (this), line]
                                                                       { if (auto* lab = safe.getComponent()) lab->toggleLowEnd (line); }); };
            low->setBounds (width - 44, y, 48, 24);
            sidebar.addAndMakeVisible (low);
        }
        y += 28;
    }

    // The picked track's effects (the master's chain, then the mastering
    // chain, for the master), from the song.
    std::vector<model::Effect> effects;
    if (selected == mixLine())
    {
        for (const auto& chain : { song->getMasterBus().getEffectChain(), song->getMasteringChain().getEffectChain() })
            for (const auto& effect : chain.getEffects())
                effects.push_back (effect);
    }
    else if (auto generator = song->findGenerator (current->ids[selected]))
    {
        for (const auto& effect : generator->getEffectChain().getEffects())
            effects.push_back (effect);
    }

    y += 8;
    heading ("EFFECTS: " + lineName (selected).toUpperCase());
    if (effects.empty())
    {
        auto* none = own (new juce::Label ({}, "No effects on this track"));
        none->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.4f));
        none->setBounds (4, y, width, 22);
        sidebar.addAndMakeVisible (none);
        y += 24;
    }
    for (const auto& effect : effects)
    {
        auto* name = own (new juce::Label ({}, sync::effectShortName (*song, effect)));
        name->setFont (juce::FontOptions (14.0f, juce::Font::bold));
        name->setBounds (4, y, width, 22);
        sidebar.addAndMakeVisible (name);
        y += 22;
        for (const auto& param : sync::effectParametersOf (*song, effect))
        {
            auto* label = own (new juce::Label ({}, param.name));
            label->setFont (juce::FontOptions (12.0f));
            label->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.7f));
            label->setBounds (4, y, width, 16);
            sidebar.addAndMakeVisible (label);
            y += 16;

            auto* slider = own (new juce::Slider (juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight));
            slider->setRange (param.minimum, juce::jmax (param.minimum + 1.0e-6f, param.maximum), 0.0);
            slider->setValue (param.current, juce::dontSendNotification);
            slider->setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 18);
            slider->setNumDecimalPlacesToDisplay (2);
            slider->onDragStart = [this]
            {
                if (! std::exchange (pinnedThisDrag, true))
                    pin();
            };
            slider->onDragEnd = [this] { pinnedThisDrag = false; };
            slider->onValueChange = [this, effect, paramId = param.paramId, slider]
            {
                sync::setEffectParameter (*song, effect, paramId, (float) slider->getValue());
                markChanged (selected);
                requestRemix();
            };
            slider->setBounds (4, y, width, 22);
            sidebar.addAndMakeVisible (slider);
            y += 26;
        }
        y += 6;
    }
    auto* add = own (new juce::ComboBox());
    add->setTextWhenNothingSelected ("+ Add an effect");
    const auto& descriptors = plugins::getEffectDescriptors();
    for (size_t i = 0; i < descriptors.size(); ++i)
        add->addItem (descriptors[i].menuName, (int) i + 1);
    add->onChange = [this, add]
    {
        const auto& rows = plugins::getEffectDescriptors();
        const auto index = add->getSelectedId() - 1;
        if (index < 0 || (size_t) index >= rows.size())
            return;
        // After the box is done with this event: adding rebuilds the sidebar.
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LabComponent> (this), type = juce::String (rows[(size_t) index].type)]
        {
            if (auto* lab = safe.getComponent())
                lab->addEffect (type);
        });
    };
    add->setBounds (4, y, width, 26);
    sidebar.addAndMakeVisible (add);
    y += 34;
    sidebar.setSize (sidebarWidth - 8, y + 8);
}

void LabComponent::addEffect (const juce::String& type)
{
    if (current == nullptr || busy)
        return;
    if (selected == mixLine())
        song->getMasterBus().getEffectChain().addEffect (type, nullptr, nullptr);
    else if (auto generator = song->findGenerator (current->ids[selected]))
        generator->getEffectChain().addEffect (type, nullptr, nullptr);
    else
        return;
    sync::fillLiveShared (*song, nullptr, sampleRate);
    markChanged (selected);
    rebuildSidebar();
    pin();
    requestRemix();
}

//==============================================================================
// Layout and painting.

juce::Rectangle<int> LabComponent::mainArea() const
{
    return getLocalBounds().withTrimmedLeft (sidebarWidth).withTrimmedTop (36);
}

// Without the piano roll the low end takes most of the height: it is what
// the window is for.
juce::Rectangle<int> LabComponent::lowPanel() const
{
    return mainArea().removeFromTop (showRoll ? 290 : mainArea().getHeight() * 58 / 100);
}

juce::Rectangle<int> LabComponent::dynamicsPanel() const
{
    const auto rest = mainArea().withTrimmedTop (lowPanel().getHeight());
    return showRoll ? rest.withHeight (220) : rest;
}

juce::Rectangle<int> LabComponent::rollPanel() const
{
    return showRoll ? mainArea().withTrimmedTop (lowPanel().getHeight() + 220) : juce::Rectangle<int>();
}

std::vector<juce::Rectangle<int>> LabComponent::bandTabs() const
{
    std::vector<juce::Rectangle<int>> out;
    auto row = lowPanel().reduced (plotRight, 4).removeFromTop (22).withTrimmedLeft (200);
    for (size_t b = 0; b < std::size (bandNames); ++b)
    {
        out.push_back (row.removeFromLeft (120));
        row.removeFromLeft (6);
    }
    return out;
}

float LabComponent::timeToX (double secs, juce::Rectangle<float> plot) const
{
    return plot.getX() + plot.getWidth() * (float) ((secs - viewStart) / (viewEnd - viewStart));
}

double LabComponent::xToTime (float x) const
{
    const auto area = mainArea().toFloat();
    const auto left = area.getX() + (float) plotLeft;
    const auto width = area.getWidth() - (float) (plotLeft + plotRight);
    return viewStart + (viewEnd - viewStart) * (double) ((x - left) / width);
}

void LabComponent::zoomAround (float x, double factor)
{
    if (current == nullptr)
        return;
    const auto length = (double) current->lines[0].left.size() / sampleRate;
    const auto at = xToTime (x);
    const auto span = juce::jlimit (0.5, juce::jmax (0.5, length), (viewEnd - viewStart) * factor);
    const auto ratio = (at - viewStart) / (viewEnd - viewStart);
    viewStart = juce::jlimit (0.0, juce::jmax (0.0, length - span), at - span * ratio);
    viewEnd = viewStart + span;
    repaint();
}

void LabComponent::paintBars (juce::Graphics& g, juce::Rectangle<float> plot, bool numbers) const
{
    if (current == nullptr)
        return;
    auto lastLabel = -1.0e9f;
    for (size_t bar = 0; bar + 1 < current->barSecs.size(); ++bar)
    {
        const auto bx = timeToX (current->barSecs[bar], plot);
        if (bx < plot.getX() || bx > plot.getRight())
            continue;
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawVerticalLine ((int) bx, plot.getY(), plot.getBottom());
        if (numbers && bx - lastLabel >= 32.0f)
        {
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (juce::String ((int) bar + 1), juce::Rectangle<float> (bx + 2.0f, plot.getBottom() + 1.0f, 30.0f, 13.0f),
                        juce::Justification::centredLeft, false);
            lastLabel = bx;
        }
    }
}

namespace
{
    // A panel's frame: its title, and the plot under it with a dB scale
    // from `top` down `range` every `step`.
    juce::Rectangle<float> panelFrame (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title,
                                       double top, double range, double step, std::function<float (float)>& yOf)
    {
        area = area.reduced (plotRight, 4);
        g.setColour (juce::Colours::white.withAlpha (0.6f));
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        g.drawText (title, area.removeFromTop (22), juce::Justification::centredLeft, true);
        area.removeFromBottom (14);
        const auto plot = area.withTrimmedLeft (plotLeft - plotRight).toFloat();
        yOf = [plot, top, range] (float db)
        {
            return plot.getY() + plot.getHeight() * (float) ((top - juce::jlimit (top - range, top, (double) db)) / range);
        };
        g.setColour (juce::Colours::white.withAlpha (0.03f));
        g.fillRect (plot);
        g.setFont (juce::FontOptions (11.0f));
        for (auto db = top; db >= top - range - 1.0e-6; db -= step)
        {
            g.setColour (juce::Colours::white.withAlpha (0.08f));
            g.drawHorizontalLine ((int) yOf ((float) db), plot.getX(), plot.getRight());
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.drawText (juce::String ((int) db), juce::Rectangle<float> ((float) area.getX(), yOf ((float) db) - 7.0f, 30.0f, 14.0f),
                        juce::Justification::centredRight, false);
        }
        return plot;
    }

    float loudestOf (const std::vector<float>& points)
    {
        // A silent line still gets a scale to show its silence on.
        auto top = -48.0f;
        for (auto x : points)
            if (! std::isnan (x))
                top = std::max (top, x);
        return top;
    }
}

namespace
{
    // Who has a low band at one moment, among the compared lines: the
    // loudest of them, or "contested" when the next is within contestDb of
    // it, or nobody when neither is within quietDb of the whole mix there
    // (the band then belongs to something else, or to nothing).
    constexpr float contestDb = 3.0f, quietDb = 10.0f;
    constexpr int contested = -1, nobody = -2;

    int ownerAt (const LabComponent::Result& r, const std::vector<int>& lines, int master, size_t band, size_t i)
    {
        auto at = [&] (int line)
        {
            const auto& bands = r.low[(size_t) line];
            if (band >= bands.size() || i >= bands[band].size() || std::isnan (bands[band][i]))
                return -200.0f;
            return bands[band][i];
        };
        auto best = nobody;
        auto first = -200.0f, second = -200.0f;
        for (size_t k = 0; k < lines.size(); ++k)
        {
            const auto db = at (lines[k]);
            if (db > first)
            {
                second = first;
                first = db;
                best = (int) k;
            }
            else
            {
                second = std::max (second, db);
            }
        }
        const auto whole = at (master);
        if (best == nobody || first < whole - quietDb || first < -90.0f)
            return nobody;
        if (second >= first - contestDb && second >= whole - quietDb)
            return contested;
        return best;
    }

    // Per compared line, its share of the moments in [from, to) (points), and
    // the contested share last.
    std::vector<double> shares (const LabComponent::Result& r, const std::vector<int>& lines, int master, size_t band, size_t from, size_t to)
    {
        std::vector<double> out (lines.size() + 1, 0.0);
        const auto n = r.low[(size_t) master].size() > band ? std::min (to, r.low[(size_t) master][band].size()) : 0;
        if (n <= from)
            return out;
        for (auto i = from; i < n; ++i)
        {
            const auto o = ownerAt (r, lines, master, band, i);
            if (o == contested)
                out.back() += 1.0;
            else if (o >= 0)
                out[(size_t) o] += 1.0;
        }
        for (auto& x : out)
            x /= (double) (n - from);
        return out;
    }
}

void LabComponent::paintLow (juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto& lines = current->low;
    const auto master = mixLine();
    if ((size_t) master >= lines.size() || (size_t) band >= lines[(size_t) master].size())
        return;
    // The scale from the loudest of the shown lines, in any band, so it
    // holds still when the band changes.
    auto top = -200.0f;
    for (const auto& b : lines[(size_t) master])
        top = std::max (top, loudestOf (b));
    for (auto line : lowEnd)
        for (const auto& b : lines[(size_t) line])
            top = std::max (top, loudestOf (b));

    // Under the plot: who leads the band, and the shares in words.
    auto below = area.removeFromBottom (112).reduced (plotRight, 0);
    std::function<float (float)> yOf;
    const auto plot = panelFrame (g, area, "LOW END OVER TIME", std::ceil (top / 6.0) * 6.0, 48.0, 12.0, yOf);

    const auto tabs = bandTabs();
    g.setFont (juce::FontOptions (12.0f));
    for (size_t b = 0; b < tabs.size(); ++b)
    {
        const auto on = (int) b == band;
        g.setColour (juce::Colours::white.withAlpha (on ? 0.16f : 0.05f));
        g.fillRoundedRectangle (tabs[b].toFloat().reduced (0.0f, 2.0f), 4.0f);
        g.setColour (juce::Colours::white.withAlpha (on ? 0.95f : 0.55f));
        g.drawText (bandNames[b], tabs[b], juce::Justification::centred, false);
    }

    const auto hasBefore = before != nullptr && before != current;
    g.saveState();
    g.reduceClipRegion (plot.toNearestInt());
    paintBars (g, plot, false);
    auto curve = [&] (const Result& r, int line, bool ghost)
    {
        if ((size_t) line < r.low.size() && (size_t) band < r.low[(size_t) line].size())
            drawCurve (g, plot, r.low[(size_t) line][(size_t) band], viewStart, viewEnd, yOf, lineColour (line), line == master ? 1.2f : 2.0f, ghost);
    };
    if (hasBefore)
        for (auto line : lowEnd)
            curve (*before, line, true);
    // The mix's band, faint: the total the compared lines make up part of.
    if ((size_t) band < current->low[(size_t) master].size())
        drawCurve (g, plot, current->low[(size_t) master][(size_t) band], viewStart, viewEnd, yOf, juce::Colours::white.withAlpha (0.45f), 1.0f, false);
    for (auto line : lowEnd)
        curve (*current, line, false);
    g.restoreState();

    // The owner strip: a pixel column takes the commonest verdict of its
    // points. Contested moments are drawn in both colours, striped.
    const auto strip = juce::Rectangle<float> (plot.getX(), (float) below.getY() + 34.0f, plot.getWidth(), 14.0f);
    auto stripRow = [&] (const Result& r, juce::Rectangle<float> row, float alpha)
    {
        g.setColour (juce::Colours::white.withAlpha (0.04f));
        g.fillRect (row);
        const auto width = (int) row.getWidth();
        const auto span = viewEnd - viewStart;
        for (int p = 0; p < width; ++p)
        {
            const auto from = (size_t) std::max (0.0, (viewStart + span * p / width) / curveHop);
            const auto to = std::max (from + 1, (size_t) std::max (0.0, (viewStart + span * (p + 1) / width) / curveHop));
            std::vector<int> votes (lowEnd.size() + 2, 0);   // nobody, contested, lines...
            for (auto i = from; i < to; ++i)
                ++votes[(size_t) (ownerAt (r, lowEnd, master, (size_t) band, i) + 2)];
            const auto verdict = (int) (std::max_element (votes.begin(), votes.end()) - votes.begin()) - 2;
            const auto x = row.getX() + (float) p;
            if (verdict >= 0)
            {
                g.setColour (lineColour (lowEnd[(size_t) verdict]).withAlpha (alpha));
                g.fillRect (x, row.getY(), 1.0f, row.getHeight());
            }
            else if (verdict == contested)
            {
                const auto h = row.getHeight() / 4.0f;
                for (int k = 0; k < 4; ++k)
                {
                    // The two loudest at the column's middle point, alternating.
                    g.setColour (juce::Colour (0xffffd54f).withAlpha (alpha));
                    if (k % 2 == 1)
                        g.setColour (juce::Colour (0xffff5252).withAlpha (alpha));
                    g.fillRect (x, row.getY() + h * (float) k, 1.0f, h);
                }
            }
        }
    };
    g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
    g.setColour (juce::Colours::white.withAlpha (0.55f));
    g.drawText (juce::String ("WHO LEADS ") + bandNames[band] + "   (striped: two within " + juce::String ((int) contestDb)
                    + " dB of each other, contested; blank: neither near the mix's level" + (hasBefore ? "; thin row: before the knob)" : ")"),
                juce::Rectangle<float> (plot.getX(), strip.getY() - 18.0f, plot.getWidth(), 16.0f), juce::Justification::centredLeft, false);
    stripRow (*current, strip, 0.9f);
    if (hasBefore)
        stripRow (*before, strip.translated (0.0f, 17.0f).withHeight (6.0f), 0.35f);

    // The shares in words, over the whole song, and against the pinned
    // before when there is one: "Drums 4 62% (was 70%)".
    if (lowEnd.empty())
    {
        g.setColour (juce::Colours::white.withAlpha (0.5f));
        g.drawText ("Mark 2-3 tracks LOW in the sidebar to compare them", below.withTrimmedTop (44).toFloat(), juce::Justification::centredLeft, false);
        return;
    }
    // One line a band, so how the bands are split between the lines reads at
    // once: the kick the sub, the bass the low, say.
    const auto all = std::numeric_limits<size_t>::max();
    auto pct = [] (double x) { return juce::String (juce::roundToInt (x * 100.0)) + "%"; };
    g.setFont (juce::FontOptions (13.0f));
    for (size_t b = 0; b < std::size (bandNames); ++b)
    {
        const auto now = shares (*current, lowEnd, master, b, 0, all);
        const auto was = hasBefore ? shares (*before, lowEnd, master, b, 0, all) : std::vector<double>();
        const auto dim = (int) b == band ? 1.0f : 0.6f;
        auto x = plot.getX();
        const auto textY = strip.getBottom() + 14.0f + 19.0f * (float) b;
        auto say = [&] (const juce::String& words, juce::Colour colour, float width)
        {
            g.setColour (colour.withMultipliedAlpha (dim));
            const auto w = std::max (width, juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), words) + 18.0f);
            g.drawText (words, juce::Rectangle<float> (x, textY, w, 18.0f), juce::Justification::centredLeft, false);
            x += w;
        };
        say (juce::String (bandNames[b]) + ((int) b == band ? "  <" : ""), juce::Colours::white.withAlpha (0.6f), 140.0f);
        for (size_t k = 0; k <= lowEnd.size(); ++k)
        {
            const auto isFight = k == lowEnd.size();
            auto words = (isFight ? juce::String ("contested") : lineName (lowEnd[k])) + " " + pct (now[k]);
            if (! was.empty() && juce::roundToInt (was[k] * 100.0) != juce::roundToInt (now[k] * 100.0))
                words << " (was " << pct (was[k]) << ")";
            say (words, isFight ? juce::Colour (0xffffd54f) : lineColour (lowEnd[k]), 170.0f);
        }
    }
}

void LabComponent::paintDynamics (juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto line = (size_t) selected;
    if (line >= current->level.size())
        return;
    const auto hasDry = line < dryLevel.size() && ! dryLevel[line].empty();

    // The upper part: the levels; the lower: after against before the effects.
    auto upper = area.removeFromTop (area.getHeight() * 62 / 100);
    auto top = loudestOf (current->level[line]);
    if (hasDry)
        top = std::max (top, loudestOf (dryLevel[line]));
    std::function<float (float)> yOf;
    const auto plot = panelFrame (g, upper, "DYNAMICS: " + lineName (selected).toUpperCase()
                                                + (hasDry ? "   (grey: before its effects, colour: after; faint: before the knob)" : ""),
                                  std::ceil (top / 6.0) * 6.0, 48.0, 12.0, yOf);
    g.saveState();
    g.reduceClipRegion (plot.toNearestInt());
    paintBars (g, plot, false);
    if (hasDry)
        drawCurve (g, plot, dryLevel[line], viewStart, viewEnd, yOf, juce::Colours::grey, 1.2f, false);
    if (before != nullptr && before != current && line < before->level.size())
        drawCurve (g, plot, before->level[line], viewStart, viewEnd, yOf, lineColour (selected), 1.0f, true);
    drawCurve (g, plot, current->level[line], viewStart, viewEnd, yOf, lineColour (selected), 1.6f, false);
    g.restoreState();

    if (! hasDry)
        return;
    // What the effects (and the fader) did: after minus before, where the
    // track sounds at all.
    auto difference = [this, line] (const Result& r)
    {
        std::vector<float> d (r.level[line].size(), nan);
        for (size_t i = 0; i < d.size() && i < dryLevel[line].size(); ++i)
            if (dryLevel[line][i] > -70.0f)
                d[i] = r.level[line][i] - dryLevel[line][i];
        return d;
    };
    std::function<float (float)> yDiff;
    const auto strip = panelFrame (g, area, "GAIN CHANGE BY ITS EFFECTS AND FADER (dB)", 12.0, 36.0, 12.0, yDiff);
    g.saveState();
    g.reduceClipRegion (strip.toNearestInt());
    paintBars (g, strip, true);
    if (before != nullptr && before != current && line < before->level.size())
        drawCurve (g, strip, difference (*before), viewStart, viewEnd, yDiff, lineColour (selected), 1.0f, true);
    drawCurve (g, strip, difference (*current), viewStart, viewEnd, yDiff, lineColour (selected), 1.4f, false);
    g.restoreState();
}

void LabComponent::paintRoll (juce::Graphics& g, juce::Rectangle<int> area) const
{
    area = area.reduced (plotRight, 4);
    g.setColour (juce::Colours::white.withAlpha (0.6f));
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.drawText ("PIANO ROLL OVER ITS SPECTRUM: " + lineName (selected).toUpperCase()
                    + "   (a note's ribbon: the track's level; outline: before the knob)",
                area.removeFromTop (22), juce::Justification::centredLeft, true);
    area.removeFromBottom (14);
    const auto plot = area.withTrimmedLeft (plotLeft - plotRight).toFloat();

    // The keys: the notes' and an octave around, or the middle of the piano.
    int low = 36, high = 96;
    if (! notes.empty())
    {
        low = 127;
        high = 0;
        for (const auto& n : notes)
        {
            low = std::min (low, n.key);
            high = std::max (high, n.key);
        }
        low = juce::jlimit (0, 115, low - 12);
        high = juce::jlimit (low + 24, 127, high + 12);
    }
    const auto keys = high - low + 1;
    const auto rowHeight = plot.getHeight() / (float) keys;
    auto rowY = [&] (int key) { return plot.getBottom() - rowHeight * (float) (key - low + 1); };

    g.setColour (juce::Colour (0xff17171a));
    g.fillRect (plot);
    if (spectrogram != nullptr && spectrogram->line == selected && spectrogram->frames > 0)
    {
        // The frames in view, the rows of the keys shown.
        const auto firstFrame = viewStart / spectrogram->hop, lastFrame = viewEnd / spectrogram->hop;
        const auto sx = juce::jlimit (0, spectrogram->frames - 1, (int) std::floor (firstFrame));
        const auto ex = juce::jlimit (sx + 1, spectrogram->frames, (int) std::ceil (lastFrame) + 1);
        const auto destX = timeToX ((double) sx * spectrogram->hop, plot);
        const auto destRight = timeToX ((double) ex * spectrogram->hop, plot);
        g.saveState();
        g.reduceClipRegion (plot.toNearestInt());
        g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality);
        // Dimmed, so the notes on it stand out.
        g.setOpacity (0.55f);
        g.drawImage (spectrogram->image, (int) destX, (int) plot.getY(), juce::jmax (1, (int) (destRight - destX)), (int) plot.getHeight(),
                     sx, 127 - high, ex - sx, keys);
        g.restoreState();
    }

    // Key names on the left, and a line at every C.
    g.setFont (juce::FontOptions (10.0f));
    for (int key = low; key <= high; ++key)
        if (key % 12 == 0)
        {
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawHorizontalLine ((int) rowY (key) + (int) rowHeight, plot.getX(), plot.getRight());
            g.setColour (juce::Colours::white.withAlpha (0.45f));
            g.drawText (juce::MidiMessage::getMidiNoteName (key, true, true, 3),
                        juce::Rectangle<float> ((float) area.getX(), rowY (key), 32.0f, rowHeight).withSizeKeepingCentre (32.0f, 12.0f),
                        juce::Justification::centredRight, false);
        }

    g.saveState();
    g.reduceClipRegion (plot.toNearestInt());
    paintBars (g, plot, false);

    // Each note, and on it a ribbon as thick as the track is loud (0 dB
    // fills its row, -60 dB is a hairline). The track's level, not
    // the note's: notes sounding together share it.
    const auto line = (size_t) selected;
    const auto colour = lineColour (selected);
    auto ribbon = [&] (const std::vector<float>& level, const Note& n, bool ghost)
    {
        const auto x0 = std::max (plot.getX(), timeToX (n.start, plot));
        const auto x1 = std::min (plot.getRight(), timeToX (n.end, plot));
        if (x1 <= x0)
            return;
        const auto centre = rowY (n.key) + rowHeight * 0.5f;
        juce::Path upperEdge, lowerEdge;
        auto first = true;
        for (auto x = x0; x <= x1; x += 1.0f)
        {
            const auto i = (size_t) std::max (0.0, xToTime (x) / curveHop);
            const auto db = i < level.size() && ! std::isnan (level[i]) ? level[i] : -200.0f;
            const auto half = 0.5f * rowHeight * juce::jlimit (0.06f, 1.0f, (db + 60.0f) / 60.0f);
            if (first)
            {
                upperEdge.startNewSubPath (x, centre - half);
                lowerEdge.startNewSubPath (x, centre + half);
            }
            else
            {
                upperEdge.lineTo (x, centre - half);
                lowerEdge.lineTo (x, centre + half);
            }
            first = false;
        }
        if (ghost)
        {
            g.setColour (juce::Colours::white.withAlpha (0.55f));
            g.strokePath (upperEdge, juce::PathStrokeType (1.0f));
            g.strokePath (lowerEdge, juce::PathStrokeType (1.0f));
            return;
        }
        // The two edges as one shape.
        juce::Path shape (upperEdge);
        juce::Path::Iterator it (lowerEdge);
        std::vector<juce::Point<float>> lowerPoints;
        while (it.next())
            lowerPoints.emplace_back (it.x1, it.y1);
        for (auto p = lowerPoints.rbegin(); p != lowerPoints.rend(); ++p)
            shape.lineTo (*p);
        shape.closeSubPath();
        g.setColour (colour.brighter (0.2f));
        g.fillPath (shape);
    };
    for (const auto& n : notes)
    {
        const auto x0 = timeToX (n.start, plot), x1 = timeToX (n.end, plot);
        if (x1 < plot.getX() || x0 > plot.getRight())
            continue;
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, rowY (n.key), x1, rowY (n.key) + rowHeight));
        g.setColour (colour.brighter (0.4f));
        g.drawRect (juce::Rectangle<float>::leftTopRightBottom (x0, rowY (n.key), x1, rowY (n.key) + rowHeight), 1.0f);
        if (line < current->level.size())
            ribbon (current->level[line], n, false);
        if (before != nullptr && before != current && line < before->level.size())
            ribbon (before->level[line], n, true);
    }
    g.restoreState();
    paintBars (g, plot.withHeight (plot.getHeight()), true);
}

void LabComponent::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));
    g.setColour (juce::Colour (0xff1c1c20));
    g.fillRect (getLocalBounds().removeFromLeft (sidebarWidth));

    g.setFont (juce::FontOptions (13.0f));
    g.setColour (juce::Colours::white.withAlpha (0.7f));
    g.drawText (file.getFileName() + "   " + status, getLocalBounds().withTrimmedLeft (sidebarWidth + 12).removeFromTop (36).withTrimmedRight (260),
                juce::Justification::centredLeft, true);

    if (current == nullptr || current->lines.empty())
        return;
    paintLow (g, lowPanel());
    paintDynamics (g, dynamicsPanel());
    if (showRoll)
        paintRoll (g, rollPanel());
}

void LabComponent::resized()
{
    sidebarView.setBounds (getLocalBounds().removeFromLeft (sidebarWidth).withTrimmedTop (8));
    auto top = getLocalBounds().removeFromTop (36);
    pinButton.setBounds (top.removeFromRight (140).reduced (6));
    rollToggle.setBounds (top.removeFromRight (110).reduced (6));
}

//==============================================================================
// The time axis: the wheel zooms, a drag scrolls; the band tabs.

void LabComponent::mouseDown (const juce::MouseEvent& e)
{
    const auto tabs = bandTabs();
    for (size_t b = 0; b < tabs.size(); ++b)
        if (tabs[b].contains (e.getPosition()))
        {
            band = (int) b;
            repaint();
            return;
        }
    dragFromX = e.position.x;
    dragViewStart = viewStart;
}

void LabComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (current == nullptr || ! mainArea().contains (e.getMouseDownPosition()))
        return;
    const auto length = (double) current->lines[0].left.size() / sampleRate;
    const auto span = viewEnd - viewStart;
    const auto width = (double) (mainArea().getWidth() - plotLeft - plotRight);
    viewStart = juce::jlimit (0.0, juce::jmax (0.0, length - span), dragViewStart - span * (double) (e.position.x - dragFromX) / width);
    viewEnd = viewStart + span;
    repaint();
}

void LabComponent::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (mainArea().contains (e.getPosition()))
        zoomAround (e.position.x, std::pow (2.0, (double) -wheel.deltaY * 2.0));
}

void LabComponent::mouseMagnify (const juce::MouseEvent& e, float scale)
{
    if (mainArea().contains (e.getPosition()) && scale > 0.0f)
        zoomAround (e.position.x, 1.0 / (double) scale);
}

} // namespace carve::lab
