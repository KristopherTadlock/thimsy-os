// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoAtomicFile.h's and nano/NanoSharedFiles.h's calls. Those that do something answer with the number of the
//! error, 0 for none; those that open a file with its descriptor, or that number below zero.

use std::os::fd::AsRawFd;

use nano_core::files::{self, NewFile, Places, Sync};
use nano_sys::errno::EINVAL;

use crate::bridge::{error_number, new_descriptor};

crate::ffi! {
    fn nano_ffi_atomic_write(path: &[u8], text: &[u8], mode: u32, sync: Sync) -> i32 {
        error_number(files::write_file(path, text, mode, sync))
    }
    fn nano_ffi_atomic_copy(from: &[u8], to: &[u8], mode: u32) -> i32 {
        error_number(files::copy_file(from, to, mode))
    }

    /// The file, and its name whether it could be made or not.
    fn nano_ffi_atomic_open_temp(path: &[u8]) -> (i32, Vec<u8>) {
        let (file, name) = files::open_temp(path);
        (new_descriptor(file), name)
    }

    fn nano_ffi_shared_is_private(places: Places, path: &[u8]) -> bool {
        places.is_private(path)
    }
    fn nano_ffi_shared_may_lead_to(places: Places, asked: &[u8], real: &[u8]) -> bool {
        places.may_lead_to(asked, real)
    }
    fn nano_ffi_shared_real_path(fd: i32) -> Vec<u8> {
        files::real_path(fd).unwrap_or_default()
    }
    fn nano_ffi_shared_open_folder(places: Places, folder: &[u8]) -> i32 {
        new_descriptor(places.open_folder(folder))
    }
    fn nano_ffi_shared_open_read(places: Places, path: &[u8]) -> i32 {
        new_descriptor(places.open_read(path))
    }
    fn nano_ffi_shared_folder_of(path: &[u8]) -> Vec<u8> {
        files::folder_of(path).to_vec()
    }
    fn nano_ffi_shared_create_new(places: Places, path: &[u8], mode: u32) -> i32 {
        new_descriptor(places.create_new(path, mode))
    }
    fn nano_ffi_shared_may_write_in(places: Places, folder: &[u8]) -> i32 {
        error_number(places.may_write_in(folder))
    }
    fn nano_ffi_shared_replace(places: Places, path: &[u8], text: &[u8], mode: u32, sync: bool, sync_folder: bool) -> i32 {
        error_number(places.replace(path, text, mode, sync, sync_folder))
    }
    fn nano_ffi_shared_copy(places: Places, from: &[u8], to: &[u8], mode: u32) -> i32 {
        error_number(places.copy(from, to, mode))
    }
    fn nano_ffi_shared_move(places: Places, from: &[u8], to: &[u8]) -> i32 {
        error_number(places.move_file(from, to))
    }

    new nano_ffi_new_file(places: Places, path: &[u8], mode: u32, suffix: &[u8]) -> Made {
        places.new_file(path, mode, suffix).map_err(|e| error_number(Err(e)))
    }
    /// The descriptor stays this object's: open until it is committed or dropped.
    on nano_ffi_new_file_fd(file: Made;) -> i32 {
        match file {
            Ok(file) => file.file().map_or_else(|e| -error_number(Err(e)), |f| f.as_raw_fd()),
            Err(error) => -*error,
        }
    }
    on nano_ffi_new_file_write(file: Made; data: &[u8]) -> i32 {
        file.as_mut().map_or(EINVAL, |file| error_number(file.write(data)))
    }
    on nano_ffi_new_file_commit(file: Made; sync: bool, sync_folder: bool) -> i32 {
        file.as_mut().map_or(EINVAL, |file| error_number(file.commit(sync, sync_folder)))
    }
    drop nano_ffi_new_file_free(Made);
}

/// One that could not be made has the number of the error in its place.
type Made = Result<NewFile, i32>;
