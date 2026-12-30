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
    dual_screen,
    factory_reset,
    fan,
    game_store,
    jack,
    launch,
    leds,
    pad_shell,
    perf,
    plug_wake,
    ports_image,
    programs,
    radios,
    safe_mode,
    shader_compile,
    shader_preload,
    shares,
    sleep_notice,
    sounds,
    storage_room,
    swap,
    syncthing,
    system_name,
    update,
    usb,
    volatile_storage,
    wired,
    wlan,
    write_buffer,
}

#[cfg(test)]
mod tests;
