// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The text of an .m3u or .m3u8 playlist: what it lists, and the player's changes to it (nano/NanoM3u.h). The file is the
//! player's, and other programs may read it, so a change touches only the entry it is about: comments, entries Nano does
//! not show (a file that is missing, a stream), the way paths are written, line ends and the byte order mark stay. No
//! file is opened here ([`crate::m3u_file`] does that).

use crate::bytes;
use crate::bytes::find;
use crate::scan;

const BYTE_ORDER_MARK: &[u8] = b"\xef\xbb\xbf";
/// The folder of the playlists made in Nano, on a card. Everything in it is a playlist, also one whose songs are all on
/// another device (LIBRARY-FORMAT.md 4.22).
pub const CARD_FOLDER: &[u8] = b"Thimsy/playlists/";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Change {
    Add,
    Remove,
    Move,
    /// A playlist made in Nano, whose file is not there yet ([`crate::m3u_file`] makes it); no change else.
    Make,
}
crate::wire_enum!(Change { Add = 0, Remove = 1, Move = 2, Make = 3 });

/// One change to a playlist, by full path. Making one again that is in the file already changes nothing.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Edit {
    pub change: Change,
    pub file: Vec<u8>,
    /// Move: the entry it changes places with.
    pub other: Vec<u8>,
    /// Move: -1, `file` comes before `other`; 1, after it.
    pub direction: i32,
    /// The caller's count of its changes.
    pub number: u64,
}
crate::wire_struct!(Edit {
    change,
    file,
    other,
    direction,
    number
});

/// The names of the storage that a path can be on (platform/seams/StorageNames.h), each with its last slash.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct StorageNames {
    pub internal: Vec<Vec<u8>>,
    /// Cards, as the apps see them and as they are mounted raw.
    pub volumes: Vec<u8>,
    pub volumes_raw: Vec<u8>,
}
crate::wire_struct!(StorageNames {
    internal,
    volumes,
    volumes_raw
});

/// A path without "//", "/./" and "/../", as the library names its files.
pub fn clean_path(path: &[u8]) -> Vec<u8> {
    let mut parts: Vec<&[u8]> = Vec::new();
    for part in path.split(|&c| c == b'/') {
        match part {
            b".." => {
                parts.pop();
            }
            b"" | b"." => {}
            part => parts.push(part),
        }
    }
    if parts.is_empty() {
        return b"/".to_vec();
    }
    parts
        .iter()
        .flat_map(|part| [b"/", *part])
        .flatten()
        .copied()
        .collect()
}

/// The folder of a full path, with its last slash.
pub fn folder_of(path: &[u8]) -> &[u8] {
    &path[..path.iter().rposition(|&c| c == b'/').map_or(0, |i| i + 1)]
}

