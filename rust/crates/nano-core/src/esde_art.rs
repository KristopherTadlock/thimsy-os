// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The ES-DE theme engine's pictures (nano/NanoEsdeArt.h): which stay in graphics memory, and at which size one is made
//! that is drawn at a changing size. The textures themselves are the engine's.

use std::collections::HashMap;

pub const MAX_BYTES: usize = 128 << 20;

/// The pictures in graphics memory by their key: a theme's, the games' and the frames of an animation. Over the limit
/// the ones that were not drawn for the longest go, never one drawn in this frame or the last, so a screen that needs
/// more than the limit keeps all it draws. An animation goes after the pictures: they come back from the decode
/// workers, and it is decoded whole on the render thread.
#[derive(Default)]
pub struct Use {
    entries: HashMap<Vec<u8>, Entry>,
    bytes: usize,
    frame: u64,
    grown: bool,
}

struct Entry {
    bytes: usize,
    /// The last frame that drew it.
    frame: u64,
    animation: bool,
}

impl Use {
    /// A texture was made, or made again at another size; or all of an animation's.
    pub fn made(&mut self, key: &[u8], bytes: usize, animation: bool) {
        self.forget(key);
        let entry = Entry {
            bytes,
            frame: self.frame,
            animation,
        };
        self.entries.insert(key.to_vec(), entry);
        self.bytes = self.bytes.saturating_add(bytes);
        self.grown = true;
    }

    pub fn drawn(&mut self, key: &[u8]) {
        if let Some(entry) = self.entries.get_mut(key) {
            entry.frame = self.frame;
        }
    }

    pub fn forget(&mut self, key: &[u8]) {
        if let Some(entry) = self.entries.remove(key) {
            self.bytes = self.bytes.saturating_sub(entry.bytes);
        }
    }

    pub fn clear(&mut self) {
        self.entries.clear();
        self.bytes = 0;
        self.grown = false;
    }

    /// A new frame begins.
    pub fn next_frame(&mut self) {
        self.frame += 1;
    }

    /// The keys whose textures are to go, already forgotten here. Only after a texture was made: what one screen drew
    /// over the limit is still there after a menu was open over it. Down to three quarters of the limit, so that not
    /// every new picture sends one away. Animations go only down to the limit, and the one drawn last before those on
    /// the screen stays, or a step back and forth would decode it each time.
    pub fn over(&mut self) -> Vec<Vec<u8>> {
        let grown = std::mem::take(&mut self.grown);
        if !grown || self.bytes <= MAX_BYTES {
            return Vec::new();
        }
        let old = |animation: bool| {
            let mut old: Vec<(u64, Vec<u8>)> = self
                .entries
                .iter()
                .filter(|(_, one)| one.animation == animation && one.frame + 1 < self.frame)
                .map(|(key, one)| (one.frame, key.clone()))
                .collect();
            old.sort();
            old
        };
        let (pictures, mut animations) = (old(false), old(true));
        animations.pop();

        let mut out = Vec::new();
        for (old, down_to) in [(pictures, MAX_BYTES / 4 * 3), (animations, MAX_BYTES)] {
            for (_, key) in old {
                if self.bytes <= down_to {
                    break;
                }
                self.forget(&key);
                out.push(key);
            }
        }
        out
    }

    pub fn bytes(&self) -> usize {
        self.bytes
    }

    pub fn count(&self) -> usize {
        self.entries.len()
    }
}

/// The scale to make a picture at that is drawn at `now`, on its way between two scales that it rests at: one of the
/// two, so it is made twice and no more, and at rest it is made at the very size it is drawn. On the way it is the
/// larger one drawn smaller, but never at less than half its size, where a texture without mipmaps shimmers.
pub fn resting_scale(now: f32, a: f32, b: f32) -> f32 {
    let (low, high) = (a.min(b), a.max(b));
    if now <= low + 0.001 || now * 2.0 < high {
        low
    } else {
        high
    }
}

/// The size of a picture that is fitted into a box, its shape kept.
pub fn fit(width: i32, height: i32, box_width: i32, box_height: i32) -> (i32, i32) {
    if width < 1 || height < 1 {
        return (0, 0);
    }
    let (width, height) = (width as f32, height as f32);
    let scale = (box_width as f32 / width).min(box_height as f32 / height);
    let scaled = |size: f32| ((size * scale + 0.5) as i32).max(1);
    (scaled(width), scaled(height))
}

/// Whether a picture `width` wide stands in better than one `best` wide (0: none yet) for one that is still being made
/// at `wanted`: the smallest that is large enough, else the largest.
pub fn stands_in_better(width: i32, best: i32, wanted: i32) -> bool {
    if best <= 0 {
        true
    } else if width >= wanted {
        best < wanted || width < best
    } else {
        best < wanted && width > best
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_picture_drawn_long_ago_goes_first_and_one_on_the_screen_never() {
        let mut art = Use::default();
        for (i, key) in [b"a", b"b", b"c"].iter().enumerate() {
            art.next_frame();
            art.made(key.as_slice(), MAX_BYTES / 2 + i, false);
        }
        assert_eq!(art.over(), [b"a"]);
        assert_eq!(art.over(), [b""; 0], "nothing was made since");
        art.made(b"d", 1, false);
        assert_eq!(art.over(), [b""; 0], "the last frame's and this one's");
        assert_eq!((art.count(), art.bytes()), (3, MAX_BYTES + 4));
    }

    #[test]
    fn a_picture_that_is_made_again_counts_once() {
        let mut art = Use::default();
        art.made(b"a", 10, false);
        art.made(b"a", 4, false);
        assert_eq!((art.count(), art.bytes()), (1, 4));
        art.forget(b"none");
        art.clear();
        assert_eq!((art.count(), art.bytes()), (0, 0));
    }

    #[test]
    fn a_size_fits_its_box_whatever_the_numbers() {
        assert_eq!(fit(200, 100, 100, 100), (100, 50));
        assert_eq!(fit(1, i32::MAX, i32::MAX, 1), (1, 1));
        assert_eq!(fit(0, 5, 10, 10), (0, 0));
        assert_eq!(fit(5, 5, -10, 10), (1, 1));
    }
}
