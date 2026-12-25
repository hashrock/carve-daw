//! Which layers are shown, by the marks PSDTool gives a layer's name a
//! meaning with (https://oov.github.io/psdtool/manual.html):
//!
//!   !name       always shown, even when it was saved hidden
//!   *name       one of the others marked so in its group, never two at once
//!   name:flipx  takes the place of `name` when the picture is turned over
//!               (:flipy, :flipxy), which here it never is
//!
//! The marks are ASCII, and a Shift_JIS name's other bytes are never taken
//! for one: the names need not be decoded for this.

use super::read::{Layer, Psd};

fn is_forced(layer: &Layer) -> bool {
    layer.name.starts_with(b"!") && !layer.name.starts_with(b"!?")
}

fn is_choice(layer: &Layer) -> bool {
    layer.name.starts_with(b"*")
}

/// The name of the one it takes the place of, when it is such a one.
fn turned_over(name: &[u8]) -> Option<&[u8]> {
    let mut rest = name;
    while let Some(shorter) = [&b":flipxy"[..], b":flipx", b":flipy"].iter().find_map(|end| rest.strip_suffix(*end)) {
        rest = shorter;
    }
    (rest.len() < name.len()).then_some(rest)
}

impl Psd {
    fn beside(&self, i: usize) -> impl Iterator<Item = usize> + '_ {
        let parent = self.layers[i].parent;
        // A group comes after what is in it, so this need look no further
        // back than the group before, but the files are small.
        self.layers.iter().enumerate().filter(move |(_, l)| l.parent == parent).map(|(i, _)| i)
    }

    /// As the file was saved, with the marks held to.
    pub fn shown_at_first(&self) -> Vec<bool> {
        let mut shown: Vec<bool> = self.layers.iter().map(|l| l.visible || is_forced(l)).collect();

        // Each group's names and its topmost choice, found in one walk: a
        // file can have thousands of layers in one group.
        let mut names = std::collections::HashSet::new();
        for layer in &self.layers {
            names.insert((layer.parent, layer.name.as_slice()));
        }
        let turned = |i: usize| {
            let layer = &self.layers[i];
            turned_over(&layer.name).is_some_and(|other| names.contains(&(layer.parent, other)))
        };
        let mut chosen = std::collections::HashSet::new();

        for (i, layer) in self.layers.iter().enumerate().rev() {
            if turned(i) {
                shown[i] = false;
            } else if is_choice(layer) && shown[i] {
                shown[i] = chosen.insert(layer.parent);
            }
        }
        // Saved with none of them shown: the topmost.
        for (i, layer) in self.layers.iter().enumerate().rev() {
            if is_choice(layer) && !turned(i) && chosen.insert(layer.parent) {
                shown[i] = true;
            }
        }
        shown
    }

    /// Shows one layer and the groups it is in, instead of what else could be
    /// there: the other choices, and for a layer without a mark every layer
    /// beside it that may be hidden -- the mouths of a file whose maker did
    /// not mark them are still one mouth.
    pub fn choose(&self, shown: &mut [bool], layer: usize) {
        if layer >= self.layers.len() || shown.len() != self.layers.len() {
            return;
        }
        let marked = is_choice(&self.layers[layer]);
        for other in self.beside(layer) {
            let l = &self.layers[other];
            if if marked { is_choice(l) } else { !is_forced(l) } {
                shown[other] = false;
            }
        }
        shown[layer] = true;

        let mut at = self.layers[layer].parent;
        while let Some(group) = at {
            if is_choice(&self.layers[group]) {
                for other in self.beside(group).filter(|&o| is_choice(&self.layers[o])) {
                    shown[other] = false;
                }
            }
            shown[group] = true;
            at = self.layers[group].parent;
        }
    }
}