/// The card, drive, share or internal storage a full path is on: paths within one may be relative.
pub fn storage_of<'a>(names: &'a StorageNames, path: &'a [u8]) -> &'a [u8] {
    if let Some(internal) = names.internal.iter().find(|name| path.starts_with(name)) {
        return internal;
    }
    // A card is <volumes><id>. What is mounted raw, cards and shares, is a folder in one of the folders of the first
    // one's parent. Anywhere else the first folder counts.
    let raw = names.volumes_raw.get(1..).unwrap_or_default();
    let raw = raw.iter().position(|&c| c == b'/').map_or(0, |i| i + 2);
    let parts = if path.starts_with(&names.volumes_raw[..raw]) {
        3
    } else if path.starts_with(&names.volumes) {
        2
    } else {
        1
    };
    let mut slashes = path.iter().enumerate().skip(1).filter(|(_, c)| **c == b'/');
    &path[..slashes.nth(parts - 1).map_or(path.len(), |(at, _)| at)]
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct Line {
    text: Vec<u8>,
    end: Vec<u8>,
}

fn trimmed(line: &[u8]) -> &[u8] {
    bytes::trim(line, b" \t\r")
}

fn is_stream(entry: &[u8]) -> bool {
    find(entry, b"://").is_some()
}

impl Line {
    fn is_entry(&self) -> bool {
        is_entry(&self.text)
    }

    /// One that says something about the next entry, and goes where that goes.
    fn is_about(&self) -> bool {
        let text = trimmed(&self.text);
        text.starts_with(b"#EXTINF") || text.starts_with(b"#EXTVLCOPT")
    }
}

fn is_entry(line: &[u8]) -> bool {
    !matches!(trimmed(line).first(), None | Some(b'#'))
}

#[derive(Clone, Copy)]
enum Way {
    Up,
    Down,
}

#[derive(Debug)]
pub struct Playlist {
    folder: Vec<u8>,
    names: StorageNames,
    lines: Vec<Line>,
    /// The first line's.
    line_end: Vec<u8>,
    has_mark: bool,
    last_has_end: bool,
}

impl Playlist {
    /// `path`: the playlist's own full path; its entries are relative to its folder.
    pub fn new(text: &[u8], path: &[u8], names: StorageNames) -> Self {
        let whole = text;
        let text = whole.strip_prefix(BYTE_ORDER_MARK).unwrap_or(whole);
        let lines: Vec<Line> = text
            .split_inclusive(|&c| c == b'\n')
            .map(|line| {
                let text = line
                    .strip_suffix(b"\n")
                    .map_or(line, |line| line.strip_suffix(b"\r").unwrap_or(line));
                Line {
                    text: text.to_vec(),
                    end: line[text.len()..].to_vec(),
                }
            })
            .collect();
        let has_end = |line: Option<&Line>| line.is_some_and(|line| !line.end.is_empty());
        let line_end = if has_end(lines.first()) {
            lines[0].end.clone()
        } else {
            b"\n".to_vec()
        };
        Self {
            folder: folder_of(path).to_vec(),
            names,
            line_end,
            has_mark: text.len() < whole.len(),
            last_has_end: lines.is_empty() || has_end(lines.last()),
            lines,
        }
    }

    /// The full path of each entry in the file's order, whether there is such a file or not.
    pub fn entries(&self) -> Vec<Vec<u8>> {
        let entries = self.lines.iter().filter(|line| line.is_entry());
        entries.map(|line| self.entry_path(&line.text)).collect()
    }

    /// Makes the change. False: a name this format cannot hold (one with a line break). An entry to remove or move that is
    /// not there any more is no failure.
    pub fn apply(&mut self, edit: &Edit) -> bool {
        if edit.change == Change::Make {
            return true;
        }
        let at = self.find(&edit.file, 0, Way::Down);
        match (edit.change, at) {
            (Change::Add, None) => return self.add(&edit.file),
            (Change::Remove, Some(first)) => {
                let mut next = Some(first);
                while let Some(at) = next {
                    let gone = self.block(at);
                    let mut gone = gone.iter();
                    self.lines
                        .retain(|_| !gone.next().copied().unwrap_or(false));
                    next = self.find(&edit.file, 0, Way::Down);
                }
            }
            (Change::Move, Some(at)) => {
                let way = if edit.direction < 0 {
                    Way::Up
                } else {
                    Way::Down
                };
                // On the right side already: nothing to do.
                if let Some(with) = self.find(&edit.other, at, way).filter(|&with| with != at) {
                    self.swap(at.min(with), at.max(with));
                }
            }
            _ => {}
        }
        true
    }

    /// Makes the changes one after another and gives the ones the file cannot hold: a song whose name it cannot, and the
    /// moves that name such a song. They are over when that song is removed again.
    pub fn apply_all(&mut self, edits: &[Edit]) -> Vec<Edit> {
        let mut left: Vec<Edit> = Vec::new();
        for edit in edits {
            let held = self.apply(edit);
            if edit.change == Change::Remove {
                left.retain(|l| {
                    l.file != edit.file && !(l.change == Change::Move && l.other == edit.file)
                });
            } else if !held
                || (edit.change == Change::Move
                    && (is_added(&left, &edit.file) || is_added(&left, &edit.other)))
            {
                left.push(edit.clone());
            }
        }
        left
    }

    pub fn text(&self) -> Vec<u8> {
        let mut out = if self.has_mark {
            BYTE_ORDER_MARK.to_vec()
        } else {
            Vec::new()
        };
        let Some(last) = self.lines.len().checked_sub(1) else {
            // Without a line it would be an empty file, which no scan takes for a playlist.
            return [&out, b"#EXTM3U".as_slice(), &self.line_end].concat();
        };
        for (i, line) in self.lines.iter().enumerate() {
            out.extend_from_slice(&line.text);
            if i < last || self.last_has_end {
                out.extend_from_slice(if line.end.is_empty() {
                    &self.line_end
                } else {
                    &line.end
                });
            }
        }
        out
    }

    fn entry_path(&self, line: &[u8]) -> Vec<u8> {
        let entry = trimmed(line);
        if is_stream(entry) {
            return entry.to_vec();
        }
        // Written on Windows.
        let slashes = entry.iter().map(|&c| if c == b'\\' { b'/' } else { c });
        let entry: Vec<u8> = slashes.collect();
        if entry.starts_with(b"/") {
            clean_path(&entry)
        } else {
            clean_path(&[&self.folder, &entry[..]].concat())
        }
    }

    /// The nearest entry of this file from line `from` on, that one included.
    fn find(&self, file: &[u8], from: usize, way: Way) -> Option<usize> {
        let is =
            |&i: &usize| self.lines[i].is_entry() && self.entry_path(&self.lines[i].text) == file;
        match way {
            Way::Down => (from..self.lines.len()).find(is),
            Way::Up => (0..=from).rev().find(is),
        }
    }

    /// Which lines are the entry's and the ones about it, which stand between the entry before and it.
    fn block(&self, entry: usize) -> Vec<bool> {
        let mut block = vec![false; self.lines.len()];
        block[entry] = true;
        for i in (0..entry).rev().take_while(|&i| !self.lines[i].is_entry()) {
            block[i] = self.lines[i].is_about();
        }
        block
    }

    fn swap(&mut self, a: usize, b: usize) {
        let (in_a, in_b) = (self.block(a), self.block(b));
        let pick = |block: &[bool]| -> Vec<Line> {
            let lines = self.lines.iter().zip(block);
            lines
                .filter(|(_, is_in)| **is_in)
                .map(|(line, _)| line.clone())
                .collect()
        };
        let (mut lines_a, mut lines_b) = (pick(&in_a), pick(&in_b));
        let mut out = Vec::with_capacity(self.lines.len());
        for (i, line) in std::mem::take(&mut self.lines).into_iter().enumerate() {
            if i == a {
                out.append(&mut lines_b);
            } else if i == b {
                out.append(&mut lines_a);
            } else if !in_a[i] && !in_b[i] {
                out.push(line);
            }
        }
        self.lines = out;
    }

    /// At the end, written as the file writes its other entries: from its own folder, unless they are all full paths or
    /// the file is on another storage, and with their slashes.
    fn add(&mut self, file: &[u8]) -> bool {
        let (mut full, mut relative, mut slash, mut back) = (false, false, false, false);
        for line in self.lines.iter().filter(|line| line.is_entry()) {
            let entry = trimmed(&line.text);
            if is_stream(entry) {
                continue;
            }
            *(if entry.starts_with(b"/") {
                &mut full
            } else {
                &mut relative
            }) = true;
            slash |= entry.contains(&b'/');
            back |= entry.contains(&b'\\');
        }
        let near = storage_of(&self.names, file) == storage_of(&self.names, &self.folder);
        let text = if (relative || !full) && near {
            let mut text = self.way_to(file);
            if back && !slash {
                text.iter_mut()
                    .filter(|c| **c == b'/')
                    .for_each(|c| *c = b'\\');
            }
            text
        } else {
            file.to_vec()
        };
        if text.iter().any(|c| matches!(c, b'\r' | b'\n'))
            || !is_entry(&text)
            || self.entry_path(&text) != file
        {
            return false;
        }
        self.lines.push(Line {
            text,
            end: Vec::new(),
        });
        true
    }

    /// The way to a file from the playlist's folder.
    fn way_to(&self, file: &[u8]) -> Vec<u8> {
        let equal = self
            .folder
            .iter()
            .zip(file)
            .take_while(|(a, b)| a == b)
            .count();
        // The folders both have.
        let same = folder_of(&self.folder[..equal]).len();
        let up = self.folder[same..].iter().filter(|c| **c == b'/').count();
        let text = [&b"../".repeat(up), &file[same..]].concat();
        // It would be a comment, or lose its first letters.
        if matches!(text.first(), Some(b'#' | b' ' | b'\t')) {
            [b"./", &text[..]].concat()
        } else {
            text
        }
    }
}

/// Whether these changes add the song.
pub fn is_added(edits: &[Edit], file: &[u8]) -> bool {
    edits
        .iter()
        .any(|e| e.change == Change::Add && e.file == file)
}

/// Shows the changes a file cannot hold ([`Playlist::apply_all`]) over the list of its entries. The songs it does not have
/// go to their places; the file's own keep their order.
pub fn lay_over(files: &mut Vec<Vec<u8>>, left: &[Edit]) {
    for edit in left {
        let place = |file: &[u8]| files.iter().position(|f| f == file);
        let at = place(&edit.file);
        if edit.change == Change::Add {
            if at.is_none() {
                files.push(edit.file.clone());
            }
            continue;
        }
        let (Some(at), Some(with)) = (at, place(&edit.other)) else {
            continue;
        };
        if at == with || (edit.direction < 0) == (at < with) {
            continue;
        }
        // On the wrong side: the one the file does not have moves past the other.
        let own = is_added(left, &edit.file);
        let (from, past) = if own { (at, with) } else { (with, at) };
        let song = files.remove(from);
        let past = if past > from { past - 1 } else { past };
        let before = own == (edit.direction < 0);
        files.insert(if before { past } else { past + 1 }, song);
    }
}

/// One of the playlists there are before a scan, as [`merge_scan`] has to know it.
#[derive(Clone, Debug)]
pub struct Known {
    pub path: Vec<u8>,
    pub has_changes: bool,
    pub last_edit: u64,
}
crate::wire_struct!(Known {
    path,
    has_changes,
    last_edit
});

/// A playlist after a scan: a known one as it is, or one that was found, with the changes of a known one.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Merged {
    Known(usize),
    Found(usize, Option<usize>),
}

