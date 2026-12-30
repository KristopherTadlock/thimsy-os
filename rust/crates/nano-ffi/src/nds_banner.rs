// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoNdsBanner.cpp's calls.

use nano_core::nds_banner::{self, Banner, Book, Icon, Job, Loaded, Log, News, No};

use crate::bridge::Host;

/// NanoNdsBanner.cpp, which writes a line to the log for question 1 (a warning) and 2.
struct Cpp(Host);

impl Log for Cpp {
    fn warning(&self, line: &[u8]) {
        self.0.ask(1, line)
    }
    fn debug(&self, line: &[u8]) {
        self.0.ask(2, line)
    }
}

crate::ffi! {
    /// The banner; None and whether the file could not be read, where there is none.
    fn nano_ffi_nds_banner_read(host; path: &[u8]) -> (Option<Banner>, bool) {
        match nds_banner::read(path, &Cpp(host)) {
            Ok(banner) => (Some(banner), false),
            Err(no) => (None, no == No::Unread),
        }
    }
    fn nano_ffi_nds_banner_load(host; dir: &[u8], job: Job) -> Loaded { nds_banner::load(dir, &job, &Cpp(host)) }

    new nano_ffi_nds_book_new() -> Book { Book::default() }
    drop nano_ffi_nds_book_free(Book);
    on nano_ffi_nds_book_look(book: Book; rom: &[u8], now_ms: i64) -> bool { book.look(rom, now_ms) }
    on nano_ffi_nds_book_icon(book: Book; rom: &[u8], now_ms: i64) -> (Icon, Vec<u8>, bool) { book.icon(rom, now_ms) }
    on nano_ffi_nds_book_next(book: Book;) -> Option<Job> { book.next_job() }
    on nano_ffi_nds_book_land(book: Book; rom: &[u8], got: Loaded, now_ms: i64) -> News { book.land(rom, got, now_ms) }
    on nano_ffi_nds_book_queued(book: Book;) -> bool { book.queued() }
    on nano_ffi_nds_book_title(book: Book; rom: &[u8]) -> Vec<u8> { book.title(rom).to_vec() }
    on nano_ffi_nds_book_take_stale(book: Book;) -> Vec<Vec<u8>> { book.take_stale() }
    on nano_ffi_nds_book_icons_held(book: Book;) -> usize { book.icons_held() }
}
