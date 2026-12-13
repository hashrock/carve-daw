#pragma once

#include <memory>

#include "model/SongModel.h"

namespace carve::sync
{

// The song's tempo map as the app's views need it: beats to seconds and back,
// and the tempo at a beat, in plain numbers. Built from the model alone
// (tempoSequenceOf in SongTempo.h, the same arithmetic carve-core plays by).
// What is behind it is SongTempo.cpp's business.
//
// A value: it reads the song when it is made, and a tempo edit after that
// needs a new one. Cheap enough to make per use.
class TempoMap
{
public:
    explicit TempoMap (const model::Song&);
    ~TempoMap();

    TempoMap (const TempoMap&) = delete;
    TempoMap& operator= (const TempoMap&) = delete;

    double secondsAt (double beat) const;
    double beatAt (double seconds) const;
    double bpmAt (double beat) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace carve::sync