/// Puts what a scan found in the .m3u files in the place of the playlists it is to replace. Kept as they are: the ones
/// made in Nano, one the player changed since the scan began (`scan`, as the changes are counted), and one whose file is
/// away with changes it could not take. One deleted since then (`deleted`: path and count) stays away, though the scan
/// read its file. True when the outcome is not just what the scan found.
pub fn merge_scan(
    now: &[Known],
    found: &[&[u8]],
    scan: u64,
    deleted: &[(&[u8], u64)],
) -> (Vec<Merged>, bool) {
    let (own, mut before): (Vec<_>, Vec<_>) = (0..now.len()).partition(|&i| now[i].path.is_empty());
    let mut merged: Vec<Merged> = own.into_iter().map(Merged::Known).collect();
    let mut differs = false;
    for (i, path) in found.iter().enumerate() {
        if deleted
            .iter()
            .any(|(gone, when)| gone == path && *when > scan)
        {
            differs = true;
            continue;
        }
        let was = before
            .iter()
            .position(|&b| now[b].path == *path)
            .map(|at| before.remove(at));
        match was {
            Some(was) if now[was].last_edit > scan => {
                differs = true;
                merged.push(Merged::Known(was));
            }
            was => merged.push(Merged::Found(i, was)),
        }
    }
    for i in before {
        if now[i].has_changes || now[i].last_edit > scan {
            differs = true;
            merged.push(Merged::Known(i));
        }
    }
    (merged, differs)
}

