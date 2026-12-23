#pragma once

#include <functional>
#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

// Finding, among the voicebanks at hand, the one a project was written for.
//
// Neither UTAU nor OpenUtau gives a voicebank an id. A .ustx says where the
// singer was under its maker's Singers folder ("Hayane\Hayane_CVC"), and a
// .ust where on their disk ("C:\UTAU\voice\Hayane", "%VOICE%Hayane"): the
// folder's name is what the two machines have in common, and failing that the
// name the voicebank gives itself in its character.txt.
namespace carve::voice::singers
{

// A name as it is compared: without its case, the width of its letters and
// kana, the space around it, or whether its marks are characters of their own
// (as in names a Mac has unpacked).
juce::String folded (const juce::String& name);

// Where OpenUtau installs its singers unless told otherwise, whether or not
// it is there (its PathManager.cs). On Windows that is the installed one's
// folder: a portable copy keeps them beside itself, wherever that is.
juce::File openUtauFolder();

// Every folder that could be a voicebank, in or under `places`, the earlier
// place first and the nearer to it first: what has an oto.ini at most two
// levels down (Voicebank::load), except one that only holds other voicebanks.
// A place can be any folder the user has, so it looks no further than
// singers are kept, and stops after so many folders. `shouldStop` is asked
// between folders. On any thread.
std::vector<juce::File> findVoicebanks (const juce::Array<juce::File>& places,
                                        const std::function<bool()>& shouldStop = {});

// The voicebank for `singer`, a path as the files write it: the one whose
// folder has the name of its last part, or, when none has, whose
// character.txt does. Of several, the one with more of the path before that
// in common, then the first.
std::optional<juce::File> match (const juce::String& singer, const std::vector<juce::File>& voicebanks);

} // namespace carve::voice::singers
