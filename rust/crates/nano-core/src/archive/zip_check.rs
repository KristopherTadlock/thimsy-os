// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Whether a zip would end the program in libziparchive: one that says it has files, in a list of no bytes
//! (nano/NanoZipCheck.h). Everything else, damaged or not, is left to the library.

use std::os::unix::fs::FileExt;

use nano_sys::dir::{self, O_NONBLOCK, O_RDONLY};

/// The record at a zip's end, without its comment, which can be 65535 bytes.
const END: usize = 22;
const TAIL: u64 = END as u64 + 65535;
/// Right before the end record: where the zip64 one is.
const LOCATOR: usize = 20;
const END64: usize = 56;
/// The least that one file takes in the list.
const LIST_RECORD: u64 = 46;

/// The number of `N` bytes at `at`; 0 past the end, which no caller asks for.
fn number<const N: usize>(bytes: &[u8], at: usize) -> u64 {
    let field = bytes.get(at..).and_then(|rest| rest.get(..N));
    field.map_or(0, |field| {
        field.iter().rev().fold(0, |v, &b| v << 8 | u64::from(b))
    })
}

/// Of a zip of so many bytes. `read_at(offset, size)` gives all of the bytes or None.
pub fn list_missing(file_bytes: u64, read_at: impl FnMut(u64, usize) -> Option<Vec<u8>>) -> bool {
    look(file_bytes, read_at).unwrap_or(false)
}

fn look(file_bytes: u64, mut read_at: impl FnMut(u64, usize) -> Option<Vec<u8>>) -> Option<bool> {
    if file_bytes < END as u64 {
        return None;
    }
    let tail_bytes = file_bytes.min(TAIL) as usize;
    let tail_at = file_bytes - tail_bytes as u64;
    let tail = read_at(tail_at, tail_bytes)?;
    // The last one in the file counts, also when it is in a comment.
    let at = tail
        .windows(END)
        .rposition(|r| r.starts_with(b"PK\x05\x06"))?;
    let end = &tail[at..];
    let (files_here, files) = (number::<2>(end, 8), number::<2>(end, 10));
    let list_bytes = number::<4>(end, 12);
    let in_zip64 = files_here == 0xFFFF
        || files == 0xFFFF
        || list_bytes == 0xFFFF_FFFF
        || number::<4>(end, 16) == 0xFFFF_FFFF
        || number::<2>(end, 20) == 0xFFFF;
    if !in_zip64 {
        return Some((files_here != 0 || files != 0) && list_bytes < LIST_RECORD);
    }
    let locator_at = (tail_at + at as u64).checked_sub(LOCATOR as u64)?;
    let locator = read_at(locator_at, LOCATOR)?;
    if !locator.starts_with(b"PK\x06\x07") {
        return None;
    }
    let end_at = number::<8>(&locator, 8);
    if end_at > file_bytes.checked_sub(END64 as u64)? {
        return None;
    }
    let end = read_at(end_at, END64)?;
    if !end.starts_with(b"PK\x06\x06") {
        return None;
    }
    let (files_here, files) = (number::<8>(&end, 24), number::<8>(&end, 32));
    Some((files_here != 0 || files != 0) && number::<8>(&end, 40) < LIST_RECORD)
}

/// The same of a file. False when it can't be read: the library then says what is wrong.
pub fn file_list_missing(path: &[u8]) -> bool {
    // Without waiting: a FIFO of that name must not hang the caller.
    let Ok(file) = dir::open(path, O_RDONLY | O_NONBLOCK, 0).map(std::fs::File::from) else {
        return false;
    };
    match file.metadata() {
        Ok(meta) if meta.is_file() => list_missing(meta.len(), |at, bytes| {
            let mut read = vec![0; bytes];
            file.read_exact_at(&mut read, at).ok().map(|()| read)
        }),
        _ => false,
    }
}
