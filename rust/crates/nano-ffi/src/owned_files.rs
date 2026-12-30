// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoOwnedFiles.cpp's calls.

use nano_core::owned_files::{self, FileRecord, MigrationRecord};
use nano_core::sha256;

crate::ffi! {
    fn nano_ffi_owned_migration_done(path: &[u8], id: &[u8]) -> Option<bool> {
        owned_files::migration_done(path, id)
    }
    fn nano_ffi_owned_record_migration(path: &[u8], id: &[u8], files: Vec<&[u8]>, superseded: Vec<&[u8]>) -> bool {
        owned_files::record_migration(path, id, &files, &superseded)
    }
    fn nano_ffi_owned_migration_records(path: &[u8], prefix: &[u8]) -> Option<Vec<MigrationRecord>> {
        owned_files::migration_records(path, prefix)
    }
    fn nano_ffi_owned_file_record(path: &[u8], file: &[u8]) -> Option<FileRecord> {
        owned_files::file_record(path, file)
    }
    fn nano_ffi_owned_file_records(path: &[u8], owner: &[u8]) -> Vec<FileRecord> {
        owned_files::file_records(path, owner)
    }
    fn nano_ffi_owned_record_files(path: &[u8], records: Vec<FileRecord>) -> bool {
        owned_files::record_files(path, &records)
    }
    fn nano_ffi_owned_forget_file(path: &[u8], file: &[u8]) -> bool {
        owned_files::forget_file(path, file)
    }
    fn nano_ffi_owned_owns_text(path: &[u8], file: &[u8], text: &[u8]) -> bool {
        owned_files::owns_text(path, file, text)
    }
    fn nano_ffi_owned_sha256_hex(data: &[u8]) -> Vec<u8> {
        sha256::hex(data)
    }
}
