//! Photoshop files (.psd, .psb), as far as a character drawn in layers needs
//! them: the layers, which of them are shown, and what they look like put
//! together. For carve-daw's singing characters (src/visual/Portrait.h),
//! which open the files their artists hand out.
//!
//! Written here rather than taken from a crate: the ones there are either do
//! not put layers together as they ask to be, or bring twenty thousand lines
//! for the parts of the format nobody singing needs. What is read is what
//! PSDTool (https://oov.github.io/psdtool/), which these files are made for,
//! says it reads: 8-bit RGB, groups, masks, clipping and the blend modes.
//! Text, adjustment layers and effects are not drawn, only noted.
//!
//! The files come from anywhere, so nothing in one is believed: a length is
//! held to what there is of the file, and a layer's pixels are unpacked only
//! where they are on the canvas.

mod blend;
mod colour;
mod paint;
mod read;
mod show;
#[cfg(test)]
mod tests;

pub use colour::Profile;
pub use paint::Area;
pub use read::{Layer, Psd, unsupported};
