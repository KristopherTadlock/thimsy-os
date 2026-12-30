// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoEsdeFiles.h's calls.

use nano_core::esde_files::{self, FolderNames};

crate::ffi! {
    fn nano_ffi_esde_file_readable(is_file: bool, size: i64) -> bool {
        esde_files::is_readable(is_file, size)
    }
    fn nano_ffi_esde_file_read(path: &[u8]) -> Option<Vec<u8>> { esde_files::read_file(path) }
    fn nano_ffi_esde_folder_holds(path: &[u8]) -> bool { esde_files::folder_holds(path) }
    fn nano_ffi_esde_is_game_path(path: &[u8]) -> bool { esde_files::is_game_path(path) }

    new nano_ffi_esde_folder_names() -> FolderNames { FolderNames::default() }
    on nano_ffi_esde_folder_names_has(names: FolderNames; folder: &[u8], name: &[u8]) -> bool {
        names.has(folder, name)
    }
    drop nano_ffi_esde_folder_names_free(FolderNames);
}
