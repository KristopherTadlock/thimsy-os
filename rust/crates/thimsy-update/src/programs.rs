// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The programs on the games drive as an update sees them (linux/docs/programs.md, 1 and 6): the list a system has of
//! them, their files below Linux/opt, copying one there, and deleting what no system in use names. A system without the
//! list has its programs in itself, and nothing here is done for it.

use std::collections::BTreeSet;

use thimsy_base::{json, show};

use crate::card::{CHUNK, Moved, QUIET, hash_range, part};
use crate::disk::Disk;
use crate::folder::Folder;
use crate::hash::{Sha256, is_sha256_hex};
use crate::update_file::Failed;

pub const FOLDER: &str = "Linux/opt";
pub const LIST: &str = "/usr/share/thimsy/programs.json";
pub const MAX_LIST: u64 = 1 << 20;

const HEX_IN_NAME: usize = 12;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Program {
    pub id: String,
    pub group: String,
    pub folder: String,
    pub file: String,
    pub sha: String,
    pub size: u64,
}

#[derive(Clone, Debug, Default)]
pub struct ProgramList {
    pub programs: Vec<Program>,
}

fn is_word(text: &[u8]) -> bool {
    (1..=48).contains(&text.len())
        && text
            .iter()
            .all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9' | b'_' | b'-'))
}

fn is_id(text: &[u8]) -> bool {
    is_word(text) && !matches!(text[0], b'_' | b'-')
}

/// One or two parts of [a-z0-9_-].
fn is_folder(text: &[u8]) -> bool {
    text.splitn(2, |c| *c == b'/').all(is_word)
}

/// <id>-<12 hex digits>.img, or that with .part behind it.
fn is_file(name: &[u8]) -> bool {
    let name = match name.strip_suffix(b".part") {
        Some(rest) if !rest.is_empty() => rest,
        _ => name,
    };
    let Some(name) = name.strip_suffix(b".img") else {
        return false;
    };
    let Some((id, rest)) = name
        .len()
        .checked_sub(HEX_IN_NAME + 1)
        .and_then(|at| name.split_at_checked(at))
    else {
        return false;
    };
    let hex = |c: &u8| matches!(c, b'0'..=b'9' | b'a'..=b'f');
    is_id(id) && rest[0] == b'-' && rest[1..].iter().all(hex)
}

fn below(folder: &str) -> String {
    format!("{FOLDER}/{folder}")
}

impl Program {
    /// Below Linux/opt.
    pub fn path(&self) -> String {
        format!("{}/{}", self.folder, self.file)
    }

    /// The size of the file under the program's name on the drive.
    pub fn size_there(&self, games: &[u8]) -> Option<u64> {
        let folder = Folder::open(games, &below(&self.folder), false).ok()?;
        folder.size_of(&self.file)
    }

    pub fn is_there(&self, games: &[u8]) -> bool {
        self.size_there(games) == Some(self.size)
    }

    /// The same, and every byte is the list's: a launch may have found a bad block in a file of the right size.
    pub fn is_whole(&self, games: &[u8]) -> bool {
        let name = [games, b"/", below(&self.path()).as_bytes()].concat();
        self.is_there(games)
            && Disk::open(&name, false).is_ok_and(|file| {
                file.flush().is_ok() // what the card has, not what is in memory
                    && hash_range(&file, 0, self.size, QUIET).is_ok_and(|sha| sha == self.sha)
            })
    }

