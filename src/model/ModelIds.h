#pragma once

#include <juce_data_structures/juce_data_structures.h>

// ValueTree schema:
//
// SONG {name, tempo, loopStart, loopEnd, loopOn, panLaw, videoShape,
//       transportMode}
// ├─ RETURNS                                shared effect busses. A generator
// │  └─ RETURN {id, name, busNumber,        sends into a bus by number; the
// │             volumeDb, mute}             return track carries the shared
// │     └─ EFFECTS / EFFECT {...}           effects (reverb etc.)
// ├─ GROUPS                                 sub-mix busses. A generator names
// │  └─ GROUP {id, name, volumeDb, pan,     one of these with `groupId` and
// │            mute, solo}                  its output goes there instead of
// │     └─ EFFECTS / EFFECT {...}           straight to the master, so the
// │                                         group's fader and effects apply to
// │                                         everything in it at once.
// ├─ MASTER {volumeDb}                      the mix bus: its fader and the
// │  ├─ EFFECTS                            effects across the whole mix. Same
// │  │  └─ EFFECT {...}                    EFFECT nodes a generator carries.
// │  └─ MASTERING                          the mastering chain: after the
// │     └─ EFFECTS / EFFECT {...}          master's own effects, heard only in
// │                                         mastering mode and always rendered
// │                                         into a mixdown. Absent = empty.
// ├─ TEMPOS                                 changes after the first; the song's
// │  └─ TEMPO {start, bpm}                  own "tempo" is what plays until the
// │                                         first one. Absent = one tempo.
// ├─ TIMESIGS
// │  └─ TIMESIG {start, numerator, denominator}   absent = 4/4 throughout
// ├─ GENERATORS
// │  └─ GENERATOR {id, name, type, volumeDb, pan, mute, solo, groupId}
// │     │                          type: "internal-synth" | "drum-synth" | "gabber-kick" | "plugin" | "sampler"
// │     │                                | "drum-sampler" | "soundfont" | "utau" | "vocal-model" | "break" | "audio"
// │     │                                | "visual-sampler" | "visual-piano-roll" | "visual-spectrum"
// │     │                                | "visual-text" | "visual-colour" | "visual-portrait"
// │     │                                  quickVideo: "roll" | "portrait" | "background" on the
// │     │                                  rows the Quick Video window made (QuickVideo.h)
// │     │                                  mixer properties are optional; see
// │     │                                  Generator for their defaults
// │     ├─ PLUGIN {desc, state}             desc: PluginDescription XML, state: base64 blob
// │     ├─ INSTRUMENT                        for the three internal instruments: holds the
// │     │  └─ PLUGIN {...}                   the plugin's own state tree, as an effect does
// │     ├─ SOUNDS                           sampler and soundfont types only
// │     │  └─ SOUND {id, name, file, relPath, rootNote, minNote, maxNote, gainDb, pan, length,
// │     │             start, span}
// │     │        start/span: the stretch of the file the sound is (seconds;
// │     │        span 0 = to the end of the file), as for a break slice sent
// │     │        to a drum pad. length is how much of that stretch plays.
// │     │        file: absolute path to the sample. relPath: the same file
// │     │        relative to the .carve's folder, rewritten on every save.
// │     │        Loading prefers relPath when it resolves to a file that
// │     │        exists, so a song moved with its samples plays elsewhere.
// │     │        Everything but the paths is optional; see SamplerSound for
// │     │        the defaults (whole keyboard, root C3, unity gain).
// │     │        A "soundfont" generator has exactly one SOUND, its .sf2,
// │     │        with the preset it plays in `bank` and `program` (both
// │     │        optional, 0 = the first piano of a GM font).
// │     │        A "utau" generator has exactly one SOUND too: its voicebank,
// │     │        whose `file` is the voicebank's folder rather than a file.
// │     │        Its voice settings are on the GENERATOR itself, so they
// │     │        survive a change of voicebank: voiceGender, voiceBreath,
// │     │        voiceBrightness, voiceModulation, voiceNormalize, voiceGain, and how it moves between
// │     │        and within notes: voiceVibrato, voiceVibratoRate,
// │     │        voicePortamento, voiceSnap, voiceOvershoot, voiceScoop (see VoiceStyle). Each is stored only when
// │     │        it differs from its default. voiceColour: which of the
// │     │        voicebank's voice colours sings (Generator::getVoiceColour),
// │     │        absent = the bank's own voice.
// │     │        A "visual-sampler" generator keeps no SOUNDs: its pictures
// │     │        are VISUALCLIPs on the playlist, each naming its own file.
// │     ├─ SLICES                           "break" generators only
// │     │  └─ SLICE {start}                 seconds into the loop (its one SOUND).
// │     │        Kept in order. Slice i plays from its start up to the next
// │     │        one's (the last to the end of the file) on note 36 + i.
// │     │        The GENERATOR carries breakBars (how many bars the loop is,
// │     │        for its tempo) and breakRepitch (play the whole loop faster
// │     │        or slower with the song's tempo, pitch and all). Both are
// │     │        optional; see Generator::getBreakBars.
// │     ├─ AUTOMATION
// │     │  └─ AUTOCURVE {target, param}     target: "volume" | "pan" |
// │     │     └─ PT {beat, value, curve}    "instrument" | an effect id.
// │     │           beat: position in beats. value: the parameter's own
// │     │           value (fader position for volume, -1..1 for pan).
// │     │           curve: -1..1 bend, tracktion's own convention
// │     ├─ MODIFIERS
// │     │  └─ MODIFIER {id, kind, rate, rateType, depth, wave, syncType,
// │     │     │         bipolar, phase, offset}      kind: "lfo" for now
// │     │     └─ ASSIGN {target, param, amount}      same target addressing
// │     │                                            as AUTOCURVE
// │     ├─ SENDS
// │     │  └─ SEND {returnId, gainDb}       at most one per return
// │     ├─ EFFECTS
// │     │  └─ EFFECT {id, type, desc, state, enabled, sidechainSource, duckSource}
// │     │        sidechainSource: id of the generator whose audio feeds the
// │     │        effect's sidechain input (compressor). Absent = none.
// │     │        duckSource: the same for what an EQ's bands duck under.
// │     │        type: one of Carve's plugins' xmlTypeName, or "plugin"
// │     │        for an external one (then desc/state describe it)
// │     └─ PATTERNS
// │        └─ PATTERN {id, name, lengthBeats}
// │           │        A generator holds as many as the user makes, in the
// │           │        order the pattern picker lists them. Songs written
// │           │        before patterns were named carry a `slot` property
// │           │        too; Song::fromXml drops it.
// │           ├─ CTRL {kind, beat, value}   a controller curve's points, kept in
// │           │        beat order per kind. kind: "bend" (value -1..1, the
// │           │        pitch wheel) | "mod" (0..1, the mod wheel, CC 1) |
// │           │        "pitch" (-12..12 semitones: a singer's pitch
// │           │        drawn away from the one it would sing, never MIDI).
// │           │        Nothing before a kind's first point (the wheel at
// │           │        rest), a straight line between points, the last
// │           │        value held after the last. Absent = no curve.
// │           └─ NOTE {start, length, pitch, velocity, lyric, play, retrig, buzz, buzzRamp,
// │                    tune, rollDyn, rollStep, tech}   times in beats
// │                    lyric: what a singing ("utau", "vocal-model") generator sings on
// │                    the note -- a kana, or a voicebank alias. Optional;
// │                    absent is the generator's default (see Note::getDefaultLyric)
// │                    play: how a "break" generator plays the slice --
// │                    "reverse" | "stop" | "fadein" | "fadeout" | "buzz",
// │                    absent = forward. buzz: the MIDI note a buzz sounds
// │                    (absent = 48), buzzRamp: speed up into it from a
// │                    sixteenth roll. tune: -12..12 semitones, absent = 0.
// │                    rollDyn: "cresc" | "decresc", absent = flat.
// │                    rollStep: semitones each restart of a roll adds to
// │                    the tune, -12..12, absent = 0.
// │                    tech: how an "electric-bass" generator gets to the
// │                    note -- "pluck" | "hammer" | "slide", absent = as the
// │                    generator's own setting says for overlapping notes.
// │                    slideLen: how long before the note's beat a slide
// │                    into it leaves the note before, in beats; absent =
// │                    a sixteenth (Note::defaultSlideLength).
// │                    slideOut: slide off the end of the note into nothing,
// │                    over this many beats; negative down, positive up;
// │                    absent = none.
// │                    retrig: restart the slice every 1/retrig of a beat,
// │                    absent = once. Both optional, both carried by any
// │                    generator (see Note::getPlayMode)
// │                    singVib, singPorta, singCons, singPre, singOvl: how a
// │                    "utau" generator sings the note, as offsets from the
// │                    voice and the oto.ini (see Note::SingParam); absent = 0
// │                    singColour: the voice colour it sings the note in, by
// │                    name; "" is the voicebank's own voice, absent = the
// │                    generator's voiceColour
// ├─ PLAYLIST
// │  ├─ CLIP {generatorId, patternId, start, length, transpose, offset}
// │  │                               length, transpose and offset (the beats
// │  │                               of the pattern's start left out) are
// │  │                               per-placement and optional; see
// │  │                               PlaylistClip
// │  ├─ VISUALCLIP {id, generatorId, file, relPath, start, length,
// │  │              visualEffect, visualInterval, amount, opacity,
// │  │              playMode, rate}
// │  │                               a picture (PNG, JPEG or GIF; a flipbook
// │  │                               is a GIF) shown on a visual sampler's
// │  │                               row for a stretch of the song: start and
// │  │                               length in beats. The rest is how it looks,
// │  │                               each stored only once it differs from its
// │  │                               default: visualEffect (none | shake |
// │  │                               bounce | zoom | flash | spin | strobe |
// │  │                               wobble), amount (0..1; 0.5), opacity
// │  │                               (0..1; 1), visualInterval (bar | 1/2 |
// │  │                               1/4 | 1/8; 1/4, a strobe's 1/8),
// │  │                               playMode (loop | once |
// │  │                               pingpong; loop), rate ("1/16", "1/8",
// │  │                               "1/4" of a beat, "8fps", "12fps", or
// │  │                               "source" for a GIF's own timing; "1/8").
// │  │                               On a visual-piano-roll, -spectrum or
// │  │                               -text row it has no file, and instead:
// │  │                               visualPosition, visualSize (0..1 of the
// │  │                               frame), visualTint (a name in
// │  │                               VisualLook::Tint), visualSource (a
// │  │                               generator's id: one part alone),
// │  │                               visualBeats (how many the roll shows),
// │  │                               visualStyle (bars | mirror | line),
// │  │                               visualText, visualAlign (left | centre
// │  │                               | right), visualFont (a family's name
// │  │                               alone, as the device has it; none for
// │  │                               the usual one), visualWeight (100..900,
// │  │                               as CSS counts them; 700), visualOutline
// │  │                               and visualShadow (0..1; 0.5 and 0: a
// │  │                               text's), visualLyrics (false: a roll
// │  │                               without its words), visualColour (what a
// │  │                               visual-colour row is, "ffrrggbb").
// │  │                               A picture may have visualFit ("fill":
// │  │                               the frame filled, the rest cut off).
// │  │                               A visual-text's and a visual-portrait's
// │  │                               may have visualAcross (0..1 of the
// │  │                               frame's width, 0.5 for not moved), and
// │  │                               a portrait's visualPosition is as much
// │  │                               down from where it stands. It names
// │  │                               its character without being it:
// │  │                               portraitHash (the file's SHA-256),
// │  │                               portraitBytes, portraitPath (in the
// │  │                               zip), portraitFile, portraitName.
// │  │                               See VisualClip and VisualLook
// │  └─ AUDIOCLIP {id, generatorId, file, relPath, start, length, offset}
// │                                  start is in beats; length and offset are in
// │                                  SECONDS -- see AudioClip for why
// │                                  a file placed on an "audio" generator's
// │                                  row. Its own node type rather than a CLIP
// │                                  with a file: it names no pattern, carries
// │                                  no transpose, and needs an explicit
// │                                  length, so every consumer of CLIP would
// │                                  have had to special-case it anyway.
// │                                  offset is how far into the source the
// │                                  placement begins, in seconds like its
// │                                  length. file/relPath work exactly as
// │                                  SOUND's do -- see FileRef.
// │                                  id names the placement, as every
// │                                  placement's does.
// └─ AUTOMATION (M6)

