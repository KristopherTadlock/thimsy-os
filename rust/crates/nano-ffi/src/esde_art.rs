// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoEsdeArt.h's calls.

use nano_core::esde_art::{self, Use};

crate::ffi! {
    new nano_ffi_esde_art_use() -> Use { Use::default() }
    on nano_ffi_esde_art_use_made(art: Use; key: &[u8], bytes: usize, animation: bool) -> () {
        art.made(key, bytes, animation)
    }
    on nano_ffi_esde_art_use_drawn(art: Use; key: &[u8]) -> () { art.drawn(key) }
    on nano_ffi_esde_art_use_forget(art: Use; key: &[u8]) -> () { art.forget(key) }
    on nano_ffi_esde_art_use_clear(art: Use;) -> () { art.clear() }
    on nano_ffi_esde_art_use_frame(art: Use;) -> () { art.next_frame() }
    on nano_ffi_esde_art_use_over(art: Use;) -> Vec<Vec<u8>> { art.over() }
    /// Their bytes, and how many there are.
    on nano_ffi_esde_art_use_size(art: Use;) -> (usize, usize) { (art.bytes(), art.count()) }
    drop nano_ffi_esde_art_use_free(Use);

    fn nano_ffi_esde_art_resting_scale(now: f32, a: f32, b: f32) -> f32 {
        esde_art::resting_scale(now, a, b)
    }
    fn nano_ffi_esde_art_fit(width: i32, height: i32, box_width: i32, box_height: i32) -> (i32, i32) {
        esde_art::fit(width, height, box_width, box_height)
    }
    fn nano_ffi_esde_art_stands_in_better(width: i32, best: i32, wanted: i32) -> bool {
        esde_art::stands_in_better(width, best, wanted)
    }
}
