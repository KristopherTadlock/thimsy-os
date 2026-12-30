// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoLibraryFile.h's and nano/NanoLibraryRead.h's calls.

use nano_core::library_file;
use nano_core::library_read::LibraryRead;

use crate::bridge::error_number;

crate::ffi! {
    fn nano_ffi_library_stamp(path: &[u8]) -> i64 {
        library_file::stamp(path)
    }
    /// The number of the error, 0 for none, and the new stamp; no stamp where the file is not the known one.
    fn nano_ffi_library_write(path: &[u8], text: &[u8], known: i64) -> (i32, Option<i64>) {
        library_file::write(path, text, known).map_or_else(|e| (error_number(Err(e)), None), |stamp| (0, stamp))
    }

    new nano_ffi_library_read() -> LibraryRead {
        LibraryRead::default()
    }
    on nano_ffi_library_read_scan_started(read: LibraryRead; drives_in: bool) -> () {
        read.scan_started(drives_in)
    }
    on nano_ffi_library_read_result_in(read: LibraryRead; again: bool) -> bool {
        read.result_in(again)
    }
    on nano_ffi_library_read_look_due(read: LibraryRead; now_ms: i64) -> bool {
        read.look_due(now_ms)
    }
    drop nano_ffi_library_read_free(LibraryRead);
}