namespace carve::model::ids
{

#define CARVE_DECLARE_ID(name) inline const juce::Identifier name { #name };

CARVE_DECLARE_ID (SONG)
CARVE_DECLARE_ID (GENERATORS)
CARVE_DECLARE_ID (GENERATOR)
CARVE_DECLARE_ID (PATTERNS)
CARVE_DECLARE_ID (PATTERN)
CARVE_DECLARE_ID (NOTE)
CARVE_DECLARE_ID (CTRL)
CARVE_DECLARE_ID (PLUGIN)
CARVE_DECLARE_ID (INSTRUMENT)
CARVE_DECLARE_ID (SOUNDS)
CARVE_DECLARE_ID (SOUND)
CARVE_DECLARE_ID (EFFECTS)
CARVE_DECLARE_ID (EFFECT)
CARVE_DECLARE_ID (PLAYLIST)
CARVE_DECLARE_ID (CLIP)
CARVE_DECLARE_ID (AUDIOCLIP)
CARVE_DECLARE_ID (VISUALCLIP)
CARVE_DECLARE_ID (RETURNS)
CARVE_DECLARE_ID (RETURN)
CARVE_DECLARE_ID (GROUPS)
CARVE_DECLARE_ID (GROUP)
CARVE_DECLARE_ID (AUTOCURVE)
CARVE_DECLARE_ID (PT)
CARVE_DECLARE_ID (MODIFIERS)
CARVE_DECLARE_ID (MODIFIER)
CARVE_DECLARE_ID (ASSIGN)
CARVE_DECLARE_ID (SENDS)
CARVE_DECLARE_ID (SEND)
CARVE_DECLARE_ID (MASTER)
CARVE_DECLARE_ID (MASTERING)
CARVE_DECLARE_ID (TEMPOS)
CARVE_DECLARE_ID (TEMPO)
CARVE_DECLARE_ID (TIMESIGS)
CARVE_DECLARE_ID (TIMESIG)
CARVE_DECLARE_ID (AUTOMATION)
CARVE_DECLARE_ID (SLICES)
CARVE_DECLARE_ID (SLICE)

CARVE_DECLARE_ID (id)
CARVE_DECLARE_ID (name)
CARVE_DECLARE_ID (tempo)
CARVE_DECLARE_ID (panLaw)
CARVE_DECLARE_ID (videoShape)
CARVE_DECLARE_ID (bpm)
CARVE_DECLARE_ID (numerator)
CARVE_DECLARE_ID (denominator)
CARVE_DECLARE_ID (type)
CARVE_DECLARE_ID (lengthBeats)
CARVE_DECLARE_ID (start)
CARVE_DECLARE_ID (length)
CARVE_DECLARE_ID (pitch)
CARVE_DECLARE_ID (velocity)
CARVE_DECLARE_ID (generatorId)
CARVE_DECLARE_ID (patternId)
CARVE_DECLARE_ID (desc)
CARVE_DECLARE_ID (state)
CARVE_DECLARE_ID (transpose)
CARVE_DECLARE_ID (enabled)
CARVE_DECLARE_ID (sidechainSource)
CARVE_DECLARE_ID (duckSource)
CARVE_DECLARE_ID (returnId)
CARVE_DECLARE_ID (groupId)
CARVE_DECLARE_ID (target)
CARVE_DECLARE_ID (kind)
CARVE_DECLARE_ID (rate)
CARVE_DECLARE_ID (rateType)
CARVE_DECLARE_ID (depth)
CARVE_DECLARE_ID (wave)
CARVE_DECLARE_ID (syncType)
CARVE_DECLARE_ID (bipolar)
CARVE_DECLARE_ID (phase)
CARVE_DECLARE_ID (offset)
CARVE_DECLARE_ID (span)
CARVE_DECLARE_ID (amount)
CARVE_DECLARE_ID (param)
CARVE_DECLARE_ID (beat)
CARVE_DECLARE_ID (value)
CARVE_DECLARE_ID (curve)
CARVE_DECLARE_ID (busNumber)
CARVE_DECLARE_ID (gainDb)
CARVE_DECLARE_ID (loopStart)
CARVE_DECLARE_ID (loopEnd)
CARVE_DECLARE_ID (loopOn)
CARVE_DECLARE_ID (transportMode)
CARVE_DECLARE_ID (volumeDb)
CARVE_DECLARE_ID (pan)
CARVE_DECLARE_ID (mute)
CARVE_DECLARE_ID (solo)
CARVE_DECLARE_ID (file)
CARVE_DECLARE_ID (relPath)
CARVE_DECLARE_ID (rootNote)
CARVE_DECLARE_ID (bank)
CARVE_DECLARE_ID (program)
CARVE_DECLARE_ID (lyric)
CARVE_DECLARE_ID (voiceGender)
CARVE_DECLARE_ID (voiceBreath)
CARVE_DECLARE_ID (voiceBrightness)
CARVE_DECLARE_ID (voiceModulation)
CARVE_DECLARE_ID (voiceNormalize)
CARVE_DECLARE_ID (voiceGain)
CARVE_DECLARE_ID (voiceVibrato)
CARVE_DECLARE_ID (voiceVibratoRate)
CARVE_DECLARE_ID (voicePortamento)
CARVE_DECLARE_ID (voiceSnap)
CARVE_DECLARE_ID (voiceOvershoot)
CARVE_DECLARE_ID (voiceScoop)
CARVE_DECLARE_ID (voiceColour)
CARVE_DECLARE_ID (minNote)
CARVE_DECLARE_ID (maxNote)
CARVE_DECLARE_ID (breakBars)
CARVE_DECLARE_ID (breakRepitch)
CARVE_DECLARE_ID (play)
CARVE_DECLARE_ID (retrig)
CARVE_DECLARE_ID (buzz)
CARVE_DECLARE_ID (buzzRamp)
CARVE_DECLARE_ID (tune)
CARVE_DECLARE_ID (rollDyn)
CARVE_DECLARE_ID (rollStep)
CARVE_DECLARE_ID (tech)
CARVE_DECLARE_ID (slideLen)
CARVE_DECLARE_ID (slideOut)
CARVE_DECLARE_ID (singVib)
CARVE_DECLARE_ID (singPorta)
CARVE_DECLARE_ID (singCons)
CARVE_DECLARE_ID (singPre)
CARVE_DECLARE_ID (singOvl)
CARVE_DECLARE_ID (singColour)
CARVE_DECLARE_ID (matchLevel)
CARVE_DECLARE_ID (visualEffect)
CARVE_DECLARE_ID (visualInterval)
CARVE_DECLARE_ID (visualPosition)
CARVE_DECLARE_ID (visualSize)
CARVE_DECLARE_ID (visualTint)
CARVE_DECLARE_ID (visualSource)
CARVE_DECLARE_ID (visualBeats)
CARVE_DECLARE_ID (visualStyle)
CARVE_DECLARE_ID (visualText)
CARVE_DECLARE_ID (visualFont)
CARVE_DECLARE_ID (visualWeight)
CARVE_DECLARE_ID (visualOutline)
CARVE_DECLARE_ID (visualShadow)
CARVE_DECLARE_ID (visualAlign)
CARVE_DECLARE_ID (visualLyrics)
CARVE_DECLARE_ID (visualColour)
CARVE_DECLARE_ID (visualFit)
CARVE_DECLARE_ID (quickVideo)
CARVE_DECLARE_ID (visualAcross)
CARVE_DECLARE_ID (portraitHash)
CARVE_DECLARE_ID (portraitBytes)
CARVE_DECLARE_ID (portraitPath)
CARVE_DECLARE_ID (portraitFile)
CARVE_DECLARE_ID (portraitName)
CARVE_DECLARE_ID (opacity)
CARVE_DECLARE_ID (playMode)

#undef CARVE_DECLARE_ID

} // namespace carve::model::ids
