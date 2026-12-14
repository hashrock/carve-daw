//! What an instrument is told: the MIDI subset a Carve generator listens to,
//! already decoded. Offsets are samples from the start of the block.

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Event {
    /// `velocity` is 0..1, as JUCE's `getFloatVelocity` gives it (v / 127).
    NoteOn { note: u8, velocity: f32 },
    NoteOff { note: u8 },
    /// -1..1
    PitchBend(f32),
    /// Raw controller number and value (0..127). CC 64 is the sustain pedal.
    Controller { number: u8, value: u8 },
    AllNotesOff,
    /// The transport stopped or jumped (a stop, a seek), after the releases
    /// it sent: what the song set sounding that no release ends -- a
    /// singer's sung notes, which triggers start, not keys -- ends now.
    /// Keys played live carry on, as they do through a stop. Carve's own
    /// instruments hear it as `effects::HALT`; a plugin from elsewhere
    /// never does.
    Halt,
    /// MIDI the song carries as bytes (controllers, SysEx...), for
    /// instruments that take MIDI as it is: the host's (`hosted`). The others
    /// ignore it.
    Raw(RawMidi),
}

/// A view of MIDI bytes owned by the arrangement that scheduled the event,
/// which outlives every block the event is delivered in.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct RawMidi {
    ptr: *const u8,
    len: u32,
    /// Where it goes among events on the same sample (see `rank`).
    rank: u8,
    /// The key, for a note-on or a release.
    key: u8,
}

// SAFETY: a read-only view of bytes that are never written after scheduling;
// it travels with its arrangement.
unsafe impl Send for RawMidi {}
unsafe impl Sync for RawMidi {}

impl RawMidi {
    /// `bytes` must stay where they are, unchanged, for as long as the event
    /// can be delivered (the arrangement keeps them).
    pub(crate) fn new(bytes: &[u8]) -> RawMidi {
        let rank = match bytes {
            [0xf0, ..] => 3,
            [s, _, 0, ..] if s & 0xf0 == 0x90 => 0,
            [s, ..] if s & 0xf0 == 0x80 => 0,
            [s, ..] if s & 0xf0 == 0x90 => 2,
            _ => 1,
        };
        let key = if rank == 0 || rank == 2 { bytes.get(1).copied().unwrap_or(0) & 127 } else { 0 };
        RawMidi { ptr: bytes.as_ptr(), len: bytes.len() as u32, rank, key }
    }

    /// The message's bytes.
    pub(crate) fn bytes(&self) -> &[u8] {
        // SAFETY: `new`'s caller keeps the bytes where they are, unchanged,
        // for as long as the event can be seen.
        unsafe { std::slice::from_raw_parts(self.ptr, self.len as usize) }
    }

    pub fn as_ptr(&self) -> *const u8 {
        self.ptr
    }

    pub fn len(&self) -> usize {
        self.len as usize
    }

    /// Among events on one sample: 0 a release, 1 a controller or the
    /// like, 2 a note-on, 3 a SysEx -- the order the player sorts them in.
    pub fn rank(&self) -> u8 {
        self.rank
    }

    /// Some((true, key)) for a note-on, Some((false, key)) for a release.
    pub fn note(&self) -> Option<(bool, u8)> {
        match self.rank {
            0 => Some((false, self.key)),
            2 => Some((true, self.key)),
            _ => None,
        }
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct TimedEvent {
    pub offset: usize,
    pub event: Event,
}

impl Event {
    /// 0..127 velocity to the float an instrument sees. Kept identical to
    /// JUCE (`MidiMessage::getFloatVelocity`) so renders can be compared
    /// against the C++ kernels sample for sample.
    pub fn velocity_from_midi(v: u8) -> f32 {
        f32::from(v) * (1.0 / 127.0)
    }
}
