// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The session's modules (core/module.rs says what one is and how it joins). Each is a file here with a line in
//! `modules!` below, which is the whole of its registration.

use crate::core::module::Module;

/// `mod name;` for each, and a function that makes them all.
macro_rules! modules {
    ($($name:ident),* $(,)?) => {
        $(pub mod $name;)*

        /// Every module, in the order of their names.
        pub fn all() -> Vec<Box<dyn Module>> {
            vec![$($name::make()),*]
        }
    };
}

modules! {
    accel,
    audio_card,
    battery,
    boot_end,
    bt_sleep,
    card_notice,
    charge,
    clock,
    debug,
    display_route,
    doze,
    factory_reset,
    fan,
    jack,
    leds,
    pad_shell,
    perf,
    plug_wake,
    radios,
    safe_mode,
    sleep_notice,
    sounds,
    system_name,
    wired,
    wlan,
}

#[cfg(test)]
mod tests;
