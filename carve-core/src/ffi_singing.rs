//! A C interface to what the singers share (singing/), for carve-daw's
//! src/voice. Declared in include/carve_singing.h; keep the two in step.
//! Every function catches panics, and then answers as for nothing.

#![allow(clippy::not_unsafe_ptr_arg_deref)]

use std::ffi::{c_char, c_int};
use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::ffi_util::{fill, text};
use crate::singing::english::{self, Share};

/// Text, by where it is and how long.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveText {
    pub text: *const c_char,
    pub len: usize,
}

impl CarveText {
    /// # Safety
    /// It is as its maker says, for as long as what is returned.
    pub(crate) unsafe fn read<'a>(self) -> std::borrow::Cow<'a, str> {
        unsafe { text(self.text, self.len) }
    }
}

fn caught<T: Default>(f: impl FnOnce() -> T) -> T {
    catch_unwind(AssertUnwindSafe(f)).unwrap_or_default()
}

/// The pronouncing dictionary, kept where it is: it lives as long as the
/// process. The first one handed in stays.
#[unsafe(no_mangle)]
pub extern "C" fn carve_english_set_dictionary(dictionary: CarveText) {
    caught(|| {
        // SAFETY: the caller promises it is never freed.
        let bytes = unsafe { std::slice::from_raw_parts(dictionary.text.cast::<u8>(), dictionary.len) };
        if let Ok(text) = std::str::from_utf8(bytes) {
            english::set_dictionary(text);
        }
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_english_has_dictionary() -> bool {
    english::has_dictionary()
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_english_is_vowel(symbol: CarveText) -> bool {
    // SAFETY: as CarveText says.
    caught(|| english::is_vowel(&unsafe { symbol.read() }))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_english_is_symbol(symbol: CarveText) -> bool {
    // SAFETY: as CarveText says.
    caught(|| english::is_symbol(&unsafe { symbol.read() }))
}

#[unsafe(no_mangle)]
pub extern "C" fn carve_english_is_extender(lyric: CarveText) -> bool {
    // SAFETY: as CarveText says.
    caught(|| english::is_extender(&unsafe { lyric.read() }))
}

/// One sound of a lyric, as include/carve_singing.h lays it out.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CarveSymbol {
    pub name: [u8; 6],
    pub stress: i8,
    pub starts_word: bool,
}

/// The sounds a lyric sings into `out`: how many there are.
#[unsafe(no_mangle)]
pub extern "C" fn carve_english_pronounce(lyric: CarveText, out: *mut CarveSymbol, capacity: c_int) -> c_int {
    caught(|| {
        let mut symbols = Vec::new();
        // SAFETY: as CarveText says.
        for word in english::pronounce(&unsafe { lyric.read() }) {
            for (i, symbol) in word.iter().enumerate() {
                let mut name = [0; 6];
                // The last byte stays 0. No symbol is longer than three.
                for (to, from) in name[..5].iter_mut().zip(symbol.name.bytes()) {
                    *to = from;
                }
                symbols.push(CarveSymbol { name, stress: symbol.stress.map_or(-1, |s| s as i8), starts_word: i == 0 });
            }
        }
        // SAFETY: the caller has room for `capacity`.
        unsafe { fill(&symbols, out, capacity) }
    })
}

/// Words shared out over their notes: `count` lyrics, the syllables each has,
/// and room for as many shares.
#[unsafe(no_mangle)]
pub extern "C" fn carve_english_share_out(lyrics: *const CarveText, syllables: *const u32, count: c_int, out: *mut Share) {
    caught(|| {
        let n = usize::try_from(count).unwrap_or(0);
        if n == 0 || lyrics.is_null() || syllables.is_null() {
            return;
        }
        // SAFETY: the caller passes `count` of each.
        let (lyrics, syllables) = unsafe { (std::slice::from_raw_parts(lyrics, n), std::slice::from_raw_parts(syllables, n)) };
        let lyrics: Vec<_> = lyrics.iter().map(|l| unsafe { l.read() }).collect();
        let notes: Vec<_> = lyrics.iter().zip(syllables).map(|(l, s)| (l.as_ref(), *s as usize)).collect();
        // SAFETY: the caller has room for `count`.
        unsafe { fill(&english::share_out(&notes), out, count) };
    });
}
