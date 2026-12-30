// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoEsdePlatforms.h's calls.

use nano_core::esde_platforms;

crate::ffi! {
    /// The list with them.
    fn nano_ffi_esde_platforms_append(list: Vec<i32>, apps: bool, recent: bool) -> Vec<i32> {
        let mut list = list;
        esde_platforms::append(&mut list, apps, recent);
        list
    }
    fn nano_ffi_esde_platforms_step(list: Vec<i32>, selected: i32, step: i32, with_apps: bool) -> i32 {
        esde_platforms::step(&list, selected, step, with_apps)
    }
}