pub fn in_card_folder(path: &[u8]) -> bool {
    let card = folder_of(path)
        .strip_suffix(CARD_FOLDER)
        .and_then(|card| card.strip_suffix(b"/"));
    card.is_some_and(|card| !card.is_empty())
}

/// The name as a file on any card can have it: exFAT and FAT forbid some characters and a dot or space at the end, and no
/// scan reads a name that begins with a dot. Cut to `most` bytes between two characters.
pub fn file_name_for(name: &[u8], most: usize) -> Vec<u8> {
    let allowed = |&c: &u8| {
        if c < 0x20 || c == 0x7f || b"\"*/:<>?\\|".contains(&c) {
            b'_'
        } else {
            c
        }
    };
    let mut out: Vec<u8> = scan::trim_start(name, b" ").iter().map(allowed).collect();
    if let Some(first @ b'.') = out.first_mut() {
        *first = b'_';
    }
    let out = bytes::trim_end(scan::cut(&out, most), b" .");
    if out.is_empty() {
        b"Playlist".to_vec()
    } else {
        out.to_vec()
    }
}

/// Names on a card that differ only in case are one file.
pub fn same_file_name(a: &[u8], b: &[u8]) -> bool {
    a.eq_ignore_ascii_case(b)
}

/// A playlist as [`names_in_folder`] has to know it. One kept on the device has no path.
#[derive(Clone, Debug)]
pub struct Listed {
    pub path: Vec<u8>,
    pub name: Vec<u8>,
    pub files: Vec<Vec<u8>>,
}
crate::wire_struct!(Listed { path, name, files });

