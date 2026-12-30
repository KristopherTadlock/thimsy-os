// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoAppFiles.cpp's calls. Those that change a text give it back.

use nano_core::app_files::{self, CardPlace, settings};
use nano_core::shared_prefs;

type Bytes = Vec<u8>;

/// `prefs` after `change`, and whether that worked.
fn changed(prefs: &[u8], change: impl FnOnce(&mut Bytes) -> bool) -> (bool, Bytes) {
    let mut prefs = prefs.to_vec();
    let done = change(&mut prefs);
    (done, prefs)
}

fn removed(prefs: &[u8], remove: impl FnOnce(&mut Bytes)) -> Bytes {
    let mut prefs = prefs.to_vec();
    remove(&mut prefs);
    prefs
}

crate::ffi! {
    fn nano_ffi_app_canon(path: &[u8]) -> Bytes {
        app_files::canon(path)
    }
    fn nano_ffi_app_on_share(path: &[u8], shares: Vec<&[u8]>) -> bool {
        app_files::on_share(path, &shares)
    }
    fn nano_ffi_app_lexical(path: &[u8], shares: Vec<&[u8]>) -> Bytes {
        app_files::lexical(path, &shares)
    }
    fn nano_ffi_app_too_broad(source: &[u8], esde_itself: bool) -> bool {
        app_files::too_broad(source, esde_itself)
    }
    fn nano_ffi_app_source_root(source: &[u8], package: &[u8], root: &[u8]) -> Bytes {
        app_files::source_root(source, package, root).unwrap_or_default()
    }
    fn nano_ffi_app_volume_of(path: &[u8], root: &[u8]) -> Bytes {
        app_files::volume_of(path, root)
    }
    fn nano_ffi_app_same_volume(a: &[u8], b: &[u8], root: &[u8]) -> bool {
        app_files::same_volume(a, b, root)
    }
    fn nano_ffi_app_card_place(from: &[u8], card: &[u8], root: &[u8]) -> CardPlace {
        app_files::card_place(from, card, root)
    }
    fn nano_ffi_app_is_private_folder(path: &[u8], card: &[u8], package: &[u8], root: &[u8]) -> bool {
        app_files::is_app_private_folder(path, card, package, root)
    }
    fn nano_ffi_app_azahar_move_parts(from: &[u8], to: &[u8]) -> Vec<(Bytes, Bytes)> {
        app_files::azahar_move_parts(from, to)
    }
    /// `top`: only those that are games at the top of the emulator's folder.
    fn nano_ffi_app_game_extensions(emulator: &[u8], top: bool) -> Vec<&'static str> {
        if top { app_files::top_game_extensions(emulator) } else { app_files::game_extensions(emulator) }.to_vec()
    }
    fn nano_ffi_app_seedless_saves_only(folder: &[u8]) -> bool {
        app_files::seedless_saves_only(folder)
    }
    fn nano_ffi_app_ppsspp_memstick_at(root: &[u8]) -> Bytes {
        app_files::ppsspp_memstick(root)
    }
    fn nano_ffi_app_flycast_home_at(root: &[u8]) -> (Bytes, Option<Bytes>) {
        app_files::flycast_home(root)
    }

    fn nano_ffi_prefs_string(prefs: &[u8], name: &[u8]) -> Bytes {
        shared_prefs::string(prefs, name)
    }
    fn nano_ffi_prefs_set_string(prefs: &[u8], name: &[u8], value: &[u8]) -> (bool, Bytes) {
        changed(prefs, |prefs| shared_prefs::set_string(prefs, name, value))
    }
    fn nano_ffi_prefs_remove_string(prefs: &[u8], name: &[u8]) -> Bytes {
        removed(prefs, |prefs| shared_prefs::remove_string(prefs, name))
    }
    fn nano_ffi_prefs_int(prefs: &[u8], name: &[u8], default: i32) -> i32 {
        shared_prefs::int(prefs, name, default)
    }
    fn nano_ffi_prefs_set_int(prefs: &[u8], name: &[u8], value: i32) -> (bool, Bytes) {
        changed(prefs, |prefs| shared_prefs::set_int(prefs, name, value))
    }
    fn nano_ffi_prefs_bool(prefs: &[u8], name: &[u8]) -> Option<bool> {
        shared_prefs::bool(prefs, name)
    }
    fn nano_ffi_prefs_set_bool(prefs: &[u8], name: &[u8], value: bool) -> (bool, Bytes) {
        changed(prefs, |prefs| shared_prefs::set_bool(prefs, name, value))
    }
    fn nano_ffi_prefs_remove_bool(prefs: &[u8], name: &[u8]) -> Bytes {
        removed(prefs, |prefs| shared_prefs::remove_bool(prefs, name))
    }

    fn nano_ffi_app_file_uri(path: &[u8]) -> Bytes {
        settings::file_uri(path)
    }
    fn nano_ffi_app_uri_decode(text: &[u8]) -> Bytes {
        settings::uri_decode(text)
    }
    fn nano_ffi_app_trim_dir(text: &[u8]) -> Bytes {
        settings::trim_dir(text)
    }
    fn nano_ffi_app_ini_key(line: &[u8], key: &[u8]) -> Option<Bytes> {
        settings::ini_key(line, key)
    }
    fn nano_ffi_app_flycast_home(prefs: &[u8]) -> Bytes {
        settings::flycast_home(prefs)
    }
    fn nano_ffi_app_mupen_data_dir(prefs: &[u8]) -> Option<Bytes> {
        settings::mupen_data_dir(prefs)
    }
    fn nano_ffi_app_armsx2_system_dir(prefs: &[u8]) -> (Bytes, bool) {
        settings::armsx2_system_dir(prefs)
    }
    fn nano_ffi_app_ppsspp_memstick(text: &[u8]) -> Option<Bytes> {
        settings::ppsspp_memstick(text)
    }
    fn nano_ffi_app_vita3k_pref_path(config: &[u8]) -> Bytes {
        settings::vita3k_pref_path(config)
    }
    fn nano_ffi_app_vita3k_set_pref_path(config: &[u8], folder: &[u8]) -> Bytes {
        settings::vita3k_set_pref_path(config, folder)
    }
    fn nano_ffi_app_scummvm_save_path(ini: &[u8]) -> Bytes {
        settings::scummvm_save_path(ini)
    }
    fn nano_ffi_app_scummvm_set_save_path(ini: &[u8], from: &[u8], folder: &[u8]) -> Bytes {
        settings::scummvm_set_save_path(ini, from, folder)
    }
    /// The folder and its address.
    fn nano_ffi_app_azahar_dir(prefs: &[u8]) -> (Bytes, Bytes) {
        settings::azahar_dir(prefs)
    }
    fn nano_ffi_app_tree_uri(volume: &[u8], folder: &[u8]) -> Bytes {
        settings::tree_uri(volume, folder)
    }
    /// The folder, the place's number and the folder's address.
    fn nano_ffi_app_seedless_save_dir(prefs: &[u8]) -> (Bytes, i32, Bytes) {
        settings::seedless_save_dir(prefs)
    }
    fn nano_ffi_app_flycast_rewrite(config: &[u8], moves: Vec<(&[u8], &[u8])>) -> Bytes {
        settings::flycast_rewrite(config, &moves)
    }
    fn nano_ffi_app_armsx2_rewrite_json(json: &[u8], from: &[u8], to: &[u8]) -> Bytes {
        settings::armsx2_rewrite_json(json, from, to)
    }
    fn nano_ffi_app_armsx2_rewrite_ini(ini: &[u8], from: &[u8], to: &[u8], bios: &[u8], resources_too: bool) -> Bytes {
        settings::armsx2_rewrite_ini(ini, from, to, bios, resources_too)
    }
}
