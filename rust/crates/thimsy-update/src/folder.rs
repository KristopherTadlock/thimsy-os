// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Folders on the games drive: the programs' (programs.rs), and the update's, Linux/var/update, with the files a waiting
//! update has:
//!
//! ```text
//! system.bak         the old system, byte for byte as it was on the card
//! system.new         what makes the new one: "THIMNEW1", the number of runs (u32) and of own blocks (u32), the system's
//!                    size (u64), the runs (block_map.rs), zeroes up to a multiple of 4096, and then the update's own
//!                    blocks
//! programs.folders   the folders of Linux/opt that the old or the new system's list has, one a line, when there are
//!                    programs: what is left over there is deleted once the update has ended
//! ```
//!
//! The drive is the user's: anything may lie under these names. So the folder is opened step by step below the drive's own
//! folder and no link is followed, a file is made new after the old name was removed, and what is read is a plain file or
//! nothing. What the files hold is trusted by their SHA-256 in the record.

use std::ffi::{CStr, CString};
use std::fs::{File, OpenOptions};
use std::io;
use std::os::fd::{AsRawFd, OwnedFd};
use std::os::unix::fs::OpenOptionsExt;

use thimsy_base::{path, show, sys};

use crate::block_map::{self, BLOCK, BlockMap, RUN_BYTES, blocks_of};
use crate::bytes::{get32, get64, put32, put64};
use crate::disk::{Disk, why};
use crate::kernel;

pub const UPDATE: &str = "Linux/var/update";
pub const BACKUP: &str = "system.bak";
pub const NEW: &str = "system.new";
pub const FOLDERS: &str = "programs.folders";

const NEW_MAGIC: &[u8; 8] = b"THIMNEW1";
const HEAD_FIXED: usize = 24;

pub struct Folder {
    fd: OwnedFd,
    /// The drive's own folder, and this one, for messages.
    #[cfg_attr(not(test), expect(dead_code))]
    drive: String,
    name: String,
}

fn c_name(name: &[u8]) -> io::Result<CString> {
    sys::c_string(name)
}

impl Folder {
    /// Opens `below` (one name or several) in the drive's folder; `create` makes what is missing of it.
    pub fn open(drive: &[u8], below: &str, create: bool) -> Result<Self, String> {
        let drive_name = show(drive).into_owned();
        let mut fd: OwnedFd = OpenOptions::new()
            .read(true)
            .custom_flags(sys::O_DIRECTORY)
            .open(path(drive))
            .map_err(|e| format!("cannot open {drive_name}: {}", why(&e)))?
            .into();
        let mut name = drive_name.clone();
        for part in below.split('/') {
            name = format!("{name}/{part}");
            let part = c_name(part.as_bytes()).map_err(|e| why(&e))?;
            if create
                && let Err(e) = kernel::make_folder(&fd, &part)
                && sys::code(&e) != sys::EEXIST
            {
                return Err(format!("cannot make {name}: {}", why(&e)));
            }
            let flags = sys::O_RDONLY | sys::O_DIRECTORY | sys::O_NOFOLLOW;
            fd = sys::open_at(fd.as_raw_fd(), &part, flags)
                .map_err(|e| format!("cannot open {name}: {}", why(&e)))?;
        }
        Ok(Self {
            fd,
            drive: drive_name,
            name,
        })
    }

    fn shown(&self, name: &str) -> String {
        format!("{}/{name}", self.name)
    }

    pub fn read(&self, name: &str) -> Result<Disk, String> {
        let shown = self.shown(name);
        let flags = sys::O_RDONLY | sys::O_NOFOLLOW | sys::O_NONBLOCK;
        let fd = c_name(name.as_bytes())
            .and_then(|name| sys::open_at(self.fd.as_raw_fd(), &name, flags))
            .map_err(|e| format!("cannot open {shown}: {}", why(&e)))?;
        Disk::adopt(File::from(fd), shown, false)
    }

    /// A new file, whose writes may go on past its end.
    pub fn make(&self, name: &str, mode: u32) -> Result<Disk, String> {
        let shown = self.shown(name);
        self.remove(name.as_bytes());
        let file = c_name(name.as_bytes())
            .and_then(|name| kernel::make_file(&self.fd, &name, mode))
            .map_err(|e| format!("cannot make {shown}: {}", why(&e)))?;
        Disk::adopt(file, shown, true)
    }

