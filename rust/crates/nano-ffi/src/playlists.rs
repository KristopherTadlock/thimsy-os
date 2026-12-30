// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The calls of the lists of songs, stations and channels: nano/NanoM3u.h, nano/NanoM3uFile.h, nano/NanoStreamList.h, and
//! those of an address in them: nano/NanoHttpAddress.h, nano/NanoLogUrl.h.

use nano_core::files::Places;
use nano_core::http_address;
use nano_core::m3u::{self, Edit, Known, Listed, Merged, Playlist, StorageNames};
use nano_core::m3u_file::{self, Ask, Text};
use nano_core::stream_list::{self, Files, List, Outcome, Rules, Screen};

use crate::bridge::{Host, error_number};

/// What a playlist's write asks of C++.
impl Ask for Host {
    fn is_mounted(&mut self, folder: &[u8]) -> bool {
        self.ask(1, folder)
    }
    fn before_check(&mut self) {
        self.ask(2, ())
    }
}

/// Which links a list leaves out: none, video pages, or those that C++ names (question 4).
#[derive(Clone, Copy, PartialEq)]
enum Skip {
    None,
    VideoPages,
    Ask,
}
nano_core::wire_enum!(Skip { None = 0, VideoPages = 1, Ask = 2 });

impl Skip {
    fn skips(self, host: &Host, url: &[u8]) -> bool {
        match self {
            Skip::None => false,
            Skip::VideoPages => stream_list::is_video_page(url),
            Skip::Ask => host.ask(4, url),
        }
    }
}

struct Menu {
    host: Host,
    skip: Skip,
}

impl Screen for Menu {
    fn fetch(&mut self, url: &[u8], file: &[u8]) -> (bool, bool) {
        self.host.ask(1, (url, file))
    }
    fn show(&mut self, from: &[u8], list: List) {
        self.host.ask(2, (from, list))
    }
    fn quits(&mut self) -> bool {
        self.host.ask(3, ())
    }
    fn skips(&mut self, url: &[u8]) -> bool {
        self.skip.skips(&self.host, url)
    }
}

/// A group's title and the names of its parts.
type Named<'a> = (&'a [u8], Vec<&'a [u8]>);

