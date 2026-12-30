// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The programs' files on the games drive (linux/docs/programs.md 1.1, 4.3 and 4.6): what is there, by name and size
//! alone, taking a group away, and the folder tree the user sees. Folders are opened part by part from the drive
//! without following a link: the drive is the user's, and a computer can write it.

use std::collections::btree_map::Entry;
use std::collections::{BTreeMap, BTreeSet};
use std::ffi::{CStr, CString};
use std::fs::{File, Metadata, OpenOptions};
use std::io::{self, Write};
use std::os::fd::{AsFd, AsRawFd};
use std::os::unix::fs::{MetadataExt, OpenOptionsExt, fchown};

use thimsy_base::sys::{
    EEXIST, ENOENT, EPERM, Names, O_DIRECTORY, O_NOFOLLOW, O_NONBLOCK, O_PATH, O_RDONLY, c_string,
    code, open_at,
};
use thimsy_base::users::{GID_NANO, UID_NANO};
use thimsy_base::{atomic_file, path as as_path};

use super::sys::{self, O_CREAT, O_EXCL, O_TRUNC, O_WRONLY};
use crate::core::programs::{
    FileState, FileStates, PROGRAMS_FOLDER, Program, is_file_of, is_file_or_part_of,
};

const FOLDER_FLAGS: i32 = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
const README: &CStr = c"README.txt";
const README_PART: &CStr = c"README.txt.part";

/// A program's file as a launch found it damaged: that holds until the file is another one.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct FileMark {
    size: u64,
    changed: (i64, i64),
}

/// By the file's name
pub type Marks = BTreeMap<String, FileMark>;

impl FileMark {
    fn new(about: &Metadata) -> Self {
        Self {
            size: about.size(),
            changed: (about.mtime(), about.mtime_nsec()),
        }
    }

    /// The program's file as it is now.
    pub fn of(drive: &[u8], program: &Program) -> io::Result<Self> {
        let folder = open_folder_of(drive, program)?;
        about_in(&folder, &program.file).map(|about| Self::new(&about))
    }
}

fn open_drive(drive: &[u8]) -> io::Result<File> {
    let mut options = OpenOptions::new();
    options.read(true).custom_flags(O_DIRECTORY);
    options.open(as_path(drive))
}

fn open_in(folder: &File, name: &CStr, flags: i32) -> io::Result<File> {
    open_at(folder.as_raw_fd(), name, flags).map(File::from)
}

fn open_folder_of(drive: &[u8], program: &Program) -> io::Result<File> {
    let mut at = open_drive(drive)?;
    let folders = [PROGRAMS_FOLDER, &program.folder];
    for part in folders.iter().flat_map(|path| path.split('/')) {
        at = open_in(&at, &c_string(part.as_bytes())?, FOLDER_FLAGS)?;
    }
    Ok(at)
}

/// What has the name in the folder, a link itself.
fn about_in(folder: &File, name: &str) -> io::Result<Metadata> {
    open_in(folder, &c_string(name.as_bytes())?, O_PATH | O_NOFOLLOW)?.metadata()
}

fn names_in(folder: &File) -> Vec<CString> {
    let names = open_at(folder.as_raw_fd(), c".", FOLDER_FLAGS).and_then(Names::new);
    names.into_iter().flatten().collect()
}

/// Each listed program's file on the drive at `drive`. Marks of files that have changed or gone are dropped.
pub fn look_at<'a>(drive: &[u8], list: &'a [Program], damaged: &mut Marks) -> FileStates {
    let mut names = BTreeMap::new();
    let mut marked = BTreeSet::new();
    let mut state_of = |program: &'a Program| {
        let Ok(folder) = open_folder_of(drive, program) else {
            return FileState::Missing;
        };
        if let Ok(about) = about_in(&folder, &program.file)
            && about.is_file()
        {
            if damaged.get(&program.file) == Some(&FileMark::new(&about)) {
                marked.insert(program.file.clone());
                return FileState::Damaged;
            }
            return match about.size() == program.size {
                true => FileState::Ok,
                false => FileState::Damaged,
            };
        }
        let names = match names.entry(&program.folder) {
            Entry::Occupied(known) => known.into_mut(),
            Entry::Vacant(new) => new.insert(names_in(&folder)),
        };
        let mut names = names.iter();
        match names.any(|name| is_file_of(&program.id, name.to_bytes())) {
            true => FileState::Other,
            false => FileState::Missing,
        }
    };
    let states = list.iter().map(|p| (p.id.clone(), state_of(p))).collect();
    damaged.retain(|file, _| marked.contains(file));
    states
}

