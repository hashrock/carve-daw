#pragma once

#include "model/SongModel.h"

namespace carve::app
{

// The song a file being read on another thread is for: the one open when the
// reading began. It can take seconds, and another song can be opened
// meanwhile, which is not the place for it.
class ImportTarget
{
public:
    ImportTarget() = default;
    explicit ImportTarget (const model::Song& song) : state (song.state) {}

    // Whether `song` is that very song, however it has been edited since: not
    // another, nor the same file opened again.
    bool isStill (const model::Song& song) const  { return state.isValid() && state == song.state; }

private:
    juce::ValueTree state;
};

} // namespace carve::app