    /// Puts the program's file, at `at` in `from`, into its place: beside it as <file>.part, flushed, read back, and only
    /// then under its name. The folder is not flushed. The reasons of an error are damaged, io and readback; nothing of the
    /// file is left then.
    pub fn copy(
        &self,
        games: &[u8],
        (from, at): (&Disk, u64),
        writing: Moved,
        reading: Moved,
    ) -> Result<(), Failed> {
        let failed = |reason: &str, why: &str| {
            Failed::new(reason, format!("{reason}: {}: {why}", self.path()))
        };
        let io = |why: String| failed("io", &why);
        let folder = Folder::open(games, &below(&self.folder), true).map_err(io)?;
        let part_name = format!("{}.part", self.file);
        let write = || {
            let file = folder.make(&part_name, 0o644).map_err(io)?;
            let mut buffer = vec![0; CHUNK];
            let mut sha = Sha256::new();
            let mut done = 0;
            while done < self.size {
                let part = part(&mut buffer, self.size - done);
                from.read(at + done, part)
                    .map_err(|why| failed("damaged", &why))?;
                file.write(done, part).map_err(io)?;
                sha.update(part);
                done += part.len() as u64;
                writing(part.len() as u64);
            }
            if sha.hex() != self.sha {
                return Err(failed("damaged", "it is not what the list names"));
            }
            file.flush().map_err(io)?;
            if hash_range(&file, 0, self.size, reading).map_err(io)? != self.sha {
                return Err(failed("readback", "it reads back different"));
            }
            drop(file);
            folder.rename(&part_name, &self.file).map_err(io)
        };
        write().inspect_err(|_| {
            folder.remove(part_name.as_bytes());
        })
    }
}

impl ProgramList {
    /// An error for a list of another format, or one with an entry whose file could be anywhere but in its own folder.
    pub fn parse(text: &[u8]) -> Result<Self, String> {
        let list = json::parse(text, json::ParseOptions::default())
            .map_err(|why| format!("the programs' list: {why}"))?;
        let json::Value::Array(entries) = &list["programs"] else {
            return Err("the programs' list has another format".into());
        };
        if list["format"].as_int() != Some(1) {
            return Err("the programs' list has another format".into());
        }
        let mut ids = BTreeSet::new();
        let programs = entries.iter().map(|entry| {
            let field = |key: &str| entry[key].as_bytes().unwrap_or_default();
            let wrong = || format!("the programs' list: entry {}", show(field("id")));
            // The file's name follows from the id and the hash, so what is written and deleted is a program's.
            let good = is_id(field("id"))
                && is_id(field("group"))
                && is_folder(field("folder"))
                && is_sha256_hex(field("sha256"));
            let size = entry["size"]
                .as_int()
                .and_then(|size| u64::try_from(size).ok());
            let (true, Some(size @ 1..)) = (good, size) else {
                return Err(wrong());
            };
            let text = |key| show(field(key)).into_owned();
            let program = Program {
                id: text("id"),
                group: text("group"),
                folder: text("folder"),
                file: text("file"),
                sha: text("sha256"),
                size,
            };
            let name = format!("{}-{}.img", program.id, &program.sha[..HEX_IN_NAME]);
            if field("file") != name.as_bytes() || !ids.insert(program.id.clone()) {
                return Err(wrong());
            }
            Ok(program)
        });
        Ok(Self {
            programs: programs.collect::<Result<_, _>>()?,
        })
    }

    pub fn find(&self, id: &str) -> Option<&Program> {
        self.programs.iter().find(|p| p.id == id)
    }

    pub fn folders(&self) -> BTreeSet<String> {
        self.programs.iter().map(|p| p.folder.clone()).collect()
    }
}

/// Deletes, in these folders of Linux/opt and in those of the lists, the program files that none of the lists names, and
/// flushes. Without a list nothing is deleted. What cannot be deleted stays: the next settle tries again.
pub fn clean(games: &[u8], in_use: &[&ProgramList], mut folders: BTreeSet<Vec<u8>>) {
    if in_use.is_empty() {
        return;
    }
    let programs = || in_use.iter().flat_map(|list| &list.programs);
    let named: BTreeSet<Vec<u8>> = programs().map(|p| p.path().into()).collect();
    let listed: BTreeSet<Vec<u8>> = programs().map(|p| p.folder.clone().into()).collect();
    folders.extend(listed.iter().cloned());
    for name in folders {
        if !is_folder(&name) {
            continue;
        }
        let path = below(&show(&name));
        let Ok(folder) = Folder::open(games, &path, false) else {
            continue;
        };
        let mut gone = false;
        for file in folder.names() {
            if is_file(&file) && !named.contains(&[&name, &b"/"[..], &file].concat()) {
                gone |= folder.remove(&file);
            }
        }
        if !gone {
            continue;
        }
        let _ = folder.sync();
        if !listed.contains(&name)
            && let Some((above, last)) = path.rsplit_once('/')
            && let Ok(above) = Folder::open(games, above, false)
        {
            above.remove(last.as_bytes()); // when it is empty
        }
    }
}
