// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the session decides, apart from what it does. The cores never read a clock: every call that depends on time
//! takes `now` in milliseconds of CLOCK_MONOTONIC (the tests pass a clock of their own), and every core tells its next
//! deadline, so the loop knows how long it may sleep.

pub mod accounts;
pub mod audio_route;
pub mod bytes;
pub mod deferred_watch;
pub mod display_route;
pub mod dual_screen;
pub mod env;
pub mod gpu_env;
pub mod host;
pub mod input_codes;
pub mod input_nodes;
pub mod input_repeater;
pub mod key_machine;
pub mod late_drivers;
pub mod launch_again;
pub mod launch_end;
pub mod launch_views;
pub mod led_effects;
pub mod module;
pub mod nano_jail;
pub mod node_policy;
pub mod ports_image;
pub mod power_watch;
pub mod programs;
pub mod radio_verbs;
pub mod requests;
pub mod share_mounts;
pub mod sleep_plan;
pub mod supervisor;
pub mod usb_gadget;
pub mod usb_wifi;
pub mod volume_policy;

#[cfg(test)]
pub(crate) mod tests;

pub type Ms = i64;
/// Later than any time.
pub const NEVER: Ms = Ms::MAX;
