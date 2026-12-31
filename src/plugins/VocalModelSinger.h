#pragma once

#include <map>
#include <memory>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>

#include "LiveShared.h"
#include "VocalModelKernel.h"

namespace carve::plugins
{

// The modelled singer's preparing (VocalModelPlugin.h says why a sung note is
// prepared ahead): a part's notes in, per note an id and how far ahead of the
// note its trigger goes. The plans go into the kernel's Shared, the one kept
// for the generator's model id (LiveShared), and the singer is kept there
// itself (forKey), so carve-core and the instrument's window reach it with
// the song alone. The knobs a plan reads (the folds, the expression, the
// speed) and the live lyric come from the plugin's tree in the song
// (setState).
class VocalModelSinger final : public std::enable_shared_from_this<VocalModelSinger>,
                               private juce::Timer
{
public:
    using K = VocalModelKernel;
    using Plan = K::Plan;

    explicit VocalModelSinger (std::shared_ptr<K::Shared>);
    ~VocalModelSinger() override;

    // The singer of the plugin `key` names (LiveShared::instrumentKey), made
    // now if there is none, writing into the Shared kept for that key.
    static std::shared_ptr<VocalModelSinger> forKey (const juce::String& key);

    // The plugin's PLUGIN tree, the knobs and the live lyric read from it.
    void setState (juce::ValueTree pluginState);

    // Modelled Voice (EN): the lyrics are English words rather than kana.
    void setEnglish (bool);
    bool isEnglish() const  { return english; }

    // How far ahead of each note its trigger goes, and the trigger itself.
    struct Prepared
    {
        int id = -1;            // -1: nothing to sing (the lyric reads as nothing)
        double leadSec = 0.0;
    };

    // One pass of the sync over this generator's parts: begin, prepare each
    // part (a clip's notes, or one repeat of them, and the pitch drawn over them), end. Parts not prepared in
    // a pass are let go of a little later.
    void beginPreparing();
    std::vector<Prepared> preparePart (const juce::String& partKey, const std::vector<voice::vocal::PartNote>& notes,
                                       const std::vector<voice::vocal::Bend>& drawn = {});
    void endPreparing();

    K::Shared& getShared() noexcept  { return *shared; }

private:
    static constexpr int maxPlans = K::maxPlans;

    // The breath and the expression are planned with the folds' size and the
    // expression knob as they were when a note was prepared; the timer
    // notices either moving, and plans the song again.
    void timerCallback() override;
    void replanAll();
    double currentCenter() const;
    float knob (size_t index) const;
    void retire (std::shared_ptr<const Plan>);
    void markUnwanted (int id, double now);
    void setLiveLyric (const juce::String&);

    std::shared_ptr<K::Shared> shared;
    juce::ValueTree state;
    bool english = false;

    struct Slot
    {
        juce::String key;                  // partKey:index
        std::shared_ptr<const Plan> plan;
        double unwantedSinceMs = 0.0;      // 0 while in the song
    };

    struct Part
    {
        std::vector<voice::vocal::PartNote> notes;
        std::vector<voice::vocal::Bend> drawn;
        std::vector<int> ids;
        juce::uint32 generation = 0;
    };

    std::map<juce::String, int> idsByKey;
    std::map<int, Slot> slots;
    std::map<juce::String, Part> parts;
    int nextId = 0;
    juce::uint32 generation = 0;
    double plannedCenter = 0.0, plannedStrength = 1.0, plannedSpeed = 1.0;
    std::vector<std::pair<std::shared_ptr<const Plan>, double>> retired;
    juce::String parsedLiveLyric;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalModelSinger)
};

} // namespace carve::plugins
