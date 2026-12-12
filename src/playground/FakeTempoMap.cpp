// NOT the app's tempo map. The UI playground's stand-in for sync::TempoMap,
// whose real body (SongTempo.cpp) is built on tracktion's tempo sequence,
// which the playground does not link. The stories only turn a playhead's
// seconds into beats and back, so the song's base tempo, held constant, is
// enough; a tempo change in a story's song is ignored here.

#include "sync/TempoMap.h"

namespace carve::sync
{

struct TempoMap::Impl
{
    double bpm = 120.0;
};

TempoMap::TempoMap (const model::Song& song) : impl (std::make_unique<Impl> (Impl { song.getTempo() })) {}
TempoMap::~TempoMap() = default;

double TempoMap::secondsAt (double beat) const     { return beat * 60.0 / impl->bpm; }
double TempoMap::beatAt (double seconds) const     { return seconds * impl->bpm / 60.0; }
double TempoMap::bpmAt (double) const              { return impl->bpm; }

} // namespace carve::sync
