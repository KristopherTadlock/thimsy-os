// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The devices: the panel, the power key, the backlight, the RTC's alarm and the kernel's uevents.

pub mod display;
pub mod keys;
pub mod power;
#[allow(unsafe_code)]
mod sys;
pub mod uevents;
