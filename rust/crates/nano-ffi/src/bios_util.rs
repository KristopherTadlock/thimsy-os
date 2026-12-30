// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoBiosUtil.cpp's calls. Those that do something answer with the number of the error, 0 for none.

use std::os::fd::AsFd;

use nano_core::bios_util::app_file::{self, AppFolder, Calls, How};
use nano_core::bios_util::owner::{self, Maker, Owner};
use nano_core::bios_util::{self as util, ini};
use nano_sys::dir;

use crate::bridge::{Host, error_number, new_descriptor};

type Bytes = Vec<u8>;

/// What a call asks of the C++ (NanoBiosUtil.cpp): to log a line, and to run restorecon on a path, whether that worked.
const WARN: u32 = 1;
const RESTORE_LABEL: u32 = 2;

crate::ffi! {
    fn nano_ffi_bios_lower(text: &[u8]) -> Bytes {
        text.to_ascii_lowercase()
    }
    fn nano_ffi_bios_base_name(path: &[u8]) -> Bytes {
        util::base_name(path).to_vec()
    }
    fn nano_ffi_bios_dir_name(path: &[u8]) -> Bytes {
        util::dir_name(path).to_vec()
    }
    fn nano_ffi_bios_exists(path: &[u8]) -> bool {
        util::exists(path)
    }
    fn nano_ffi_bios_is_dir(path: &[u8]) -> bool {
        util::is_dir(path)
    }
    fn nano_ffi_bios_app_view(path: &[u8]) -> Bytes {
        util::app_view(path)
    }
    fn nano_ffi_bios_raw_view(path: &[u8]) -> Bytes {
        util::raw_view(path)
    }
    fn nano_ffi_bios_canonical(path: &[u8]) -> Bytes {
        util::canonical(path)
    }
    fn nano_ffi_bios_is_inside(path: &[u8], folder: &[u8]) -> bool {
        util::is_inside(path, folder)
    }
    fn nano_ffi_bios_is_safe(path: &[u8]) -> bool {
        util::is_safe(path)
    }
    fn nano_ffi_bios_is_in_system(path: &[u8]) -> bool {
        util::is_in_system(path)
    }
    fn nano_ffi_bios_part_after(path: &[u8], prefix: &[u8]) -> Bytes {
        util::part_after(path, prefix).to_vec()
    }
    fn nano_ffi_bios_round_up(n: u64, block: u64) -> u64 {
        util::round_up(n, block)
    }
    fn nano_ffi_bios_admit(admitted: u64, n: u64, spare: u64, available: u64) -> Option<u64> {
        util::admit(admitted, n, spare, available)
    }
    fn nano_ffi_bios_is_card_move_folder(path: &[u8]) -> bool {
        util::is_card_move_folder(path)
    }
    fn nano_ffi_bios_through_move_links(path: &[u8], root: &[u8]) -> Bytes {
        util::through_move_links(path, root)
    }

    fn nano_ffi_bios_owner_for(path: &[u8], package: &[u8], root: &[u8]) -> Owner {
        owner::owner_for(path, package, root)
    }
    fn nano_ffi_bios_set_plain_roots(roots: Vec<Vec<u8>>) -> () {
        owner::set_plain_roots(roots)
    }
    fn nano_ffi_bios_packages(path: &[u8]) -> Option<Vec<(Bytes, u32)>> {
        util::packages(path)
    }

    /// The folder (nanoffi::opened).
    fn nano_ffi_bios_open_dir(path: &[u8]) -> i32 {
        new_descriptor(util::open_dir(path))
    }
    /// The same, making what is missing of it for the app `package`, whose user is `user` where that is known. And the
    /// topmost folder that was made: `top`, where that has one already.
    fn nano_ffi_bios_make_dir(host; path: &[u8], package: &[u8], user: Option<u32>, root: &[u8], top: Bytes) -> (i32, Bytes) {
        let mut top = top;
        let folder = Maker { package, user, root, warn: &warn(host) }.open_dir(path, &mut top);
        (new_descriptor(folder), top)
    }
    fn nano_ffi_bios_remove(path: &[u8], folder: bool) -> () {
        util::remove(path, folder)
    }
    fn nano_ffi_bios_copy_new(
        host;
        from: &[u8],
        to: &[u8],
        package: &[u8],
        user: Option<u32>,
        root: &[u8],
        top: Bytes,
    ) -> (i32, Bytes) {
        let mut top = top;
        let maker = Maker { package, user, root, warn: &warn(host) };
        (error_number(maker.copy(from, to, host.stop_flag(), &mut top)), top)
    }
    fn nano_ffi_bios_write_new(
        host;
        data: &[u8],
        to: &[u8],
        package: &[u8],
        user: Option<u32>,
        root: &[u8],
        top: Bytes,
    ) -> (i32, Bytes) {
        let mut top = top;
        let maker = Maker { package, user, root, warn: &warn(host) };
        (error_number(maker.write(data, to, host.stop_flag(), &mut top)), top)
    }

    fn nano_ffi_ini_main_get(ini: &[u8], key: &[u8]) -> Bytes {
        ini::main_get(ini, key)
    }
    fn nano_ffi_ini_main_set(ini: &[u8], key: &[u8], value: &[u8]) -> Bytes {
        ini::main_set(ini, key, value)
    }
    fn nano_ffi_ini_plain_get(ini: &[u8], key: &[u8]) -> Bytes {
        ini::plain_get(ini, key)
    }
    fn nano_ffi_ini_plain_set(ini: &[u8], key: &[u8], value: &[u8]) -> Bytes {
        ini::plain_set(ini, key, value)
    }

    /// Whether it is in an app's folder that can be trusted, and that app's user; None: it is in none.
    fn nano_ffi_app_file_owner(path: &[u8], root: &[u8]) -> Option<(bool, u32)> {
        match app_file::app_folder(path, root) {
            AppFolder::None => None,
            AppFolder::Untrusted => Some((false, 0)),
            AppFolder::Of(user) => Some((true, user)),
        }
    }
    fn nano_ffi_app_file_read(path: &[u8], root: &[u8]) -> Option<Bytes> {
        app_file::read(path, root)
    }
    fn nano_ffi_app_file_read_prefs(path: &[u8], root: &[u8]) -> Option<Bytes> {
        app_file::read_prefs(path, root)
    }
    fn nano_ffi_app_file_is_backup_there(path: &[u8]) -> bool {
        app_file::is_backup_there(path)
    }
    fn nano_ffi_app_file_write(host; path: &[u8], text: &[u8], root: &[u8], create: bool) -> bool {
        let calls = Calls {
            warn: &|line| host.ask(WARN, line),
            restore_label: &|path| host.ask(RESTORE_LABEL, path),
        };
        let how = if create { How::Create } else { How::Replace };
        app_file::write(path, text, root, how, calls).is_some()
    }
    fn nano_ffi_app_file_move_if_free(folder: i32, from: &[u8], to: &[u8]) -> i32 {
        error_number(dir::same_as(folder).and_then(|folder| app_file::move_if_free(folder.as_fd(), from, to)))
    }
}

fn warn(host: Host) -> impl Fn(&str) {
    move |line| host.ask(WARN, line)
}
