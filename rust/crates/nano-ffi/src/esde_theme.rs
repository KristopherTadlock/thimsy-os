// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoEsdeTheme.cpp's calls.

use nano_core::esde_theme::{self, Capabilities, Capability, Loaded, Request};

/// What a load tells its caller: a line for the log.
const LOG: u32 = 1;
/// What the choice of a variant asks: whether the system has media of any of these types.
const HAS_MEDIA: u32 = 1;

crate::ffi! {
    fn nano_ffi_esde_theme_load(host; request: Request) -> Loaded {
        esde_theme::load(&request, host.stop_flag(), &mut |line| host.ask(LOG, line))
    }
    fn nano_ffi_esde_theme_capabilities(folder: &[u8]) -> Option<Capabilities> {
        esde_theme::read_capabilities(folder)
    }
    fn nano_ffi_esde_theme_variant_for_media(host; selected: &[u8], variants: Vec<Capability>) -> Vec<u8> {
        esde_theme::variant_for_media(selected, &variants, |types| host.ask(HAS_MEDIA, types))
    }
}
