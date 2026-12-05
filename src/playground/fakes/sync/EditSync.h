#pragma once

// NOT EditSync. The UI playground's stand-in for src/sync/EditSync.h, which
// includes tracktion: visual/VisualRenderer.h includes it only for the name
// sync::Audition (a pointer parameter, null for Song mode), so the name is
// all there is here. Only carve-playground finds this file; see
// fakes/tracktion_engine/tracktion_engine.h.

namespace carve::sync
{
struct Audition;
}