crate::ffi! {
    fn nano_ffi_http_scheme_length(text: &[u8]) -> usize { http_address::scheme_length(text) }
    /// Whether it is an http(s) address, and the text with what cannot be asked escaped.
    fn nano_ffi_http_repair(text: &[u8]) -> (bool, Vec<u8>) {
        let mut text = text.to_vec();
        (http_address::repair(&mut text), text)
    }
    fn nano_ffi_log_url(address: &[u8]) -> Vec<u8> { http_address::for_log(address) }

    fn nano_ffi_m3u_clean_path(path: &[u8]) -> Vec<u8> { m3u::clean_path(path) }
    fn nano_ffi_m3u_storage_of(names: StorageNames, path: &[u8]) -> Vec<u8> { m3u::storage_of(&names, path).to_vec() }
    new nano_ffi_m3u_new(text: &[u8], path: &[u8], names: StorageNames) -> Playlist { Playlist::new(text, path, names) }
    drop nano_ffi_m3u_free(Playlist);
    on nano_ffi_m3u_entries(list: Playlist;) -> Vec<Vec<u8>> { list.entries() }
    on nano_ffi_m3u_apply(list: Playlist; edit: Edit) -> bool { list.apply(&edit) }
    on nano_ffi_m3u_apply_all(list: Playlist; edits: Vec<Edit>) -> Vec<Edit> { list.apply_all(&edits) }
    on nano_ffi_m3u_text(list: Playlist;) -> Vec<u8> { list.text() }
    fn nano_ffi_m3u_lay_over(files: Vec<Vec<u8>>, left: Vec<Edit>) -> Vec<Vec<u8>> {
        let mut files = files;
        m3u::lay_over(&mut files, &left);
        files
    }
    /// Each playlist after the scan: the place of a known one, or -1; of a found one, or -1; and of the known one whose
    /// changes a found one gets, or -1. And whether that is not just what the scan found.
    fn nano_ffi_m3u_merge_scan(
        now: Vec<Known>, found: Vec<&[u8]>, scan: u64, deleted: Vec<(&[u8], u64)>,
    ) -> (Vec<(i32, i32, i32)>, bool) {
        let (merged, differs) = m3u::merge_scan(&now, &found, scan, &deleted);
        let place = |i: usize| i as i32;
        let merged = merged.iter().map(|one| match *one {
            Merged::Known(i) => (place(i), -1, -1),
            Merged::Found(i, was) => (-1, place(i), was.map_or(-1, place)),
        });
        (merged.collect(), differs)
    }
    fn nano_ffi_m3u_in_card_folder(path: &[u8]) -> bool { m3u::in_card_folder(path) }
    fn nano_ffi_m3u_file_name_for(name: &[u8], most: usize) -> Vec<u8> { m3u::file_name_for(name, most) }
    fn nano_ffi_m3u_same_file_name(a: &[u8], b: &[u8]) -> bool { m3u::same_file_name(a, b) }
    /// For each playlist without a path: its name in the folder, or None when it goes.
    fn nano_ffi_m3u_names_in_folder(lists: Vec<Listed>, folder: &[u8], device: &[u8]) -> Vec<Option<Vec<u8>>> {
        m3u::names_in_folder(&lists, folder, device)
    }

    /// The number of the error, the text as far as it came, and where the file really is.
    fn nano_ffi_m3u_read_file(places: Places, path: &[u8]) -> (i32, Vec<u8>, Vec<u8>) {
        let mut text = Text::default();
        let error = error_number(m3u_file::read(&places, path, &mut text));
        (error, text.bytes, text.place)
    }
    fn nano_ffi_m3u_mode_without(was: u32, owner_kept: bool, group_kept: bool) -> u32 {
        m3u_file::mode_without(was, owner_kept, group_kept)
    }
    fn nano_ffi_m3u_is_mounted(folder: &[u8]) -> bool { m3u_file::is_mounted(folder) }
    /// The number of the error, and the changes the file cannot hold where it came to that. Asks C++: 1, whether a card is
    /// mounted at a folder; 2, nothing, before the last look at the old file.
    fn nano_ffi_m3u_write_edits(
        host; places: Places, names: StorageNames, path: &[u8], edits: Vec<Edit>,
    ) -> (i32, Option<Vec<Edit>>) {
        let (mut host, mut left) = (host, None);
        let result = m3u_file::write_edits(&places, &names, path, &edits, &mut left, &mut host);
        (error_number(result), left)
    }
    fn nano_ffi_m3u_remove_file(path: &[u8]) -> i32 { error_number(m3u_file::remove(path)) }

    fn nano_ffi_streams_trimmed(text: &[u8]) -> Vec<u8> { stream_list::trimmed(text).to_vec() }
    fn nano_ffi_streams_shortened(text: &[u8], most: usize) -> Vec<u8> { stream_list::shortened(text, most) }
    fn nano_ffi_streams_address(typed: &[u8], standard: &[u8]) -> Vec<u8> { stream_list::address(typed, standard) }
    fn nano_ffi_streams_on_site(url: &[u8], site: &[u8]) -> bool { stream_list::on_site(url, site) }
    fn nano_ffi_streams_is_video_page(url: &[u8]) -> bool { stream_list::is_video_page(url) }
    fn nano_ffi_streams_is_due(saved: i64, now: i64) -> bool { stream_list::is_due(saved, now) }
    fn nano_ffi_streams_attribute(line: &[u8], name: &[u8]) -> Vec<u8> { stream_list::attribute(line, name).to_vec() }
    fn nano_ffi_streams_name_of(line: &[u8]) -> Vec<u8> { stream_list::name_of(line).to_vec() }
    fn nano_ffi_streams_lead(name: &[u8], characters: usize) -> Vec<u8> { stream_list::lead(name, characters) }
    fn nano_ffi_streams_parse(host; text: &[u8], rules: Rules, skip: Skip) -> List {
        stream_list::parse(text, &rules, |url| skip.skips(&host, url))
    }
    fn nano_ffi_streams_read_list(host; path: &[u8], rules: Rules, skip: Skip) -> Option<List> {
        stream_list::read_list(path, &rules, |url| skip.skips(&host, url))
    }
    fn nano_ffi_streams_read_marker(path: &[u8]) -> Vec<u8> { stream_list::read_marker(path) }
    fn nano_ffi_streams_address_of(file: &[u8], value: &[u8]) -> Vec<u8> { stream_list::address_of(file, value) }
    fn nano_ffi_streams_address_to_ask(file: &[u8], value: &[u8], standard: &[u8]) -> Vec<u8> {
        stream_list::address_to_ask(file, value, standard)
    }
    /// Asks C++: 1, to store a value, and whether that worked.
    fn nano_ffi_streams_save_address(host; file: &[u8], old: &[u8], typed: &[u8]) -> bool {
        stream_list::save_address(file, old, typed, |value| host.ask(1, value))
    }
    fn nano_ffi_streams_row_text(address: &[u8]) -> Vec<u8> { stream_list::row_text(address) }
    /// Asks C++: 1, to download an address into a file (whether it is there, and whether something answered); 2, to show a
    /// list that came from an address; 3, whether the menu is going; 4, whether a link is left out.
    fn nano_ffi_streams_refresh(
        host; files: Files, rules: Rules, skip: Skip, url: &[u8], now: i64, on: &[u8],
    ) -> Outcome {
        stream_list::refresh(&files, &rules, url, now, on, &mut Menu { host, skip })
    }
    /// The group and the part, -1 for a group that is gone.
    fn nano_ffi_streams_place_of(groups: Vec<Named>, title: &[u8], part: &[u8], was: i32) -> (i32, i32) {
        stream_list::place_of(&groups, title, part, was).map_or((-1, -1), |(group, part)| (group as i32, part as i32))
    }
}