    /// What is under the name, itself and not where a link leads.
    fn about(&self, name: &CStr) -> io::Result<std::fs::Metadata> {
        let fd = sys::open_at(self.fd.as_raw_fd(), name, sys::O_PATH | sys::O_NOFOLLOW)?;
        File::from(fd).metadata()
    }

    /// The size of the plain file under the name.
    pub fn size_of(&self, name: &str) -> Option<u64> {
        let about = self.about(&c_name(name.as_bytes()).ok()?).ok()?;
        about.is_file().then_some(about.len())
    }

    /// In the kernel's order.
    pub fn names(&self) -> Vec<Vec<u8>> {
        let flags = sys::O_RDONLY | sys::O_DIRECTORY;
        sys::open_at(self.fd.as_raw_fd(), c".", flags)
            .and_then(sys::Names::new)
            .into_iter()
            .flatten()
            .map(CString::into_bytes)
            .filter(|name| name != b"." && name != b"..")
            .collect()
    }

    /// Gives a file another name, over what has it.
    pub fn rename(&self, from: &str, to: &str) -> Result<(), String> {
        #[cfg(test)]
        crate::tests::watch::before_rename(&self.shown(from), &self.shown(to));
        c_name(from.as_bytes())
            .and_then(|from| kernel::rename(&self.fd, &from, &c_name(to.as_bytes())?))
            .map_err(|e| format!("cannot rename {}: {}", self.shown(from), why(&e)))
    }

    /// True when nothing is under the name afterwards.
    pub fn remove(&self, name: &[u8]) -> bool {
        let Ok(c_name) = c_name(name) else {
            return false;
        };
        let about = match self.about(&c_name) {
            Ok(about) => about,
            Err(e) => return sys::code(&e) == sys::ENOENT,
        };
        #[cfg(test)]
        if about.is_file() {
            crate::tests::watch::before_remove(&self.shown(&show(name)));
        }
        kernel::remove(&self.fd, &c_name, about.is_dir()).is_ok()
    }

    /// The names and the files are on the card.
    pub fn sync(&self) -> Result<(), String> {
        kernel::sync_all(&self.fd)
            .map_err(|e| format!("cannot sync {}: {}", self.name, why(&e)))?;
        #[cfg(test)]
        crate::tests::watch::flushed(&self.drive);
        Ok(())
    }

    /// What is free on the drive, and what one file's length is rounded up to there.
    pub fn room(&self) -> io::Result<(u64, u64)> {
        let room = kernel::room(&self.fd);
        #[cfg(test)]
        let room = room.map(|(free, cluster)| (crate::tests::watch::free(free), cluster));
        room
    }
}

/// system.new's head for a map.
pub fn new_file_head(map: &BlockMap, own: u32, root_size: u64) -> Vec<u8> {
    let mut head = vec![0; HEAD_FIXED];
    head[..8].copy_from_slice(NEW_MAGIC);
    put32(&mut head, 8, map.len() as u32);
    put32(&mut head, 12, own);
    put64(&mut head, 16, root_size);
    head.extend(block_map::encode(map));
    head.resize(head.len().next_multiple_of(BLOCK as usize), 0);
    head
}

/// What system.new says of itself.
pub struct NewFile {
    pub map: BlockMap,
    pub root_size: u64,
    /// Where the own blocks start in the file.
    pub blocks_at: u64,
}

impl NewFile {
    pub fn read(file: &Disk, old_size: u64) -> Result<Self, String> {
        let mut head = [0; HEAD_FIXED];
        file.read(0, &mut head)?;
        let (runs, own) = (get32(&head, 8), get32(&head, 12));
        let root_size = get64(&head, 16);
        let length = u64::from(runs) * RUN_BYTES as u64;
        let blocks_at = (HEAD_FIXED as u64 + length).next_multiple_of(BLOCK);
        let own_bytes = file.size().checked_sub(blocks_at);
        if head[..8] != *NEW_MAGIC || runs == 0 || own_bytes != Some(u64::from(own) * BLOCK) {
            return Err("system.new is not what was prepared".into());
        }
        let mut runs = vec![0; length as usize];
        file.read(HEAD_FIXED as u64, &mut runs)?;
        Ok(Self {
            map: block_map::decode(&runs, blocks_of(root_size), blocks_of(old_size), own)?,
            root_size,
            blocks_at,
        })
    }
}