/// For each playlist kept on the device until now the name it gets in `folder`, which was scanned: where the card has one
/// of that name it stays, and the device's becomes "<name> (<device>)" (OA-64 A29). None for one that the card has with
/// all of its songs: it is there already, from a move that a power cut kept Nano from noting.
pub fn names_in_folder(lists: &[Listed], folder: &[u8], device: &[u8]) -> Vec<Option<Vec<u8>>> {
    const MOST_DEVICE_BYTES: usize = 60;
    let file = |name: &[u8], end: &str| [folder, name, end.as_bytes()].concat();
    // Those that get a file on the way count too; one that goes has none.
    let mut paths: Vec<Vec<u8>> = lists.iter().map(|list| list.path.clone()).collect();
    let holder = |paths: &[Vec<u8>], name: &[u8]| {
        let names = [file(name, ".m3u8"), file(name, ".m3u")];
        paths
            .iter()
            .position(|path| names.iter().any(|name| same_file_name(path, name)))
    };
    let mut out = Vec::new();
    for (i, list) in lists
        .iter()
        .enumerate()
        .filter(|(_, list)| list.path.is_empty())
    {
        let mut name = file_name_for(&list.name, MOST_NAME_BYTES);
        if let Some(there) = holder(&paths, &name) {
            if list.files.iter().all(|f| lists[there].files.contains(f)) {
                out.push(None);
                continue;
            }
            if !device.is_empty() {
                name = [
                    &name[..],
                    b" (",
                    &file_name_for(device, MOST_DEVICE_BYTES),
                    b")",
                ]
                .concat();
            }
            let base = name.clone();
            let mut number = 2;
            while holder(&paths, &name).is_some() {
                name = [&base[..], format!(" {number}").as_bytes()].concat();
                number += 1;
            }
        }
        paths[i] = file(&name, ".m3u8");
        out.push(Some(name));
    }
    out
}

/// The longest name of a playlist's file, without its ending.
pub const MOST_NAME_BYTES: usize = 120;

#[cfg(test)]
mod tests;