/// Deletes the group's files, those of other versions and half written ones too. All that can be deleted go; the first
/// error comes back.
pub fn remove_group(drive: &[u8], list: &[Program], group: &str) -> io::Result<()> {
    let mut first = Ok(());
    let mut note = |result: io::Result<()>| match result {
        // Not there: gone already.
        Err(e) if code(&e) != ENOENT && first.is_ok() => first = Err(e),
        _ => {}
    };
    for program in list.iter().filter(|p| p.group == group) {
        let folder = match open_folder_of(drive, program) {
            Ok(folder) => folder,
            Err(e) => {
                note(Err(e));
                continue;
            }
        };
        let mut gone = false;
        for name in names_in(&folder) {
            if is_file_or_part_of(&program.id, name.to_bytes()) {
                let removed = sys::remove_in(&folder, &name, false);
                gone |= removed.is_ok();
                note(removed);
            }
        }
        if gone {
            note(folder.sync_all());
        }
    }
    first
}

// ---- The folder tree ------------------------------------------------------------------------------------------------

/// What is on a file system with owners is nano's, as all of the drive.
fn give_to_nano(file: &File) -> io::Result<()> {
    match fchown(file, Some(UID_NANO), Some(GID_NANO)) {
        Err(e) if code(&e) == EPERM => Ok(()), // exFAT has none
        given => given,
    }
}

/// Makes the folder when it is missing, and opens it.
fn make_folder_in(parent: &File, name: &CStr) -> io::Result<File> {
    let made = match sys::make_dir_in(parent.as_fd(), name, 0o755) {
        Err(e) if code(&e) == EEXIST => false,
        made => made.map(|()| true)?,
    };
    let folder = open_in(parent, name, FOLDER_FLAGS)?;
    if made {
        give_to_nano(&folder)?;
    }
    Ok(folder)
}

fn make_file_in(parent: &File, name: &CStr, text: &[u8], how: i32) -> io::Result<()> {
    // A FIFO of that name is not waited for: it is an error, at the latest when it is synced.
    let flags = O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | how;
    let mut file = sys::open_in(parent, name, flags, 0o644)?;
    file.write_all(text)?;
    give_to_nano(&file)?;
    file.sync_all()
}

pub fn tree_is_there(drive: &[u8]) -> bool {
    let readme = [drive, b"/Linux/", README.to_bytes()].concat();
    std::fs::symlink_metadata(as_path(&readme)).is_ok()
}

/// The folders of `Linux/`, the .nomedia files and last README.txt, a copy of `readme`: what is missing of them.
/// Nothing is replaced. After an error there is no README, so it is done again.
pub fn make_tree(drive: &[u8], readme: &[u8]) -> io::Result<()> {
    let text = atomic_file::read(readme).map_err(|_| io::Error::from_raw_os_error(ENOENT))?;
    let linux = make_folder_in(&open_drive(drive)?, c"Linux")?;
    // Each with a folder in it, and whether Android's media scan passes it by
    let folders: [(&CStr, Option<&CStr>, bool); 5] = [
        (c"opt", None, true),
        (c"usr", Some(c"local"), true),
        (c"home", Some(c"player"), false),
        (c"etc", None, true),
        (c"var", Some(c"update"), true),
    ];
    for (name, below, no_media) in folders {
        let folder = make_folder_in(&linux, name)?;
        if let Some(below) = below {
            make_folder_in(&folder, below)?;
        }
        if no_media {
            match make_file_in(&folder, c".nomedia", b"", O_EXCL) {
                Err(e) if code(&e) == EEXIST => {}
                made => made?,
            }
        }
    }
    make_file_in(&linux, README_PART, &text, O_TRUNC)?;
    sys::rename_in(&linux, README_PART, README)?;
    let _ = linux.sync_all();
    Ok(())
}
