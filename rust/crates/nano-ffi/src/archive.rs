// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoArchive.cpp's, nano/NanoArchiveMem.h's and nano/NanoZipCheck.h's calls. That .cpp has the libraries that
//! know the formats, and answers the questions here.

use std::os::fd::{IntoRawFd, OwnedFd};

use nano_core::archive::{
    self, Archive, Compressed, Ended, Extracted, Fault, Format, Library, Listed, Opened, Packer,
    Shown, Wanted, Watch, memory, zip_check,
};
use nano_core::files::Places;
use nano_core::wire::In;

use crate::bridge::Host;

/// The questions, as NanoArchive.cpp has them.
mod ask {
    pub const LIST: u32 = 1;
    pub const READ: u32 = 2;
    pub const TOTAL_KB: u32 = 3;
    pub const TOTAL: u32 = 4;
    pub const MOVED: u32 = 5;
    pub const ROOM: u32 = 6;
    pub const ZIP_OPEN: u32 = 7;
    pub const ZIP_BEGIN: u32 = 8;
    pub const ZIP_BYTES: u32 = 9;
    pub const ZIP_END: u32 = 10;
    pub const ZIP_FINISH: u32 = 11;
    pub const ZIP_CLOSE: u32 = 12;
    /// NanoZipCheck.h's only one.
    pub const READ_AT: u32 = 1;
}

/// NanoArchive.cpp, with what it has open for this call or object.
struct Cpp(Host);

impl Library for Cpp {
    fn list(&self, each: &mut dyn FnMut(Listed) -> bool) -> Result<Opened, Fault> {
        let mut each = |piece: &[u8]| {
            let mut entry = In::new(piece);
            let listed = entry.get();
            entry.end();
            each(listed)
        };
        let (ended, free_kb) = self
            .0
            .ask_with::<(Ended, Option<i64>)>(ask::LIST, (), &mut each);
        ended.0.map(|()| match free_kb {
            Some(free_kb) => Opened::Solid { free_kb },
            None => Opened::Streamed,
        })
    }

    fn read(&self, wanted: &Wanted, take: &mut dyn FnMut(&[u8]) -> bool) -> Result<(), Fault> {
        let about = (wanted.number, wanted.size, wanted.name, wanted.memory);
        self.0.ask_with::<Ended>(ask::READ, about, take).0
    }

    fn total_kb(&self) -> i64 {
        self.0.ask(ask::TOTAL_KB, ())
    }
}

impl Watch for Cpp {
    fn stopped(&self) -> bool {
        self.0.stopped()
    }
    fn total(&self, bytes: u64) {
        self.0.ask(ask::TOTAL, bytes)
    }
    fn moved(&self, bytes: u64) {
        self.0.ask(ask::MOVED, bytes)
    }
    fn room(&self, need: u64, free: u64) {
        self.0.ask(ask::ROOM, (need, free))
    }
}

impl Packer for Cpp {
    fn open(&self, file: OwnedFd) -> Option<i32> {
        self.0.ask(ask::ZIP_OPEN, file.into_raw_fd())
    }
    fn begin(&self, name: &[u8], folder: bool, modified: i64) -> Option<i32> {
        self.0.ask(ask::ZIP_BEGIN, (name, folder, modified))
    }
    fn bytes(&self, bytes: &[u8]) -> Option<i32> {
        self.0.ask(ask::ZIP_BYTES, bytes)
    }
    fn end(&self) -> Option<i32> {
        self.0.ask(ask::ZIP_END, ())
    }
    fn finish(&self) -> Option<i32> {
        self.0.ask(ask::ZIP_FINISH, ())
    }
    fn close(&self, keep: bool) -> Option<i32> {
        self.0.ask(ask::ZIP_CLOSE, keep)
    }
}

crate::ffi! {
    fn nano_ffi_archive_format_of_name(name: &[u8]) -> Format { Format::of_name(name) }
    fn nano_ffi_archive_format_of_start(start: &[u8]) -> Format { Format::of_start(start) }
    fn nano_ffi_archive_format_of_file(path: &[u8]) -> Format { Format::of_file(path) }

    /// The archive that the host has the library of.
    new nano_ffi_archive_open(host; format: Format) -> Tried { Archive::open(Cpp(host), format) }
    on nano_ffi_archive_list(archive: Tried;) -> (Ended, Vec<Shown>) {
        match archive {
            Ok(archive) => (Ended(Ok(())), archive.list()),
            Err(fault) => (Ended(Err(*fault)), Vec::new()),
        }
    }
    /// How it ended, and whether more free memory could help. The bytes stay with the C++, which decodes them.
    on nano_ffi_archive_read(archive: Tried; inner: &[u8], max_bytes: u64, max_block: u64) -> (Ended, bool) {
        let (result, low_memory) = match archive {
            Ok(archive) => archive.read_entry(inner, max_bytes, max_block),
            Err(fault) => (Err(*fault), false),
        };
        (Ended(result), low_memory)
    }
    drop nano_ffi_archive_close(Tried);

    fn nano_ffi_archive_extract(host; places: Places, format: Format, inner: &[u8], dest: &[u8], new_folder: bool)
        -> Extracted {
        archive::extract(Cpp(host), format, &Cpp(host), &places, inner, dest, new_folder)
    }
    fn nano_ffi_archive_compress(host; path: &[u8]) -> Compressed {
        archive::compress(&Cpp(host), &Cpp(host), path)
    }

    fn nano_ffi_archive_solid_block_cap(free_kb: i64) -> u64 { memory::solid_block_cap(free_kb) }
    fn nano_ffi_archive_read_block_cap(free_kb: i64) -> u64 { memory::read_block_cap(free_kb) }

    fn nano_ffi_zip_list_missing(host; file_bytes: u64) -> bool {
        zip_check::list_missing(file_bytes, |at, bytes| host.ask(ask::READ_AT, (at, bytes)))
    }
    fn nano_ffi_zip_file_list_missing(path: &[u8]) -> bool { zip_check::file_list_missing(path) }
}

/// One that could not be opened has the reason in its place.
type Tried = Result<Archive<Cpp>, Fault>;
