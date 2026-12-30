// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoEsdeSystemName.cpp's calls.

use nano_core::esde_system::{self, SystemCommand};

crate::ffi! {
    fn nano_ffi_esde_system_known(name: &[u8]) -> bool { esde_system::is_known(name) }
    fn nano_ffi_esde_system_full_name(name: &[u8]) -> &'static str { esde_system::full_name(name) }
    fn nano_ffi_esde_system_second_of(name: &[u8]) -> &[u8] {
        esde_system::second_of(name).unwrap_or_default()
    }
    fn nano_ffi_esde_system_canonical(folder: &[u8], short: &[u8]) -> Vec<u8> {
        esde_system::canonical(folder, short)
    }
    fn nano_ffi_esde_system_platform(folder: &[u8], short: &[u8]) -> Vec<u8> {
        esde_system::platform(folder, short)
    }
    fn nano_ffi_esde_system_played(folder: &[u8], short: &[u8]) -> Vec<u8> {
        esde_system::played(folder, short)
    }
    fn nano_ffi_esde_system_in_theme(folder: &[u8], short: &[u8]) -> Vec<u8> {
        esde_system::in_theme(folder, short)
    }
    fn nano_ffi_esde_system_art(folder: &[u8], short: &[u8]) -> Vec<u8> {
        esde_system::art(folder, short)
    }
    fn nano_ffi_esde_system_catalog_alias(name: &[u8]) -> &'static str {
        esde_system::catalog_alias(name)
    }
    fn nano_ffi_esde_system_is_catalog_platform(name: &[u8], id: &[u8]) -> bool {
        esde_system::is_catalog_platform(name, id)
    }
    fn nano_ffi_esde_system_commands(system: &[u8]) -> Vec<SystemCommand> {
        esde_system::commands(system)
    }
    /// Its extension, platform and theme.
    fn nano_ffi_esde_system_definition(system: &[u8]) -> Option<(&'static str, &'static str, &'static str)> {
        esde_system::definition(system)
    }
    fn nano_ffi_esde_system_emulator_key(is_core: bool, core: &[u8], package: &[u8]) -> Vec<u8> {
        esde_system::emulator_key(is_core, core, package)
    }
    fn nano_ffi_esde_system_label_for_key(system: &[u8], key: &[u8]) -> &'static str {
        esde_system::label_for_key(system, key)
    }
    fn nano_ffi_esde_system_default_label(system: &[u8]) -> &'static str {
        esde_system::default_label(system)
    }
    fn nano_ffi_esde_system_keys_for_label(system: &[u8], label: &[u8]) -> Vec<&'static str> {
        esde_system::keys_for_label(system, label)
    }
    fn nano_ffi_esde_gamelists_in_order(esde: Vec<Vec<u8>>, platform: Vec<u8>) -> Vec<Vec<u8>> {
        esde_system::gamelists_in_order(esde, platform)
    }
    fn nano_ffi_esde_path_in_gamelist(gamelist: &[u8], rom: &[u8]) -> Vec<u8> {
        esde_system::path_in_gamelist(gamelist, rom).to_vec()
    }
}
